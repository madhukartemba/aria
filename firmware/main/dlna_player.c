// DLNA media player: HTTP(S) fetch -> format detect -> esp_audio_codec decode -> audio.c.
//
// One task plays a chain of tracks: the requested URL, then whatever was queued
// with dlna_player_set_next(). Consecutive tracks at the same sample rate share
// one audio session, so the next track starts without a gap; the track change
// is reported when its first sample is actually heard.

#include "dlna_player.h"
#include "sdkconfig.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "esp_audio_dec_default.h"
#include "esp_audio_simple_dec.h"
#include "esp_audio_simple_dec_default.h"
#include "esp_aac_dec.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#if CONFIG_ARIA_BLUETOOTH
#include "bt_send.h"
#include "halve.h"
#endif

static const char *TAG = "dlna_player";

#define IN_BUF_SIZE     8192
#define MAX_REDIRECTS   5
#define MAX_RECONNECTS  3
#define MAX_DEC_ERRORS  50

static const audio_stream_cfg_t DLNA_CFG = {
    .source = "dlna",
    .prebuffer_ms = 1000,
    .max_fill_ms = 4000,
    .drift_correct = false,   // pulled from a server: we set the pace
    .format = AUDIO_FMT_S32,
};

typedef enum { F_NONE, F_MP3, F_AAC, F_M4A, F_FLAC, F_WAV, F_OGG, F_L16 } fmt_t;
static const char *const FMT_NAMES[] = {"", "mp3", "aac", "m4a", "flac", "wav", "ogg", "l16"};

typedef enum { R_DONE, R_ABORT, R_PREEMPT, R_FAIL } result_t;

static dlna_player_cb_t s_cb;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_mutex;
static char *s_req_url;               // waiting to be started
static uint32_t s_req_start_ms;       // ...from this position (seek)
static uint32_t s_req_dur_ms;         // ...whose length is this (to turn time into bytes)
static char *s_next_url;              // queued after the current track
static volatile uint32_t s_gen;       // bumped by start/stop: the running chain aborts

// Playback position bookkeeping (player task writes, others read)
static volatile uint32_t s_id;                 // audio session
static volatile uint32_t s_rate;               // session sample rate
static volatile uint64_t s_track_start;        // session frame where the audible track began
static volatile uint32_t s_duration_ms;
static volatile uint32_t s_kbps;
static volatile fmt_t s_fmt;
static volatile uint32_t s_pos_offset_ms;      // where in the track the session started (seek)
static volatile bool s_seekable;
static uint64_t s_written;                     // frames written into the session

// Next track already written into the session but not yet audible
static char *s_pending_url;
static uint64_t s_pending_at;
static uint32_t s_pending_duration;
static uint32_t s_pending_kbps;
static fmt_t s_pending_fmt;
static bool s_pending_seekable;

// Buffers (PSRAM)
static uint8_t *s_in;
static uint8_t *s_out;
static size_t s_out_cap;
#if CONFIG_ARIA_BLUETOOTH
static halve_t *s_halve;               // only once it was needed
#endif
static bool s_halved;                  // what went to the session last was from it
static int32_t *s_conv;
static size_t s_conv_cap;

static void *ps_realloc(void *p, size_t n)
{
    return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

// ---- track state -------------------------------------------------------------

static void clear_pending(void)
{
    free(s_pending_url);
    s_pending_url = NULL;
}

// Report the pending track once playback reaches its first sample.
static void check_pending(void)
{
    if (s_pending_url && audio_stream_played_frames(s_id) >= s_pending_at) {
        s_track_start = s_pending_at;
        s_duration_ms = s_pending_duration;
        s_kbps = s_pending_kbps;
        s_fmt = s_pending_fmt;
        s_pos_offset_ms = 0;
        s_seekable = s_pending_seekable;
        ESP_LOGI(TAG, "now playing next track");
        s_cb(DLNA_PLAYER_TRACK_CHANGED, s_pending_url);
        clear_pending();
    }
}

typedef enum { LIVE_OK, LIVE_ABORT, LIVE_PREEMPT } wait_t;

static wait_t check_live(uint32_t gen)
{
    if (gen != s_gen) {
        return LIVE_ABORT;
    }
    if (s_id && !audio_stream_active(s_id)) {
        return LIVE_PREEMPT;
    }
    return LIVE_OK;
}

static wait_t wait_drained(uint32_t gen)
{
    for (;;) {
        wait_t w = check_live(gen);
        if (w != LIVE_OK) {
            return w;
        }
        check_pending();
        audio_stats_t st;
        audio_get_stats(&st);
        if (st.state == AUDIO_IDLE) {
            return LIVE_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

// ---- HTTP --------------------------------------------------------------------

typedef struct {
    char ctype[96];
} http_info_t;

static esp_err_t http_evt(esp_http_client_event_t *evt)
{
    http_info_t *hi = evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_HEADER && hi &&
        strcasecmp(evt->header_key, "Content-Type") == 0) {
        strlcpy(hi->ctype, evt->header_value, sizeof(hi->ctype));
    }
    return ESP_OK;
}

// Open url at byte offset; follows redirects. Returns NULL on failure.
static esp_http_client_handle_t http_open(const char *url, uint64_t offset, http_info_t *hi,
                                          int64_t *content_len)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 8000,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .disable_auto_redirect = true,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = http_evt,
        .user_data = hi,
        .user_agent = "Aria/1.0 UPnP/1.0 DLNADOC/1.50",
        .keep_alive_enable = true,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return NULL;
    }
    for (int hop = 0; hop <= MAX_REDIRECTS; hop++) {
        char range[48];
        if (offset) {
            snprintf(range, sizeof(range), "bytes=%" PRIu64 "-", offset);
            esp_http_client_set_header(c, "Range", range);
        }
        esp_http_client_set_header(c, "transferMode.dlna.org", "Streaming");
        hi->ctype[0] = '\0';
        esp_err_t err = esp_http_client_open(c, 0);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "connect failed: %s", esp_err_to_name(err));
            break;
        }
        int64_t len = esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            esp_http_client_set_redirection(c);
            esp_http_client_close(c);
            continue;
        }
        if (status == 200 && offset == 0) {
            *content_len = esp_http_client_is_chunked_response(c) || len <= 0 ? -1 : len;
            return c;
        }
        if (status == 206 && offset) {
            *content_len = len > 0 ? (int64_t)offset + len : -1;
            return c;
        }
        ESP_LOGW(TAG, "HTTP %d%s", status, offset ? " (resume)" : "");
        esp_http_client_close(c);
        break;
    }
    esp_http_client_cleanup(c);
    return NULL;
}

static void http_close(esp_http_client_handle_t c)
{
    if (c) {
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
    }
}

// ---- format ------------------------------------------------------------------

static bool contains_ci(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (; *hay; hay++) {
        if (strncasecmp(hay, needle, n) == 0) {
            return true;
        }
    }
    return false;
}

static fmt_t detect(const uint8_t *b, size_t n, const char *ctype, const char *url)
{
    if (n >= 4 && memcmp(b, "fLaC", 4) == 0) return F_FLAC;
    if (n >= 12 && memcmp(b, "RIFF", 4) == 0 && memcmp(b + 8, "WAVE", 4) == 0) return F_WAV;
    if (n >= 4 && memcmp(b, "OggS", 4) == 0) return F_OGG;
    if (n >= 8 && memcmp(b + 4, "ftyp", 4) == 0) return F_M4A;

    if (contains_ci(ctype, "audio/l16")) return F_L16;
    if (contains_ci(ctype, "flac")) return F_FLAC;
    if (contains_ci(ctype, "wav")) return F_WAV;
    if (contains_ci(ctype, "ogg") || contains_ci(ctype, "opus")) return F_OGG;
    if (contains_ci(ctype, "mp4") || contains_ci(ctype, "m4a")) return F_M4A;
    if (contains_ci(ctype, "aac")) return F_AAC;
    if (contains_ci(ctype, "mpeg") || contains_ci(ctype, "mp3")) return F_MP3;

    // File extension (ignoring any query string)
    const char *q = strchr(url, '?');
    size_t ulen = q ? (size_t)(q - url) : strlen(url);
    const char *dot = NULL;
    for (size_t i = 0; i < ulen; i++) {
        if (url[i] == '.') dot = url + i;
        if (url[i] == '/') dot = NULL;
    }
    if (dot) {
        char ext[8] = {0};
        for (size_t i = 0; i < sizeof(ext) - 1 && dot + 1 + i < url + ulen; i++) {
            ext[i] = (char)tolower((unsigned char)dot[1 + i]);
        }
        if (!strcmp(ext, "mp3")) return F_MP3;
        if (!strcmp(ext, "aac")) return F_AAC;
        if (!strcmp(ext, "m4a") || !strcmp(ext, "mp4")) return F_M4A;
        if (!strcmp(ext, "flac")) return F_FLAC;
        if (!strcmp(ext, "wav")) return F_WAV;
        if (!strcmp(ext, "ogg") || !strcmp(ext, "oga") || !strcmp(ext, "opus")) return F_OGG;
    }

    if (n >= 3 && memcmp(b, "ID3", 3) == 0) return F_MP3;
    if (n >= 2 && b[0] == 0xFF && (b[1] & 0xF6) == 0xF0) return F_AAC;   // ADTS: layer 00
    if (n >= 2 && b[0] == 0xFF && (b[1] & 0xE0) == 0xE0) return F_MP3;
    return F_NONE;
}

static uint32_t ctype_param(const char *ctype, const char *key, uint32_t dflt)
{
    const char *p = ctype;
    size_t kl = strlen(key);
    while ((p = strchr(p, ';')) != NULL) {
        p++;
        while (*p == ' ') p++;
        if (strncasecmp(p, key, kl) == 0 && p[kl] == '=') {
            return (uint32_t)strtoul(p + kl + 1, NULL, 10);
        }
    }
    return dflt;
}

// ---- PCM conversion ----------------------------------------------------------

// Samples are widened to s32, left-justified, so 24-bit sources keep all bits.
static inline int32_t sample32(const uint8_t *p, int bytes, bool big_endian)
{
    switch (bytes) {
    case 1: return (int32_t)((uint32_t)(p[0] ^ 0x80) << 24);   // unsigned 8-bit
    case 2: return big_endian ? (int32_t)((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16)
                              : (int32_t)((uint32_t)p[1] << 24 | (uint32_t)p[0] << 16);
    case 3: return (int32_t)((uint32_t)p[2] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 8);
    default: return (int32_t)((uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 |
                              (uint32_t)p[1] << 8 | p[0]);
    }
}

// Convert to s32 stereo in s_conv; returns frames.
static size_t to_s32_stereo(const uint8_t *in, size_t len, int bits, int ch, bool big_endian)
{
    int bytes = bits / 8;
    if (bytes < 1 || bytes > 4 || ch < 1) {
        return 0;
    }
    size_t frame = (size_t)bytes * ch;
    size_t frames = len / frame;
    if (frames * 8 > s_conv_cap) {
        int32_t *p = ps_realloc(s_conv, frames * 8);
        if (!p) {
            return 0;
        }
        s_conv = p;
        s_conv_cap = frames * 8;
    }
    if (bytes == 3 && ch == 2 && !big_endian) {   // 96 kHz comes like this, and leaves little time
        for (size_t i = 0; i < 2 * frames; i++, in += 3) s_conv[i] = (int32_t)((uint32_t)in[0] << 8 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 24);
        return frames;
    }
    for (size_t i = 0; i < frames; i++) {
        const uint8_t *f = in + i * frame;
        int32_t l = sample32(f, bytes, big_endian);
        int32_t r = ch > 1 ? sample32(f + bytes, bytes, big_endian) : l;
        s_conv[2 * i] = l;
        s_conv[2 * i + 1] = r;
    }
    return frames;
}

// ---- one track ---------------------------------------------------------------

typedef struct {
    const char *url;
    uint32_t gen;
    bool first;
    bool started;          // first PCM of this track has gone to a session
    fmt_t fmt;
    int64_t content_len;
    uint32_t rate;
    int bits, ch;
    uint32_t bitrate;      // from the decoder, for a duration estimate
    uint32_t header_ms;    // exact duration from the file header (FLAC), 0 if unknown
    uint32_t start_ms;     // playback starts this far in (seek)
    bool raw;              // PCM without a decoder (L16, or WAV after a seek)
    bool seekable;
    bool big_endian;
    bool half;             // goes to the session with half its rate
    result_t stop;         // set when writing must end (R_ABORT / R_PREEMPT)
} track_t;

// Above 48 kHz there is no time left for Bluetooth, less so with an equalizer or a group (2026-12-31: 150 % of a core), and
// headphones get 44.1 kHz anyway. So while some are connected, such music goes on with half its rate, for a group as well.
static bool half_wanted(const track_t *t)
{
#if CONFIG_ARIA_BLUETOOTH
    if (t->rate <= 48000 || !bt_send_connected()) return false;
    if (!s_halve) {
        s_halve = heap_caps_malloc(sizeof(*s_halve), MALLOC_CAP_SPIRAM);
        if (s_halve) halve_init(s_halve);
    }
    return s_halve;
#else
    return false;
#endif
}

static uint32_t session_rate(const track_t *t)
{
    return t->half ? t->rate / 2 : t->rate;
}

static void begin_session(const track_t *t, uint32_t from_ms)
{
    audio_stream_cfg_t cfg = DLNA_CFG;
    cfg.sample_rate = session_rate(t);
    cfg.bits = t->bits;
    s_rate = cfg.sample_rate;
    s_written = 0;
    s_track_start = 0;
    s_pos_offset_ms = from_ms;
    s_halved = false;
    s_id = audio_stream_begin(&cfg);
}

// What has been written is played, then nothing. False: somebody wants something else.
static bool end_session(track_t *t)
{
    audio_stream_end(s_id);
    const wait_t w = wait_drained(t->gen);
    if (w != LIVE_OK) t->stop = w == LIVE_ABORT ? R_ABORT : R_PREEMPT;
    return w == LIVE_OK;
}

// Headphones were connected in the middle of a track: it goes on with half its rate, after a short break.
static bool go_half(track_t *t)
{
    if (!end_session(t)) return false;
    const uint32_t at = s_pos_offset_ms + (uint32_t)((s_written - s_track_start) * 1000 / s_rate);
    t->half = true;
    begin_session(t, at);
    ESP_LOGI(TAG, "on with %" PRIu32 " Hz for the headphones", s_rate);
    return true;
}

// Make sure this track has a session to write into.
static bool track_begin(track_t *t)
{
    uint32_t bytes_per_sec = t->rate * (t->bits / 8) * t->ch;
    uint32_t dur = t->header_ms;
    if (!dur && t->content_len > 0) {
        if (t->fmt == F_L16 || t->fmt == F_WAV) {
            dur = bytes_per_sec ? (uint32_t)(t->content_len * 1000 / bytes_per_sec) : 0;
        } else if (t->bitrate) {
            dur = (uint32_t)(t->content_len * 8000 / t->bitrate);   // exact for CBR only
        }
    }
    const uint32_t kbps = t->fmt == F_L16 || t->fmt == F_WAV ? bytes_per_sec / 125
                        : t->header_ms && t->content_len > 0 ? (uint32_t)(t->content_len * 8 / t->header_ms) : t->bitrate / 1000;

    t->half = half_wanted(t);
    if (!t->first && s_id && audio_stream_active(s_id) && session_rate(t) == s_rate) {
        // Same rate: append to the running session; report it once audible.
        clear_pending();
        s_pending_url = strdup(t->url);
        s_pending_at = s_written;
        s_pending_duration = dur;
        s_pending_kbps = kbps;
        s_pending_fmt = t->fmt;
        s_pending_seekable = t->seekable;
        return true;
    }
    if (!t->first && s_id) {
        if (!audio_stream_active(s_id)) {
            t->stop = R_PREEMPT;
            return false;
        }
        if (!end_session(t)) return false;   // let the previous track finish first
    }
    if (t->gen != s_gen) {
        t->stop = R_ABORT;
        return false;
    }
    s_duration_ms = dur;
    s_kbps = kbps;
    s_fmt = t->fmt;
    s_seekable = t->seekable;
    clear_pending();
    begin_session(t, t->start_ms);
    ESP_LOGI(TAG, "%s %" PRIu32 " Hz %d-bit %dch", FMT_NAMES[t->fmt], t->rate, t->bits, t->ch);
    s_cb(t->first ? DLNA_PLAYER_PLAYING : DLNA_PLAYER_TRACK_CHANGED, t->url);
    return true;
}

// Deliver decoded PCM. Returns false when the track must stop (t->stop says why).
static bool emit(track_t *t, const uint8_t *pcm, size_t len)
{
    if (!t->started) {
        if (t->rate < 8000 || t->rate > 96000) {
            ESP_LOGE(TAG, "unsupported sample rate %" PRIu32, t->rate);
            t->stop = R_FAIL;
            return false;
        }
        if (!track_begin(t)) {
            return false;
        }
        t->started = true;
    }
    if (!t->half && half_wanted(t) && check_live(t->gen) == LIVE_OK && !go_half(t)) return false;
    size_t frames = to_s32_stereo(pcm, len, t->bits, t->ch, t->big_endian);
#if CONFIG_ARIA_BLUETOOTH
    if (t->half) {
        if (!s_halved) halve_reset(s_halve);
        frames = halve_run(s_halve, s_conv, frames);
    }
#endif
    s_halved = t->half;
    const uint8_t *p = (const uint8_t *)s_conv;
    size_t left = frames * 8;
    while (left) {
        wait_t w = check_live(t->gen);
        if (w != LIVE_OK) {
            t->stop = w == LIVE_ABORT ? R_ABORT : R_PREEMPT;
            return false;
        }
        check_pending();
        size_t n = audio_write(s_id, p, left, pdMS_TO_TICKS(100));
        p += n;
        left -= n;
    }
    s_written += frames;
    // Until the buffer is full nothing makes this task wait. At 96 kHz that took seconds: the web server did not answer, and the
    // watchdog's report about it, written with everything else stopped, left a gap in the music.
    static int64_t rested;
    if (esp_timer_get_time() - rested > 100000) {
        vTaskDelay(pdMS_TO_TICKS(3));
        rested = esp_timer_get_time();
    }
    return true;
}

typedef struct {
    esp_audio_simple_dec_handle_t h;
    bool have_info;
    int errors;
} decoder_t;

// Feed bytes to the decoder (eos: flush). Returns false when the track must stop.
static bool decode(track_t *t, decoder_t *d, uint8_t *buf, size_t len, bool eos)
{
    esp_audio_simple_dec_raw_t raw = {.buffer = buf, .len = len, .eos = eos};
    for (;;) {
        esp_audio_simple_dec_out_t out = {.buffer = s_out, .len = s_out_cap};
        esp_audio_err_t ret = esp_audio_simple_dec_process(d->h, &raw, &out);
        if (ret == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
            uint8_t *p = ps_realloc(s_out, out.needed_size);
            if (!p) {
                t->stop = R_FAIL;
                return false;
            }
            s_out = p;
            s_out_cap = out.needed_size;
            continue;
        }
        if (ret != ESP_AUDIO_ERR_OK && ret != ESP_AUDIO_ERR_DATA_LACK) {
            if (++d->errors > MAX_DEC_ERRORS) {
                ESP_LOGE(TAG, "too many decode errors (%d)", ret);
                t->stop = R_FAIL;
                return false;
            }
            return true;   // drop this chunk, resync on the next
        }
        if (raw.consumed > raw.len) {
            raw.consumed = raw.len;
        }
        raw.buffer += raw.consumed;
        raw.len -= raw.consumed;
        if (out.decoded_size) {
            if (!d->have_info) {
                esp_audio_simple_dec_info_t info = {0};
                esp_audio_simple_dec_get_info(d->h, &info);
                d->have_info = true;
                t->rate = info.sample_rate;
                t->bits = info.bits_per_sample ? info.bits_per_sample : 16;
                t->ch = info.channel ? info.channel : 2;
                // MP3 reports kbps, AAC bps
                t->bitrate = info.bitrate < 10000 ? info.bitrate * 1000 : info.bitrate;
            }
            if (!emit(t, out.buffer, out.decoded_size)) {
                return false;
            }
        } else if (raw.consumed == 0 || raw.len == 0) {
            return true;
        }
    }
}

static inline uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }

// RIFF/WAVE header: PCM format and where the samples start.
static bool wav_parse(const uint8_t *b, size_t n, track_t *t, uint64_t *data_off)
{
    if (n < 12 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) return false;
    bool have_fmt = false;
    size_t pos = 12;
    while (pos + 8 <= n) {
        uint32_t sz = le32(b + pos + 4);
        if (!memcmp(b + pos, "fmt ", 4) && pos + 24 <= n) {
            uint16_t tag = le16(b + pos + 8);
            if (tag != 1 && tag != 0xFFFE) return false;   // PCM only
            t->ch = le16(b + pos + 10);
            t->rate = le32(b + pos + 12);
            t->bits = le16(b + pos + 22);
            have_fmt = true;
        } else if (!memcmp(b + pos, "data", 4)) {
            *data_off = pos + 8;
            return have_fmt;
        }
        pos += 8 + sz + (sz & 1);
    }
    return false;
}

// Feed a FLAC file's metadata blocks (all bytes before the first audio frame)
// to the decoder. s_in holds the first `have` bytes read from c.
// Returns the offset of the first frame, 0 on failure.
static uint64_t flac_feed_meta(track_t *t, decoder_t *d, esp_http_client_handle_t c, size_t have)
{
    uint64_t off = 0, skip = 0;
    uint8_t hdr[4];
    int hl = 0;
    bool last = false, done = false;
    size_t len = have;
    for (;;) {
        size_t i = 0;
        while (i < len && !done) {
            if (off < 4) {                              // "fLaC"
                size_t k = 4 - off < len - i ? 4 - off : len - i;
                i += k;
                off += k;
            } else if (skip) {                          // block body
                size_t k = skip < len - i ? skip : len - i;
                i += k;
                off += k;
                skip -= k;
                done = !skip && last;
            } else {                                    // block header
                hdr[hl++] = s_in[i++];
                off++;
                if (hl == 4) {
                    hl = 0;
                    last = hdr[0] & 0x80;
                    skip = (uint32_t)hdr[1] << 16 | hdr[2] << 8 | hdr[3];
                    done = !skip && last;
                }
            }
        }
        if (!decode(t, d, s_in, i, false)) return 0;
        if (done) return off;
        int r = esp_http_client_read(c, (char *)s_in, IN_BUF_SIZE);
        if (r <= 0) return 0;
        len = r;
    }
}

static result_t play_track(const char *url, uint32_t gen, bool first, uint32_t start_ms, uint32_t dur_ms)
{
    ESP_LOGI(TAG, "open %.160s", url);
    track_t t = {.url = url, .gen = gen, .first = first, .stop = R_DONE};
    http_info_t hi = {0};
    esp_http_client_handle_t c = http_open(url, 0, &hi, &t.content_len);
    if (!c) {
        return R_FAIL;
    }

    // Read enough to recognise the format.
    size_t have = 0;
    while (have < 64) {
        int n = esp_http_client_read(c, (char *)s_in + have, IN_BUF_SIZE - have);
        if (n <= 0) break;
        have += n;
    }
    t.fmt = detect(s_in, have, hi.ctype, url);
    if (t.fmt == F_NONE || have == 0) {
        ESP_LOGE(TAG, "unknown format (Content-Type '%s')", hi.ctype);
        http_close(c);
        return R_FAIL;
    }

    // FLAC STREAMINFO (first metadata block) holds the exact length.
    if (t.fmt == F_FLAC && have >= 8 + 18 && (s_in[4] & 0x7F) == 0) {
        const uint8_t *si = s_in + 8;
        uint32_t rate = si[10] << 12 | si[11] << 4 | si[12] >> 4;
        uint64_t total = (uint64_t)(si[13] & 0x0F) << 32 | (uint32_t)si[14] << 24 | si[15] << 16 |
                         si[16] << 8 | si[17];
        if (rate) {
            t.header_ms = (uint32_t)(total * 1000 / rate);
        }
    }

    decoder_t d = {0};
    if (t.fmt == F_L16) {
        t.rate = ctype_param(hi.ctype, "rate", 44100);
        t.ch = (int)ctype_param(hi.ctype, "channels", 2);
        t.bits = 16;
        t.big_endian = true;
        t.raw = true;
    } else {
        static const esp_audio_simple_dec_type_t TYPES[] = {
            [F_MP3] = ESP_AUDIO_SIMPLE_DEC_TYPE_MP3, [F_AAC] = ESP_AUDIO_SIMPLE_DEC_TYPE_AAC,
            [F_M4A] = ESP_AUDIO_SIMPLE_DEC_TYPE_M4A, [F_FLAC] = ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC,
            [F_WAV] = ESP_AUDIO_SIMPLE_DEC_TYPE_WAV, [F_OGG] = ESP_AUDIO_SIMPLE_DEC_TYPE_OGG,
        };
        esp_aac_dec_cfg_t aac = ESP_AAC_DEC_CONFIG_DEFAULT();
        aac.aac_plus_enable = true;   // HE-AAC internet radio
        esp_audio_simple_dec_cfg_t dc = {.dec_type = TYPES[t.fmt]};
        if (t.fmt == F_AAC) {
            dc.dec_cfg = &aac;
            dc.cfg_size = sizeof(aac);
        }
        if (esp_audio_simple_dec_open(&dc, &d.h) != ESP_AUDIO_ERR_OK) {
            ESP_LOGE(TAG, "cannot open %s decoder", FMT_NAMES[t.fmt]);
            http_close(c);
            return R_FAIL;
        }
    }

    t.seekable = t.content_len > 0 && (t.fmt == F_MP3 || t.fmt == F_AAC || t.fmt == F_FLAC ||
                                       t.fmt == F_WAV || t.fmt == F_L16);
    uint64_t total = have;
    size_t n = have;

    // Seek: work out the byte offset for start_ms and reopen there.
    if (start_ms && dur_ms && t.seekable && start_ms < dur_ms) {
        uint64_t data_start = 0;
        bool can = true;
        if (t.fmt == F_MP3 && have >= 10 && !memcmp(s_in, "ID3", 3)) {
            data_start = 10 + ((s_in[6] & 0x7F) << 21 | (s_in[7] & 0x7F) << 14 |
                               (s_in[8] & 0x7F) << 7 | (s_in[9] & 0x7F)) + (s_in[5] & 0x10 ? 10 : 0);
        } else if (t.fmt == F_WAV) {
            can = wav_parse(s_in, have, &t, &data_start) && t.bits >= 8 && t.ch >= 1;
            if (can) {   // play the samples directly; the decoder needs the header
                esp_audio_simple_dec_close(d.h);
                d.h = NULL;
                t.raw = true;
            }
        } else if (t.fmt == F_FLAC) {
            data_start = flac_feed_meta(&t, &d, c, have);
            can = data_start != 0;
        }
        if (can && (uint64_t)t.content_len > data_start) {
            uint64_t span = (uint64_t)t.content_len - data_start;
            uint64_t off = data_start + span * start_ms / dur_ms;
            if (t.raw) {
                size_t frame = (size_t)t.ch * (t.bits / 8);
                off = data_start + (off - data_start) / frame * frame;
            }
            http_close(c);
            int64_t len2 = 0;
            c = http_open(url, off, &hi, &len2);
            if (c) {
                ESP_LOGI(TAG, "seek to %" PRIu32 " ms = byte %" PRIu64, start_ms, off);
                t.start_ms = start_ms;
                total = off;
                n = 0;
            } else {   // server without Range support: read up to the offset instead
                ESP_LOGW(TAG, "no Range support, skipping %" PRIu64 " bytes", off);
                c = http_open(url, 0, &hi, &t.content_len);
                total = 0;
                n = 0;
                while (c && total < off && check_live(gen) == LIVE_OK) {
                    size_t want = off - total < IN_BUF_SIZE ? off - total : IN_BUF_SIZE;
                    int r = esp_http_client_read(c, (char *)s_in, want);
                    if (r <= 0) break;
                    total += r;
                }
                if (!c || total < off) {
                    http_close(c);
                    if (d.h) esp_audio_simple_dec_close(d.h);
                    return check_live(gen) == LIVE_ABORT ? R_ABORT : R_FAIL;
                }
                t.start_ms = start_ms;
            }
        }
    }

    size_t carry = 0;          // raw PCM: partial frame left over from the previous read
    int reconnects = 0;
    bool ok = true;
    for (;;) {
        // Process s_in[0 .. carry + n)
        if (n) {
            if (t.raw) {
                size_t len = carry + n;
                size_t frame = (size_t)t.ch * (t.bits / 8);
                size_t whole = len / frame * frame;
                ok = emit(&t, s_in, whole);
                carry = len - whole;
                memmove(s_in, s_in + whole, carry);
            } else {
                ok = decode(&t, &d, s_in, n, false);
            }
            if (!ok) break;
        }
        if (check_live(gen) != LIVE_OK) {
            t.stop = check_live(gen) == LIVE_ABORT ? R_ABORT : R_PREEMPT;
            ok = false;
            break;
        }

        int r = esp_http_client_read(c, (char *)s_in + carry, IN_BUF_SIZE - carry);
        if (r > 0) {
            n = r;
            total += r;
            continue;
        }
        n = 0;
        bool complete = r == 0 && (t.content_len < 0 ? esp_http_client_is_complete_data_received(c)
                                                     : (int64_t)total >= t.content_len);
        if (complete || (t.content_len < 0 && r == 0)) {
            break;   // end of file
        }
        // Dropped mid-file (e.g. after a long pause): resume where we were.
        if (++reconnects > MAX_RECONNECTS) {
            ESP_LOGW(TAG, "giving up after %d reconnects", MAX_RECONNECTS);
            break;
        }
        ESP_LOGW(TAG, "connection lost at %" PRIu64 " bytes, resuming", total);
        http_close(c);
        int64_t len2 = 0;
        c = http_open(url, total, &hi, &len2);
        if (!c) {
            break;
        }
    }

    if (ok && !t.raw && d.h) {
        decode(&t, &d, s_in, 0, true);   // flush
    }
    if (d.h) {
        esp_audio_simple_dec_close(d.h);
    }
    http_close(c);
    ESP_LOGI(TAG, "track done: %" PRIu64 " bytes, %d decode errors", total, d.errors);

    if (t.stop == R_ABORT || t.stop == R_PREEMPT) {
        return t.stop;
    }
    if (!t.started) {
        return R_FAIL;
    }
    return R_DONE;
}

// ---- task --------------------------------------------------------------------

static void run_chain(char *url, uint32_t gen, uint32_t start_ms, uint32_t dur_ms)
{
    bool first = true;
    s_id = 0;
    while (url) {
        result_t r = play_track(url, gen, first, first ? start_ms : 0, dur_ms);
        if (r == R_ABORT) {
            free(url);
            clear_pending();
            return;
        }
        if (r == R_PREEMPT) {
            s_cb(DLNA_PLAYER_PREEMPTED, url);
            free(url);
            clear_pending();
            return;
        }
        if (r == R_FAIL && (s_id == 0 || !audio_stream_active(s_id))) {
            s_cb(DLNA_PLAYER_FAILED, url);
            free(url);
            return;
        }
        free(url);
        first = false;
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        url = gen == s_gen ? s_next_url : NULL;
        if (url) {
            s_next_url = NULL;
        }
        xSemaphoreGive(s_mutex);
    }

    audio_stream_end(s_id);
    wait_t w = wait_drained(gen);
    clear_pending();
    if (w == LIVE_OK) {
        s_cb(DLNA_PLAYER_ENDED, NULL);
    } else if (w == LIVE_PREEMPT) {
        s_cb(DLNA_PLAYER_PREEMPTED, NULL);
    }
}

static void player_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        char *url = s_req_url;
        s_req_url = NULL;
        uint32_t gen = s_gen, start_ms = s_req_start_ms, dur_ms = s_req_dur_ms;
        xSemaphoreGive(s_mutex);
        if (url) {
            run_chain(url, gen, start_ms, dur_ms);
        }
    }
}

// ---- API ---------------------------------------------------------------------

void dlna_player_start_at(const char *url, uint32_t start_ms, uint32_t dur_ms)
{
    char *copy = strdup(url);
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    free(s_req_url);
    s_req_url = copy;
    s_req_start_ms = start_ms;
    s_req_dur_ms = dur_ms;
    s_gen++;
    s_duration_ms = start_ms ? dur_ms : 0;
    s_pos_offset_ms = start_ms;   // reported while the new position loads
    xSemaphoreGive(s_mutex);
    audio_stream_stop(s_id);   // silence the old track now
    xTaskNotifyGive(s_task);
}

void dlna_player_start(const char *url)
{
    dlna_player_start_at(url, 0, 0);
}

bool dlna_player_can_seek(void)
{
    return s_seekable;
}

void dlna_player_set_next(const char *url)
{
    char *copy = url && *url ? strdup(url) : NULL;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    free(s_next_url);
    s_next_url = copy;
    xSemaphoreGive(s_mutex);
}

void dlna_player_pause(bool pause)
{
    audio_stream_pause(s_id, pause);
}

void dlna_player_stop(void)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    free(s_req_url);
    s_req_url = NULL;
    s_gen++;
    xSemaphoreGive(s_mutex);
    audio_stream_stop(s_id);
}

uint32_t dlna_player_position_ms(void)
{
    uint32_t rate = s_rate;
    uint64_t played = audio_stream_played_frames(s_id);
    if (!rate || played < s_track_start) {
        return s_pos_offset_ms;
    }
    return s_pos_offset_ms + (uint32_t)((played - s_track_start) * 1000 / rate);
}

uint32_t dlna_player_duration_ms(void)
{
    return s_duration_ms;
}

uint32_t dlna_player_kbps(void)
{
    return s_kbps;
}

const char *dlna_player_format(void)
{
    return FMT_NAMES[s_fmt];
}

esp_err_t dlna_player_init(dlna_player_cb_t cb)
{
    s_cb = cb;
    s_mutex = xSemaphoreCreateMutex();
    s_in = heap_caps_malloc(IN_BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_out_cap = 16384;
    s_out = heap_caps_malloc(s_out_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_mutex || !s_in || !s_out) {
        return ESP_ERR_NO_MEM;
    }
    esp_audio_dec_register_default();
    esp_audio_simple_dec_register_default();
    if (xTaskCreatePinnedToCoreWithCaps(player_task, "dlna_play", 12288, NULL, 6, &s_task, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
