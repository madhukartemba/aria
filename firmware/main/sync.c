// Follower side of synchronized playback: a leader sends audio with the time (on its
// clock) at which each packet is to be heard; docs/sync.md describes the protocol.
//
// The network task keeps the packets in a ring and learns the leader's clock. The audio
// task pulls samples from the ring (render), compares when they will be heard with when
// they should be, and trims the DAC clock to remove the difference.

#include "sync.h"

#include <inttypes.h>
#include <math.h>
#include <string.h>
#include "audio.h"
#include "direct.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"
#include "name.h"
#include "output_delay.h"
#include "stretch.h"
#include "link_codec.h"
#include "sync_core.h"
#include "sync_proto.h"
#if CONFIG_ARIA_SYNC_PROBE
#include "driver/gpio.h"
#include "hal/gpio_ll.h"
#endif

#if CONFIG_ARIA_SYNC

static const char *TAG = "sync";

// ---- state --------------------------------------------------------------------------------

#define RING           512      // packets; 4 s at 44.1 kHz/16-bit, 1.3 s at 96 kHz/24-bit
#define REALIGN_US     3000     // a larger error is a jump, not drift
#define FADE_FRAMES    64
#define EARLY_US       100000   // start the output (as silence) this long before the audio
#define TIMEOUT_US     3000000
#define LEFT_US        500000   // packets may still arrive this long after "stop"
#define RESEND_MS      25       // before asking again
#define GOT_US         40000    // between telling the leader what has arrived...
#define GOT_IDLE_US    200000   // ...and while nothing does
#define GOT_PACKETS    10       // or so many at once: after a pause the leader waits for it
#define DIRECT_US      2500000  // the direct way counts as open so long after the last packet

typedef struct {
    int64_t play_at;
    uint32_t seq;
    uint32_t asked_ms;
    bool have;
    uint8_t pcm[SYNC_MAX_PCM];
} slot_t;

static SemaphoreHandle_t s_mx;   // everything below
static struct {
    bool open;
    uint32_t id;
    struct sockaddr_in leader;
    uint32_t rate;
    int frames, format;
    slot_t *ring;
    bool any;                    // an audio packet has arrived
    uint32_t first;              // no use asking for packets from before this one
    uint32_t newest;             // highest sequence number seen...
    int64_t newest_at;           // ...and when it is due
    int64_t end;                 // one past the last packet, -1 = unknown
    bool done;                   // played to the end
    int64_t last_rx;
    sync_clock_t clock;
    float leader_ppm;            // the leader plays this much faster than `rate`
    sync_pll_t pll;
    int64_t pos;                 // next frame to play; negative = before the first
    bool aligned;
    int gain;                    // 0..FADE_FRAMES
    double err_sum;
    int err_n;
    sync_stats_t st;
    link_dec_t *dec;             // FMT_CODED: slots hold a length and coded samples
    float *decoded;              // piece dec_seq
    int64_t dec_seq;             // -1 = none yet
    stretch_dec_t *stretch;      // for CODED; network task only
    float *room;                 // a decoded stretch, then what decoding it needs
} S = {.end = -1};
static uint32_t s_audio_id;      // network task and render only. Kept when another source has
                                 // interrupted us, so that the leader's next song does not
                                 // interrupt that one in turn.
static uint32_t s_closed[4];     // sessions that ended or were replaced: ignore stragglers
static uint32_t s_left;          // the same for one that may be opened again, but not at once
static int64_t s_left_at;
static int s_fd = -1;

static slot_t *slot_of(int64_t seq)
{
    slot_t *s = &S.ring[seq % RING];
    return s->have && s->seq == (uint32_t)seq ? s : NULL;
}

// When frame `pos` is due, on the leader's clock.
static double due(int64_t pos)
{
    int64_t seq = pos >= 0 ? pos / S.frames : 0;
    const slot_t *s = pos >= 0 ? slot_of(seq) : NULL;
    int64_t from = s ? seq * S.frames : (int64_t)S.newest * S.frames;
    int64_t at = s ? s->play_at : S.newest_at;
    return (double)at + (double)(pos - from) * 1e6 / S.rate;
}

// ---- audio task ------------------------------------------------------------------------------

static void copy_samples(int32_t *out, const slot_t *s, int off, int n, bool fade_out)
{
    if (S.format == FMT_S16) {
        const uint8_t *in = s->pcm + off * 4;
        for (int i = 0; i < 2 * n; i++, in += 2) {
            out[i] = (int32_t)((uint32_t)in[0] << 16 | (uint32_t)in[1] << 24);
        }
    } else {
        const uint8_t *in = s->pcm + off * 6;
        for (int i = 0; i < 2 * n; i++, in += 3) {
            out[i] = (int32_t)((uint32_t)in[0] << 8 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 24);
        }
    }
    // Around a gap, fade instead of clicking.
    int fade_from = fade_out ? S.frames - off - FADE_FRAMES : n;
    if (S.gain == FADE_FRAMES && fade_from >= n) return;
    for (int i = 0; i < n; i++) {
        if (i >= fade_from) {
            if (S.gain > 0) S.gain--;
        } else if (S.gain < FADE_FRAMES) {
            S.gain++;
        }
        out[2 * i] = out[2 * i] / FADE_FRAMES * S.gain;
        out[2 * i + 1] = out[2 * i + 1] / FADE_FRAMES * S.gain;
    }
}

#if CONFIG_ARIA_LOW_DELAY
// The decoder needs the pieces in order. One that is not there by now is made up.
static void copy_decoded(int32_t *out, int64_t seq, int off, int n)
{
    if (S.dec_seq < 0 || seq < S.dec_seq || seq > S.dec_seq + 1) {
        link_dec_init(S.dec);
        S.dec_seq = seq - 1;
        S.gain = 0;
    }
    if (seq != S.dec_seq) {
        const slot_t *s = slot_of(seq);
        if (!s) S.st.lost++;
        link_decode(S.dec, s ? s->pcm + 1 : NULL, s ? s->pcm[0] : 0, S.decoded);
        S.dec_seq = seq;
    }
    const float *in = S.decoded + 2 * off;
    for (int i = 0; i < n; i++) {
        const float gain = S.gain * (2147483648.0f / FADE_FRAMES);
        if (S.gain < FADE_FRAMES) S.gain++;
        for (int c = 0; c < 2; c++) {
            float v = *in++ * gain;
            *out++ = v >= 2147483520.0f ? INT32_MAX : v <= -2147483648.0f ? INT32_MIN : (int32_t)v;
        }
    }
}
#endif

static bool render(int32_t *out, size_t frames, int64_t heard_us)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (!S.open || !S.any || S.done || (!S.aligned && !sync_clock_ready(&S.clock))) {
        xSemaphoreGive(s_mx);
        return false;
    }
    // What is connected to this speaker may add a delay of its own: play that much earlier.
    double now = (double)sync_clock_to_leader(&S.clock, heard_us) + output_delay_ms() * 1000.0;
    double err = now - due(S.pos);   // > 0: late
    int hold = 0;                    // frames of silence before S.pos
    if (!S.aligned || fabs(err) > REALIGN_US) {
        int64_t before = S.pos, jump = llround(err * S.rate / 1e6);
        S.pos += jump;
        if (S.pos < -(int64_t)S.rate * EARLY_US / 1000000) {   // not yet
            S.aligned = false;
            xSemaphoreGive(s_mx);
            return false;
        }
        if (S.aligned && jump < 0 && fabs(now - due(S.pos)) > REALIGN_US) {
            // The leader's times have a step here (its own output delay was changed), and what comes
            // before it is due at the old ones: wait.
            S.pos = before;
            hold = -jump < (int64_t)frames ? (int)-jump : (int)frames;
        }
        if (S.aligned && S.gain) {   // else it is still waiting
            S.st.resyncs++;
            ESP_LOGW(TAG, "%.1f ms off after %" PRIu32 " packets: realigning", err / 1000, S.st.received);
        }
        S.aligned = true;
        S.gain = 0;
        S.err_sum = S.err_n = 0;
        err = hold ? 0 : now - due(S.pos);
    }
    memset(out, 0, hold * 8);
    out += 2 * hold;
    frames -= hold;
    for (int i = 0; i < (int)frames;) {
        int64_t p = S.pos + i;
        int n = (int)frames - i;
        if (p < 0) {
            if (n > -p) n = (int)-p;
            memset(out + 2 * i, 0, n * 8);
            i += n;
            continue;
        }
        int64_t seq = p / S.frames;
        int off = (int)(p % S.frames);
        if (n > S.frames - off) n = S.frames - off;
        const slot_t *s = slot_of(seq);
#if CONFIG_ARIA_LOW_DELAY
        if (S.dec) {
            if (S.end >= 0 && seq >= S.end) {
                memset(out + 2 * i, 0, n * 8);
                S.done = true;
            } else {
                copy_decoded(out + 2 * i, seq, off, n);
            }
        } else
#endif
        if (s) {
            copy_samples(out + 2 * i, s, off, n, !slot_of(seq + 1) && seq + 1 != S.end);
        } else {
            memset(out + 2 * i, 0, n * 8);
            S.gain = 0;
            if (S.end >= 0 && seq >= S.end) {
                S.done = true;
            } else if (off + n == S.frames) {
                S.st.lost++;
            }
        }
        i += n;
    }
    S.pos += frames;

    // Ten times a second: adjust the DAC clock.
    S.err_sum += err;
    S.err_n++;
    if (fabs(err) > abs((int)S.st.peak_us)) S.st.peak_us = (int32_t)err;
    bool adjust = S.err_n * frames >= S.rate / 10;
    double ppm = 0;
    if (adjust) {
        double avg = S.err_sum / S.err_n;
        ppm = sync_pll_update(&S.pll, avg, S.clock.skew + S.leader_ppm, (double)(S.err_n * frames) / S.rate);
        S.st.error_us = (int32_t)lround(avg);
        S.st.ppm = (float)ppm;
        S.err_sum = S.err_n = 0;
    }
    xSemaphoreGive(s_mx);
    if (adjust) audio_trim_rate(s_audio_id, ppm);
    return true;
}

// ---- network task ------------------------------------------------------------------------------

static void begin_audio(void)
{
    const audio_stream_cfg_t cfg = {
        .source = "sync",
        .sample_rate = S.rate,
        .format = AUDIO_FMT_S32,
        .bits = S.format == FMT_S16 ? 16 : 24,
        .render = render,
        .near = S.dec != NULL,
    };
    xSemaphoreTake(s_mx, portMAX_DELAY);
    S.aligned = false;
    sync_pll_reset(&S.pll);
    xSemaphoreGive(s_mx);
    s_audio_id = audio_stream_begin(&cfg);
}

// `again`: the leader may open this session again later on.
static void close_session(const char *why, bool again)
{
    if (!S.open) return;
    ESP_LOGI(TAG, "%s: %" PRIu32 " packets, %" PRIu32 " recovered, %" PRIu32 " lost, %" PRIu32 " resyncs",
             why, S.st.received, S.st.recovered, S.st.lost, S.st.resyncs);
    if (audio_stream_active(s_audio_id)) {
        audio_stream_stop(s_audio_id);
        s_audio_id = 0;
    }
    if (again) {
        s_left = S.id;
        s_left_at = esp_timer_get_time();
    } else {
        memmove(s_closed + 1, s_closed, sizeof(s_closed) - sizeof(s_closed[0]));
        s_closed[0] = S.id;
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    S.open = false;
    heap_caps_free(S.ring);
    heap_caps_free(S.dec);
    heap_caps_free(S.decoded);
    heap_caps_free(S.stretch);
    heap_caps_free(S.room);
    S.ring = NULL;
    S.stretch = NULL;
    S.room = NULL;
    S.dec = NULL;
    S.decoded = NULL;
    xSemaphoreGive(s_mx);
}

static bool open_session(const audio_pkt_t *p, const struct sockaddr_in *from)
{
    for (int i = 0; i < 4; i++) {
        if (s_closed[i] == p->h.session) return false;
    }
    if (s_left == p->h.session && esp_timer_get_time() - s_left_at < LEFT_US) return false;
    int bytes = p->format == FMT_S16 ? 4 : p->format == FMT_S24 ? 6 : 0;
    bool coded = false;
#if CONFIG_ARIA_LOW_DELAY
    coded = p->format == FMT_CODED && p->frames == LINK_CODEC_FRAMES && p->rate <= 48000;
#endif
    if ((!bytes && !coded) || p->frames < FADE_FRAMES || p->frames * bytes > SYNC_MAX_PCM || p->rate < 8000 || p->rate > 96000) {
        return false;
    }
    close_session("replaced", false);
    // The next song from the same leader: its clock is known already.
    sync_clock_t clock = {0};
    if (S.last_rx && esp_timer_get_time() - S.last_rx < TIMEOUT_US &&
        S.leader.sin_addr.s_addr == from->sin_addr.s_addr && S.leader.sin_port == from->sin_port) {
        clock = S.clock;
    } else {
        s_audio_id = 0;
    }
    slot_t *ring = heap_caps_calloc(RING, sizeof(slot_t), MALLOC_CAP_SPIRAM);
    if (!ring) return false;
    link_dec_t *dec = NULL;
    float *decoded = NULL;
#if CONFIG_ARIA_LOW_DELAY
    if (coded) {
        dec = heap_caps_malloc(sizeof(*dec), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        decoded = heap_caps_malloc(2 * LINK_CODEC_FRAMES * sizeof(float), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!dec || !decoded) {
            ESP_LOGE(TAG, "no memory for the decoder");
            heap_caps_free(dec);
            heap_caps_free(decoded);
            heap_caps_free(ring);
            return false;
        }
        link_dec_init(dec);   // the first time it makes its tables: not in the audio task
    }
#endif
    xSemaphoreTake(s_mx, portMAX_DELAY);
    memset(&S, 0, sizeof(S));
    S.ring = ring;
    S.id = p->h.session;
    S.leader = *from;
    S.clock = clock;
    S.rate = p->rate;
    S.frames = p->frames;
    S.format = p->format;
    S.end = -1;
    S.dec = dec;
    S.decoded = decoded;
    S.dec_seq = -1;
    S.open = true;
    inet_ntoa_r(from->sin_addr, S.st.leader, sizeof(S.st.leader));
    xSemaphoreGive(s_mx);
    ESP_LOGI(TAG, "leader %s: %" PRIu32 " Hz, %d-bit", S.st.leader, S.rate, bytes ? bytes * 4 : 24);
    return true;
}

// However far ahead: the leader may have left us alone for longer than the ring holds (watch_way() in group.c), and
// without the first packet after that all others would be too far ahead as well, for good.
static bool in_reach(uint32_t seq)
{
    return !S.any || (int32_t)(seq - S.newest) > -RING;
}

// A place for the samples of a packet; NULL: not needed. Caller holds s_mx.
static uint8_t *store(uint32_t seq, int64_t play_at, bool again)
{
    uint8_t *pcm = NULL;
    if (S.aligned && ((int64_t)seq + 1) * S.frames <= S.pos) {
        S.st.late++;
    } else {
        slot_t *s = &S.ring[seq % RING];
        if (!s->have || s->seq != seq) {
            pcm = s->pcm;
            s->play_at = play_at;
            s->seq = seq;
            s->have = true;
            s->asked_ms = 0;
            if (again) S.st.recovered++;
        }
    }
    if (!S.any) S.first = seq > 16 ? seq - 16 : 0;   // joined in the middle
    if (!S.any || (int32_t)(seq - S.newest) > 0) {
        S.newest = seq;
        S.newest_at = play_at;
        S.any = true;
    }
    return pcm;
}

// The sound of several packets in one, for a Wi-Fi that does not carry more. It becomes packets again right here.
static void on_coded(const coded_pkt_t *p, int len)
{
    const int all = STRETCH_FRAMES(S.rate), n = all / S.frames;
    if (S.format == FMT_CODED || all % S.frames || p->seq % n || !in_reach(p->seq)) return;
    bool needed = false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    S.st.received++;
    for (int k = 0; k < n; k++) needed |= !slot_of((int64_t)p->seq + k) && ((int64_t)p->seq + k + 1) * S.frames > S.pos;
    if (!needed) S.st.late++;
    xSemaphoreGive(s_mx);
    if (!needed) return;
    if (!S.stretch) {
        S.stretch = heap_caps_malloc(sizeof(*S.stretch), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!S.stretch) S.stretch = heap_caps_malloc(sizeof(*S.stretch), MALLOC_CAP_SPIRAM);   // slower
        S.room = heap_caps_malloc((all + 960) * 2 * sizeof(float), MALLOC_CAP_SPIRAM);
        if (!S.stretch || !S.room) {
            ESP_LOGE(TAG, "no memory for coded sound");
            heap_caps_free(S.stretch);
            heap_caps_free(S.room);
            S.stretch = NULL;
            S.room = NULL;
            return;
        }
        stretch_dec_init(S.stretch);
    }
    if (!stretch_decode(S.stretch, S.rate, p->data, len - (int)sizeof(*p), S.room, S.room + 2 * all)) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    const uint32_t before = S.st.recovered;
    for (int k = 0; k < n; k++) {
        uint8_t *to = store(p->seq + k, p->play_at + (int64_t)k * S.frames * 1000000 / S.rate, p->flags & FLAG_AGAIN);
        const float *in = S.room + 2 * k * S.frames;
        const float top = S.format == FMT_S16 ? 32767 : 8388607;
        for (int i = 0; to && i < 2 * S.frames; i++) {
            const float v = in[i] * (top + 1);
            const int32_t x = (int32_t)(v >= top ? top : v <= -top ? -top : v < 0 ? v - 0.5f : v + 0.5f);
            *to++ = x;
            *to++ = x >> 8;
            if (S.format == FMT_S24) *to++ = x >> 16;
        }
    }
    if (S.st.recovered > before) S.st.recovered = before + 1;   // one packet
    xSemaphoreGive(s_mx);
    if (!s_audio_id) begin_audio();
}

static void on_audio(const audio_pkt_t *p, int len)
{
    if (p->rate != S.rate || p->frames != S.frames || p->format != S.format) return;
    int bytes = len - (int)sizeof(*p);
    if (bytes != S.frames * (S.format == FMT_S16 ? 4 : 6)) return;
    if (!in_reach(p->seq)) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    S.st.received++;
    uint8_t *pcm = store(p->seq, p->play_at, p->flags & FLAG_AGAIN);
    if (pcm) memcpy(pcm, p->pcm, bytes);
    xSemaphoreGive(s_mx);
    if (!s_audio_id) begin_audio();
}

static void header(void *pkt, uint8_t type)
{
    *(hdr_t *)pkt = (hdr_t){.magic = {'A', 'S'}, .version = 1, .type = type, .session = S.id};
}

static void take_time(const time_resp_t *t, int len, int64_t now)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    sync_clock_add(&S.clock, t->t1, t->t2, t->t3, now);
    float ppm = len >= (int)sizeof(time_resp_t) ? t->speed_ppm : 0;
    S.leader_ppm = ppm > -SYNC_MAX_PPM && ppm < SYNC_MAX_PPM ? ppm : 0;   // also not NaN
    xSemaphoreGive(s_mx);
}

#if CONFIG_ARIA_LOW_DELAY
// ---- straight from the leader -------------------------------------------------------------------

typedef struct {
    int len;
    int64_t at;
    uint8_t data[sizeof(direct_pkt_t) + DIRECT_COPIES * (1 + DIRECT_PIECE)];
} direct_t;
static QueueHandle_t s_direct_q;
static direct_t *s_arriving;           // for the Wi-Fi task
static volatile int64_t s_direct_us;   // the last one of this session
static volatile int64_t s_clock_us;    // the last answer about the time that came directly
static volatile int64_t s_asked_us[4]; // our last questions; the answers go to everybody

static void on_direct(const uint8_t *data, int len)   // Wi-Fi task
{
    direct_t *d = s_arriving;
    const hdr_t *h = (const hdr_t *)data;
    if (len < (int)sizeof(hdr_t) || len > (int)sizeof(d->data) || h->magic[0] != 'A' || h->magic[1] != 'S' ||
        h->version != 1 || !S.open || h->session != S.id) {
        return;
    }
    if (h->type == P_TIME_REQ) return;   // another follower's
    d->at = esp_timer_get_time();
    // Not the answers to our own questions: we would go on asking for good after the leader has stopped
    if (h->type == P_DIRECT || h->type == P_BEACON) s_direct_us = d->at;
    if (h->type != P_DIRECT && h->type != P_TIME_RESP) return;
    d->len = len;
    memcpy(d->data, data, len);
    xQueueSend(s_direct_q, d, 0);
}

static void take_pieces(const direct_pkt_t *p, int len)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (S.open && S.dec && p->h.session == S.id && (!S.any || (int32_t)(p->seq - S.newest) > -RING)) {
        S.st.received++;
        S.last_rx = esp_timer_get_time();
        const uint8_t *at = p->pieces, *end = (const uint8_t *)p + len;
        for (uint32_t k = 0; k < DIRECT_COPIES && k <= p->seq && at < end && at + 1 + *at <= end; k++, at += 1 + *at) {
            const uint32_t seq = p->seq - k;
            slot_t *s = &S.ring[seq % RING];
            if (!*at || (s->have && s->seq == seq) || (S.any && S.newest >= seq && S.newest - seq >= RING)) continue;
            if (S.dec_seq >= (int64_t)seq) {
                if (!k) S.st.late++;
                continue;
            }
            memcpy(s->pcm, at, 1 + *at);
            s->play_at = p->play_at - (int64_t)k * S.frames * 1000000 / S.rate;
            s->seq = seq;
            s->have = true;
            if (k) S.st.recovered++;
        }
        if (!S.any || (int32_t)(p->seq - S.newest) > 0) {
            if (!S.any) S.first = p->seq;
            S.newest = p->seq;
            S.newest_at = p->play_at;
            S.any = true;
        }
    }
    xSemaphoreGive(s_mx);
}

static void direct_task(void *arg)
{
    direct_t *d = arg;
    for (;;) {
        if (xQueueReceive(s_direct_q, d, portMAX_DELAY) != pdTRUE) continue;
        const hdr_t *h = (const hdr_t *)d->data;
        if (h->type == P_DIRECT && d->len > (int)sizeof(direct_pkt_t)) take_pieces((const direct_pkt_t *)d->data, d->len);
        if (h->type == P_TIME_RESP && d->len == sizeof(time_resp_t)) {
            const time_resp_t *t = (const time_resp_t *)d->data;
            bool mine = false;
            for (int i = 0; i < 4; i++) mine |= t->t1 == s_asked_us[i];
            if (!mine) continue;
            s_clock_us = d->at;
            take_time(t, d->len, d->at);
        }
    }
}

// Not before a leader asks for it
static void listen_direct(void)
{
    static bool tried;
    if (tried) return;
    tried = true;
    s_direct_q = xQueueCreateWithCaps(6, sizeof(direct_t), MALLOC_CAP_SPIRAM);
    s_arriving = heap_caps_malloc(2 * sizeof(direct_t), MALLOC_CAP_SPIRAM);
    if (s_direct_q && s_arriving && xTaskCreatePinnedToCoreWithCaps(direct_task, "direct", 3072, s_arriving + 1, 16, NULL, 0, MALLOC_CAP_SPIRAM) == pdPASS) {
        if (direct_prepare() == ESP_OK) direct_listen(on_direct);
    }
}
#endif

static void send_leader(void *pkt, size_t len, uint8_t type)
{
    header(pkt, type);
    sendto(s_fd, pkt, len, 0, (struct sockaddr *)&S.leader, sizeof(S.leader));
}

// Ask for packets that are missing between what is playing and the newest.
static void request_missing(uint32_t now_ms)
{
    if (!S.any || S.dec || !audio_stream_active(s_audio_id)) return;
    resend_t r = {0};
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int64_t from = (int64_t)S.newest - RING + 1;
    if (from < S.first) from = S.first;
    if (S.aligned && S.pos / S.frames + 1 > from) from = S.pos / S.frames + 1;
    int64_t base = -1;
    for (int64_t q = from; q < S.newest && (base < 0 || q < base + 64); q++) {
        slot_t *s = &S.ring[q % RING];
        if (s->have && s->seq == (uint32_t)q) continue;
        if (s->seq != (uint32_t)q || s->have) {   // first time it is missed
            s->have = false;
            s->seq = (uint32_t)q;
            s->asked_ms = 0;
        }
        if (s->asked_ms && now_ms - s->asked_ms < RESEND_MS) continue;
        s->asked_ms = now_ms | 1;
        if (base < 0) base = q;
        r.mask |= 1ULL << (q - base);
    }
    if (base >= 0) S.st.resend_requests++;
    xSemaphoreGive(s_mx);
    if (base >= 0) {
        r.seq = (uint32_t)base;
        send_leader(&r, sizeof(r), P_RESEND);
    }
}

void sync_get_stats(sync_stats_t *out)
{
    if (!s_mx) {
        *out = (sync_stats_t){0};
        return;
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = S.st;
    if (!S.open) {
        out->leader[0] = '\0';
    } else {
        out->clock_ready = sync_clock_ready(&S.clock);
        out->playing = S.aligned;
        out->skew_ppm = (float)S.clock.skew;
        out->clock_error_us = (uint32_t)sync_clock_error(&S.clock);
        out->rtt_min_us = S.clock.rtt_min;
        int64_t ahead = S.any ? ((int64_t)S.newest + 1) * S.frames - S.pos : 0;
        out->buffered_ms = S.aligned && ahead > 0 ? (uint32_t)(ahead * 1000 / S.rate) : 0;
    }
    xSemaphoreGive(s_mx);
}

static int s_told_delay;         // to the leader
static int s_told_volume, s_told_mute;
static uint32_t s_volume_seq, s_volume_session;   // of the last P_VOLUME

// Plays something of its own, which the group's volume is not for
static int busy(void)
{
    audio_stats_t st;
    audio_get_stats(&st);
    return !st.source[0] || !strcmp(st.source, "sync") ? 0 : st.resumed ? BUSY_RESUMED : BUSY_NEW;
}

static void take_volume(const volume_t *p)
{
    if (s_volume_session == S.id && (int32_t)(p->seq - s_volume_seq) <= 0) return;   // again: the answer got lost
    s_volume_session = S.id;
    s_volume_seq = p->seq;
    if (busy()) return;
    if (p->volume <= 100) audio_set_volume(p->volume, true);
    audio_set_mute(p->muted != 0);
}

static int s_told_busy;

static void send_report(void)
{
    sync_stats_t st;
    sync_get_stats(&st);
    report_t r = {
        .clock_ready = st.clock_ready, .playing = st.playing && audio_stream_active(s_audio_id),
        .error_us = st.error_us, .peak_us = st.peak_us, .ppm = st.ppm, .skew_ppm = st.skew_ppm,
        .clock_error_us = st.clock_error_us, .rtt_min_us = st.rtt_min_us,
        .received = st.received, .recovered = st.recovered, .lost = st.lost, .late = st.late,
        .resend_requests = st.resend_requests, .resyncs = st.resyncs, .buffered_ms = st.buffered_ms,
        .delay_ms = s_told_delay = output_delay_ms(), .busy = (uint8_t)(s_told_busy = busy()),
        .volume_seq = s_volume_session == S.id ? s_volume_seq : 0, .coded = 1,
    };
    s_told_volume = audio_get_volume();
    s_told_mute = audio_get_mute();
    r.volume = s_told_volume < 0 ? 255 : (uint8_t)s_told_volume;
    r.volume_max = (uint8_t)audio_get_volume_limit();
    r.muted = s_told_mute;
#if CONFIG_ARIA_LOW_DELAY
    r.direct = s_direct_us && esp_timer_get_time() - s_direct_us < DIRECT_US;
#endif
    memcpy(r.id, name_id(), sizeof(r.id));
    send_leader(&r, sizeof(r), P_REPORT);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    S.st.peak_us = 0;
    xSemaphoreGive(s_mx);
}

#if CONFIG_ARIA_SYNC_PROBE
// Development: when does a click after silence really leave the chip? The data pin
// interrupts on its first rising edge.
static volatile int64_t s_probe_us;

static void IRAM_ATTR on_probe(void *arg)
{
    s_probe_us = esp_timer_get_time();
    gpio_ll_intr_disable(&GPIO, CONFIG_ARIA_I2S_DOUT_GPIO);
}

static void probe_init(void)
{
    gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    gpio_input_enable(CONFIG_ARIA_I2S_DOUT_GPIO);
    gpio_set_intr_type(CONFIG_ARIA_I2S_DOUT_GPIO, GPIO_INTR_POSEDGE);
    gpio_isr_handler_add(CONFIG_ARIA_I2S_DOUT_GPIO, on_probe, NULL);
}

static void probe_tick(void)
{
    int64_t at = s_probe_us;
    if (at && esp_timer_get_time() - at > 100000) {
        s_probe_us = 0;
        probe_t p = {.at = sync_clock_to_leader(&S.clock, at)};
        send_leader(&p, sizeof(p), P_PROBE);
        gpio_intr_enable(CONFIG_ARIA_I2S_DOUT_GPIO);
    }
}
#endif

static void sync_task(void *arg)
{
    uint8_t *buf = heap_caps_malloc(1600, MALLOC_CAP_SPIRAM);
    int64_t next_time = 0, next_report = 0, next_got = 0, last_audio = 0;
    uint32_t told_got = 0;
    int asked = 0;
#if CONFIG_ARIA_SYNC_PROBE
    probe_init();
#endif
    for (;;) {
        // Without a session there is nothing to do but wait for one.
        struct timeval tv = {.tv_usec = S.open ? 5000 : 0};
        setsockopt(s_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        int n = recvfrom(s_fd, buf, 1600, 0, (struct sockaddr *)&from, &flen);
        int64_t now = esp_timer_get_time();
        const hdr_t *h = (const hdr_t *)buf;
        if (n >= (int)sizeof(hdr_t) && h->magic[0] == 'A' && h->magic[1] == 'S' && h->version == 1) {
            if ((h->type == P_HELLO || h->type == P_AUDIO) && n >= (int)sizeof(audio_pkt_t) &&
                (!S.open || h->session != S.id) && open_session((audio_pkt_t *)buf, &from)) {
                next_time = next_report = next_got = now;
                asked = sync_clock_ready(&S.clock) ? 45 : 0;
            }
            if (h->type == P_LEAD && n >= (int)sizeof(lead_t) && h->session == S.id && from.sin_addr.s_addr == S.leader.sin_addr.s_addr) {
                group_take(buf, S.leader.sin_addr.s_addr);   // it has left us before
                hdr_t a;
                send_leader(&a, sizeof(a), P_LED);
            }
            if (S.open && h->session == S.id && from.sin_addr.s_addr == S.leader.sin_addr.s_addr) {
                S.last_rx = now;
#if CONFIG_ARIA_LOW_DELAY
                if (h->type == P_HELLO && n >= (int)sizeof(audio_pkt_t)) {
                    const bool low = ((audio_pkt_t *)buf)->flags & FLAG_LISTEN;
                    if (low) listen_direct();
                    group_note_low_delay(low);
                }
#endif
                if (h->type == P_AUDIO && n >= (int)sizeof(audio_pkt_t)) {
                    on_audio((audio_pkt_t *)buf, n);
                    last_audio = now;
                } else if (h->type == P_CODED && n > (int)sizeof(coded_pkt_t)) {
                    on_coded((coded_pkt_t *)buf, n);
                    last_audio = now;
                } else if (h->type == P_END && n >= (int)sizeof(end_pkt_t)) {
                    xSemaphoreTake(s_mx, portMAX_DELAY);
                    S.end = ((end_pkt_t *)buf)->seq;
                    xSemaphoreGive(s_mx);
                } else if (h->type == P_VOLUME && n >= (int)sizeof(volume_t)) {
                    take_volume((const volume_t *)buf);
                    next_report = now;   // which is the answer
                } else if (h->type == P_TIME_RESP && n >= (int)TIME_RESP_MIN) {
#if CONFIG_ARIA_LOW_DELAY
                    if (s_clock_us && now - s_clock_us < DIRECT_US) continue;   // the direct ones are better, and may differ
#endif
                    take_time((const time_resp_t *)buf, n, now);
                }
            }
        }
        if (!S.open) continue;

        now = esp_timer_get_time();
        if (S.done || (S.end == 0)) {
            close_session("finished", S.end == 0);
            continue;
        }
        if (now - S.last_rx > TIMEOUT_US) {
            close_session("leader gone", true);
            continue;
        }
        if (now >= next_time) {   // quickly at first, then five times a second
            next_time = now + (++asked < 25 ? 20000 : asked < 45 ? 50000 : 200000);
            time_req_t t;
#if CONFIG_ARIA_LOW_DELAY
            if (s_direct_us && now - s_direct_us < DIRECT_US) {
                header(&t, P_TIME_REQ);
                s_asked_us[asked & 3] = t.t1 = esp_timer_get_time();
                direct_send((const uint8_t *)&t, sizeof(t));
            }
#endif
            t.t1 = esp_timer_get_time();
            send_leader(&t, sizeof(t), P_TIME_REQ);
        }
        request_missing((uint32_t)(now / 1000));
        const uint32_t got = S.any ? S.newest + 1 : 0;
        if (!S.dec && (now >= next_got || got - told_got >= GOT_PACKETS)) {   // it does not send much more than has arrived
            next_got = now + (now - last_audio < GOT_IDLE_US ? GOT_US : GOT_IDLE_US);
            told_got = got;
            got_t g = {.next = got};
            send_leader(&g, sizeof(g), P_GOT);
        }
        if (S.dec && S.any && !s_audio_id) begin_audio();
        if (now >= next_report || output_delay_ms() != s_told_delay ||   // the leader may have to send earlier
            audio_get_volume() != s_told_volume || audio_get_mute() != s_told_mute || busy() != s_told_busy) {
            send_report();
            next_report = now + (s_told_busy == BUSY_NEW ? 200000 : 1000000);   // it is to make us the leader
        }
        // Another source took the speaker: come back when it has finished.
        if (S.any && s_audio_id && !audio_stream_active(s_audio_id) && audio_stream_may_resume(s_audio_id)) {
            begin_audio();
        }
#if CONFIG_ARIA_SYNC_PROBE
        probe_tick();
#endif
    }
}

esp_err_t sync_start(void)
{
    stretch_prepare();   // 0.1 s: not while something plays
    s_mx = xSemaphoreCreateMutex();
    s_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(CONFIG_ARIA_SYNC_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (!s_mx || s_fd < 0 || bind(s_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        return ESP_FAIL;
    }
    int tos = 0xB8;   // expedited: Wi-Fi sends our clock requests ahead of other traffic
    setsockopt(s_fd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(sync_task, "sync", 5120, NULL, 14, NULL, 0,
                                                    MALLOC_CAP_SPIRAM);   // it never writes flash
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

#endif
