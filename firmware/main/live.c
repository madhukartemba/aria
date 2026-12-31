#include "live.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "psram_task.h"
#include "live_core.h"
#include "live_proto.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

static const char *TAG = "live";

#define ANSWER_US   200000LL    // the sender hears from us this often
#define TIMEOUT_US  2000000LL   // nothing for this long: the sender is gone
#define MAX_FRAMES  360

static live_core_t *s_core;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;   // s_core: network task and audio task
static volatile uint32_t s_audio;     // session of the audio core, 0 = none
static uint32_t s_sender;             // its session number
static uint32_t s_done[4];            // those that have ended: what they still send does not count
static uint8_t s_done_why[4];
static int s_done_at;
static volatile uint32_t s_age, s_rtt;   // 0.1 ms, smoothed

// Who holds the sound up: the worst of the last ten seconds, in us. Late in sending counts against the
// sender, and what the way took beyond its quickest against the Wi-Fi.
typedef struct { int32_t base, worst[10]; bool known; } hold_t;
static hold_t s_hold_sender, s_hold_net;

static void hold_note(hold_t *h, int32_t value, int second)
{
    if (!h->known || value - h->base < 0 || value - h->base > 2000000) h->base = value;
    h->known = true;
    int32_t over = value - h->base;
    if (over > h->worst[second % 10]) h->worst[second % 10] = over;
}

static double hold_ms(const hold_t *h)
{
    int32_t worst = 0;
    for (int i = 0; i < 10; i++) if (h->worst[i] > worst) worst = h->worst[i];
    return worst / 1000.0;
}

static uint32_t delay_us(void)
{
    float level = s_core->level;
    // The oldest frame waits for all others in the buffer, then for the output buffer to begin. `age` has the
    // time from recording that frame to sending it.
    return (uint32_t)(level * 1e6f / LIVE_RATE) + LIVE_BLOCK * 1000000 / LIVE_RATE + s_rtt * 50
        + (s_age * 100 > LIVE_BLOCK * 1000000 / LIVE_RATE ? s_age * 100 - LIVE_BLOCK * 1000000 / LIVE_RATE : 0);
}

static bool render(int32_t *out, size_t frames, int64_t heard_us)
{
    if (frames != LIVE_BLOCK) return false;
    portENTER_CRITICAL(&s_mux);
    bool ok = live_core_get(s_core, out);
    portEXIT_CRITICAL(&s_mux);
    return ok;
}

static void begin(uint32_t sender)
{
    static const audio_stream_cfg_t CFG = {
        .source = "phone", .prebuffer_ms = 0, .max_fill_ms = 100, .sample_rate = LIVE_RATE,
        .format = AUDIO_FMT_S16, .render = render, .near = true,
    };
    portENTER_CRITICAL(&s_mux);
    live_core_reset(s_core);
    portEXIT_CRITICAL(&s_mux);
    s_age = s_rtt = 0;
    memset(&s_hold_sender, 0, sizeof(s_hold_sender));
    memset(&s_hold_net, 0, sizeof(s_hold_net));
    s_sender = sender;
    s_audio = audio_stream_begin(&CFG);
}

static void done(uint8_t why)
{
    ESP_LOGI(TAG, "ends (%u): %" PRIu32 " gaps, %" PRIu32 " frames lost, %" PRIu32 " late", why, s_core->gaps, s_core->lost, s_core->late);
    audio_stream_stop(s_audio);
    s_audio = 0;
    s_done[s_done_at] = s_sender;
    s_done_why[s_done_at] = why;
    s_done_at = (s_done_at + 1) % 4;
}

static void smooth(volatile uint32_t *value, uint32_t now)
{
    if (now) *value = *value ? (*value * 31 + now + 16) / 32 : now;
}

static void live_task(void *arg)
{
    static uint8_t buf[sizeof(live_packet_t) + MAX_FRAMES * 4 + 4];
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in addr = {
        .sin_family = AF_INET, .sin_port = htons(CONFIG_ARIA_LIVE_PORT), .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGE(TAG, "cannot listen on port %d", CONFIG_ARIA_LIVE_PORT);
        psram_task_end();
        return;
    }
    struct timeval wait = {.tv_usec = 200000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    int tos = 0xb8;
    setsockopt(fd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
    ESP_LOGI(TAG, "listening on UDP %d", CONFIG_ARIA_LIVE_PORT);

    int64_t heard = 0, answered = 0;
    float ppm = 0;
    for (;;) {
        struct sockaddr_in peer;
        socklen_t peer_len = sizeof(peer);
        int n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&peer, &peer_len);
        const int64_t now = esp_timer_get_time();
        if (s_audio && !audio_stream_active(s_audio)) done(LIVE_TAKEN_OVER);
        if (s_audio && !audio_direct_possible()) done(LIVE_GROUP);
        if (s_audio && now - heard > TIMEOUT_US) {
            ESP_LOGW(TAG, "the sender is gone");
            audio_stream_stop(s_audio);   // not done(): it may come back, if nothing else plays by then
            s_audio = 0;
        }
        live_packet_t p;
        if (n < (int)sizeof(p)) continue;
        memcpy(&p, buf, sizeof(p));
        if (p.magic != LIVE_MAGIC || p.version != LIVE_VERSION || p.frames > MAX_FRAMES || n != (int)sizeof(p) + p.frames * 4) continue;

        live_answer_t a = {.magic = LIVE_MAGIC, .version = LIVE_VERSION, .state = LIVE_PLAYING, .session = p.session, .time = p.time};
        for (int i = 0; i < 4; i++) {
            if (s_done[i] == p.session) a.state = s_done_why[i];
        }
        bool first = false;
        if (a.state == LIVE_PLAYING && p.type == LIVE_END) {
            if (s_audio && p.session == s_sender) done(LIVE_TAKEN_OVER);
            continue;
        }
        if (a.state == LIVE_PLAYING && !audio_direct_possible()) a.state = LIVE_GROUP;   // the app takes the other way
        if (a.state == LIVE_PLAYING && (!s_audio || p.session != s_sender)) {
            audio_stats_t st;
            audio_get_stats(&st);
            if (p.session == s_sender && st.state != AUDIO_IDLE) {   // back after a while, but something else plays
                done(LIVE_TAKEN_OVER);
                a.state = LIVE_TAKEN_OVER;
            } else {
                begin(p.session);
                ESP_LOGI(TAG, "from %s", inet_ntoa(peer.sin_addr));
                ppm = 0;
                first = true;
            }
        }
        if (a.state == LIVE_PLAYING) {
            heard = now;
            static int second;
            if (second != (int)(now / 1000000)) {
                second = (int)(now / 1000000);
                s_hold_sender.worst[second % 10] = s_hold_net.worst[second % 10] = 0;
                s_hold_sender.base += 50;   // the clocks differ a little
                s_hold_net.base += 50;
            }
            hold_note(&s_hold_sender, (int32_t)(p.time - (uint32_t)((uint64_t)p.frame * 125 / 6)), second);
            hold_note(&s_hold_net, (int32_t)((uint32_t)now - p.time), second);
            smooth(&s_age, p.age);
            smooth(&s_rtt, p.rtt);
            portENTER_CRITICAL(&s_mux);
            live_core_put(s_core, p.frame, (const int16_t *)(buf + sizeof(p)), p.frames);
            portEXIT_CRITICAL(&s_mux);
            if (s_core->ppm != ppm) {
                ppm = s_core->ppm;
                audio_trim_rate(s_audio, ppm);
            }
            uint32_t delay = delay_us() / 100;
            a.delay = delay > UINT16_MAX ? UINT16_MAX : delay;
            a.gaps = s_core->gaps;
        }
        if (first || now - answered > (a.state == LIVE_PLAYING ? ANSWER_US : ANSWER_US / 4)) {
            answered = now;
            sendto(fd, &a, sizeof(a), 0, (struct sockaddr *)&peer, peer_len);
        }
    }
}

float live_delay_ms(void)
{
    return s_core && s_audio && s_core->running ? delay_us() / 1000.0f : 0;
}

void live_json(char *out, size_t len)
{
    const live_core_t *l = s_core;
    if (!l) {
        snprintf(out, len, "null");
        return;
    }
    bool on = s_audio && l->running;
    snprintf(out, len, "{\"active\":%s,\"delay_ms\":%.1f,\"phone_ms\":%.1f,\"rtt_ms\":%.1f,\"buffer_ms\":%.1f,\"margin_ms\":%.1f,\"held_phone_ms\":%.0f,\"held_wifi_ms\":%.0f,\"ppm\":%.0f,"
             "\"gaps\":%" PRIu32 ",\"lost\":%" PRIu32 ",\"late\":%" PRIu32 ",\"skips\":%" PRIu32 "}",
             on ? "true" : "false", on ? delay_us() / 1000.0 : 0.0, s_age / 10.0, s_rtt / 10.0, l->level * 1000 / LIVE_RATE,
             l->margin * 1000.0 / LIVE_RATE, hold_ms(&s_hold_sender), hold_ms(&s_hold_net), l->ppm, l->gaps, l->lost, l->late, l->skips);
}

esp_err_t live_start(void)
{
    live_core_t *l = heap_caps_calloc(1, sizeof(*l), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int16_t *ring = heap_caps_calloc(LIVE_RING, 4, MALLOC_CAP_SPIRAM);
    uint8_t *have = heap_caps_calloc(LIVE_RING, 1, MALLOC_CAP_SPIRAM);
    if (!l || !ring || !have) return ESP_ERR_NO_MEM;
    live_core_init(l, ring, have);
    s_core = l;
    return xTaskCreatePinnedToCoreWithCaps(live_task, "live", 4096, NULL, 15, NULL, 0, MALLOC_CAP_SPIRAM) == pdPASS   // it never writes flash
        ? ESP_OK : ESP_ERR_NO_MEM;
}
