// Audio output: PSRAM stream buffer (s32 stereo) -> EQ -> volume -> I2S -> PCM5102.
//
// Sources (raw TCP, AirPlay) open a session with audio_stream_begin(); the
// newest session wins and writes from older sessions are dropped. Writers are
// serialised by s_wlock; the playback task is the only reader. The I2S clock
// paces playback.
//
// Pull-paced sources (TCP) block in audio_write() once max_fill_ms is buffered,
// so TCP flow control slows the sender to the DAC clock. Push sources
// (AirPlay) send at their own clock, so playback holds the buffer level at the
// target by dropping or repeating one frame at a time (drift_correct).

#include "audio.h"

#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "eq.h"
#include "leds.h"
#include "esp_timer.h"
#include "nvs.h"

static const char *TAG = "audio";

#define DEFAULT_RATE    CONFIG_ARIA_SAMPLE_RATE
#define MAX_RATE        96000   // buffer capacity is sized for this rate
#define BYTES_PER_FRAME 8   // internal format: s32 stereo
#define BYTES_PER_SEC   (s_rate * BYTES_PER_FRAME)
#define CHUNK_FRAMES    256
#define QUIET_LEVEL     (8 << 16)   // samples within +-8 (of 16 bits) count as silence
#define MS_TO_BYTES(ms) ((size_t)(((uint64_t)BYTES_PER_SEC * (ms) / 1000) & ~(uint64_t)(BYTES_PER_FRAME - 1)))

#define DRIFT_START_MS  20   // start correcting when the average level is this far off
#define DRIFT_STOP_MS   5    // ...and stop once it is back within this

typedef struct {
    int freq_hz;
    int ms;
    const int16_t *clip;   // stereo samples at clip_rate instead of a sine, or NULL
    int clip_frames;
    uint32_t clip_rate;
} tone_t;

static i2s_chan_handle_t s_tx;
static volatile uint32_t s_rate = DEFAULT_RATE;   // current I2S sample rate
static SemaphoreHandle_t s_i2s_lock;   // playback writes vs. diagnostic reconfigure
static int s_pin_bck = CONFIG_ARIA_I2S_BCK_GPIO, s_pin_ws = CONFIG_ARIA_I2S_WS_GPIO,
           s_pin_dout = CONFIG_ARIA_I2S_DOUT_GPIO;
static StreamBufferHandle_t s_sb;
static StaticStreamBuffer_t s_sb_struct;
static SemaphoreHandle_t s_lock;    // reader vs. reset; protects state
static SemaphoreHandle_t s_wlock;   // one writer at a time; taken before s_lock
// Frames handed to and played from the DMA ring, and when the last piece of it finished.
static portMUX_TYPE s_dma_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_dma_in, s_dma_out;
static int64_t s_dma_out_us;
static QueueHandle_t s_tones;
static TaskHandle_t s_play_task;
static bool s_asleep;               // I2S stopped; guarded by s_i2s_lock
static size_t s_capacity;

// Session (changed only with both locks held)
static uint32_t s_session;          // 0 = none
static uint32_t s_session_counter;
static uint32_t s_cut_off;          // last session that another one interrupted
static volatile uint32_t s_idle_since;   // ms, valid while idle
static const char *s_source = "";
static size_t s_prebuf_bytes;
static size_t s_max_fill_bytes;
static bool s_drift_correct;
static audio_format_t s_format;
static uint8_t s_bits;
static size_t (*s_render)(int16_t *out, size_t frames);
static uint8_t s_carry[8];          // partial input frame left over from audio_write
static size_t s_carry_len;

static volatile audio_state_t s_state = AUDIO_IDLE;
static volatile bool s_eos = true;
static int64_t s_ema;               // smoothed buffer level, bytes
static int s_adjusting;             // +1 dropping, -1 repeating, 0 none

static volatile bool s_paused, s_muted;
static volatile uint64_t s_session_frames;   // frames of the current session played
static volatile int s_volume = 60;
static volatile int32_t s_gain;   // Q30
static volatile uint32_t s_underruns, s_drops, s_repeats;
static volatile uint64_t s_bytes_played;
static volatile uint32_t s_last_loud;   // ms, when sound was last played

const char *audio_state_name(audio_state_t s)
{
    switch (s) {
    case AUDIO_IDLE: return "idle";
    case AUDIO_BUFFERING: return "buffering";
    case AUDIO_PLAYING: return "playing";
    }
    return "?";
}

static void set_state(audio_state_t s)
{
    if (s_state != s) {
        ESP_LOGI(TAG, "%s -> %s (%s)", audio_state_name(s_state), audio_state_name(s), s_source);
        if (s == AUDIO_IDLE) s_idle_since = esp_log_timestamp();
        s_state = s;
        leds_set_playing(s == AUDIO_PLAYING);
    }
}

// ---- volume ---------------------------------------------------------------

static int32_t volume_to_gain(int v)
{
    if (v <= 0) return 0;
    if (v >= 100) return 1 << 30;
    float db = (v - 100) * 0.5f;   // 0.5 dB per step: 100 -> 0 dB, 1 -> -49.5 dB
    return (int32_t)lround(ldexp(pow(10.0, db / 20), 30));
}

// Volume is saved 2 s after the last change, so dragging a slider (dozens of
// changes a second over AirPlay) costs one flash write, not dozens.
static esp_timer_handle_t s_save_timer;
static int s_saved_volume = -1;

static void save_volume(void *arg)
{
    int v = s_volume;
    if (v == s_saved_volume) return;
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_i32(h, "volume", v) == ESP_OK && nvs_commit(h) == ESP_OK) {
            s_saved_volume = v;
            ESP_LOGI(TAG, "volume %d saved", v);
        }
        nvs_close(h);
    }
}

void audio_set_volume(int v, bool persist)
{
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    s_volume = v;
    s_gain = volume_to_gain(v);
    if (persist && s_save_timer) {
        esp_timer_stop(s_save_timer);
        esp_timer_start_once(s_save_timer, 2000 * 1000);
    }
}

int audio_get_volume(void)
{
    return s_volume;
}

// Call after giving the playback task something to do.
static void wake_output(void)
{
    if (s_play_task) xTaskNotifyGive(s_play_task);
}

void audio_play_tone(int freq_hz, int ms)
{
    tone_t t = {.freq_hz = freq_hz, .ms = ms};
    xQueueSend(s_tones, &t, 0);
    wake_output();
}

// ---- chime ----------------------------------------------------------------

// The welcome chime is rendered offline by sounds/make_chime.py (s16le stereo,
// 44.1 kHz) and embedded in the image; other sample rates get a resampled copy.
extern const uint8_t chime_raw_start[] asm("_binary_chime_raw_start");
extern const uint8_t chime_raw_end[] asm("_binary_chime_raw_end");
#define CHIME_RATE 44100

static int16_t *resample_chime(uint32_t rate, int *frames_out)
{
    const int16_t *src = (const int16_t *)chime_raw_start;
    int src_frames = (chime_raw_end - chime_raw_start) / 4;
    int frames = (int)((int64_t)src_frames * rate / CHIME_RATE);
    int16_t *out = heap_caps_malloc((size_t)frames * 4, MALLOC_CAP_SPIRAM);
    if (!out) return NULL;
    for (int i = 0; i < frames; i++) {   // linear interpolation is plenty for a chime
        int64_t pos = (int64_t)i * CHIME_RATE * 65536 / rate;
        int j = (int)(pos >> 16), f = (int)(pos & 0xffff);
        int k = j + 1 < src_frames ? j + 1 : j;
        for (int c = 0; c < 2; c++) {
            int a = src[2 * j + c], b = src[2 * k + c];
            out[2 * i + c] = (int16_t)(a + (((b - a) * f) >> 16));
        }
    }
    *frames_out = frames;
    return out;
}

void audio_play_chime(void)
{
    // One clip per sample rate seen (48/96 kHz copies are ~330/660 KB of PSRAM).
    // Clips are never freed, so a queued one stays valid.
    static struct { uint32_t rate; int frames; int16_t *pcm; } cache[4];
    static SemaphoreHandle_t lock;
    if (!lock) lock = xSemaphoreCreateMutex();   // first call is from app_main
    xSemaphoreTake(lock, portMAX_DELAY);
    uint32_t rate = s_rate;
    size_t i = 0;
    while (i < 4 && cache[i].pcm && cache[i].rate != rate) i++;
    if (i == 4) i = 3;   // more rates than expected: replace the last (leaks it, rare)
    if (!cache[i].pcm || cache[i].rate != rate) {
        if (rate == CHIME_RATE) {
            cache[i].pcm = (int16_t *)chime_raw_start;   // in flash, used as is
            cache[i].frames = (chime_raw_end - chime_raw_start) / 4;
        } else {
            cache[i].pcm = resample_chime(rate, &cache[i].frames);
        }
        cache[i].rate = rate;
    }
    tone_t t = {.clip = cache[i].pcm, .clip_frames = cache[i].frames, .clip_rate = rate};
    xSemaphoreGive(lock);
    if (t.clip) xQueueSend(s_tones, &t, 0);
    wake_output();
}

bool audio_chime_enabled(void)
{
    uint8_t on = CONFIG_ARIA_BOOT_CHIME;
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "chime", &on);
        nvs_close(h);
    }
    return on != 0;
}

esp_err_t audio_set_chime_enabled(bool on)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("audio", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "chime", on);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    return err;
}

// ---- sessions -------------------------------------------------------------

// ---- DAC soft mute (PCM5102 XSMT) ---------------------------------------------

#define DAC_MUTE_PIN     CONFIG_ARIA_DAC_MUTE_GPIO
#define DAC_IDLE_MUTE_MS 2000   // mute after this long without audio
#define DAC_RAMP_MS      20     // let the soft-mute ramp finish

static volatile bool s_dac_on;

static void dac_unmute(bool on)
{
    if (DAC_MUTE_PIN < 0 || on == s_dac_on) {
        return;
    }
    gpio_set_level(DAC_MUTE_PIN, on);
    s_dac_on = on;
}

// Switch the I2S clock; caller holds s_lock so nothing is mid-read.
static void set_rate(uint32_t rate)
{
    if (rate == s_rate) {
        return;
    }
    if (s_dac_on) {   // fade out first: the clock change would click
        dac_unmute(false);
        vTaskDelay(pdMS_TO_TICKS(DAC_RAMP_MS));
    }
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    if (!s_asleep) i2s_channel_disable(s_tx);
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    esp_err_t err = i2s_channel_reconfig_std_clock(s_tx, &clk);
    portENTER_CRITICAL(&s_dma_mux);
    s_dma_in = s_dma_out;   // stopping dropped what was queued
    portEXIT_CRITICAL(&s_dma_mux);
    if (!s_asleep) i2s_channel_enable(s_tx);
    xSemaphoreGive(s_i2s_lock);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "sample rate %" PRIu32 " -> %" PRIu32 " Hz", s_rate, rate);
        s_rate = rate;
        eq_set_rate(rate);
    } else {
        ESP_LOGE(TAG, "cannot switch to %" PRIu32 " Hz: %s", rate, esp_err_to_name(err));
    }
}

static void lock_both(void)
{
    xSemaphoreTake(s_wlock, portMAX_DELAY);
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock_both(void)
{
    xSemaphoreGive(s_lock);
    xSemaphoreGive(s_wlock);
}

uint32_t audio_stream_begin(const audio_stream_cfg_t *cfg)
{
    lock_both();
    xStreamBufferReset(s_sb);   // nobody blocks on s_sb, so this always succeeds
    set_rate(cfg->sample_rate ? cfg->sample_rate : DEFAULT_RATE);
    if (s_session && s_state != AUDIO_IDLE && !s_eos) {
        s_cut_off = s_session;
    }
    s_paused = false;
    s_session_frames = 0;
    if (++s_session_counter == 0) {
        s_session_counter = 1;
    }
    s_session = s_session_counter;
    s_source = cfg->source;
    s_prebuf_bytes = MS_TO_BYTES(cfg->prebuffer_ms);
    s_max_fill_bytes = MS_TO_BYTES(cfg->max_fill_ms);
    if (s_max_fill_bytes > s_capacity) s_max_fill_bytes = s_capacity;
    if (s_prebuf_bytes > s_max_fill_bytes) s_prebuf_bytes = s_max_fill_bytes;
    s_drift_correct = cfg->drift_correct;
    s_render = cfg->render;
    s_format = cfg->format;
    static const uint8_t fmt_bits[] = {16, 24, 32};
    s_bits = cfg->bits ? cfg->bits : fmt_bits[cfg->format];
    s_carry_len = 0;
    s_adjusting = 0;
    s_eos = false;
    s_state = AUDIO_IDLE;
    set_state(AUDIO_BUFFERING);
    uint32_t id = s_session;
    unlock_both();
    wake_output();
    return id;
}

bool audio_stream_active(uint32_t id)
{
    return id != 0 && id == s_session;
}

bool audio_stream_may_resume(uint32_t id)
{
    return id && id != s_session && s_state == AUDIO_IDLE &&
           esp_log_timestamp() - s_idle_since >= (id == s_cut_off ? 1000 : 3000);
}

void audio_stream_end(uint32_t id)
{
    if (id == s_session) {
        s_eos = true;
    }
}

void audio_stream_stop(uint32_t id)
{
    lock_both();
    if (id == s_session) {
        xStreamBufferReset(s_sb);
        s_session = 0;
        s_eos = true;
        set_state(AUDIO_IDLE);
    }
    unlock_both();
}

void audio_stream_flush(uint32_t id)
{
    lock_both();
    if (id == s_session) {
        xStreamBufferReset(s_sb);
        s_eos = false;
        s_adjusting = 0;
        set_state(AUDIO_BUFFERING);
    }
    unlock_both();
}

void audio_stream_pause(uint32_t id, bool pause)
{
    if (id == s_session && s_paused != pause) {
        s_paused = pause;
        if (!pause) wake_output();
        leds_set_playing(!pause && s_state == AUDIO_PLAYING);
        ESP_LOGI(TAG, "%s (%s)", pause ? "paused" : "resumed", s_source);
    }
}

uint64_t audio_stream_played_frames(uint32_t id)
{
    return id == s_session ? s_session_frames : 0;
}

uint32_t audio_stream_position_ms(uint32_t id)
{
    if (id != s_session || s_rate == 0) {
        return 0;
    }
    return (uint32_t)(s_session_frames * 1000 / s_rate);
}

void audio_set_mute(bool mute)
{
    s_muted = mute;
}

bool audio_get_mute(void)
{
    return s_muted;
}

uint32_t audio_get_rate(void)
{
    return s_rate;
}

static size_t in_frame_bytes(audio_format_t f)
{
    return f == AUDIO_FMT_S16 ? 4 : f == AUDIO_FMT_S24_3LE ? 6 : 8;
}

// Convert whole input frames to the internal s32 format.
static void convert(audio_format_t f, const uint8_t *in, int32_t *out, size_t frames)
{
    size_t n = frames * 2;
    switch (f) {
    case AUDIO_FMT_S16:
        for (size_t i = 0; i < n; i++, in += 2) {
            out[i] = (int32_t)((uint32_t)in[0] << 16 | (uint32_t)in[1] << 24);
        }
        break;
    case AUDIO_FMT_S24_3LE:
        for (size_t i = 0; i < n; i++, in += 3) {
            out[i] = (int32_t)((uint32_t)in[0] << 8 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 24);
        }
        break;
    case AUDIO_FMT_S32:
        memcpy(out, in, n * 4);
        break;
    }
}

#define CONV_FRAMES 256

// Convert and queue up to `frames` frames; caller holds s_wlock. Returns frames queued.
static size_t push_frames(const uint8_t *in, size_t frames)
{
    static int32_t conv[CONV_FRAMES * 2];   // only used under s_wlock
    size_t fb = in_frame_bytes(s_format), done = 0;
    while (done < frames) {
        size_t n = frames - done < CONV_FRAMES ? frames - done : CONV_FRAMES;
        convert(s_format, in + done * fb, conv, n);
        size_t sent = xStreamBufferSend(s_sb, conv, n * BYTES_PER_FRAME, 0) / BYTES_PER_FRAME;
        done += sent;
        if (sent < n) break;
    }
    return done;
}

size_t audio_write(uint32_t id, const void *data, size_t len, TickType_t timeout)
{
    const uint8_t *p = data;
    size_t off = 0;
    TickType_t start = xTaskGetTickCount();

    while (off < len) {
        xSemaphoreTake(s_wlock, portMAX_DELAY);
        if (id != s_session) {
            xSemaphoreGive(s_wlock);
            return len;   // preempted: discard
        }
        size_t fb = in_frame_bytes(s_format);
        size_t avail = xStreamBufferBytesAvailable(s_sb);
        size_t space = (avail < s_max_fill_bytes ? s_max_fill_bytes - avail : 0) / BYTES_PER_FRAME;
        if (space && s_carry_len) {   // complete the frame left over from last time
            size_t n = fb - s_carry_len < len - off ? fb - s_carry_len : len - off;
            memcpy(s_carry + s_carry_len, p + off, n);
            s_carry_len += n;
            off += n;
            if (s_carry_len == fb) {
                push_frames(s_carry, 1);
                s_carry_len = 0;
                space--;
            }
        }
        if (space && off < len) {
            size_t frames = (len - off) / fb;
            if (frames > space) frames = space;
            off += push_frames(p + off, frames) * fb;
            size_t tail = len - off;
            if (tail && tail < fb) {   // a partial frame at the end: keep it for next time
                memcpy(s_carry, p + off, tail);
                s_carry_len = tail;
                off = len;
            }
        }
        xSemaphoreGive(s_wlock);

        if (off < len) {
            if (xTaskGetTickCount() - start >= timeout) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    return off;
}

uint32_t audio_buffered_frames(void)
{
    return xStreamBufferBytesAvailable(s_sb) / BYTES_PER_FRAME;
}

void audio_get_stats(audio_stats_t *out)
{
    size_t avail = xStreamBufferBytesAvailable(s_sb);
    out->state = s_state;
    out->source = s_state == AUDIO_IDLE ? "" : s_source;
    out->buffered_ms = (uint32_t)((uint64_t)avail * 1000 / BYTES_PER_SEC);
    out->target_ms = (uint32_t)((uint64_t)s_prebuf_bytes * 1000 / BYTES_PER_SEC);
    out->underruns = s_underruns;
    out->drift_drops = s_drops;
    out->drift_repeats = s_repeats;
    out->bytes_played = s_bytes_played;
    out->volume = s_volume;
    out->paused = s_paused;
    out->muted = s_muted;
    out->sample_rate = s_rate;
    out->bits = s_state == AUDIO_IDLE ? 0 : s_bits;
    out->last_source = s_source;
    out->quiet_ms = esp_log_timestamp() - s_last_loud;
}

// ---- playback -------------------------------------------------------------

// Like read_stream() for a session with its own render function. That runs unlocked: it
// may wait for the source's tasks, which may be starting or ending sessions.
static size_t render_stream(int32_t *buf, uint32_t id, size_t (*render)(int16_t *, size_t))
{
    static int16_t pcm[CHUNK_FRAMES * 2];
    size_t frames = render(pcm, CHUNK_FRAMES);
    if (frames > CHUNK_FRAMES) frames = CHUNK_FRAMES;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (id != s_session) {
        frames = 0;   // cut off meanwhile
    } else {
        set_state(frames ? AUDIO_PLAYING : AUDIO_BUFFERING);
        s_session_frames += frames;
    }
    xSemaphoreGive(s_lock);
    for (size_t i = 0; i < 2 * frames; i++) {
        buf[i] = (int32_t)pcm[i] << 16;
    }
    return frames * BYTES_PER_FRAME;
}

// Fill buf (room for CHUNK_FRAMES + 1 frames) with stream audio; returns bytes.
static size_t read_stream(int32_t *buf)
{
    size_t got = 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_paused) {
        xSemaphoreGive(s_lock);
        return 0;   // hold the buffer, output silence
    }
    if (s_render && s_session && !s_eos) {
        uint32_t id = s_session;
        size_t (*render)(int16_t *, size_t) = s_render;
        xSemaphoreGive(s_lock);
        return render_stream(buf, id, render);
    }
    size_t avail = xStreamBufferBytesAvailable(s_sb);

    if (s_state == AUDIO_BUFFERING) {
        if (avail >= s_prebuf_bytes || (s_eos && avail >= BYTES_PER_FRAME)) {
            s_ema = avail;
            set_state(AUDIO_PLAYING);
        } else if (s_eos) {
            set_state(AUDIO_IDLE);
        }
    }

    if (s_state == AUDIO_PLAYING) {
        int adjust = 0;
        if (s_drift_correct && !s_eos) {
            s_ema += ((int64_t)avail - s_ema) / 256;   // ~1.5 s time constant
            int64_t err = s_ema - (int64_t)s_prebuf_bytes;
            int64_t start = MS_TO_BYTES(DRIFT_START_MS), stop = MS_TO_BYTES(DRIFT_STOP_MS);
            if (s_adjusting == 0 && err > start) s_adjusting = 1;
            else if (s_adjusting == 0 && err < -start) s_adjusting = -1;
            else if (s_adjusting != 0 && llabs(err) < stop) s_adjusting = 0;
            adjust = s_adjusting;
        }

        size_t want = (CHUNK_FRAMES + adjust) * BYTES_PER_FRAME;
        size_t n = (avail < want ? avail : want) & ~(size_t)(BYTES_PER_FRAME - 1);
        if (n) {
            got = xStreamBufferReceive(s_sb, buf, n, 0);
        }
        if (got == want && adjust > 0) {
            got -= BYTES_PER_FRAME;   // too much buffered: skip one frame
            s_drops++;
        } else if (got == want && adjust < 0) {
            memcpy((uint8_t *)buf + got, (uint8_t *)buf + got - BYTES_PER_FRAME, BYTES_PER_FRAME);
            got += BYTES_PER_FRAME;   // too little buffered: repeat one frame
            s_repeats++;
        }

        s_session_frames += got / BYTES_PER_FRAME;
        if (got == 0) {
            if (s_eos) {
                set_state(AUDIO_IDLE);
            } else {
                s_underruns++;
                ESP_LOGW(TAG, "underrun #%" PRIu32, s_underruns);
                set_state(AUDIO_BUFFERING);
            }
        }
    }
    xSemaphoreGive(s_lock);
    return got;
}

// Apply the volume to EQ output that is shifted down by `shift` bits. The gain glides
// to its new value over the chunk, so volume steps and mute do not click.
static void apply_volume(int32_t *buf, size_t frames, int shift)
{
    static int32_t gain;
    int32_t target = s_muted ? 0 : s_gain;
    if (gain == target && target == 1 << 30 && shift == 0) {
        return;   // full volume, no EQ: samples pass unchanged
    }
    int32_t step = (target - gain) / (int32_t)frames;
    const int down = 30 - shift;
    const int64_t half = 1LL << (down - 1);
    uint32_t clipped = 0;
    for (size_t i = 0; i < 2 * frames; i++) {
        int64_t v = ((int64_t)buf[i] * gain + half) >> down;
        int32_t out = (int32_t)v;
        if (out != v) {
            out = v < 0 ? INT32_MIN : INT32_MAX;
            clipped++;
        }
        buf[i] = out;
        if (i & 1) gain += step;
    }
    gain = target;
    if (clipped) eq_count_clipped(clipped);
}

// ---- when samples are heard -------------------------------------------------

#define DMA_DESCS  6
#define DMA_FRAMES 240

static bool IRAM_ATTR on_dma_sent(i2s_chan_handle_t h, i2s_event_data_t *ev, void *ctx)
{
    portENTER_CRITICAL_ISR(&s_dma_mux);
    s_dma_out += DMA_FRAMES;
    if ((int32_t)(s_dma_out - s_dma_in) > 0) {
        s_dma_in = s_dma_out;   // ran dry: silence was played
    }
    s_dma_out_us = esp_timer_get_time();
    portEXIT_CRITICAL_ISR(&s_dma_mux);
    return false;
}

static void dma_queued(size_t frames)
{
    portENTER_CRITICAL(&s_dma_mux);
    s_dma_in += frames;
    portEXIT_CRITICAL(&s_dma_mux);
}

int64_t audio_playout_us(void)
{
    portENTER_CRITICAL(&s_dma_mux);
    int32_t queued = (int32_t)(s_dma_in - s_dma_out);
    int64_t since = s_dma_out_us;
    portEXIT_CRITICAL(&s_dma_mux);
    int64_t now = esp_timer_get_time();
    if (queued > DMA_DESCS * DMA_FRAMES) queued = DMA_DESCS * DMA_FRAMES;
    if (queued <= 0) return now;
    int64_t at = since + (int64_t)queued * 1000000 / s_rate;
    return at > now ? at : now;
}

// Nothing to play and the DAC is muted: stop the I2S clocks and wait for wake_output().
static void sleep_output(void)
{
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    i2s_channel_disable(s_tx);
    s_asleep = true;
    xSemaphoreGive(s_i2s_lock);
    while ((s_state == AUDIO_IDLE || s_paused) && uxQueueMessagesWaiting(s_tones) == 0) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    portENTER_CRITICAL(&s_dma_mux);
    s_dma_in = s_dma_out;
    portEXIT_CRITICAL(&s_dma_mux);
    i2s_channel_enable(s_tx);
    s_asleep = false;
    xSemaphoreGive(s_i2s_lock);
}

static void playback_task(void *arg)
{
    static int32_t buf[(CHUNK_FRAMES + 1) * 2];   // s32 stereo; volume is applied in place
    tone_t tone = {0};
    int tone_total = 0, tone_left = 0;
    float phase = 0;
    int64_t idle_since = 0;
    int eq_tail = 0;   // frames of silence still to run through the EQ

    for (;;) {
        size_t got;

        if (tone_left == 0 && xQueueReceive(s_tones, &tone, 0) == pdTRUE) {
            tone_total = tone_left = tone.clip
                ? (tone.clip_rate == s_rate ? tone.clip_frames : 0)   // rate changed: skip it
                : (int)((int64_t)s_rate * tone.ms / 1000);
            phase = 0;
        }

        if (tone_left > 0) {
            int n = tone_left < CHUNK_FRAMES ? tone_left : CHUNK_FRAMES;
            if (tone.clip) {
                const int16_t *src = tone.clip + 2 * (tone_total - tone_left);
                for (int i = 0; i < 2 * n; i++) {
                    buf[i] = (int32_t)src[i] << 16;
                }
            } else {
                const float step = 2.0f * (float)M_PI * tone.freq_hz / s_rate;
                const int fade = s_rate / 200;   // 5 ms fade in/out avoids clicks
                for (int i = 0; i < n; i++) {
                    int pos = tone_total - tone_left + i;
                    float env = 1.0f;
                    if (pos < fade) env = (float)pos / fade;
                    if (tone_total - pos < fade) env = (float)(tone_total - pos) / fade;
                    int32_t s = (int32_t)(sinf(phase) * 8000.0f * env) << 16;
                    buf[2 * i] = s;
                    buf[2 * i + 1] = s;
                    phase += step;
                    if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
                }
            }
            tone_left -= n;
            got = n * BYTES_PER_FRAME;
        } else {
            got = read_stream(buf);
            s_bytes_played += got;
            for (size_t i = 0; i < got / sizeof(int32_t); i++) {
                if (buf[i] > QUIET_LEVEL || buf[i] < -QUIET_LEVEL) {
                    s_last_loud = esp_log_timestamp();
                    break;
                }
            }
        }

        // DAC on while audio flows, soft-muted after a while without any, then asleep.
        if (got) {
            idle_since = 0;
            dac_unmute(true);
        } else {
            int64_t now = esp_timer_get_time();
            if (!idle_since) {
                idle_since = now;
            } else if (now - idle_since > (DAC_IDLE_MUTE_MS + 5 * DAC_RAMP_MS) * 1000LL) {
                if (eq_tail <= 0 && (s_state == AUDIO_IDLE || s_paused)) {
                    sleep_output();
                    idle_since = 0;
                    continue;
                }
            } else if (now - idle_since > DAC_IDLE_MUTE_MS * 1000LL) {
                dac_unmute(false);
            }
        }

        // A short or empty chunk is padded with silence to a full chunk.
        size_t samples = got / sizeof(int32_t);
        size_t out_samples = samples > CHUNK_FRAMES * 2 ? samples : CHUNK_FRAMES * 2;
        if (samples < out_samples) {
            memset(buf + samples, 0, (out_samples - samples) * sizeof(int32_t));
        }
        size_t frames = out_samples / 2;
        if (got) {
            eq_tail = s_rate;   // when the audio ends, let the filters ring out for 1 s
        }
        if (eq_tail > 0) {
            apply_volume(buf, frames, eq_process(buf, frames));
            if (!got && (eq_tail -= frames) <= 0) {
                eq_idle();
            }
        }
        size_t out = out_samples * sizeof(int32_t);

        size_t written;
        xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
        esp_err_t err = i2s_channel_write(s_tx, buf, out, &written, portMAX_DELAY);
        xSemaphoreGive(s_i2s_lock);
        if (err != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(10));
        } else {
            dma_queued(frames);
        }
    }
}

static esp_err_t i2s_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = DMA_DESCS;
    chan_cfg.dma_frame_num = DMA_FRAMES;
    chan_cfg.auto_clear = true;   // send silence if we ever fall behind
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx, NULL), TAG, "new channel");

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(s_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,   // PCM5102 makes its own clock from BCK (SCK tied to GND)
            .bclk = CONFIG_ARIA_I2S_BCK_GPIO,
            .ws = CONFIG_ARIA_I2S_WS_GPIO,
            .dout = CONFIG_ARIA_I2S_DOUT_GPIO,
            .din = I2S_GPIO_UNUSED,
        },
    };
    // 32-bit samples in 32-bit slots (BCK = 64 x fs).

    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &std_cfg), TAG, "std mode");
    const i2s_event_callbacks_t cbs = {.on_sent = on_dma_sent};
    ESP_RETURN_ON_ERROR(i2s_channel_register_event_callback(s_tx, &cbs, NULL), TAG, "callback");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "enable");
    ESP_LOGI(TAG, "I2S: %d Hz 32-bit, BCK=GPIO%d LCK=GPIO%d DIN=GPIO%d", DEFAULT_RATE,
             CONFIG_ARIA_I2S_BCK_GPIO, CONFIG_ARIA_I2S_WS_GPIO, CONFIG_ARIA_I2S_DOUT_GPIO);
    return ESP_OK;
}

esp_err_t audio_i2s_reconfig(int bck, int ws, int dout)
{
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    if (!s_asleep) i2s_channel_disable(s_tx);

    // Release pins that are no longer used so they stop driving the line.
    int old[3] = {s_pin_bck, s_pin_ws, s_pin_dout};
    for (int i = 0; i < 3; i++) {
        if (old[i] != bck && old[i] != ws && old[i] != dout) {
            gpio_reset_pin(old[i]);
        }
    }
    i2s_std_gpio_config_t g = {
        .mclk = I2S_GPIO_UNUSED, .bclk = bck, .ws = ws, .dout = dout, .din = I2S_GPIO_UNUSED,
    };
    esp_err_t err = i2s_channel_reconfig_std_gpio(s_tx, &g);
    if (err == ESP_OK) {
        s_pin_bck = bck;
        s_pin_ws = ws;
        s_pin_dout = dout;
    }
    if (!s_asleep) i2s_channel_enable(s_tx);
    xSemaphoreGive(s_i2s_lock);
    ESP_LOGI(TAG, "I2S pins: BCK=GPIO%d LCK=GPIO%d DIN=GPIO%d: %s", bck, ws, dout,
             esp_err_to_name(err));
    return err;
}

esp_err_t audio_init(void)
{
    s_capacity = (size_t)((uint64_t)MAX_RATE * BYTES_PER_FRAME * CONFIG_ARIA_BUFFER_CAPACITY_MS / 1000) & ~(size_t)(BYTES_PER_FRAME - 1);
    uint8_t *storage = heap_caps_malloc(s_capacity + 1, MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(storage, ESP_ERR_NO_MEM, TAG, "no PSRAM for buffer");
    s_sb = xStreamBufferCreateStatic(s_capacity, 1, storage, &s_sb_struct);
    s_lock = xSemaphoreCreateMutex();
    s_i2s_lock = xSemaphoreCreateMutex();
    s_wlock = xSemaphoreCreateMutex();
    s_tones = xQueueCreate(8, sizeof(tone_t));

    int32_t v = 60;
    const esp_timer_create_args_t ta = {.callback = save_volume, .name = "vol_save"};
    esp_timer_create(&ta, &s_save_timer);
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "volume", &v);
        nvs_close(h);
    }
    audio_set_volume(v, false);
    s_saved_volume = v;

    if (DAC_MUTE_PIN >= 0) {   // muted until there is something to play
        gpio_reset_pin(DAC_MUTE_PIN);
        gpio_set_direction(DAC_MUTE_PIN, GPIO_MODE_OUTPUT);
        gpio_set_level(DAC_MUTE_PIN, 0);
    }
    eq_init(s_rate);
    ESP_RETURN_ON_ERROR(i2s_init(), TAG, "i2s");
    ESP_LOGI(TAG, "buffer capacity %u bytes (%d ms), volume %d",
             (unsigned)s_capacity, CONFIG_ARIA_BUFFER_CAPACITY_MS, s_volume);

    xTaskCreatePinnedToCore(playback_task, "playback", 4096, NULL, 15, &s_play_task, 1);
    return ESP_OK;
}
