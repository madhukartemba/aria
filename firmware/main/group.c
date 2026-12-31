// Leader side of synchronized playback: sends what this speaker is about to play to the
// other speakers of its group, with the time at which it will be heard here (docs/sync.md).
//
// The audio core plays as always, only some time later: LEAD_MS, or more
// if one of the others has to play early (output_delay.h). One task reads ahead in its buffer
// (audio_tap_*), sends the packets, and answers questions about our clock and requests for
// lost packets. While nothing plays it keeps a session without audio open, so the followers
// know our clock when the music starts.

#include "group.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "audio.h"
#include "direct.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "psram_task.h"
#include "link_codec.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include "name.h"
#include "net.h"
#include "nvs.h"
#include "output_delay.h"
#include "sleep.h"
#include "stretch.h"
#include "sdkconfig.h"
#include "sync.h"
#include "sync_proto.h"

#if CONFIG_ARIA_SYNC

static const char *TAG = "group";

#if defined(ARP_TABLE_SIZE) && ARP_TABLE_SIZE < GROUP_MAX + 10
#error "lwIP needs room for the addresses of the whole group: see firmware/CMakeLists.txt"
#endif

#define LEAD_MS        200        // from sending a packet until it is due at the speaker that plays first
#define LEAD_STEP_MS   100        // a longer lead costs a break, so not for every step of a slider
#define LATE_US        40000      // less time than this is not enough for a new packet...
#define JOIN_US        150000     // ...so go on with one that is due in this time
#define SENT           320        // packets kept for sending again (0.8 s at 96 kHz), more than the longest lead
#define BURST          4          // new packets at once: the Wi-Fi driver's queue is short
#define TICK_MS        4
#define LOW_TICK_MS    1
#define WINDOW_MS      120        // so much audio may be on its way to a speaker
#define SILENT_US      500000     // with older firmware, which does not tell what it has got (P_GOT)
#define STUCK_US       1000000    // everything gets there too late for so long: leave it alone...
#define REST_US        1000000    // ...at first for this time, then twice as long each time...
#define REST_MAX_US    16000000
#define WELL_US        10000000   // ...until it has worked for so long
// Hard to reach over Wi-Fi: it gets the sound coded (stretch.h), a third of the bytes or less, until there is room again
#define SLOW_US        100000     // a packet has been on its way for so long: half of LEAD_MS...
#define SLOW_AGAIN_US  10000000   // ...twice in this time...
#define SLOW_ONCE_US   1000000    // (what comes so close together counts once)
#define SLOW_SURE_US   150000     // ...or once for so long
#ifndef CALM_US
#define CALM_US        60000000   // coded, and all was well for so long: see whether there is room...
#endif
#define CALM_MAX_US    960000000  // ...or twice as long as the last time if there was not
#define CALM_AGAIN_US  120000000
#define TRY_US         8000000    // for so long it gets the original as well, at first every fourth part of it. That is not heard
#define TRY_SLOW_US    80000      // not for a second then...
#define TRY_PAUSES     3          // ...and there is no room if that has happened so often
#define ENCODER_US     10000000   // until its memory is given back
#define SKIPPED_US     2500000    // what is missing within this time after sound was left out is not the Wi-Fi's fault
#define AGAIN_BAD      20         // one of so many packets had to be sent again: that is a lot
#define CODED          64         // kept for sending again: 0.96 s
#define AGAIN_MAX      24         // packets sent again for every P_GOT
#define IDLE_MS        50         // without a group
#define HELLO_US       500000     // after the first three
#define END_US         50000
#define ALIVE_US       3000000    // heard from a member since then
#define SEARCH_US      20000000   // between searches for members that are away
// Low delay (docs/link.md): line-in and USB go straight to the others
#define LOW_LEAD_MS    25         // instead of LEAD_MS; the output's own buffers come on top
#define LOW_STEP_MS    20
#define BEACON_US      500000
#define LOW_SURE_US    2000000    // everybody has to hear us for this long first
#define LOW_BAD        10         // pieces lost in a second (5 %)...
#define LOW_BAD_TIMES  4          // ...in so many reports in a row: over the router for a while
#define LOW_AGAIN_US   60000000
#define IDLE_US        2000000    // nothing played here for this long: whoever starts something leads...
#define IDLE_LONG_US   8000000    // ...or whatever had been cut off there and goes on by itself
#define ALONE_US       60000000   // a source has set the volume of what became the leader then
#define HEIR_US        2000000    // so long for the next leader to answer
#define SETTLE_US      10000000   // so long for the others to be ready for the volume of the new leader's source
#define VOLUME_US      100000     // until a volume is sent again...
#define VOLUME_LAST_US 3000000    // ...as long as this

typedef struct {
    uint32_t seq;
    int len;                      // 0 = empty
    int64_t made_us;
    uint8_t data[sizeof(audio_pkt_t) + SYNC_MAX_PCM];
} sent_t;

typedef struct {
    uint32_t seq;                 // of its first packet
    int len;                      // 0 = empty, -1 = some of its packets are missing
    uint8_t data[sizeof(coded_pkt_t) + STRETCH_BYTES];
} coded_t;

typedef struct {
    uint32_t ip;                  // network byte order; 0 = not found yet
    char id[13];                  // "" = not known yet
    bool confirmed;               // it is the right speaker: chosen by address, or it has told its ID
    int64_t heard_us;             // last packet from it
    report_t r;
    bool same;                    // r is from this session
    int bad;                      // reports in a row with too much lost on the direct way
    int64_t got_us;               // the last P_GOT, 0 = it does not send any
    uint32_t got;                 // one past the newest packet that it has got
    uint32_t next;                // the next one for it
    uint32_t settled;             // before this one nothing is on its way
    bool one_more;                // may be sent one although too much is on its way
    int again;                    // so many may be sent again until the next P_GOT
    int64_t late_us, well_us;     // since when everything gets there too late, or in time; 0 = it does not
    int64_t rest_until, rest_us;  // it gets no audio until then; how long the last rest was
    bool coded;                   // it gets CODED packets
    int64_t slow_us;              // when it was last slow; 0 = not lately
    int64_t calm_us, calm_need;   // coded: so long all has been well, and so long it has to be
    int pauses;                   // while the original is tried
    int64_t pause_until;
    int64_t back_us;              // when it got the original again
    bool free;                    // it has played nothing of its own since it is in the group
    bool has_volume;              // that can be set: not a phone's, not with older firmware
    int from, made;               // group_set_volume(): the volume it started from, and what it made of it
    bool known, shared;           // s_settle: from is known, and it has got its share
    int volume;                   // what it has been told...
    bool muted;
    uint32_t volume_seq;          // ...with this P_VOLUME, 0 = it has done so
    int64_t volume_next, volume_until;
} member_t;

static SemaphoreHandle_t s_mx;    // the members
static member_t s_m[GROUP_MAX];
static int s_n;
static uint32_t s_lead_ms = LEAD_MS;   // how far ahead of our own output we send
static uint32_t s_low_ms;         // the same for line-in and USB on the direct way; 0 = they take the router as well
static bool s_low;                // the setting
static int64_t s_low_not_before;
static volatile float s_delay_ms; // group_delay_ms()
static int s_from, s_made = -1;   // like a member's, for this speaker
static uint32_t s_volume_seq;
static int64_t s_alone_at;        // a source has set the volume of only this speaker, ...
static int s_alone_from, s_alone_to;   // ...which was that before

// After group_take(): the source sets the volume for the whole group at about the same time, but the others can only take it
// once they have told theirs, and the old leader once it has stopped playing its own.
static struct {
    int64_t until;                // 0 = all have it
    int from, to;                 // this speaker's before that; what the source wants, -1 = nothing yet
} s_settle;
static int64_t s_played_at;       // this speaker, for the group
static uint32_t s_gone[2 * GROUP_MAX];   // addresses that have just left: tell them to stop
static int s_n_gone;
static TaskHandle_t s_task;
static esp_timer_handle_t s_save_timer;
static volatile bool s_searching;
static int s_fd = -1;
static SemaphoreHandle_t s_fd_mx; // its priority

// The group was given to another speaker, until that says so. Ours has ended before: with two leaders for a moment some
// speakers went from one to the other and back, and stayed with neither.
EXT_RAM_BSS_ATTR static struct {
    uint32_t ip;                  // 0 = nobody
    int64_t until;
    lead_t p;
    member_t m[GROUP_MAX];        // to have the group back if it does not answer
    int n;
} s_heir;

// The current session; group task only.
static struct {
    uint32_t id;
    uint32_t line;                // audio core's line it carries, 0 = no audio
    uint32_t rate;
    int frames, format;
    int stretch;                  // packets that one CODED takes the place of
    int64_t skipped_us;           // when some sound was left out for everybody
    uint32_t seq;                 // next packet
    bool ended;                   // everything has been sent
    int64_t over_at;              // when the last frame has been heard
    int64_t next_hello, next_end;
    int hellos;
    float ppm;
    int coded;                    // FMT_CODED: how many pieces in a row are in C->pieces
} L;
static sent_t *s_sent;
static link_enc_t *s_enc;         // internal RAM, only while it is needed: for low delay or by code_task, never both at once
static SemaphoreHandle_t s_enc_mx;     // code_task is at work, and the session stays the same
typedef struct {
    coded_t sent[CODED];          // like s_sent
    stretch_enc_t enc;
    uint8_t bytes[STRETCH_BYTES];
} helper_t;
static helper_t *H;               // only while somebody is hard to reach. Changes under both s_enc_mx and s_sent_mx
static SemaphoreHandle_t s_sent_mx;
#if CONFIG_ARIA_LOW_DELAY
static struct {                   // internal RAM, only when it is needed
    int32_t pcm[2 * LINK_CODEC_FRAMES];
    float in[2 * LINK_CODEC_FRAMES];
    uint8_t pieces[DIRECT_COPIES][1 + DIRECT_PIECE];   // by seq: length, bytes
    uint8_t packet[sizeof(direct_pkt_t) + DIRECT_COPIES * (1 + DIRECT_PIECE)];
} *C;
#endif

static bool get_encoder(void)
{
    if (!s_enc) s_enc = heap_caps_malloc(sizeof(*s_enc), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return s_enc != NULL;
}

static void free_encoder(void)
{
#if CONFIG_ARIA_LOW_DELAY
    if (C) return;
#endif
    if (H) return;
    heap_caps_free(s_enc);
    s_enc = NULL;
}

// ---- members ------------------------------------------------------------------------------

static void ip_str(uint32_t ip, char out[16])
{
    struct in_addr a = {.s_addr = ip};
    if (ip) inet_ntoa_r(a, out, 16);
    else out[0] = '\0';
}

// NVS `group`/`members`: a line "ID address" for each. Written by a timer, whose stack is in
// internal RAM, as writing flash needs.
static void save(void *arg)
{
    char text[GROUP_MAX * 32] = "";
    size_t o = 0;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_n; i++) {
        char ip[16];
        ip_str(s_m[i].ip, ip);
        o += snprintf(text + o, sizeof(text) - o, "%s %s\n", s_m[i].id[0] ? s_m[i].id : "-", ip[0] ? ip : "-");
    }
    xSemaphoreGive(s_mx);
    nvs_handle_t h;
    if (nvs_open("group", NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t err = nvs_set_str(h, "members", text);
#if CONFIG_ARIA_LOW_DELAY
    if (err == ESP_OK) err = nvs_set_u8(h, "low", s_low);
#endif
    if (err != ESP_OK || nvs_commit(h) != ESP_OK) {
        ESP_LOGW(TAG, "could not save the group");
    }
    nvs_close(h);
}

static void save_soon(void)
{
    esp_timer_stop(s_save_timer);
    esp_timer_start_once(s_save_timer, 1000 * 1000);
}

static void load(void)
{
    char text[GROUP_MAX * 32] = "";
    size_t len = sizeof(text);
    nvs_handle_t h;
    if (nvs_open("group", NVS_READONLY, &h) != ESP_OK) return;
    nvs_get_str(h, "members", text, &len);
#if CONFIG_ARIA_LOW_DELAY
    uint8_t low = 0;
    if (nvs_get_u8(h, "low", &low) == ESP_OK) s_low = low;
#endif
    nvs_close(h);
    char *at;
    for (char *line = strtok_r(text, "\n", &at); line && s_n < GROUP_MAX; line = strtok_r(NULL, "\n", &at)) {
        char id[13], ip[16];
        if (sscanf(line, "%12s %15s", id, ip) != 2) continue;
        member_t m = {0};
        struct in_addr a;
        if (inet_aton(ip, &a)) m.ip = a.s_addr;
        if (strcmp(id, "-")) strlcpy(m.id, id, sizeof(m.id));
        m.confirmed = !m.id[0];   // else once it says so: the address may be another's by now
        if (m.ip || m.id[0]) s_m[s_n++] = m;
    }
}

static bool alive(const member_t *m, int64_t now)
{
    return m->ip && m->heard_us && now - m->heard_us < ALIVE_US;
}

// ---- volume -------------------------------------------------------------------------------

// Its volume belongs to the group's. Caller holds s_mx for all of these.
static bool in_volume(const member_t *m, int64_t now)
{
    return m->has_volume && m->confirmed && alive(m, now) && !m->r.busy;
}

static int volume_of(const member_t *m)
{
    return m->volume_seq ? m->volume : m->r.volume;
}

static bool muted(const member_t *m)
{
    return m->volume_seq ? m->muted : m->r.muted;
}

static void tell_volume(member_t *m, int volume, bool mute, int64_t now)
{
    if (volume == volume_of(m) && mute == muted(m)) return;
    m->volume = volume;
    m->muted = mute;
    if (!s_volume_seq) s_volume_seq = esp_random() | 1;   // not those of before a restart
    if (!++s_volume_seq) s_volume_seq = 1;
    m->volume_seq = s_volume_seq;
    m->volume_next = now;
    m->volume_until = now + VOLUME_LAST_US;
}

static int loudest(int64_t now)
{
    int top = audio_get_volume();
    for (int i = 0; i < s_n; i++) {
        if (in_volume(&s_m[i], now) && volume_of(&s_m[i]) > top) top = volume_of(&s_m[i]);
    }
    return top;
}

// As GroupVolume in the app does it. A step is half a dB, so the balance stays when all move by as many.
static int moved(int from, int top, int to, int limit)
{
    int v = !to ? 0 : !top ? to : !from ? 0 : from + to - top < 1 ? 1 : from + to - top;
    return v < limit ? v : limit;
}

int group_get_volume(void)
{
    if (!s_mx) return audio_get_volume();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int v = loudest(esp_timer_get_time());
    xSemaphoreGive(s_mx);
    return v;
}

// Everybody's share of s_settle.to, from the volumes there were before. anew: it has just been set. Caller holds s_mx.
static void settle(bool anew, int64_t now)
{
    bool all = true;
    for (int i = 0; i < s_n; i++) {
        member_t *m = &s_m[i];
        const bool heard = m->confirmed && alive(m, now) && m->r.h.type == P_REPORT;
        if (heard && m->has_volume && !m->known) {   // also while it is busy
            m->known = true;
            m->from = volume_of(m);
            anew = true;                             // it may be the loudest
        }
        all &= in_volume(m, now) || (heard && !m->has_volume);
    }
    if (s_settle.to >= 0) {
        int top = s_settle.from;
        for (int i = 0; i < s_n; i++) {
            if (s_m[i].known && s_m[i].from > top) top = s_m[i].from;
        }
        if (anew) {
            s_from = s_settle.from;
            s_made = moved(s_from, top, s_settle.to, audio_get_volume_limit());
            audio_set_volume(s_made, true);
        }
        for (int i = 0; i < s_n; i++) {
            member_t *m = &s_m[i];
            if (!in_volume(m, now) || (m->shared && !anew)) continue;
            m->shared = true;
            m->made = moved(m->from, top, s_settle.to, m->r.volume_max);
            tell_volume(m, m->made, muted(m), now);
        }
    }
    if (all || now > s_settle.until) s_settle.until = 0;
}

void group_set_volume(int to)
{
    to = to < 0 ? 0 : to > 100 ? 100 : to;
    if (!s_mx) {
        audio_set_volume(to, true);
        return;
    }
    const int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_settle.until && s_n) {
        s_settle.to = to;
        settle(true, now);
        xSemaphoreGive(s_mx);
        if (s_task) xTaskNotifyGive(s_task);
        return;
    }
    const int own = audio_get_volume();
    if (!s_n) {
        if (!s_alone_at || now - s_alone_at > ALONE_US || own != s_made) s_alone_from = own;
        s_alone_at = now;
        s_alone_to = to;
    }
    bool same = own == s_made;   // nobody has touched them since: go on from the differences there were before
    for (int i = 0; i < s_n; i++) same &= !in_volume(&s_m[i], now) || volume_of(&s_m[i]) == s_m[i].made;
    if (!same) s_from = own;
    int top = s_from;
    for (int i = 0; i < s_n; i++) {
        member_t *m = &s_m[i];
        if (!in_volume(m, now)) continue;
        if (!same) m->from = volume_of(m);
        if (m->from > top) top = m->from;
    }
    s_made = moved(s_from, top, to, audio_get_volume_limit());
    audio_set_volume(s_made, true);
    for (int i = 0; i < s_n; i++) {
        member_t *m = &s_m[i];
        if (!in_volume(m, now)) continue;
        m->made = moved(m->from, top, to, m->r.volume_max);
        tell_volume(m, m->made, muted(m), now);
    }
    xSemaphoreGive(s_mx);
    if (s_task) xTaskNotifyGive(s_task);
}

void group_set_mute(bool mute)
{
    audio_set_mute(mute);
    if (!s_mx) return;
    const int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_n; i++) {
        if (in_volume(&s_m[i], now)) tell_volume(&s_m[i], volume_of(&s_m[i]), mute, now);
    }
    xSemaphoreGive(s_mx);
    if (s_task) xTaskNotifyGive(s_task);
}

void group_note_low_delay(bool on)
{
    if (!s_task || s_n || s_low == on) return;
    s_low = on;
    save_soon();
}

esp_err_t group_set_low_delay(bool on)
{
#if CONFIG_ARIA_LOW_DELAY
    s_low = on;
    s_low_not_before = 0;
    L.next_hello = 0;   // it tells the others to listen
    nvs_handle_t h;
    esp_err_t err = nvs_open("group", NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, "low", on);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

int group_count(void)
{
    return s_n;
}

// The group task does it, so that no more audio is sent after it. Caller holds s_mx.
static void leaves(uint32_t ip)
{
    if (ip && s_n_gone < 2 * GROUP_MAX) s_gone[s_n_gone++] = ip;
}

static void set_members(member_t want[GROUP_MAX], int n)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_n; i++) {
        bool stays = false;
        for (int k = 0; k < n; k++) {
            if (want[k].ip == s_m[i].ip) {
                stays = true;
                if (s_m[i].confirmed) want[k] = s_m[i];
            }
        }
        if (!stays) leaves(s_m[i].ip);
    }
    memcpy(s_m, want, sizeof(s_m));
    s_n = n;
    if (!n) {
        s_lead_ms = LEAD_MS;
        s_low_ms = 0;
    }
    audio_tap_enable(n ? s_lead_ms : 0, s_low_ms);
    xSemaphoreGive(s_mx);
    ESP_LOGI(TAG, "%d other speakers", n);
    save_soon();
}

esp_err_t group_set(const char *list, char *err, size_t err_size)
{
    if (!s_task) {
        strlcpy(err, "Grouping is not running", err_size);
        return ESP_FAIL;
    }
    member_t want[GROUP_MAX] = {0};
    int n = 0;
    for (const char *p = list;;) {
        p += strspn(p, " ,;\r\n\t");
        size_t len = strcspn(p, " ,;\r\n\t");
        if (!len) break;
        char word[16];
        struct in_addr a;
        if (len >= sizeof(word) || (memcpy(word, p, len), word[len] = '\0', !inet_aton(word, &a))) {
            snprintf(err, err_size, "Not an IP address: %.*s", len > 40 ? 40 : (int)len, p);
            return ESP_ERR_INVALID_ARG;
        }
        p += len;
        if (!net_is_neighbour(a.s_addr)) {
            snprintf(err, err_size, "%s is not another speaker on this network", word);
            return ESP_ERR_INVALID_ARG;
        }
        bool twice = false;
        for (int i = 0; i < n; i++) twice |= want[i].ip == a.s_addr;
        if (twice) continue;
        if (n == GROUP_MAX) {
            snprintf(err, err_size, "A group can have %d speakers besides this one", GROUP_MAX);
            return ESP_ERR_INVALID_ARG;
        }
        want[n++] = (member_t){.ip = a.s_addr, .confirmed = true};
    }
    s_heir.ip = 0;
    set_members(want, n);
    return ESP_OK;
}

void group_take(const void *packet, uint32_t old_leader)
{
    lead_t p;
    memcpy(&p, packet, sizeof(p));
    if (!s_task || s_n || !p.n || p.n > LEAD_MAX) return;   // the answer to it got lost
    member_t want[GROUP_MAX] = {0};
    int n = 0;
    for (int i = 0; i < p.n && n < GROUP_MAX; i++) {
        member_t m = {.ip = p.m[i].ip ? p.m[i].ip : old_leader, .confirmed = true};   // a wrong ID still counts (on_report())
        if (!net_is_neighbour(m.ip)) continue;
        memcpy(m.id, p.m[i].id, 12);
        if (strspn(m.id, "0123456789ABCDEF") != strlen(m.id)) continue;
        want[n++] = m;
    }
    const int64_t now = esp_timer_get_time();
    ESP_LOGI(TAG, "the group is ours, because of what plays here");
    if (p.sleep_s) sleep_set_s(p.sleep_s < SLEEP_MAX_MIN * 60 ? (int)p.sleep_s : SLEEP_MAX_MIN * 60);
    set_members(want, n);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    const int own = audio_get_volume();
    const bool set = s_alone_at && now - s_alone_at < ALONE_US && own == s_made;   // only here, before that
    s_settle.from = set ? s_alone_from : own;
    s_settle.to = set ? s_alone_to : -1;
    s_settle.until = now + SETTLE_US;
    s_alone_at = 0;
    s_played_at = now;
    xSemaphoreGive(s_mx);
}

void group_json(char *out, size_t n)
{
    member_t m[GROUP_MAX];
    int count = 0;
    if (s_mx) {
        xSemaphoreTake(s_mx, portMAX_DELAY);
        memcpy(m, s_m, sizeof(m));
        count = s_n;
        xSemaphoreGive(s_mx);
    }
    int64_t now = esp_timer_get_time();
    const int volume = group_get_volume();
    size_t o = snprintf(out, n, "{\"id\":\"%s\",\"max\":%d,", name_id(), GROUP_MAX);
#if CONFIG_ARIA_LOW_DELAY
    o += snprintf(out + o, n - o, "\"low\":%s,\"direct\":%s,", s_low ? "true" : "false", s_low_ms ? "true" : "false");
#endif
    o += snprintf(out + o, n - o, "\"volume\":%d,\"muted\":%s,\"members\":[", volume, audio_get_mute() ? "true" : "false");
    for (int i = 0; i < count && o < n; i++) {
        char ip[16];
        ip_str(m[i].ip, ip);
        bool here = alive(&m[i], now) && m[i].confirmed;
        o += snprintf(out + o, n - o,
                      "%s{\"address\":\"%s\",\"id\":\"%s\",\"state\":\"%s\",\"error_us\":%" PRId32
                      ",\"buffered_ms\":%" PRIu32 ",\"recovered\":%" PRIu32 ",\"lost\":%" PRIu32 ",\"direct\":%s,\"coded\":%s,\"volume\":%d}",
                      i ? "," : "", ip, m[i].id, !here ? "away" : m[i].r.playing ? "playing" : "ready",
                      here ? m[i].r.error_us : 0, here ? m[i].r.buffered_ms : 0, m[i].r.recovered, m[i].r.lost,
                      here && m[i].r.direct ? "true" : "false",
                      here && m[i].coded && H && L.line && L.format != FMT_CODED ? "true" : "false", here && m[i].has_volume ? volume_of(&m[i]) : -1);
    }
    if (o < n) snprintf(out + o, n - o, "]}");
}

// Members that are away may have got another address: ask for their IDs over mDNS. Takes
// two seconds, so not in the group task.
static void search_task(void *arg)
{
    mdns_result_t *all = NULL;
    if (mdns_query_ptr("_aria", "_tcp", 2000, 16, &all) == ESP_OK) {
        int64_t now = esp_timer_get_time();
        for (mdns_result_t *r = all; r; r = r->next) {
            const char *id = NULL;
            for (size_t i = 0; i < r->txt_count; i++) {
                if (!strcmp(r->txt[i].key, "id")) id = r->txt[i].value;
            }
            uint32_t ip = 0;
            for (mdns_ip_addr_t *a = r->addr; a && !ip; a = a->next) {
                if (a->addr.type == ESP_IPADDR_TYPE_V4) ip = a->addr.u_addr.ip4.addr;
            }
            if (!id || !net_is_neighbour(ip)) continue;
            xSemaphoreTake(s_mx, portMAX_DELAY);
            for (int i = 0; i < s_n; i++) {
                if (strcmp(s_m[i].id, id) || (alive(&s_m[i], now) && s_m[i].confirmed) || s_m[i].ip == ip) continue;
                s_m[i].ip = ip;
                s_m[i].confirmed = false;
                s_m[i].heard_us = 0;
                ESP_LOGI(TAG, "%s has moved", id);
                save_soon();
            }
            xSemaphoreGive(s_mx);
        }
        mdns_query_results_free(all);
    }
    s_searching = false;
    psram_task_end();
}

static void search_if_needed(int64_t now)
{
    static int64_t next;
    if (now < next || s_searching || !net_is_connected()) return;
    next = now + SEARCH_US;
    bool needed = false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_n; i++) {
        needed |= s_m[i].id[0] && !(s_m[i].confirmed && alive(&s_m[i], now));
    }
    xSemaphoreGive(s_mx);
    if (!needed) return;
    s_searching = true;
    if (xTaskCreatePinnedToCoreWithCaps(search_task, "group_find", 4096, NULL, 3, NULL, 0,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        s_searching = false;
    }
}

// A speaker that plays early needs its packets earlier. A longer lead is set at once, which may break
// off what plays for a moment; a shorter one waits for the next pause.
static void fit_lead(bool plays, int64_t now)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int early = 0;
    bool company = false;
    for (int i = 0; i < s_n; i++) {
        if (!s_m[i].confirmed || !alive(&s_m[i], now)) continue;
        company = true;
        if (s_m[i].r.delay_ms > early) early = s_m[i].r.delay_ms;
    }
    audio_set_company(company);
    early -= output_delay_ms();   // the others get our own delay on top (send_audio)
    uint32_t lead = LEAD_MS + (early > 0 ? (early + LEAD_STEP_MS - 1) / LEAD_STEP_MS * LEAD_STEP_MS : 0);
    if (s_n && (lead > s_lead_ms || (lead < s_lead_ms && !plays))) {
        ESP_LOGI(TAG, "sending %" PRIu32 " ms ahead", lead);
        s_lead_ms = lead;
        audio_tap_enable(lead, s_low_ms);
    }
#if CONFIG_ARIA_LOW_DELAY
    // Only while everybody who is there hears us. Changing it breaks them off for a moment.
    static int64_t deaf;      // when somebody did not, last
    bool any = false, all = s_low && s_n;
    for (int i = 0; i < s_n; i++) {
        if (!s_m[i].confirmed || !alive(&s_m[i], now)) continue;
        any = true;
        all = all && s_m[i].r.direct;
        if (s_low_ms && s_m[i].bad >= LOW_BAD_TIMES) {
            ESP_LOGW(TAG, "%s loses too much of the direct packets", s_m[i].id);
            s_low_not_before = now + LOW_AGAIN_US;
        }
    }
    if (!any || !all) deaf = now;
    uint32_t low = 0;
    if (any && all && now - deaf > LOW_SURE_US && now >= s_low_not_before) {
        low = LOW_LEAD_MS + (early > 0 ? (early + LOW_STEP_MS - 1) / LOW_STEP_MS * LOW_STEP_MS : 0);
        if (!C && (!get_encoder() || !(C = heap_caps_malloc(sizeof(*C), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)))) {
            ESP_LOGE(TAG, "no memory for the encoder");
            free_encoder();
            s_low_not_before = now + LOW_AGAIN_US;
            low = 0;
        }
    } else if (s_low_ms && s_low && any && now >= s_low_not_before && now - deaf < LOW_SURE_US) {
        low = s_low_ms;       // reports get lost as well
        for (int i = 0; i < s_n; i++) {
            if (s_m[i].confirmed && alive(&s_m[i], now) && !s_m[i].r.direct) low = 0;
        }
    }
    if (low && !s_low_ms) link_codec_prepare();
    if (low != s_low_ms && (!plays || !s_low_ms || !low || low > s_low_ms)) {
        ESP_LOGI(TAG, "line-in and USB: %" PRIu32 " ms ahead%s", low ? low : s_lead_ms, low ? ", directly" : "");
        if (low && !s_low_ms) direct_prepare();
        s_low_ms = low;
        for (int i = 0; i < s_n; i++) s_m[i].bad = 0;
        audio_tap_enable(s_lead_ms, s_low_ms);
    }
    if (C && !s_low && !s_low_ms && L.format != FMT_CODED) {   // this task uses it only for FMT_CODED
        heap_caps_free(C);
        C = NULL;
        free_encoder();
    }
#endif
    xSemaphoreGive(s_mx);
}

// ---- sending ------------------------------------------------------------------------------

static void header(void *pkt, uint8_t type)
{
    *(hdr_t *)pkt = (hdr_t){.magic = {'A', 'S'}, .version = 1, .type = type, .session = L.id};
}

// The clock's few small packets go ahead of other traffic, audio does not: when an access point cannot deliver it, all
// others there would have to wait for that. Measured: a speaker lost its power, and with audio at the high priority
// other devices lost 14 to 100 % of their pings, with the normal one none.
static void tell(uint32_t ip, const void *pkt, size_t len)
{
    static int now_set;
    const int tos = ((const hdr_t *)pkt)->type == P_AUDIO || ((const hdr_t *)pkt)->type == P_CODED ? 0 : 0xB8;
    struct sockaddr_in to = {
        .sin_family = AF_INET,
        .sin_port = htons(CONFIG_ARIA_SYNC_PORT),
        .sin_addr.s_addr = ip,
    };
    xSemaphoreTake(s_fd_mx, portMAX_DELAY);
    if (tos != now_set) setsockopt(s_fd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
    now_set = tos;
    sendto(s_fd, pkt, len, 0, (struct sockaddr *)&to, sizeof(to));
    xSemaphoreGive(s_fd_mx);
}

// In the session that they are in, so before a new one. Returns how many members there are.
static int send_goodbyes(void)
{
    uint32_t to[2 * GROUP_MAX];
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int n = s_n_gone, members = s_n;
    memcpy(to, s_gone, sizeof(to));
    s_n_gone = 0;
    xSemaphoreGive(s_mx);
    end_pkt_t p = {.seq = 0};   // stop now
    header(&p, P_END);
    for (int i = 0; i < 3 * n; i++) tell(to[i % n], &p, sizeof(p));
    return members;
}

// To every member, or only to those that can play now.
static void tell_all(const void *pkt, size_t len, bool audio)
{
    uint32_t to[GROUP_MAX];
    int n = 0;
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_n; i++) {
        if (audio ? s_m[i].confirmed && alive(&s_m[i], now) : s_m[i].ip != 0) to[n++] = s_m[i].ip;
    }
    xSemaphoreGive(s_mx);
    for (int i = 0; i < n; i++) tell(to[i], pkt, len);
}

// An access point goes on trying to deliver what it has got for a speaker that was unplugged: every packet about ten
// times, at its slowest rate and ahead of all other traffic. Three seconds of audio kept a whole home off the
// Wi-Fi for minutes. It also gets there with one that hears it badly. So there must never be much on
// its way. Caller holds s_mx.
static bool has_room(member_t *m, int64_t now)
{
    if (!m->got_us) return now - m->heard_us < SILENT_US;
    if ((int32_t)(m->got - m->settled) > 0) m->settled = m->got;
    if (m->next < m->settled || m->next - m->settled < L.rate * WINDOW_MS / 1000 / L.frames) return true;
    const bool one = m->one_more;   // one for every P_GOT: when it arrives, all before it is settled
    m->one_more = false;
    return one;
}

// What a speaker says it has got came too late, all of it: the way there is jammed. That does not end by itself while
// more is sent, and takes everything else on the same access point down with it. In a home with a repeater the
// Wi-Fi was gone for minutes, but back within a second or two after a stop. ahead: how long before its time the newest
// packet is that has arrived. Caller holds s_mx.
static void watch_way(member_t *m, int64_t ahead, int64_t now)
{
    if (now < m->rest_until) return;
    if (ahead > 0 || m->next <= m->got) {
        m->late_us = 0;
        if (!m->well_us) m->well_us = now;
        if (now - m->well_us > WELL_US) m->rest_us = 0;
        return;
    }
    m->well_us = 0;
    if (!m->late_us) m->late_us = now;
    if (now - m->late_us < STUCK_US) return;
    m->rest_us = !m->rest_us ? REST_US : m->rest_us * 2 < REST_MAX_US ? m->rest_us * 2 : REST_MAX_US;
    m->rest_until = now + m->rest_us;
    m->late_us = 0;
    ESP_LOGW(TAG, "nothing gets to %s in time: a rest of %d s", m->id, (int)(m->rest_us / 1000000));
}

static void longer(member_t *m)
{
    m->calm_need = m->calm_need * 2 < CALM_MAX_US ? m->calm_need * 2 : CALM_MAX_US;
}

static bool trying(const member_t *m)
{
    return m->coded && m->calm_us > m->calm_need;
}

static void go_coded(member_t *m, int64_t now)
{
    m->slow_us = 0;
    m->calm_us = 0;
    m->pauses = 0;
    if (m->coded || !m->r.coded) return;
    m->coded = true;
    if (m->back_us && now - m->back_us < CALM_AGAIN_US) longer(m);
    else m->calm_need = CALM_US;
    ESP_LOGW(TAG, "%s is hard to reach: coded sound for it", m->id);
}

// The Wi-Fi to a speaker does not carry enough (sure: sound is missing or about to be; else a packet took long, which
// happens now and then). Caller holds s_mx.
static void struggles(member_t *m, bool sure, int64_t now)
{
    if (L.format == FMT_CODED) return;
    if (trying(m)) {
        if (!sure && now < m->pause_until) return;
        m->pause_until = now + SLOW_ONCE_US;
        if (!sure && ++m->pauses < TRY_PAUSES) return;
        longer(m);
        ESP_LOGI(TAG, "%s: no room for the original yet, next try in %d s", m->id, (int)(m->calm_need / 1000000));
    } else if (!sure) {
        const int64_t last = m->slow_us;
        if (last && now - last < SLOW_ONCE_US) return;
        m->slow_us = now;
        if (!last || now - last > SLOW_AGAIN_US) return;
    }
    if (!m->coded) {   // often it is our own Wi-Fi that has too much to carry, above 48 kHz nearly always
        for (int i = 0; i < s_n; i++) {
            member_t *x = &s_m[i];
            if (x != m && !x->coded && (L.rate > 48000 || (x->slow_us && now - x->slow_us < SLOW_AGAIN_US))) go_coded(x, now);
        }
    }
    go_coded(m, now);
}

// All is well, and it has said so `since` after the last time. Caller holds s_mx.
static void calm(member_t *m, int64_t since, int64_t now)
{
#if CONFIG_ARIA_CODED_ALWAYS
    m->coded = m->r.coded;
#else
    if (!m->coded || (trying(m) && now < m->pause_until)) return;
    for (int i = 0; i < s_n && !trying(m); i++) {
        if (trying(&s_m[i]) && m->calm_us + since > m->calm_need) return;   // one after the other
    }
    if (since < 1000000) m->calm_us += since;
    if (m->calm_us < m->calm_need + TRY_US) return;
    m->coded = false;
    m->back_us = now;
    m->slow_us = 0;
    ESP_LOGI(TAG, "%s: the original sound again", m->id);
#endif
}

// Whether a coded speaker gets the original of this stretch as well. Caller holds s_mx.
static bool try_original(const member_t *m, uint32_t seq, int64_t now)
{
    const int64_t t = m->calm_us - m->calm_need;
    return t > 0 && now >= m->pause_until && seq / L.stretch % 4 <= t * 4 / TRY_US;
}

// Coding. The sound of the packets, for the encoder; one that is not there is silent.
static void read_sent(int64_t from, float *pcm, int n)
{
    while (n > 0) {
        const int64_t seq = from >= 0 ? from / L.frames : -1;
        const int off = from >= 0 ? (int)(from % L.frames) : 0;
        int k = from >= 0 ? L.frames - off : -from < n ? (int)-from : n;
        if (k > n) k = n;
        const sent_t *s = seq >= 0 ? &s_sent[seq % SENT] : NULL;
        if (!s || !s->len || s->seq != seq) {
            memset(pcm, 0, k * 2 * sizeof(float));
        } else if (L.format == FMT_S16) {
            const uint8_t *in = ((const audio_pkt_t *)s->data)->pcm + 4 * off;
            for (int i = 0; i < 2 * k; i++, in += 2) pcm[i] = (int16_t)(in[0] | in[1] << 8) / 32768.0f;
        } else {
            const uint8_t *in = ((const audio_pkt_t *)s->data)->pcm + 6 * off;
            for (int i = 0; i < 2 * k; i++, in += 3) {
                pcm[i] = (int32_t)((uint32_t)in[0] << 8 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 24) / 2147483648.0f;
            }
        }
        from += k;
        pcm += 2 * k;
        n -= k;
    }
}

// Also for the task that answers, which may come while the session changes
static uint32_t stretch(void)
{
    const int n = L.stretch;
    return n ? n : 1;
}

static const coded_t *coded_of(uint32_t seq)
{
    const coded_t *c = &H->sent[seq / stretch() % CODED];
    return c->len && c->seq == seq ? c : NULL;
}

// The next stretch that somebody needs coded, once for all of them. Returns whether there may be another one.
// Caller holds s_enc_mx, so the session stays the same.
static bool code_one(int64_t now)
{
    static uint32_t session;
    if (!H || !L.line || L.format == FMT_CODED) return false;
    bool any = false;
    const bool ended = L.ended;
    uint32_t from = UINT32_MAX;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    const uint32_t end = L.seq;
    for (int i = 0; i < s_n; i++) {
        const member_t *m = &s_m[i];
        if (!m->coded || !m->confirmed || !alive(m, now) || now < m->rest_until) continue;
        any = true;
        if (m->next < from) from = m->next;
    }
    xSemaphoreGive(s_mx);
    if (!any) return false;
    if (session != L.id) stretch_enc_init(&H->enc, s_enc, L.rate);
    session = L.id;
    if (end > SENT && from < end - SENT) from = end - SENT;
    for (uint32_t k = (from + L.stretch - 1) / L.stretch;; k++) {
        const uint32_t seq = k * L.stretch;
        const uint32_t needs = seq + (STRETCH_FRAMES(L.rate) + STRETCH_AHEAD(L.rate) + L.frames - 1) / L.frames;
        if (seq >= end || (needs > end && !ended)) return false;
        if (coded_of(seq)) continue;
        const sent_t *first = &s_sent[seq % SENT];
        if (first->seq == seq && first->len && ((const audio_pkt_t *)first->data)->play_at < now + LATE_US) continue;
        bool whole = true;
        for (uint32_t q = seq; q < seq + L.stretch && q < end; q++) whole &= s_sent[q % SENT].len && s_sent[q % SENT].seq == q;
        const int len = whole ? stretch_encode(&H->enc, k, read_sent, H->bytes) : 0;
        xSemaphoreTake(s_sent_mx, portMAX_DELAY);
        coded_t *c = &H->sent[k % CODED];
        coded_pkt_t *p = (coded_pkt_t *)c->data;
        header(p, P_CODED);
        p->seq = c->seq = seq;
        p->flags = 0;
        p->play_at = ((const audio_pkt_t *)first->data)->play_at;
        memcpy(p->data, H->bytes, len);
        c->len = whole ? (int)sizeof(*p) + len : -1;
        xSemaphoreGive(s_sent_mx);
        return true;
    }
}

// On the other core: at 96 kHz decoding a FLAC file, sending it and this are more than one core can do. Below the
// playback's priority.
static void code_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (bool more = true; more;) {
            xSemaphoreTake(s_enc_mx, portMAX_DELAY);
            more = code_one(esp_timer_get_time());
            xSemaphoreGive(s_enc_mx);
            if (more) xTaskNotifyGive(s_task);
        }
    }
}

// Group task: gets what coding needs, and gives it back when nobody has needed it for a while.
static void help(int64_t now)
{
    static TaskHandle_t task;
    static int64_t until, not_before;
    bool any = false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_n; i++) any |= s_m[i].coded && s_m[i].confirmed && alive(&s_m[i], now);
    xSemaphoreGive(s_mx);
    any = any && L.line && L.format != FMT_CODED;
    if (any) until = now + ENCODER_US;
    if (H && now > until) {
        xSemaphoreTake(s_enc_mx, portMAX_DELAY);
        xSemaphoreTake(s_sent_mx, portMAX_DELAY);
        heap_caps_free(H);
        H = NULL;
        xSemaphoreGive(s_sent_mx);
        free_encoder();
        xSemaphoreGive(s_enc_mx);
    }
    if (any && !H && now >= not_before) {
        not_before = now + REST_US;
        helper_t *h = heap_caps_calloc(1, sizeof(*h), MALLOC_CAP_SPIRAM);
        if (!h || !get_encoder() || (!task && xTaskCreatePinnedToCoreWithCaps(code_task, "group_code", 6144, NULL, 10, &task, 1, MALLOC_CAP_SPIRAM) != pdPASS)) {
            ESP_LOGE(TAG, "no memory to code the sound");
            heap_caps_free(h);
            free_encoder();
        } else {
            xSemaphoreTake(s_enc_mx, portMAX_DELAY);
            xSemaphoreTake(s_sent_mx, portMAX_DELAY);
            H = h;
            xSemaphoreGive(s_sent_mx);
            stretch_enc_init(&H->enc, s_enc, L.rate);
            xSemaphoreGive(s_enc_mx);
        }
    }
    if (any && H) xTaskNotifyGive(task);
}

// Send everybody what is there for them. What has to wait goes out later, in order: the Wi-Fi often stands still
// for a tenth of a second, and leaving packets out then would only make the speakers ask for them.
static void tell_audio(int64_t now)
{
    const uint32_t oldest = L.seq > SENT ? L.seq - SENT : 0;
    help(now);
    for (int i = 0; i < GROUP_MAX; i++) {
        uint32_t ip = 0;
        struct { const void *data; int len; } go[BURST + 6];   // 6: STRETCH_FRAMES / 240
        int n = 0;
        xSemaphoreTake(s_mx, portMAX_DELAY);
        member_t *m = &s_m[i];
        if (i < s_n && m->confirmed && alive(m, now)) {
            ip = m->ip;
            if (m->next < oldest) m->next = m->settled = oldest;
            while (n < BURST && m->next < L.seq) {
                const sent_t *s = &s_sent[m->next % SENT];   // only this task writes them
                if (now < m->rest_until || !s->len || s->seq != m->next || ((const audio_pkt_t *)s->data)->play_at < now + LATE_US) {
                    m->next++;
                    m->settled++;
                    continue;
                }
                const coded_t *c = NULL;
                if (m->coded && H && m->next % L.stretch == 0) {
                    xSemaphoreTake(s_sent_mx, portMAX_DELAY);
                    c = coded_of(m->next);
                    xSemaphoreGive(s_sent_mx);
                    if (!c) break;            // not yet
                    if (c->len < 0) c = NULL;
                }
                if (!has_room(m, now)) break;
                go[n].data = c ? c->data : s->data;
                go[n++].len = c ? c->len : s->len;
                const bool both = c && try_original(m, m->next, now);
                for (uint32_t q = m->next; both && q < m->next + L.stretch && q < L.seq; q++) {
                    go[n].data = s_sent[q % SENT].data;
                    go[n++].len = s_sent[q % SENT].len;
                }
                m->next += c ? L.stretch : 1;
                if (both) break;
            }
        }
        xSemaphoreGive(s_mx);
        for (int k = 0; k < n; k++) tell(ip, go[k].data, go[k].len);
    }
}

// The sleep timer fades out this speaker's output; the others get it faded.
static void fade(int32_t *pcm, int frames)
{
    static int32_t now = 1 << 30;
    const int32_t to = audio_get_fade();
    if (now == to && to == 1 << 30) return;
    const int32_t step = (to - now) / frames;
    for (int i = 0; i < frames; i++, now += step) {
        pcm[2 * i] = (int32_t)((int64_t)pcm[2 * i] * now >> 30);
        pcm[2 * i + 1] = (int32_t)((int64_t)pcm[2 * i + 1] * now >> 30);
    }
    now = to;
}

static void send_volumes(int64_t now)
{
    for (int i = 0; i < GROUP_MAX; i++) {
        volume_t p;
        uint32_t ip = 0;
        xSemaphoreTake(s_mx, portMAX_DELAY);
        member_t *m = &s_m[i];
        if (i < s_n && m->volume_seq && now >= m->volume_next) {
            if (now > m->volume_until) {
                m->volume_seq = 0;   // it is not there; what it says next counts
            } else {
                ip = m->ip;
                p = (volume_t){.seq = m->volume_seq, .volume = (uint8_t)m->volume, .muted = m->muted};
                m->volume_next = now + VOLUME_US;
            }
        }
        xSemaphoreGive(s_mx);
        if (!ip) continue;
        header(&p, P_VOLUME);
        tell(ip, &p, sizeof(p));
    }
}

static void new_session(const audio_tap_t *t)
{
    send_goodbyes();
    uint32_t old = L.id;
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_enc_mx, portMAX_DELAY);
    memset(&L, 0, sizeof(L));
    while (!(L.id = esp_random()) || L.id == old) {}
    L.line = t->line;
    L.rate = t->rate;
    L.format = t->low && t->line ? FMT_CODED : t->bits > 16 ? FMT_S24 : FMT_S16;
    L.frames = L.format == FMT_S16 ? 360 : 240;
    L.stretch = L.rate ? STRETCH_FRAMES(L.rate) / L.frames : 1;
    L.next_hello = now;
    xSemaphoreTake(s_sent_mx, portMAX_DELAY);
    for (int i = 0; i < SENT; i++) s_sent[i].len = 0;
    for (int i = 0; H && i < CODED; i++) H->sent[i].len = 0;
    xSemaphoreGive(s_sent_mx);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_n; i++) s_m[i].got = s_m[i].next = s_m[i].settled = 0, s_m[i].late_us = 0, s_m[i].same = false;
    xSemaphoreGive(s_mx);
    xSemaphoreGive(s_enc_mx);
}

static void send_hello(int64_t now)
{
    if (now < L.next_hello) return;
    L.next_hello = now + (++L.hellos < 3 ? 20000 : HELLO_US);
    audio_pkt_t p = {.rate = L.rate, .frames = L.frames, .format = L.format, .flags = s_low ? FLAG_LISTEN : 0};
    header(&p, P_HELLO);
    tell_all(&p, sizeof(p), false);
}

// s32 to s16 or s24, whichever holds all bits of the source (all but 8 of a 32-bit one).
static void pack(uint8_t *out, const int32_t *in, int samples)
{
    if (L.format == FMT_S16) {
        for (int i = 0; i < samples; i++) {
            *out++ = in[i] >> 16;
            *out++ = in[i] >> 24;
        }
    } else {
        for (int i = 0; i < samples; i++) {
            *out++ = in[i] >> 8;
            *out++ = in[i] >> 16;
            *out++ = in[i] >> 24;
        }
    }
}

static void send_audio(const audio_tap_t *t, int64_t now)
{
    EXT_RAM_BSS_ATTR static int32_t pcm[360 * 2];
    const int64_t lead = s_lead_ms * 1000LL, own_delay = output_delay_ms() * 1000LL;
    int64_t frame = (int64_t)L.seq * L.frames;
    int64_t at = sync_line_time(&t->time, frame);
    if (at < now + LATE_US) {   // the group was made in the middle, or we were held up
        L.seq += (uint32_t)ceil((double)(now + JOIN_US + lead - LEAD_MS * 1000 - at) * t->rate / 1e6 / L.frames);
        L.skipped_us = now;
    }
    for (int i = 0; i < BURST && !L.ended; i++) {
        frame = (int64_t)L.seq * L.frames;
        at = sync_line_time(&t->time, frame);
        if (at > now + lead + 30000) return;   // 30 ms are in the output's own buffers
        int64_t there = t->end - frame;
        int frames = there >= L.frames ? L.frames : there > 0 && t->last ? (int)there : 0;
        if (frames) {
            if (!audio_tap_read(t->line, frame, pcm, frames)) return;
            memset(pcm + 2 * frames, 0, (L.frames - frames) * 8);
            fade(pcm, L.frames);
            sent_t *s = &s_sent[L.seq % SENT];
            xSemaphoreTake(s_sent_mx, portMAX_DELAY);
            audio_pkt_t *p = (audio_pkt_t *)s->data;
            header(p, P_AUDIO);
            p->seq = L.seq;
            p->rate = L.rate;
            p->frames = L.frames;
            p->format = L.format;
            p->flags = 0;
            p->play_at = at + own_delay;   // that is when it is really heard here
            pack(p->pcm, pcm, 2 * L.frames);
            s->seq = L.seq;
            s->made_us = now;
            s->len = sizeof(audio_pkt_t) + L.frames * (L.format == FMT_S24 ? 6 : 4);
            xSemaphoreGive(s_sent_mx);
            L.seq++;
            L.over_at = at + own_delay + (int64_t)L.frames * 1000000 / L.rate;
        }
        if (t->last && t->end <= (int64_t)L.seq * L.frames) {
            L.ended = true;
        } else if (!frames) {
            return;
        }
    }
}

#if CONFIG_ARIA_LOW_DELAY
typedef struct { int64_t t1, t2; } asked_t;
static QueueHandle_t s_asked;     // the time, directly

static void on_direct(const uint8_t *data, int len)   // Wi-Fi task
{
    const time_req_t *r = (const time_req_t *)data;
    if (len != (int)sizeof(*r) || r->h.magic[0] != 'A' || r->h.magic[1] != 'S' || r->h.version != 1 ||
        r->h.type != P_TIME_REQ || !s_low || !L.id || r->h.session != L.id) {
        return;
    }
    asked_t a = {r->t1, esp_timer_get_time()};
    xQueueSend(s_asked, &a, 0);
}

static void answer_direct(void)
{
    asked_t a;
    while (s_asked && xQueueReceive(s_asked, &a, 0) == pdTRUE) {
        time_resp_t r = {.t1 = a.t1, .t2 = a.t2, .speed_ppm = L.ppm};
        header(&r, P_TIME_RESP);
        r.t3 = esp_timer_get_time();   // so it does not matter how long the question has waited here
        direct_send((const uint8_t *)&r, sizeof(r));
    }
}

static void send_beacon(int64_t now)
{
    static int64_t next;
    if (!s_low || now < next || !net_is_connected()) return;
    next = now + BEACON_US;
    hdr_t h;
    header(&h, P_BEACON);
    if (!s_low_ms) direct_prepare();   // Wi-Fi may have been away
    if (!s_asked && (s_asked = xQueueCreate(8, sizeof(asked_t)))) direct_listen(on_direct);
    direct_send((const uint8_t *)&h, sizeof(h));
}

// Every piece as soon as it is there
static void send_coded(const audio_tap_t *t)
{
    const int64_t own_delay = output_delay_ms() * 1000LL;
    for (int i = 0; i < BURST && !L.ended; i++) {
        int64_t frame = (int64_t)L.seq * L.frames;
        if (frame < t->played) {   // held up: what the output has got already cannot be read any more
            L.seq = (uint32_t)(t->played / L.frames) + 2;
            L.coded = 0;
            frame = (int64_t)L.seq * L.frames;
        }
        int64_t there = t->end - frame;
        if (there < L.frames) {
            if (t->last) L.ended = true;   // up to 5 ms of silence are missing
            return;
        }
        if (!audio_tap_read(t->line, frame, C->pcm, L.frames)) return;
        fade(C->pcm, L.frames);
        if (!L.coded) link_enc_init(s_enc, L.rate);
        for (int k = 0; k < 2 * L.frames; k++) C->in[k] = C->pcm[k] / 2147483648.0f;
        uint8_t *piece = C->pieces[L.seq % DIRECT_COPIES];
        piece[0] = (uint8_t)link_encode(s_enc, C->in, piece + 1, DIRECT_PIECE);
        L.coded++;
        direct_pkt_t *p = (direct_pkt_t *)C->packet;
        header(p, P_DIRECT);
        p->seq = L.seq;
        // What comes out of the decoder is that much behind
        p->play_at = sync_line_time(&t->time, frame - LINK_CODEC_OVERLAP) + own_delay;
        uint8_t *to = p->pieces;
        for (int k = 0; k < DIRECT_COPIES && k < L.coded; k++) {
            piece = C->pieces[(L.seq - k) % DIRECT_COPIES];
            memcpy(to, piece, 1 + piece[0]);
            to += 1 + piece[0];
        }
        direct_send(C->packet, to - C->packet);
        L.seq++;
        L.over_at = p->play_at + (int64_t)L.frames * 1000000 / L.rate;
    }
}
#endif

static void send_ends(int64_t now)
{
    if (!L.ended || now < L.next_end) return;
    L.next_end = now + END_US;
    end_pkt_t p = {.seq = L.seq};
    header(&p, P_END);
    tell_all(&p, sizeof(p), true);
}

// ---- answering ------------------------------------------------------------------------------

static void on_report(member_t *m, const report_t *r, int len, int64_t now)
{
    char id[13] = "";
    if (len >= (int)REPORT_WITH_ID) {
        memcpy(id, r->id, 12);
        for (char *c = id; *c; c++) {   // it ends up in JSON
            if (!((*c >= '0' && *c <= '9') || (*c >= 'A' && *c <= 'F'))) return;
        }
    }
    if (m->id[0] && strcmp(m->id, id)) {
        if (m->confirmed) ESP_LOGW(TAG, "another speaker has the address of %s", m->id);
        leaves(m->ip);
        m->ip = 0;   // search_task finds the new one
        m->confirmed = false;
        return;
    }
    if (!m->id[0] && id[0]) {
        strcpy(m->id, id);
        save_soon();
    }
    m->confirmed = true;
    const report_t before = m->r;
    memset(&m->r, 0, sizeof(m->r));
    memcpy(&m->r, r, len < (int)sizeof(m->r) ? len : sizeof(m->r));
    if (m->r.delay_ms > OUTPUT_DELAY_MAX_MS) m->r.delay_ms = OUTPUT_DELAY_MAX_MS;
    m->has_volume = len >= (int)REPORT_WITH_VOLUME && m->r.volume <= 100 && m->r.volume_max <= 100;
    if (m->volume_seq && m->r.volume_seq == m->volume_seq) m->volume_seq = 0;
    if (!m->r.busy) m->free = true;
    m->bad = L.format == FMT_CODED && m->r.lost > before.lost + LOW_BAD ? m->bad + 1 : 0;
    // Its numbers begin anew with every session
    const bool same = m->same;
    m->same = true;
    if (!same || L.format == FMT_CODED || !before.playing || !m->r.playing || now - L.skipped_us < SKIPPED_US) return;
    const uint32_t lost = m->r.lost - before.lost, again = m->r.recovered - before.recovered;
    if (lost) struggles(m, true, now);
    else if (again > 2 && again * AGAIN_BAD > m->r.received - before.received) struggles(m, false, now);
}

// Whatever somebody plays to any speaker of a group is for the whole group, so that nobody has to know which one leads.
// Not what it had been playing when it came into the group (its reports are busy until our audio gets there), and
// not at once what had been cut off by the group and only goes on in a pause between two songs.
static bool shall_lead(const member_t *m, int64_t now)
{
    if (!m->confirmed || !m->r.busy) return false;
    const int64_t idle = now - s_played_at;
    return m->r.busy == BUSY_RESUMED ? idle > IDLE_LONG_US : m->free || idle > IDLE_US;
}

// Caller holds s_mx.
static void give_away(const member_t *heir, int64_t now)
{
    lead_t *p = &s_heir.p;
    p->n = 0;
    memset(p->m, 0, sizeof(p->m));
    header(p, P_LEAD);
    memcpy(s_heir.m, s_m, sizeof(s_m));
    s_heir.n = s_n;
    s_heir.until = now + HEIR_US;
    s_heir.ip = heir->ip;
    p->sleep_s = sleep_left_s();
    memcpy(p->m[p->n++].id, name_id(), 12);
    for (int i = 0; i < s_n && p->n < LEAD_MAX; i++) {
        if (&s_m[i] == heir || !s_m[i].ip) continue;
        p->m[p->n].ip = s_m[i].ip;
        memcpy(p->m[p->n++].id, s_m[i].id, 12);
    }
}

// Without a group: group task, every IDLE_MS
static void tell_heir(int64_t now)
{
    if (!s_heir.ip) return;
    if (now < s_heir.until) {
        tell(s_heir.ip, &s_heir.p, sizeof(s_heir.p));
        return;
    }
    ESP_LOGW(TAG, "it does not answer: the group is ours again");
    s_heir.ip = 0;
    set_members(s_heir.m, s_heir.n);
}

static bool heir_leads(const uint8_t *buf, int n, const struct sockaddr_in *from)
{
    const hdr_t *h = (const hdr_t *)buf;
    if (n < (int)sizeof(hdr_t) || h->type != P_LED) return false;
    if (from->sin_addr.s_addr == s_heir.ip && h->session == s_heir.p.h.session) {
        s_heir.ip = 0;
        sleep_set_s(0);           // the new one has it
    }
    return true;
}

static void on_packet(const uint8_t *buf, int n, const struct sockaddr_in *from, int64_t now)
{
    const hdr_t *h = (const hdr_t *)buf;
    if (n < (int)sizeof(hdr_t) || h->magic[0] != 'A' || h->magic[1] != 'S' || h->version != 1 ||
        h->session != L.id) {
        return;
    }
    const bool got = h->type == P_GOT && n >= (int)sizeof(got_t);
    const uint32_t next = got ? ((const got_t *)buf)->next : 0;
    int64_t ahead = -1;   // nothing yet, or something very old
    int64_t takes = 0;    // how long the next one has been on its way
    if (next) {
        xSemaphoreTake(s_sent_mx, portMAX_DELAY);
        const sent_t *s = &s_sent[(next - 1) % SENT];
        if (s->len && s->seq == next - 1) ahead = ((const audio_pkt_t *)s->data)->play_at - now;
        s = &s_sent[next % SENT];
        if (s->len && s->seq == next) takes = now - s->made_us;
        xSemaphoreGive(s_sent_mx);
    }
    member_t *m = NULL;
    bool given = false, as_coded = false;
    int again = 0;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_n && !m; i++) {
        if (s_m[i].ip == from->sin_addr.s_addr) m = &s_m[i];
    }
    if (m) {
        m->heard_us = now;
        if (h->type == P_REPORT && n >= (int)REPORT_MIN) {
            on_report(m, (const report_t *)buf, n, now);
            if (now - m->got_us > 3000000) m->got_us = 0;   // it has older firmware now
            if ((given = shall_lead(m, now))) give_away(m, now);
        } else if (got) {
            const int64_t since = now - m->got_us;
            m->got = next;
            m->got_us = now;
            m->one_more = true;
            m->again = AGAIN_MAX;
            watch_way(m, ahead - m->r.delay_ms * 1000, now);
            if (now < m->rest_until || (m->late_us && now - m->late_us > STUCK_US / 3)) struggles(m, true, now);
            else if (takes > (trying(m) ? TRY_SLOW_US : SLOW_US)) struggles(m, takes > SLOW_SURE_US, now);
            else if (next) calm(m, since, now);
        } else if (h->type == P_RESEND && n >= (int)sizeof(resend_t) && now >= m->rest_until) {
            as_coded = m->coded;
            again = __builtin_popcountll(((const resend_t *)buf)->mask);
            if (m->got_us && again > m->again) again = m->again;
            m->again -= again;
        }
    }
    xSemaphoreGive(s_mx);
    if (!m) return;
    if (given) {
        member_t nobody[GROUP_MAX] = {0};
        ESP_LOGI(TAG, "another speaker of the group plays something: it is to lead");
        set_members(nobody, 0);
        return;
    }

    if (h->type == P_TIME_REQ && n >= (int)sizeof(time_req_t)) {
        time_resp_t r = {.t1 = ((const time_req_t *)buf)->t1, .t2 = now, .speed_ppm = L.ppm};
        header(&r, P_TIME_RESP);
        r.t3 = esp_timer_get_time();
        tell(from->sin_addr.s_addr, &r, sizeof(r));
    } else if (h->type == P_RESEND && n >= (int)sizeof(resend_t)) {
        const resend_t *r = (const resend_t *)buf;
        uint32_t base = r->seq;
        uint64_t mask = r->mask;
        xSemaphoreTake(s_sent_mx, portMAX_DELAY);
        for (int i = 0; i < 64 && again > 0; i++) {
            sent_t *s = &s_sent[(base + i) % SENT];
            if (!(mask >> i & 1) || !s->len || s->seq != base + i) continue;
            const uint32_t seq = base + i - (base + i) % stretch();
            coded_t *c = as_coded && H ? (coded_t *)coded_of(seq) : NULL;
            if (c && c->len > 0) {
                for (int k = i; k < 64 && base + k < seq + stretch(); k++) mask &= ~(1ULL << k);
                coded_pkt_t *p = (coded_pkt_t *)c->data;
                if (p->play_at < now) continue;
                p->flags = FLAG_AGAIN;
                again--;
                tell(from->sin_addr.s_addr, p, c->len);
                continue;
            }
            audio_pkt_t *p = (audio_pkt_t *)s->data;
            if (p->play_at < now) continue;
            p->flags = FLAG_AGAIN;
            again--;
            tell(from->sin_addr.s_addr, p, s->len);
        }
        xSemaphoreGive(s_sent_mx);
    }
}

// A task of its own: the others take a late answer for a difference between the clocks, and coding a piece takes
// longer than they may be off. Also without a group everything that arrives has to be read: speakers
// that missed the goodbye go on asking for seconds, and each packet left in the socket keeps one of the Wi-Fi driver's
// receive buffers. When it has none left, this speaker is off the network.
static void answer_task(void *arg)
{
    static uint8_t buf[256];
    for (;;) {
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        int n = recvfrom(s_fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &flen);
        if (n > 0 && heir_leads(buf, n, &from)) continue;
        if (n > 0 && L.id) {
            on_packet(buf, n, &from, esp_timer_get_time());
            if (s_task) xTaskNotifyGive(s_task);   // so that it catches up sooner when it was held up
        } else if (n < 0) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}

// The newest sound has just come in, so the time until it is heard is the delay.
static void measure_delay(const audio_tap_t *t, int64_t now)
{
    static uint32_t line;
    static int64_t end;
    static float us;
    if (!t->line) {
        s_delay_ms = line = 0;
        return;
    }
    if (t->line == line && t->end == end) return;
    const float d = sync_line_time(&t->time, t->end) + output_delay_ms() * 1000LL - now;
    us = t->line == line ? us + (d - us) / 128 : d;   // evens out how the pieces come in
    line = t->line;
    end = t->end;
    s_delay_ms = us > 0 ? us / 1000 : 0;
}

float group_delay_ms(void)
{
    return s_delay_ms;
}

static void group_task(void *arg)
{
    for (;;) {
        if (!send_goodbyes()) {
            L.id = 0;
            s_delay_ms = 0;
            audio_set_company(false);
            tell_heir(esp_timer_get_time());
            vTaskDelay(pdMS_TO_TICKS(IDLE_MS));
            continue;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(L.format == FMT_CODED ? LOW_TICK_MS : TICK_MS));
        const int64_t now = esp_timer_get_time();

        audio_tap_t t;
        audio_tap_get(&t);
        fit_lead(t.line, now);
        if (t.line) s_played_at = now;
        xSemaphoreTake(s_mx, portMAX_DELAY);
        if (s_settle.until) settle(false, now);
        xSemaphoreGive(s_mx);
        if (t.line && (t.rate < 8000 || t.rate > 96000)) t.line = 0;
        measure_delay(&t, now);
        L.ppm = t.line ? t.ppm : 0;
        if (!L.id) {
            new_session(&t);
        } else if (t.line != L.line) {
            // Played to its end: let it end there too, before anything new. Broken off (pause,
            // seek, another source): the new session stops the old one at once.
            bool wait = L.line && L.ended && t.finished == L.line && now < L.over_at + END_US;
            if (!wait) new_session(&t);
        }
        send_hello(now);
        send_volumes(now);
#if CONFIG_ARIA_LOW_DELAY
        send_beacon(now);
        answer_direct();
        if (t.line && t.line == L.line && L.format == FMT_CODED) send_coded(&t);
        else
#endif
        if (t.line && t.line == L.line) send_audio(&t, now);
        if (L.id && L.format != FMT_CODED) tell_audio(now);
        send_ends(now);
        search_if_needed(now);
    }
}

esp_err_t group_start(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_sent_mx = xSemaphoreCreateMutex();
    s_enc_mx = xSemaphoreCreateMutex();
    s_fd_mx = xSemaphoreCreateMutex();
    s_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    s_sent = heap_caps_calloc(SENT, sizeof(sent_t), MALLOC_CAP_SPIRAM);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (!s_mx || !s_sent_mx || !s_enc_mx || !s_fd_mx || !s_sent || s_fd < 0 || bind(s_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        return ESP_FAIL;
    }
    const esp_timer_create_args_t ta = {.callback = save, .name = "group_save"};
    esp_err_t err = esp_timer_create(&ta, &s_save_timer);
    if (err != ESP_OK) return err;
    load();
    if (s_n) audio_tap_enable(s_lead_ms, 0);
    TaskHandle_t task;
    if (xTaskCreatePinnedToCoreWithCaps(group_task, "group", 7168, NULL, 13, &task, 0,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {   // it never writes flash
        audio_tap_enable(0, 0);
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCoreWithCaps(answer_task, "group_rx", 4096, NULL, 15, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) return ESP_ERR_NO_MEM;
    s_task = task;
    return ESP_OK;
}

#endif
