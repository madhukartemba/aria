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
//
// The playback task fills the DMA buffers itself, so it knows when each one will be heard.
// Sources that play in time with other speakers use that (cfg.render, audio_trim_rate), and
// so does the leader of a group, which sends out what is in the buffer (audio_tap_*).

#include "audio.h"

#include <inttypes.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#if CONFIG_ARIA_LINE_IN
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "soc/gpio_sig_map.h"
#endif
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "eq.h"
#include "leds.h"
#if CONFIG_ARIA_OPTICAL
#include "optical.h"
#endif
#if CONFIG_ARIA_BLUETOOTH
#include "bt_send.h"
#endif
#if CONFIG_ARIA_MIC
#include "mic.h"
#endif
#include "esp_timer.h"
#include "nvs.h"
#if CONFIG_IDF_TARGET_ESP32S31
#include "hal/clk_tree_ll.h"
#include "soc/lp_clkrst_struct.h"
#else
#include "soc/i2s_struct.h"
#endif
#include "sync_core.h"

static const char *TAG = "audio";

#define DEFAULT_RATE    CONFIG_ARIA_SAMPLE_RATE
#define MAX_RATE        96000   // buffer capacity is sized for this rate
#define BYTES_PER_FRAME 8   // internal format: s32 stereo
#define BYTES_PER_SEC   (s_rate * BYTES_PER_FRAME)
#define CHUNK_FRAMES    240   // one DMA buffer
#define DMA_BUFFERS     6     // 33 ms at 44.1 kHz
#define QUIET_LEVEL     (8 << 16)   // samples within +-8 (of 16 bits) count as silence
#define MS_TO_BYTES(ms) ((size_t)(((uint64_t)BYTES_PER_SEC * (ms) / 1000) & ~(uint64_t)(BYTES_PER_FRAME - 1)))

// The DMA works ahead of the I2S FIFO: a buffer is reported as played about 3 frames
// before its last sample leaves the chip (measured with CONFIG_ARIA_SYNC_PROBE).
#define OUTPUT_DELAY_US(rate) (3 * 1000000 / (int)(rate))

#define NEAR_NEED_US    300  // cfg.near: later than this before a buffer begins is too late for it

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
#if CONFIG_ARIA_LINE_IN
#define MCLK_PIN CONFIG_ARIA_LINE_IN_MCLK_GPIO
static i2s_chan_handle_t s_rx;      // the ADC, on the clocks of s_tx
static QueueHandle_t s_rx_q;        // buffers it has just filled
#else
#define MCLK_PIN I2S_GPIO_UNUSED    // PCM5102 makes its own clock from BCK (SCK tied to GND)
#endif
static volatile bool s_capture;     // somebody listens to the ADC: keep the clocks running

// Line-in without a stream buffer. ADC and DAC run on the same clocks, so the buffers of one end at a
// fixed distance from those of the other: i2s_start() makes the ADC's end DIRECT_LEAD_US earlier.
// The audio task then only has to get each one into the output buffer that is played next.
#define DIRECT_LEAD_US   3500
#define DIRECT_NEED_US   1800       // for ten bands of equalizer at 48 kHz
static volatile bool s_direct;
static volatile bool s_mix;         // add the ADC to what plays
static int32_t s_mix_gain;          // Q30, gliding; audio task only
static volatile bool s_mix_optical; // the setting is on, whether there is sound or not
static const void *s_direct_src;    // the ADC's buffer to play now; audio task only
static volatile bool s_near;        // the session renders into the buffer that is played next
static volatile uint32_t s_rate = DEFAULT_RATE;   // current I2S sample rate
static SemaphoreHandle_t s_i2s_lock;   // playback writes vs. diagnostic reconfigure
static int s_pin_bck = CONFIG_ARIA_I2S_BCK_GPIO, s_pin_ws = CONFIG_ARIA_I2S_WS_GPIO,
           s_pin_dout = CONFIG_ARIA_I2S_DOUT_GPIO;
static SemaphoreHandle_t s_lock;    // reader vs. reset; protects state
static SemaphoreHandle_t s_wlock;   // one writer at a time; taken before s_lock
static QueueHandle_t s_tones;
static TaskHandle_t s_play_task;
static volatile bool s_asleep;      // I2S stopped; guarded by s_i2s_lock
static uint32_t s_nominal_clock;    // clock setting (register) at the exact rate
static bool s_trimmed;

// A DMA buffer that has just been played and can be filled again.
typedef struct {
    void *buf;
    int64_t us;      // when it finished
    uint32_t run;    // s_run then
} dma_slot_t;
static QueueHandle_t s_dma_q;
static volatile uint32_t s_run;     // counts I2S starts; older slots are void
static void *s_dma_bufs[DMA_BUFFERS];   // all of them, once each has been played
// Written together by the interrupt: how many buffers have been played, the last one, and when.
static volatile struct { uint32_t count; int index; int64_t us; } s_sent;
static size_t s_capacity;

// The stream buffer: one writer (holding s_wlock), one reader (holding s_lock). FreeRTOS's
// own clears its whole memory on a reset, with interrupts off: 3 MB, tens of milliseconds.
static uint8_t *s_ring;
static atomic_size_t s_head, s_tail;   // 0..2*s_capacity-1, so that full and empty differ

static size_t ring_used(void)
{
    size_t h = atomic_load_explicit(&s_head, memory_order_acquire);
    size_t t = atomic_load_explicit(&s_tail, memory_order_acquire);
    return h >= t ? h - t : h + 2 * s_capacity - t;
}

// Copies between the ring at `pos` and linear memory; returns the new position.
static size_t ring_copy(size_t pos, uint8_t *mem, size_t len, bool in)
{
    size_t at = pos % s_capacity, first = len < s_capacity - at ? len : s_capacity - at;
    if (in) {
        memcpy(s_ring + at, mem, first);
        memcpy(s_ring, mem + first, len - first);
    } else {
        memcpy(mem, s_ring + at, first);
        memcpy(mem + first, s_ring, len - first);
    }
    return (pos + len) % (2 * s_capacity);
}

static size_t ring_write(const void *data, size_t len)
{
    size_t space = s_capacity - ring_used();
    if (len > space) len = space;
    size_t head = ring_copy(atomic_load(&s_head), (uint8_t *)data, len, true);
    atomic_store_explicit(&s_head, head, memory_order_release);
    return len;
}

static size_t ring_read(void *data, size_t len)
{
    size_t used = ring_used();
    if (len > used) len = used;
    size_t tail = ring_copy(atomic_load(&s_tail), data, len, false);
    atomic_store_explicit(&s_tail, tail, memory_order_release);
    return len;
}

static void ring_reset(void)   // with both locks held
{
    atomic_store(&s_tail, 0);
    atomic_store(&s_head, 0);
}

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
static bool (*s_render)(int32_t *out, size_t frames, int64_t heard_us);
static uint8_t s_carry[8];          // partial input frame left over from audio_write
static size_t s_carry_len;

static volatile audio_state_t s_state = AUDIO_IDLE;
static volatile bool s_eos = true;
static int64_t s_ema;               // smoothed buffer level, bytes
static int s_adjusting;             // +1 dropping, -1 repeating, 0 none

// What is being played, for a group's leader (audio_tap_*); guarded by s_lock.
#define TAP_MARGIN_MS  50        // buffered on top of the lead
#define LOW_MARGIN_MS  25        // the same with a low delay, for a source with a clock of its own
#define TAP_ROOM_MS    250       // that a source may fill above its level
#define TAP_JUMP_US    2000      // off by more: the output skipped buffers
static volatile uint32_t s_tap_lead_ms;   // 0 = off. The current session's: one of these two
static uint32_t s_tap_normal_ms, s_tap_low_ms;
static bool s_tap_low;           // it is the low one
static bool s_from_adc;          // the session is line-in
static bool s_may_low;           // it, or another one that wants a short delay (cfg.low)
static uint32_t s_own_prebuf_ms; // what the session asked for
static struct {
    bool on;
    bool waiting;                // for start_us
    uint32_t id, finished;
    int64_t start_us;
    int64_t pos;                 // frames played
    double ppm;
    sync_line_t time;
    int since_trim;              // frames
} s_line;
static bool s_tap_join;          // the group was made while playing: carry on without a gap

// Line-in for a group: the ADC's sound with a place in the line, far enough ahead that it is there
// before the frame is sent to the others. audio_tap_read() and read_line() add the same samples.
#define TRACK_FRAMES   65536     // 1.37 s at 48 kHz; more than the lead, a power of two
#define TRACK_AHEAD_MS 30        // beyond the lead
static int32_t *s_track;         // stereo, in PSRAM
static uint32_t s_track_line;    // whose
static int64_t s_track_from, s_track_to;   // frames of the line that are in it
static bool s_yields;
static uint32_t s_allowed_ms;       // when audio_stream_may_resume() last said yes, 0 = never
static bool s_resumed;

static volatile bool s_paused, s_muted;
static volatile uint64_t s_session_frames;   // frames of the current session played
static volatile int s_volume = 60;
static volatile int32_t s_gain;   // Q30
static volatile int32_t s_fade = 1 << 30;   // Q30, for the sleep timer
static volatile int32_t s_lift = 1 << 16;   // Q16, for the noise in the room
static volatile uint32_t s_underruns, s_drops, s_repeats;
static volatile uint64_t s_bytes_played;
static volatile uint32_t s_last_loud;   // ms, when sound was last played

#define SCOPE_FRAMES 1024               // power of two
static int16_t *volatile s_scope;       // latest samples for the display; NULL without one
static volatile uint32_t s_scope_pos;
static int16_t s_line_scope[CHUNK_FRAMES];   // the same of line-in that is mixed in; audio task only
static bool s_line_scope_new;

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
static int s_saved_volume = -1, s_saved_limit = 100, s_saved_channel;
static volatile int s_limit = 100, s_channel;
static volatile bool s_company;

static void save_volume(void *arg)
{
    int v = s_volume, limit = s_limit, channel = s_channel;
    nvs_handle_t h;
    if (channel != s_saved_channel && nvs_open("device", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_u8(h, "channel", (uint8_t)channel) == ESP_OK && nvs_commit(h) == ESP_OK) s_saved_channel = channel;
        nvs_close(h);
    }
    if (v == s_saved_volume && limit == s_saved_limit) return;
    if (nvs_open("audio", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_i32(h, "volume", v) == ESP_OK && nvs_set_u8(h, "limit", (uint8_t)limit) == ESP_OK && nvs_commit(h) == ESP_OK) {
            s_saved_volume = v;
            s_saved_limit = limit;
            ESP_LOGI(TAG, "volume %d saved", v);
        }
        nvs_close(h);
    }
}

static void save_soon(void)
{
    if (!s_save_timer) return;
    esp_timer_stop(s_save_timer);
    esp_timer_start_once(s_save_timer, 2000 * 1000);
}

void audio_set_volume(int v, bool persist)
{
    if (v < 0) v = 0;
    if (v > s_limit) v = s_limit;
    s_volume = v;
    s_gain = volume_to_gain(v);
    if (persist) save_soon();
}

int audio_get_volume_limit(void)
{
    return s_limit;
}

void audio_set_volume_limit(int limit)
{
    s_limit = limit < AUDIO_LIMIT_MIN ? AUDIO_LIMIT_MIN : limit > 100 ? 100 : limit;
    if (s_volume > s_limit) audio_set_volume(s_limit, false);
    save_soon();
}

audio_channel_t audio_get_channel(void)
{
    return (audio_channel_t)s_channel;
}

void audio_set_channel(audio_channel_t c)
{
    if (c >= AUDIO_CHANNELS) return;
    s_channel = c;
    save_soon();
}

void audio_set_company(bool others)
{
    s_company = others;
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

static volatile bool s_dac_on, s_dac_silent;

// Many DACs have their mute pin tied to "on", so what is only for headphones never gets into the DMA buffers: each has a twin that
// gets it instead, for whoever reads it from there or adds line-in to it.
static int32_t *s_twins;                 // DMA_BUFFERS chunks
static bool s_twinned;                   // only the playback task's
static volatile bool s_volume_elsewhere;

void audio_silence_dac(bool silent)      // the playback task does it with its next buffer
{
    if (silent && !s_twins) s_twins = heap_caps_calloc(DMA_BUFFERS, CHUNK_FRAMES * BYTES_PER_FRAME, MALLOC_CAP_SPIRAM);
    s_dac_silent = silent;
}

void audio_volume_elsewhere(bool on)
{
    s_volume_elsewhere = on;
}

static void twins_update(void)
{
    const bool on = s_dac_silent && s_twins;
    if (on && !s_twinned) memset(s_twins, 0, DMA_BUFFERS * CHUNK_FRAMES * BYTES_PER_FRAME);
    s_twinned = on;
}

// Where the sound of this DMA buffer is
static void *sound_of(void *dma)
{
    for (int i = 0; s_twinned && i < DMA_BUFFERS; i++) {
        if (s_dma_bufs[i] == dma) return s_twins + i * CHUNK_FRAMES * 2;
    }
    return dma;
}

bool audio_dac_silenced(void)
{
    return s_dac_silent;
}

static void dac_unmute(bool on)
{
    on = on && !s_dac_silent;
    if (DAC_MUTE_PIN < 0 || on == s_dac_on) {
        return;
    }
    gpio_set_level(DAC_MUTE_PIN, on);
    s_dac_on = on;
}

// ---- I2S on and off, clock trim ---------------------------------------------------

static bool IRAM_ATTR on_dma_sent(i2s_chan_handle_t h, i2s_event_data_t *ev, void *ctx)
{
    BaseType_t woken = pdFALSE, woken2 = pdFALSE;
    dma_slot_t slot = {ev->dma_buf, esp_timer_get_time(), s_run}, old;
    int at = 0;
    while (at < DMA_BUFFERS - 1 && s_dma_bufs[at] && s_dma_bufs[at] != ev->dma_buf) at++;
    s_dma_bufs[at] = ev->dma_buf;
    s_sent.count++;
    s_sent.index = at;
    s_sent.us = slot.us;
    if (xQueueIsQueueFullFromISR(s_dma_q)) {   // nobody filled it: it plays silence
        xQueueReceiveFromISR(s_dma_q, &old, &woken);
    }
    xQueueSendFromISR(s_dma_q, &slot, &woken2);
    return woken || woken2;
}

#if CONFIG_ARIA_LINE_IN
static bool IRAM_ATTR on_dma_received(i2s_chan_handle_t h, i2s_event_data_t *ev, void *ctx)
{
    BaseType_t woken = pdFALSE, woken2 = pdFALSE;
    dma_slot_t slot = {ev->dma_buf, esp_timer_get_time(), s_run}, old;
    if (xQueueIsQueueFullFromISR(s_rx_q)) xQueueReceiveFromISR(s_rx_q, &old, &woken);   // about to be overwritten
    xQueueSendFromISR(s_rx_q, &slot, &woken2);
    return woken || woken2;
}
#endif

#if CONFIG_ARIA_LINE_IN
#if CONFIG_IDF_TARGET_ESP32S31
#define MCLK_SIGNAL I2S1_MCLK_PAD_OUT_IDX
#else
#define MCLK_SIGNAL I2S0_MCLK_OUT_IDX
#endif

// The ADC's master clock is on its wire only while somebody listens, and never above 48 kHz: at
// 96 kHz its harmonics (24.576 MHz x 98, 99, 100) fall into Wi-Fi's channels, and with a module on
// loose wires hardly anything came through any more. Caller holds s_i2s_lock.
static void mclk_update(void)
{
    bool on = s_capture && s_rate <= AUDIO_CAPTURE_MAX_RATE;
    gpio_set_level(MCLK_PIN, 0);
    esp_rom_gpio_connect_out_signal(MCLK_PIN, on ? MCLK_SIGNAL : SIG_GPIO_OUT_IDX, false, false);
}
#endif

// Callers hold s_i2s_lock.
static void i2s_stop(void)
{
#if CONFIG_ARIA_LINE_IN
    i2s_channel_disable(s_rx);
#endif
    i2s_channel_disable(s_tx);
}

#if CONFIG_ARIA_LINE_IN
// Right after s_tx, so that the ADC's buffers end DIRECT_LEAD_US before the output's.
static esp_err_t rx_start(void)
{
    xQueueReset(s_rx_q);
    if (s_rate <= AUDIO_CAPTURE_MAX_RATE) esp_rom_delay_us(CHUNK_FRAMES * 1000000 / s_rate - DIRECT_LEAD_US);
    return i2s_channel_enable(s_rx);
}
#endif

static void i2s_start(void)
{
    s_run++;
    xQueueReset(s_dma_q);
    for (int i = 0; i < DMA_BUFFERS; i++) {   // audio from before the stop would play again
        if (s_dma_bufs[i]) memset(s_dma_bufs[i], 0, CHUNK_FRAMES * BYTES_PER_FRAME);
    }
    i2s_channel_enable(s_tx);
#if CONFIG_ARIA_LINE_IN
    rx_start();
#endif
}

#if CONFIG_IDF_TARGET_ESP32S31
// The audio PLL runs at exactly 2 x MCLK, so MCLK has no jitter from a fractional divider:
// APLL = 40 MHz * (4 + sdm / 65536) / (2 * (o_div + 2)), one step of sdm is about 1.6 ppm.
// All of sdm sits in one register. (i2s_channel_tune_rate() stops and recalibrates the
// PLL instead.) Not tried on a chip yet.
#define I2S_PORT I2S_NUM_1   // only I2S0 can receive the PDM microphone

static uint32_t clock_get(void)
{
    uint32_t o_div, sdm0, sdm1, sdm2;
    clk_ll_apll_get_config(&o_div, &sdm0, &sdm1, &sdm2);
    return sdm2 << 16 | sdm1 << 8 | sdm0;
}

static void clock_set(uint32_t sdm)
{
    HAL_FORCE_MODIFY_U32_REG_FIELD(LP_CLKRST.apll_sdm, apll_sdm, sdm);
}

// The setting for a rate that is off by ppm; false if there is none.
static bool clock_trimmed(double ppm, uint32_t *setting)
{
    static double carry;   // rounding error of the last setting, made up for by the next
    double want = (4 * 65536.0 + s_nominal_clock) * (1 + ppm * 1e-6) - 4 * 65536.0 + carry;
    if (want < 0 || want >= (1 << 22) - 1) {
        return false;
    }
    *setting = (uint32_t)(want + 0.5);
    carry = want - *setting;
    return true;
}
#else
// MCLK = 160 MHz / (N + b/a). All of b/a sits in one register, so writing it changes the
// speed between two clock edges. (i2s_channel_tune_rate() goes through N = 2 instead,
// which makes the clock run away for a moment.)
#define I2S_PORT I2S_NUM_0

static uint32_t clock_get(void)
{
    return I2S0.tx_clkm_div_conf.val;
}

static void clock_set(uint32_t div_conf)
{
    I2S0.tx_clkm_div_conf.val = div_conf;
#if CONFIG_ARIA_OPTICAL
    optical_trim(div_conf);   // on the S31 both hang on the same PLL
#endif
}

// The setting for a rate that is off by ppm; false if there is none.
static bool clock_trimmed(double ppm, uint32_t *setting)
{
    static double carry;   // rounding error of the last setting, made up for by the next
    double div = 160e6 / (256.0 * s_rate) / (1 + ppm * 1e-6), want = div + carry;
    int whole = (int)(160e6 / (256.0 * s_rate));
    uint32_t a, b;
    if (want <= whole || want >= whole + 1) {
        return false;
    }
    sync_best_fraction(want - whole, &b, &a);
    carry = want - (whole + (double)b / a);
    bool yn1 = 2 * b > a;
    uint32_t z = yn1 ? a - b : b;
    typeof(I2S0.tx_clkm_div_conf) reg = {.val = 0};
    reg.tx_clkm_div_yn1 = yn1;
    reg.tx_clkm_div_z = z;
    reg.tx_clkm_div_y = a % z;
    reg.tx_clkm_div_x = a / z - 1;
    *setting = reg.val;
    return true;
}
#endif

static void remember_clock(void)
{
    s_nominal_clock = clock_get();
    s_trimmed = false;
}

void audio_trim_rate(uint32_t id, double ppm)
{
    uint32_t setting;
    if (!clock_trimmed(ppm, &setting)) {
        return;
    }
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    if (id == s_session && !s_asleep) {
        clock_set(setting);
        s_trimmed = true;
    }
    xSemaphoreGive(s_i2s_lock);
}

// Back to the exact rate; the caller holds s_lock.
static void untrim(void)
{
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    if (s_trimmed) {
        clock_set(s_nominal_clock);
        s_trimmed = false;
    }
    xSemaphoreGive(s_i2s_lock);
}

static i2s_std_clk_config_t clock_config(uint32_t rate)
{
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(rate);
#if CONFIG_IDF_TARGET_ESP32S31
    clk.clk_src = I2S_CLK_SRC_APLL;   // the default is the 40 MHz crystal, too slow for 96 kHz
#endif
    return clk;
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
    if (!s_asleep) i2s_stop();
#if CONFIG_ARIA_OPTICAL
    optical_release_clock();
#endif
    i2s_std_clk_config_t clk = clock_config(rate);
#if CONFIG_IDF_TARGET_ESP32S31 && CONFIG_ARIA_LINE_IN
    // ESP-IDF does not change the audio PLL while two channels use it, and does not say so. The
    // receiver takes the crystal meanwhile, which is too slow for it at 96 kHz.
    const i2s_std_clk_config_t crystal = I2S_STD_CLK_DEFAULT_CONFIG(44100);
    i2s_channel_reconfig_std_clock(s_rx, &crystal);
#endif
    esp_err_t err = i2s_channel_reconfig_std_clock(s_tx, &clk);
#if CONFIG_ARIA_LINE_IN
    if (err == ESP_OK) err = i2s_channel_reconfig_std_clock(s_rx, &clk);   // it samples with one of its own
#endif
    remember_clock();
    if (!s_asleep) i2s_start();
    xSemaphoreGive(s_i2s_lock);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "sample rate %" PRIu32 " -> %" PRIu32 " Hz", s_rate, rate);
        s_rate = rate;
#if CONFIG_ARIA_LINE_IN
        xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
        mclk_update();
        xSemaphoreGive(s_i2s_lock);
#endif
        eq_set_rate(rate);
    } else {
        ESP_LOGE(TAG, "cannot switch to %" PRIu32 " Hz: %s", rate, esp_err_to_name(err));
    }
#if CONFIG_ARIA_OPTICAL
    optical_set_rate(s_rate);
#endif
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

// The audio does not go on from what the others have got. Caller holds s_lock.
static void line_end(bool finished)
{
    if (s_line.on && finished) s_line.finished = s_line.id;
    s_line.on = false;
    s_tap_join = false;
}

static void line_begin(int64_t start_us, bool wait)
{
    s_line.on = true;
    s_line.waiting = wait;
    s_line.id++;
    s_line.start_us = start_us;
    s_line.pos = 0;
    s_line.ppm = 0;
    s_line.since_trim = 0;
    sync_line_start(&s_line.time, 0, start_us, s_rate);
}

static void tap_choose(void)
{
    s_tap_low = s_tap_normal_ms && s_tap_low_ms && s_may_low;
    s_tap_lead_ms = s_tap_low ? s_tap_low_ms : s_tap_normal_ms;
}

// The others get everything lead_ms early, so the buffer has to hold more than that.
static void tap_levels(void)
{
    size_t least = MS_TO_BYTES(s_tap_lead_ms + TAP_MARGIN_MS);
    if (s_tap_low) {   // line-in comes in chunks, by our own clock
        least = MS_TO_BYTES(s_tap_lead_ms) + (s_from_adc ? CHUNK_FRAMES * BYTES_PER_FRAME : MS_TO_BYTES(LOW_MARGIN_MS));
    }
    if (s_prebuf_bytes < least) s_prebuf_bytes = least;
    if (s_max_fill_bytes < s_prebuf_bytes + MS_TO_BYTES(TAP_ROOM_MS)) {
        s_max_fill_bytes = s_prebuf_bytes + MS_TO_BYTES(TAP_ROOM_MS);
    }
    if (s_max_fill_bytes > s_capacity) s_max_fill_bytes = s_capacity;
}

void audio_tap_enable(uint32_t lead_ms, uint32_t low_ms)
{
    lock_both();
    const uint32_t was = s_tap_lead_ms;
    const bool was_low = s_tap_low;
    s_tap_normal_ms = lead_ms;
    s_tap_low_ms = low_ms;
    tap_choose();
    lead_ms = s_tap_lead_ms;
    if (lead_ms) s_direct = false;   // the source sees it and fills the buffer from now on
    if (!lead_ms) {
        line_end(false);
        if (was && !s_render) untrim();
    } else if ((was_low || s_tap_low) && lead_ms != was && s_session && !s_eos) {   // start over with other levels
        line_end(false);
        ring_reset();
        s_prebuf_bytes = MS_TO_BYTES(s_own_prebuf_ms);
        tap_levels();
        set_state(AUDIO_BUFFERING);
    } else if (lead_ms > was && s_session && !s_render) {
        tap_levels();
        if (s_state == AUDIO_PLAYING && !s_paused) {
            if (ring_used() >= MS_TO_BYTES(lead_ms + TAP_MARGIN_MS)) {
                if (!was) s_tap_join = true;   // else the line goes on
            } else if (!s_eos) {
                if (was) {   // start over: what is there has waited for the old lead already
                    line_end(false);
                    ring_reset();
                }
                set_state(AUDIO_BUFFERING);
            }
        }
    }
    unlock_both();
}

void audio_tap_get(audio_tap_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = (audio_tap_t){
        .line = s_line.on ? s_line.id : 0,
        .finished = s_line.finished,
        .rate = s_rate,
        .bits = s_bits,
        .played = s_line.pos,
        .last = s_eos,   // before looking at the buffer: nothing is added after it
        .low = s_tap_low,
        .ppm = (float)s_line.ppm,
        .time = s_line.time,
    };
    out->end = s_line.pos + ring_used() / BYTES_PER_FRAME;
    xSemaphoreGive(s_lock);
}

// Adds what line-in has for these frames of the line. Caller holds s_lock.
static void track_add(int32_t *pcm, int64_t frame, size_t frames)
{
    if (!s_track || s_track_line != s_line.id || frame >= s_track_to || frame + (int64_t)frames <= s_track_from) return;
    for (size_t i = 0; i < frames; i++, frame++) {
        if (frame < s_track_from || frame >= s_track_to) continue;
        const int32_t *t = s_track + 2 * (frame % TRACK_FRAMES);
        for (int c = 0; c < 2; c++) {
            int32_t sum;
            if (__builtin_add_overflow(pcm[2 * i + c], t[c], &sum)) sum = t[c] < 0 ? INT32_MIN : INT32_MAX;
            pcm[2 * i + c] = sum;
        }
    }
}

bool audio_tap_read(uint32_t line, int64_t frame, int32_t *out, size_t frames)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int64_t ahead = frame - s_line.pos;
    bool ok = s_line.on && line == s_line.id && ahead >= 0 &&
              (size_t)(ahead + frames) * BYTES_PER_FRAME <= ring_used();
    if (ok) {
        ring_copy((atomic_load(&s_tail) + (size_t)ahead * BYTES_PER_FRAME) % (2 * s_capacity),
                  (uint8_t *)out, frames * BYTES_PER_FRAME, false);
        track_add(out, frame, frames);
    }
    xSemaphoreGive(s_lock);
    return ok;
}

uint32_t audio_stream_begin(const audio_stream_cfg_t *cfg)
{
    lock_both();
    line_end(false);
    ring_reset();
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
    untrim();   // from now on the old session cannot trim any more
    s_source = cfg->source;
    s_prebuf_bytes = MS_TO_BYTES(cfg->prebuffer_ms);
    s_max_fill_bytes = MS_TO_BYTES(cfg->max_fill_ms);
    if (s_max_fill_bytes > s_capacity) s_max_fill_bytes = s_capacity;
    if (s_prebuf_bytes > s_max_fill_bytes) s_prebuf_bytes = s_max_fill_bytes;
    s_own_prebuf_ms = cfg->prebuffer_ms;
    s_from_adc = cfg->direct;
    s_may_low = cfg->direct || cfg->low;
    tap_choose();
    if (s_tap_lead_ms && !cfg->render) tap_levels();
    s_drift_correct = cfg->drift_correct;
    s_direct = cfg->direct && !s_tap_lead_ms;
    s_yields = cfg->yields;
    s_resumed = s_allowed_ms && esp_log_timestamp() + 1 - s_allowed_ms < 500;   // + 1: see the | 1
    s_allowed_ms = 0;
    s_render = cfg->render;
    s_near = cfg->near && cfg->render && !s_tap_lead_ms;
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
    if (!id || id == s_session) return false;
    const bool may = (s_yields && s_session && id == s_cut_off) ||
                     (s_state == AUDIO_IDLE && esp_log_timestamp() - s_idle_since >= (id == s_cut_off ? 1000 : 3000));
    if (may) s_allowed_ms = esp_log_timestamp() | 1;
    return may;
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
        line_end(false);
        ring_reset();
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
        line_end(false);
        ring_reset();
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

void audio_set_fade(float factor)
{
    s_fade = factor >= 1 ? 1 << 30 : factor <= 0 ? 0 : (int32_t)(factor * (1 << 30));
}

void audio_set_lift(float db)
{
    s_lift = db <= 0 ? 1 << 16 : (int32_t)(65536 * powf(10, fminf(db, 20) / 20));
}

int32_t audio_get_fade(void)
{
    return s_fade;
}

bool audio_clocks_running(void)
{
    return !s_asleep;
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
        size_t sent = ring_write(conv, n * BYTES_PER_FRAME) / BYTES_PER_FRAME;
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
        size_t avail = ring_used();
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
    return ring_used() / BYTES_PER_FRAME;
}

void audio_get_stats(audio_stats_t *out)
{
    size_t avail = ring_used();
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
    out->mixing = false;
    out->resumed = s_resumed;
#if CONFIG_ARIA_LINE_IN
    out->mixing = s_mix && s_rate <= AUDIO_CAPTURE_MAX_RATE;
#endif
}

esp_err_t audio_scope_enable(void)
{
    if (!s_scope) s_scope = heap_caps_calloc(SCOPE_FRAMES, sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return s_scope ? ESP_OK : ESP_ERR_NO_MEM;
}

bool audio_scope_read(int16_t *out, size_t frames)
{
    if (!s_scope) return false;
    uint32_t pos = s_scope_pos - frames;   // a buffer that is being written does not matter for a picture
    for (size_t i = 0; i < frames; i++) out[i] = s_scope[pos++ % SCOPE_FRAMES];
    return true;
}

// ---- playback -------------------------------------------------------------

// read_stream() for a session with its own render function, which runs unlocked.
static size_t render_stream(int32_t *buf, uint32_t id, int64_t heard_us)
{
    bool ok = s_render(buf, CHUNK_FRAMES, heard_us);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (id != s_session) {
        ok = false;   // cut off meanwhile
    } else if (!s_eos) {
        set_state(ok ? AUDIO_PLAYING : AUDIO_BUFFERING);
        if (ok) s_session_frames += CHUNK_FRAMES;
    }
    xSemaphoreGive(s_lock);
    return ok ? CHUNK_FRAMES * BYTES_PER_FRAME : 0;
}

// read_stream() while others play along: starts at a set time, to the frame, and never drops
// or repeats any. Called with s_lock held, releases it.
static size_t read_line(int32_t *buf, int64_t heard_us, uint32_t run)
{
    size_t avail = ring_used(), pad = 0, got = 0;
    uint32_t session = s_session;
    bool trim = false;

    if (run != s_run) {   // the rate has just changed: heard_us is void
        xSemaphoreGive(s_lock);
        return 0;
    }
    if (!s_line.on) {
        bool join = s_tap_join;
        s_tap_join = false;
        line_begin(join ? heard_us : heard_us + s_tap_lead_ms * 1000LL, !join);
    }
    if (s_line.waiting) {
        int64_t frames = llround((double)(s_line.start_us - heard_us) * s_rate / 1e6);
        s_ema = avail;
        if (frames >= CHUNK_FRAMES) {
            xSemaphoreGive(s_lock);
            return 0;
        }
        s_line.waiting = false;
        pad = frames > 0 ? frames : 0;
        heard_us += (int64_t)pad * 1000000 / s_rate;
    }
    if (fabs(sync_line_add(&s_line.time, s_line.pos, heard_us, s_rate, s_line.ppm)) > TAP_JUMP_US) {
        // A tone was played in between, or the output fell behind: start over together.
        ESP_LOGW(TAG, "output jumped, starting the group again");
        line_end(false);
        xSemaphoreGive(s_lock);
        return 0;
    }
    size_t want = (CHUNK_FRAMES - pad) * BYTES_PER_FRAME;
    if (avail >= want || s_eos) {
        memset(buf, 0, pad * BYTES_PER_FRAME);
        size_t n = ring_read(buf + 2 * pad, avail < want ? avail : want);
        track_add(buf + 2 * pad, s_line.pos, n / BYTES_PER_FRAME);
        s_line.pos += n / BYTES_PER_FRAME;
        s_session_frames += n / BYTES_PER_FRAME;
        if (n) {
            got = pad * BYTES_PER_FRAME + n;
        } else {
            line_end(true);
            set_state(AUDIO_IDLE);
        }
    } else {
        s_underruns++;
        ESP_LOGW(TAG, "underrun #%" PRIu32, s_underruns);
        line_end(false);
        set_state(AUDIO_BUFFERING);
    }
    // Follow the clock of a source that has its own.
    s_ema += ((int64_t)avail - s_ema) / 256;
    s_line.since_trim += CHUNK_FRAMES;
    if (s_line.on && s_line.since_trim >= (int)s_rate / 10) {
        s_line.since_trim = 0;
        trim = true;
        if (s_drift_correct && !s_eos) {
            s_line.ppm = sync_level_ppm((double)(s_ema - (int64_t)s_prebuf_bytes) * 1000 / BYTES_PER_SEC);
        }
    }
    double ppm = s_line.ppm;
    xSemaphoreGive(s_lock);
    if (trim) audio_trim_rate(session, ppm);   // also without drift: evens out the divider's rounding
    return got;
}

// Fill buf (room for CHUNK_FRAMES + 1 frames) with stream audio; returns bytes.
static size_t read_stream(int32_t *buf, int64_t heard_us, uint32_t run)
{
    size_t got = 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_paused) {
        line_end(false);
        xSemaphoreGive(s_lock);
        return 0;   // hold the buffer, output silence
    }
#if CONFIG_ARIA_LINE_IN
    if (s_direct) {
        if (s_eos) {
            set_state(AUDIO_IDLE);
        } else if (s_direct_src) {
            memcpy(buf, s_direct_src, CHUNK_FRAMES * BYTES_PER_FRAME);
            got = CHUNK_FRAMES * BYTES_PER_FRAME;
            s_session_frames += CHUNK_FRAMES;
            set_state(AUDIO_PLAYING);
        }
        xSemaphoreGive(s_lock);
        return got;
    }
#endif
    if (s_render && s_session && !s_eos) {
        uint32_t id = s_session;
        xSemaphoreGive(s_lock);
        if (run != s_run) return 0;   // the rate has just changed: heard_us is void
        return render_stream(buf, id, heard_us);
    }
    size_t avail = ring_used();

    if (s_state == AUDIO_BUFFERING) {
        size_t enough = s_prebuf_bytes;   // while the others get theirs, the rest arrives
        if (s_tap_lead_ms) enough -= MS_TO_BYTES(s_tap_lead_ms);   // tap_levels() made it more
        if (avail >= enough || (s_eos && avail >= BYTES_PER_FRAME)) {
            s_ema = avail;
            set_state(AUDIO_PLAYING);
        } else if (s_eos) {
            set_state(AUDIO_IDLE);
        }
    }

    if (s_state == AUDIO_PLAYING && s_tap_lead_ms) {
        return read_line(buf, heard_us, run);   // releases s_lock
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
            got = ring_read(buf, n);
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

// Which side of the music goes where (audio_set_channel()). It glides like the volume.
#define ONE (1 << 30)
typedef struct { int32_t ll, rl, lr, rr; } sides_t;   // Q30; rl: how much of right goes to the left
static const sides_t BOTH = {ONE, 0, 0, ONE};

static void apply_sides(int32_t *buf, size_t frames, sides_t *now)
{
    static const sides_t LEFT = {ONE, 0, ONE, 0}, RIGHT = {0, ONE, 0, ONE}, MONO = {ONE / 2, ONE / 2, ONE / 2, ONE / 2};
    const int c = s_channel;
    const bool together = c != AUDIO_STEREO && (s_company || !strcmp(s_source, "sync"));
    const sides_t to = c == AUDIO_MONO ? MONO : !together ? BOTH : c == AUDIO_LEFT ? LEFT : RIGHT;
    if (!memcmp(&to, now, sizeof(to)) && !memcmp(&to, &BOTH, sizeof(to))) return;   // the samples stay as they are
    sides_t g = *now;
    const int n = (int)frames;
    const sides_t step = {(to.ll - g.ll) / n, (to.rl - g.rl) / n, (to.lr - g.lr) / n, (to.rr - g.rr) / n};
    for (int i = 0; i < n; i++) {
        const int64_t l = buf[2 * i], r = buf[2 * i + 1];
        buf[2 * i] = (int32_t)((l * g.ll + r * g.rl) >> 30);      // the two add up to ONE at most
        buf[2 * i + 1] = (int32_t)((l * g.lr + r * g.rr) >> 30);
        g.ll += step.ll, g.rl += step.rl, g.lr += step.lr, g.rr += step.rr;
    }
    *now = to;
}

// Apply the volume to EQ output that is shifted down by `shift` bits. The gain glides
// to its new value over the chunk, so volume steps and mute do not click.
static int32_t volume_now(void)
{
    if (s_muted) return 0;
    const int32_t set = s_volume_elsewhere && s_twinned && s_gain ? 1 << 30 : s_gain;   // never where the DAC plays
    const int64_t gain = ((int64_t)set * s_fade >> 30) * s_lift >> 16;
    return gain > 1 << 30 ? 1 << 30 : (int32_t)gain;
}

static void apply_volume(int32_t *buf, size_t frames, int shift, int32_t *glide, int32_t target)
{
    int32_t gain = *glide;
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
    *glide = target;
    if (clipped) eq_count_clipped(clipped);
}

// Nothing to play and the DAC is muted: stop the I2S clocks and wait for wake_output().
static void sleep_output(void)
{
#if CONFIG_ARIA_OPTICAL
    optical_silence();
#endif
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    i2s_stop();
    s_asleep = true;
    xSemaphoreGive(s_i2s_lock);
    while ((s_state == AUDIO_IDLE || s_paused) && !s_capture && uxQueueMessagesWaiting(s_tones) == 0) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    i2s_start();
    s_asleep = false;
    xSemaphoreGive(s_i2s_lock);
}

#if CONFIG_ARIA_LINE_IN
static QueueHandle_t s_monitor_q;     // the ADC's buffers on their way through, for linein.c
static int64_t s_direct_start;        // when the output buffer it goes to begins
static volatile uint32_t s_direct_delay;

static bool direct_now(void)
{
    return s_direct && s_session && !s_eos && !s_paused;
}

static bool mix_now(void)
{
    return (s_mix || s_mix_gain) && s_rate <= AUDIO_CAPTURE_MAX_RATE && !direct_now();
}

// Finds the output buffer that is played next, for one of the ADC's that has just come. Consecutive
// ones get consecutive places. Sets when it begins to be played.
static void *place_direct(const dma_slot_t *in, int64_t *begins)
{
    static uint32_t next, run;       // output buffer, counted like s_sent.count
    static int late;                 // buffers further ahead, after it was too slow
    static int64_t last;
    uint32_t count;
    int index;
    int64_t us, len = (int64_t)CHUNK_FRAMES * 1000000 / s_rate;
    do {
        count = s_sent.count;
        index = s_sent.index;
        us = s_sent.us;
    } while (count != s_sent.count);
    // Buffer number `count` is being played since `us`, number n begins at us + (n - count) * len.
    int64_t now = esp_timer_get_time();
    *begins = us + (int32_t)(next - count) * len;
    bool fresh = run != in->run || now - last > 100000;
    last = now;
    if (fresh) late = 0;
    if (fresh || *begins < now + DIRECT_NEED_US / 2 || *begins > now + (DMA_BUFFERS - 2) * len) {
        if (!fresh) {
            s_underruns++;
            if (late < 2 && !s_near) late++;   // what is played next is complete only up to there
        }
        run = in->run;
        next = count + 1;
        while (us + (int32_t)(next - count) * len < now + DIRECT_NEED_US) next++;
        next += late;
        *begins = us + (int32_t)(next - count) * len;
    }
    int ahead = next - count + 1;    // from the last one played
    next++;
    s_direct_delay = (uint32_t)(*begins + OUTPUT_DELAY_US(s_rate) - (in->us - len));
    return s_dma_bufs[(index + ahead) % DMA_BUFFERS];
}

// Waits for the ADC's next buffer, for a direct session. False: none came.
static bool next_direct(dma_slot_t *slot, int64_t *heard_us)
{
    dma_slot_t in;
    if (xQueueReceive(s_rx_q, &in, pdMS_TO_TICKS(30)) != pdTRUE || in.run != s_run) return false;
    xQueueOverwrite(s_monitor_q, &in);
    *slot = (dma_slot_t){place_direct(&in, &s_direct_start), in.us, in.run};
    *heard_us = s_direct_start + OUTPUT_DELAY_US(s_rate);
    s_direct_src = in.buf;
    return slot->buf != NULL;
}

// One of the ADC's buffers for the group. Without a line (nothing plays, or it is just beginning) there is
// no place for it.
static void track_write(const int32_t *pcm)
{
    if (!s_track && !(s_track = heap_caps_calloc(TRACK_FRAMES, BYTES_PER_FRAME, MALLOC_CAP_SPIRAM))) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_line.on && s_mix) {
        int64_t ahead = (int64_t)(s_tap_lead_ms + TRACK_AHEAD_MS) * s_rate / 1000;
        // With a low delay everything in the buffer is sent at once
        if (s_tap_low) ahead = (int64_t)(s_prebuf_bytes / BYTES_PER_FRAME) + TRACK_AHEAD_MS * s_rate / 1000;
        if (s_track_line != s_line.id || s_track_to < s_line.pos + ahead - CHUNK_FRAMES * 3 || s_track_to > s_line.pos + ahead + CHUNK_FRAMES * 3) {
            s_track_line = s_line.id;
            s_track_from = s_track_to = s_line.pos + ahead;   // begins, or somebody was held up
        }
        for (int i = 0; i < CHUNK_FRAMES; i++, s_track_to++) {
            memcpy(s_track + 2 * (s_track_to % TRACK_FRAMES), pcm + 2 * i, BYTES_PER_FRAME);
        }
        if (s_track_from < s_track_to - TRACK_FRAMES) s_track_from = s_track_to - TRACK_FRAMES;
        s_direct_delay = (uint32_t)((s_track_to - s_line.pos) * 1000000 / s_rate) + (DMA_BUFFERS - 1) * CHUNK_FRAMES * 1000000 / s_rate;
    }
    xSemaphoreGive(s_lock);
}

// Adds the ADC's next buffer to the output buffer that is played next. It ends DIRECT_LEAD_US before
// each buffer of the output, so there is one for every round of the audio task, which needs the time
// before that for what plays.
static void mix_line(void)
{
    static int32_t line[CHUNK_FRAMES * 2];
    dma_slot_t in;
    if (xQueueReceive(s_rx_q, &in, pdMS_TO_TICKS(8)) != pdTRUE || in.run != s_run) return;
    xQueueOverwrite(s_monitor_q, &in);
    memcpy(line, in.buf, sizeof(line));
    int peak = 0;
    for (int i = 0; i < CHUNK_FRAMES; i++) {
        s_line_scope[i] = (line[2 * i] >> 17) + (line[2 * i + 1] >> 17);
        if (abs(s_line_scope[i]) > peak) peak = abs(s_line_scope[i]);
    }
    if (peak < 24) memset(s_line_scope, 0, sizeof(s_line_scope));   // the ADC's noise, which the display would amplify
    s_line_scope_new = true;
    if (s_tap_lead_ms && s_line.on) {   // the others get it, too; equalizer and volume come later, with the rest
        s_mix_gain = 0;
        track_write(line);
        return;
    }
    int64_t begins;
    int32_t *out = place_direct(&in, &begins);
    if (!out) return;
    out = sound_of(out);
    static sides_t sides = {ONE, 0, 0, ONE};
    apply_sides(line, CHUNK_FRAMES, &sides);
    apply_volume(line, CHUNK_FRAMES, eq_process(1, line, CHUNK_FRAMES), &s_mix_gain, s_mix ? volume_now() : 0);
    uint32_t clipped = 0;
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    if (in.run == s_run) {
        for (int i = 0; i < 2 * CHUNK_FRAMES; i++) {
            int32_t sum;
            if (__builtin_add_overflow(out[i], line[i], &sum)) {
                sum = line[i] < 0 ? INT32_MIN : INT32_MAX;
                clipped++;
            }
            out[i] = sum;
        }
    }
    xSemaphoreGive(s_i2s_lock);
    if (clipped) eq_count_clipped(clipped);
    if (esp_timer_get_time() > begins) s_underruns++;
    if (!s_mix && !s_mix_gain) eq_idle(1);
}
#endif

static bool near_now(void)
{
    return s_near && s_session && !s_eos && !s_paused;
}

// For a session with cfg.near: turns the buffer that has just been played into the one after the one being
// played now, which begins in 5 ms. False: too late for that one.
static bool near_slot(dma_slot_t *slot, int64_t *heard_us)
{
    int64_t len = (int64_t)CHUNK_FRAMES * 1000000 / s_rate, begins = slot->us + len;
    if (esp_timer_get_time() > begins - NEAR_NEED_US) return false;
    int at = 0;
    while (at < DMA_BUFFERS && s_dma_bufs[at] != slot->buf) at++;
    void *next = at < DMA_BUFFERS ? s_dma_bufs[(at + 2) % DMA_BUFFERS] : NULL;
    if (!next) return false;   // the first round after the start
    slot->buf = next;
    *heard_us = begins + OUTPUT_DELAY_US(s_rate);
    return true;
}

// The next DMA buffer to fill, and when its first frame will be heard. It has just been
// played, so all others come first.
static void next_slot(dma_slot_t *slot, int64_t *heard_us)
{
    for (;;) {
        if (xQueueReceive(s_dma_q, slot, pdMS_TO_TICKS(200)) != pdTRUE) {
            continue;   // a rate change in progress
        }
        if (near_now() && slot->run == s_run) {
            if (near_slot(slot, heard_us)) return;
            if (s_state == AUDIO_PLAYING) s_underruns++;
            continue;
        }
        int64_t len = (int64_t)CHUNK_FRAMES * 1000000 / s_rate;
        *heard_us = slot->us + (DMA_BUFFERS - 1) * len + OUTPUT_DELAY_US(s_rate);
        if (slot->run == s_run && esp_timer_get_time() - slot->us < (DMA_BUFFERS - 2) * len) {
            return;
        }
        // Too late: it is about to be played, as silence.
    }
}

static void playback_task(void *arg)
{
    static int32_t buf[(CHUNK_FRAMES + 1) * 2];   // s32 stereo; volume is applied in place
    tone_t tone = {0};
    int tone_total = 0, tone_left = 0;
    float phase = 0;
    int64_t idle_since = 0;
    int eq_tail = 0;   // frames of silence still to run through the EQ
    int32_t glide = 0; // Q30, the volume
    sides_t sides = BOTH;

    for (;;) {
        size_t got;
        dma_slot_t slot;
        int64_t heard_us;
        const bool was_twinned = s_twinned;
        twins_update();
        if (was_twinned && !s_twinned) glide = 0;   // it may have been far louder for the headphones than the room should get it
#if CONFIG_ARIA_LINE_IN
        if (was_twinned && !s_twinned) s_mix_gain = 0;
        s_direct_src = NULL;
        bool direct = direct_now() && next_direct(&slot, &heard_us), mixing = !direct && mix_now();
        if (mixing) mix_line();
        if (!direct) next_slot(&slot, &heard_us);
#else
        const bool mixing = false;
        next_slot(&slot, &heard_us);
#endif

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
            got = read_stream(buf, heard_us, slot.run);
            s_bytes_played += got;
            for (size_t i = 0; i < got / sizeof(int32_t); i++) {
                if (buf[i] > QUIET_LEVEL || buf[i] < -QUIET_LEVEL) {
                    s_last_loud = esp_log_timestamp();
                    break;
                }
            }
        }

        int16_t *scope = s_scope;
        if (scope) {   // only reads the samples
            uint32_t pos = s_scope_pos;
            const size_t music = got / BYTES_PER_FRAME, all = s_line_scope_new ? CHUNK_FRAMES : music;
            for (size_t i = 0; i < all; i++) {
                int32_t v = i < music ? (buf[2 * i] >> 17) + (buf[2 * i + 1] >> 17) : 0;
                if (s_line_scope_new) v += s_line_scope[i];
                scope[pos++ % SCOPE_FRAMES] = v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : v;
            }
            s_line_scope_new = false;
            s_scope_pos = pos;
        }

        // DAC on while audio flows, soft-muted after a while without any, then asleep.
        if (got || mixing) {
            idle_since = 0;
            dac_unmute(true);
        } else {
            int64_t now = esp_timer_get_time();
            if (!idle_since) {
                idle_since = now;
            } else if (now - idle_since > (DAC_IDLE_MUTE_MS + 5 * DAC_RAMP_MS) * 1000LL) {
                if (eq_tail <= 0 && !s_capture && (s_state == AUDIO_IDLE || s_paused)) {
                    sleep_output();
                    idle_since = 0;
                    continue;
                }
            } else if (now - idle_since > DAC_IDLE_MUTE_MS * 1000LL) {
                dac_unmute(false);
            }
        }

        // A short or empty chunk is padded with silence to a full chunk.
        const size_t frames = CHUNK_FRAMES;
        if (got < frames * BYTES_PER_FRAME) {
            memset((uint8_t *)buf + got, 0, frames * BYTES_PER_FRAME - got);
        }
        if (got) {
            eq_tail = s_rate;   // when the audio ends, let the filters ring out for 1 s
        }
        if (eq_tail > 0) {
            apply_sides(buf, frames, &sides);
            apply_volume(buf, frames, eq_process(0, buf, frames), &glide, volume_now());
            if (!got && (eq_tail -= frames) <= 0) {
                eq_idle(0);
            }
        }
        xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
        if (slot.run == s_run) {
            void *to = sound_of(slot.buf);
            memcpy(to, buf, frames * BYTES_PER_FRAME);
            if (to != slot.buf) memset(slot.buf, 0, frames * BYTES_PER_FRAME);
        }
        xSemaphoreGive(s_i2s_lock);
#if CONFIG_ARIA_LINE_IN
        if (direct && esp_timer_get_time() > s_direct_start) s_underruns++;
#endif
#if CONFIG_ARIA_BLUETOOTH || CONFIG_ARIA_MIC
        const int32_t *all = buf;
#if CONFIG_ARIA_LINE_IN
        // As for the optical output below
        if (s_mix_optical && !direct && s_rate <= AUDIO_CAPTURE_MAX_RATE) all = sound_of(s_dma_bufs[(s_sent.index + 1) % DMA_BUFFERS]);
#endif
#endif
#if CONFIG_ARIA_BLUETOOTH
        bt_send_write(all, CHUNK_FRAMES, s_rate);
#endif
#if CONFIG_ARIA_MIC
        mic_played(s_dac_silent ? NULL : all, CHUNK_FRAMES, s_rate);
#endif
#if CONFIG_ARIA_OPTICAL
#if CONFIG_ARIA_LINE_IN
        // With line-in mixed in, what is being played now: only that is complete. Decided by the
        // setting, so that nothing is repeated each time there is sound on the line-in.
        if (s_mix_optical && !direct && s_rate <= AUDIO_CAPTURE_MAX_RATE) {
            optical_write(s_dma_bufs[(s_sent.index + 1) % DMA_BUFFERS]);
            continue;
        }
#endif
        optical_write(s_twinned ? slot.buf : buf);   // as quiet as the DAC
#endif
    }
}

static esp_err_t i2s_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_PORT, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = DMA_BUFFERS;
    chan_cfg.dma_frame_num = CHUNK_FRAMES;
    chan_cfg.auto_clear_before_cb = true;   // silence if we ever fall behind (not after the
                                            // callback: the task may be writing by then)
#if CONFIG_ARIA_LINE_IN
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx, &s_rx), TAG, "new channels");
#else
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx, NULL), TAG, "new channel");
#endif

    i2s_std_config_t std_cfg = {
        .clk_cfg = clock_config(s_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = MCLK_PIN,
            .bclk = CONFIG_ARIA_I2S_BCK_GPIO,
            .ws = CONFIG_ARIA_I2S_WS_GPIO,
            .dout = CONFIG_ARIA_I2S_DOUT_GPIO,
            .din = I2S_GPIO_UNUSED,
        },
    };
    // 32-bit samples in 32-bit slots (BCK = 64 x fs).

    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &std_cfg), TAG, "std mode");
#if CONFIG_ARIA_LINE_IN
    std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;   // comes from s_tx, which can be trimmed
    std_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.din = CONFIG_ARIA_LINE_IN_DATA_GPIO;
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_rx, &std_cfg), TAG, "line-in");
    gpio_set_pull_mode(CONFIG_ARIA_LINE_IN_DATA_GPIO, GPIO_PULLDOWN_ONLY);   // silent without an ADC
    s_rx_q = xQueueCreate(DMA_BUFFERS - 2, sizeof(dma_slot_t));
    s_monitor_q = xQueueCreate(1, sizeof(dma_slot_t));
    const i2s_event_callbacks_t rx_cbs = {.on_recv = on_dma_received};
    ESP_RETURN_ON_ERROR(i2s_channel_register_event_callback(s_rx, &rx_cbs, NULL), TAG, "callback");
#endif
    remember_clock();
    s_dma_q = xQueueCreate(DMA_BUFFERS - 1, sizeof(dma_slot_t));
    const i2s_event_callbacks_t cbs = {.on_sent = on_dma_sent};
    ESP_RETURN_ON_ERROR(i2s_channel_register_event_callback(s_tx, &cbs, NULL), TAG, "callback");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "enable");
#if CONFIG_ARIA_LINE_IN
    ESP_RETURN_ON_ERROR(rx_start(), TAG, "enable line-in");
    mclk_update();
#endif
    ESP_LOGI(TAG, "I2S: %d Hz 32-bit, BCK=GPIO%d LCK=GPIO%d DIN=GPIO%d", DEFAULT_RATE,
             CONFIG_ARIA_I2S_BCK_GPIO, CONFIG_ARIA_I2S_WS_GPIO, CONFIG_ARIA_I2S_DOUT_GPIO);
    return ESP_OK;
}

#if CONFIG_ARIA_LINE_IN
_Static_assert(AUDIO_CAPTURE_FRAMES == CHUNK_FRAMES, "one DMA buffer");

void audio_capture_enable(bool on)
{
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    s_capture = on;
    mclk_update();
    xSemaphoreGive(s_i2s_lock);
    if (on) wake_output();
}

void audio_mix(bool possible, bool on)
{
    s_mix_optical = possible;
    s_mix = on;
    if (on) wake_output();
}

bool audio_direct(uint32_t id)
{
    return s_direct && id == s_session;
}

bool audio_direct_possible(void)
{
    return s_tap_lead_ms == 0;
}

uint32_t audio_direct_delay_us(void)
{
    return s_direct_delay;
}

void audio_capture_listen(void)
{
    if (s_rate <= AUDIO_CAPTURE_MAX_RATE || s_state != AUDIO_IDLE || esp_log_timestamp() - s_idle_since < 2000) return;
    lock_both();
    if (s_state == AUDIO_IDLE && s_capture) set_rate(48000);
    unlock_both();
}

size_t audio_capture_read(int32_t *out, TickType_t timeout)
{
    dma_slot_t slot;
    if (s_rate > AUDIO_CAPTURE_MAX_RATE) {   // nothing but zeros
        vTaskDelay(pdMS_TO_TICKS(20));
        return 0;
    }
    // While line-in plays directly, the audio task takes the buffers and shows them around.
    TickType_t begin = xTaskGetTickCount();
    while (xQueueReceive(direct_now() || mix_now() ? s_monitor_q : s_rx_q, &slot, pdMS_TO_TICKS(20)) != pdTRUE) {
        if (xTaskGetTickCount() - begin >= timeout) return 0;
    }
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    bool ok = slot.run == s_run && !s_asleep;
    if (ok) memcpy(out, slot.buf, CHUNK_FRAMES * BYTES_PER_FRAME);
    xSemaphoreGive(s_i2s_lock);
    return ok ? CHUNK_FRAMES : 0;
}
#endif

esp_err_t audio_i2s_reconfig(int bck, int ws, int dout)
{
    xSemaphoreTake(s_i2s_lock, portMAX_DELAY);
    if (!s_asleep) i2s_stop();

    // Release pins that are no longer used so they stop driving the line.
    int old[3] = {s_pin_bck, s_pin_ws, s_pin_dout};
    for (int i = 0; i < 3; i++) {
        if (old[i] != bck && old[i] != ws && old[i] != dout) {
            gpio_reset_pin(old[i]);
        }
    }
    i2s_std_gpio_config_t g = {
        .mclk = MCLK_PIN, .bclk = bck, .ws = ws, .dout = dout, .din = I2S_GPIO_UNUSED,
    };
    esp_err_t err = i2s_channel_reconfig_std_gpio(s_tx, &g);
    if (err == ESP_OK) {
        s_pin_bck = bck;
        s_pin_ws = ws;
        s_pin_dout = dout;
    }
    if (!s_asleep) i2s_start();
    xSemaphoreGive(s_i2s_lock);
    ESP_LOGI(TAG, "I2S pins: BCK=GPIO%d LCK=GPIO%d DIN=GPIO%d: %s", bck, ws, dout,
             esp_err_to_name(err));
    return err;
}

esp_err_t audio_init(void)
{
    s_capacity = (size_t)((uint64_t)MAX_RATE * BYTES_PER_FRAME * CONFIG_ARIA_BUFFER_CAPACITY_MS / 1000) & ~(size_t)(BYTES_PER_FRAME - 1);
    s_ring = heap_caps_malloc(s_capacity, MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(s_ring, ESP_ERR_NO_MEM, TAG, "no PSRAM for buffer");
    s_lock = xSemaphoreCreateMutex();
    s_i2s_lock = xSemaphoreCreateMutex();
    s_wlock = xSemaphoreCreateMutex();
    s_tones = xQueueCreate(8, sizeof(tone_t));

    int32_t v = 60;
    const esp_timer_create_args_t ta = {.callback = save_volume, .name = "vol_save"};
    esp_timer_create(&ta, &s_save_timer);
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READONLY, &h) == ESP_OK) {
        uint8_t limit = 100;
        nvs_get_i32(h, "volume", &v);
        nvs_get_u8(h, "limit", &limit);
        if (limit >= AUDIO_LIMIT_MIN && limit <= 100) s_limit = s_saved_limit = limit;
        nvs_close(h);
    }
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        uint8_t channel = 0;
        nvs_get_u8(h, "channel", &channel);
        if (channel < AUDIO_CHANNELS) s_channel = s_saved_channel = channel;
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
#if CONFIG_ARIA_OPTICAL
    _Static_assert(OPTICAL_FRAMES == CHUNK_FRAMES, "one DMA buffer");
    optical_init(s_rate);
#endif
    ESP_LOGI(TAG, "buffer capacity %u bytes (%d ms), volume %d",
             (unsigned)s_capacity, CONFIG_ARIA_BUFFER_CAPACITY_MS, s_volume);

    // Above lwIP's task (18), which runs on either core and took up to 8 ms of this one under load.
    xTaskCreatePinnedToCore(playback_task, "playback", 6144, NULL, 19, &s_play_task, 1);
    return ESP_OK;
}
