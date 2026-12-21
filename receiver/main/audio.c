// Audio output: PSRAM stream buffer -> volume -> I2S -> PCM5102.
//
// Format on the wire and on the DAC: signed 16-bit little-endian, stereo
// interleaved (L,R), CONFIG_WA_SAMPLE_RATE Hz. One frame = 4 bytes.
//
// One writer (the stream receiver task) and one reader (the playback task)
// share a FreeRTOS stream buffer. The I2S clock paces the reader; when the
// buffer is full the writer blocks, which stops reading the TCP socket, so
// TCP flow control paces the sender to the DAC clock.

#include "audio.h"

#include <inttypes.h>
#include <math.h>
#include <string.h>
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "leds.h"
#include "nvs.h"

static const char *TAG = "audio";

#define RATE            CONFIG_WA_SAMPLE_RATE
#define BYTES_PER_FRAME 4
#define BYTES_PER_SEC   (RATE * BYTES_PER_FRAME)
#define CHUNK_FRAMES    256
#define MS_TO_BYTES(ms) ((size_t)(((uint64_t)BYTES_PER_SEC * (ms) / 1000) & ~(uint64_t)3))

typedef struct {
    int freq_hz;
    int ms;
} tone_t;

static i2s_chan_handle_t s_tx;
static StreamBufferHandle_t s_sb;
static StaticStreamBuffer_t s_sb_struct;
static SemaphoreHandle_t s_lock;   // guards reads vs. reset of s_sb
static QueueHandle_t s_tones;
static size_t s_buf_bytes, s_prebuf_bytes;

static volatile audio_state_t s_state = AUDIO_IDLE;
static volatile bool s_eos = true;
static volatile int s_volume = 60;
static volatile int32_t s_gain_q15;
static volatile uint32_t s_underruns;
static volatile uint64_t s_bytes_played;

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
        ESP_LOGI(TAG, "%s -> %s", audio_state_name(s_state), audio_state_name(s));
        s_state = s;
        leds_set_playing(s == AUDIO_PLAYING);
    }
}

static int32_t volume_to_gain_q15(int v)
{
    if (v <= 0) {
        return 0;
    }
    if (v >= 100) {
        return 32768;
    }
    // 0.5 dB per step: 100 -> 0 dB, 1 -> -49.5 dB
    float db = (v - 100) * 0.5f;
    return (int32_t)lroundf(32768.0f * powf(10.0f, db / 20.0f));
}

void audio_set_volume(int v)
{
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    s_volume = v;
    s_gain_q15 = volume_to_gain_q15(v);
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "volume", v);
        nvs_commit(h);
        nvs_close(h);
    }
}

int audio_get_volume(void)
{
    return s_volume;
}

void audio_play_tone(int freq_hz, int ms)
{
    tone_t t = {.freq_hz = freq_hz, .ms = ms};
    xQueueSend(s_tones, &t, 0);
}

void audio_stream_begin(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    xStreamBufferReset(s_sb);   // reader never blocks on s_sb, so this succeeds
    s_eos = false;
    set_state(AUDIO_BUFFERING);
    xSemaphoreGive(s_lock);
}

void audio_stream_end(void)
{
    s_eos = true;
}

size_t audio_write(const uint8_t *data, size_t len, TickType_t timeout)
{
    return xStreamBufferSend(s_sb, data, len, timeout);
}

void audio_get_stats(audio_stats_t *out)
{
    size_t avail = xStreamBufferBytesAvailable(s_sb);
    out->state = s_state;
    out->buffered_ms = (uint32_t)((uint64_t)avail * 1000 / BYTES_PER_SEC);
    out->buffer_ms = CONFIG_WA_BUFFER_MS;
    out->underruns = s_underruns;
    out->bytes_played = s_bytes_played;
    out->volume = s_volume;
}

// Fill buf with up to CHUNK_FRAMES frames of stream audio; returns bytes read.
static size_t read_stream(int16_t *buf)
{
    const size_t want = CHUNK_FRAMES * BYTES_PER_FRAME;
    size_t got = 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t avail = xStreamBufferBytesAvailable(s_sb);

    if (s_state == AUDIO_BUFFERING) {
        if (avail >= s_prebuf_bytes || (s_eos && avail >= BYTES_PER_FRAME)) {
            set_state(AUDIO_PLAYING);
        } else if (s_eos) {
            set_state(AUDIO_IDLE);
        }
    }

    if (s_state == AUDIO_PLAYING) {
        // Only whole frames, so L/R never swap.
        size_t n = (avail < want ? avail : want) & ~(size_t)(BYTES_PER_FRAME - 1);
        if (n) {
            got = xStreamBufferReceive(s_sb, buf, n, 0);
        }
        if (got < want) {
            if (s_eos) {
                set_state(AUDIO_IDLE);
            } else if (got == 0) {
                s_underruns++;
                ESP_LOGW(TAG, "underrun #%" PRIu32, s_underruns);
                set_state(AUDIO_BUFFERING);
            }
        }
    }
    xSemaphoreGive(s_lock);
    return got;
}

static void playback_task(void *arg)
{
    static int16_t buf[CHUNK_FRAMES * 2];
    const size_t chunk_bytes = sizeof(buf);
    tone_t tone = {0};
    int tone_frames_left = 0;
    float phase = 0;

    for (;;) {
        size_t got;

        if (tone_frames_left == 0 && xQueueReceive(s_tones, &tone, 0) == pdTRUE) {
            tone_frames_left = (int)((int64_t)RATE * tone.ms / 1000);
            phase = 0;
        }

        if (tone_frames_left > 0) {
            int n = tone_frames_left < CHUNK_FRAMES ? tone_frames_left : CHUNK_FRAMES;
            const float step = 2.0f * (float)M_PI * tone.freq_hz / RATE;
            const int fade = RATE / 200;   // 5 ms fade in/out avoids clicks
            int total = (int)((int64_t)RATE * tone.ms / 1000);
            for (int i = 0; i < n; i++) {
                int pos = total - tone_frames_left + i;
                float env = 1.0f;
                if (pos < fade) env = (float)pos / fade;
                if (total - pos < fade) env = (float)(total - pos) / fade;
                int16_t s = (int16_t)(sinf(phase) * 8000.0f * env);
                buf[2 * i] = s;
                buf[2 * i + 1] = s;
                phase += step;
                if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
            }
            tone_frames_left -= n;
            got = n * BYTES_PER_FRAME;
        } else {
            got = read_stream(buf);
            s_bytes_played += got;
        }

        int32_t gain = s_gain_q15;
        size_t samples = got / sizeof(int16_t);
        if (gain != 32768) {
            for (size_t i = 0; i < samples; i++) {
                buf[i] = (int16_t)(((int32_t)buf[i] * gain) >> 15);
            }
        }
        if (got < chunk_bytes) {
            memset((uint8_t *)buf + got, 0, chunk_bytes - got);
        }

        size_t written;
        i2s_channel_write(s_tx, buf, chunk_bytes, &written, portMAX_DELAY);
    }
}

static esp_err_t i2s_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 6;
    chan_cfg.dma_frame_num = 240;
    chan_cfg.auto_clear = true;   // send silence if we ever fall behind
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx, NULL), TAG, "new channel");

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,   // PCM5102 makes its own clock from BCK (SCK tied to GND)
            .bclk = CONFIG_WA_I2S_BCK_GPIO,
            .ws = CONFIG_WA_I2S_WS_GPIO,
            .dout = CONFIG_WA_I2S_DOUT_GPIO,
            .din = I2S_GPIO_UNUSED,
        },
    };
    // 32-bit slots (BCK = 64 x fs): the PCM5102 PLL locks most reliably here.
    std_cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;
    std_cfg.slot_cfg.ws_width = 32;

    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &std_cfg), TAG, "std mode");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "enable");
    ESP_LOGI(TAG, "I2S: %d Hz, BCK=GPIO%d LCK=GPIO%d DIN=GPIO%d", RATE,
             CONFIG_WA_I2S_BCK_GPIO, CONFIG_WA_I2S_WS_GPIO, CONFIG_WA_I2S_DOUT_GPIO);
    return ESP_OK;
}

esp_err_t audio_init(void)
{
    s_buf_bytes = MS_TO_BYTES(CONFIG_WA_BUFFER_MS);
    s_prebuf_bytes = MS_TO_BYTES(CONFIG_WA_PREBUFFER_MS);
    if (s_prebuf_bytes > s_buf_bytes) {
        s_prebuf_bytes = s_buf_bytes;
    }

    uint8_t *storage = heap_caps_malloc(s_buf_bytes + 1, MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(storage, ESP_ERR_NO_MEM, TAG, "no PSRAM for buffer");
    s_sb = xStreamBufferCreateStatic(s_buf_bytes, 1, storage, &s_sb_struct);
    s_lock = xSemaphoreCreateMutex();
    s_tones = xQueueCreate(8, sizeof(tone_t));

    int32_t v = 60;
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "volume", &v);
        nvs_close(h);
    }
    s_volume = v;
    s_gain_q15 = volume_to_gain_q15(v);

    ESP_RETURN_ON_ERROR(i2s_init(), TAG, "i2s");
    ESP_LOGI(TAG, "buffer %u bytes (%d ms), prebuffer %d ms, volume %d",
             (unsigned)s_buf_bytes, CONFIG_WA_BUFFER_MS, CONFIG_WA_PREBUFFER_MS, s_volume);

    xTaskCreatePinnedToCore(playback_task, "playback", 4096, NULL, 15, NULL, 1);
    return ESP_OK;
}
