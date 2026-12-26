#include "mic.h"

#if CONFIG_ARIA_MIC

#include <math.h>
#include <stdio.h>
#include "audio.h"
#include "driver/i2s_pdm.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "noise.h"
#include "nvs.h"

static const char *TAG = "mic";

#define RATE        32000             // 2.05 MHz for the microphone, which takes 1.0 to 3.25
#define PIECE       (RATE / 100)      // 10 ms
#define STEP        10                // pieces
#define TONE_HZ     1000
#define TONE_MS     1000
#define CHECK_DB    10.0f             // the tone has to stand out by this much

// Speech and most music are between 300 and 3000 Hz; rumble and hiss would only disturb
typedef struct { float low, high, x; } band_t;

static TaskHandle_t s_task;
static i2s_chan_handle_t s_rx;        // task only
static volatile bool s_follow, s_running, s_check;
static volatile enum { NOT_YET, LISTENING, HEARD, SILENT, BROKEN } s_result;
static volatile float s_heard_db = -120, s_lift, s_tone_db;
static volatile float s_played;       // power of the last 100 ms that went to the DAC

static float band(band_t *b, float x, float rate)
{
    const float low = 1 - expf(-2 * (float)M_PI * 3000 / rate), high = expf(-2 * (float)M_PI * 300 / rate);
    b->low += (x - b->low) * low;
    b->high = high * (b->high + b->low - b->x);
    b->x = b->low;
    return b->high;
}

void mic_played(const int32_t *pcm, uint32_t frames, uint32_t rate)
{
    static float low, high, sum;
    static band_t b;
    static uint32_t n, of;
    if (!s_running) return;
    if (rate != of) {                 // the two exponentials only once
        of = rate;
        low = 1 - expf(-2 * (float)M_PI * 3000 / rate);
        high = expf(-2 * (float)M_PI * 300 / rate);
    }
    for (uint32_t i = 0; i < frames; i++) {
        const float x = pcm ? ((float)pcm[2 * i] + (float)pcm[2 * i + 1]) * (0.5f / 2147483648.0f) : 0;
        b.low += (x - b.low) * low;
        b.high = high * (b.high + b.low - b.x);
        b.x = b.low;
        sum += b.high * b.high;
    }
    if ((n += frames) >= rate / 10) {
        s_played = sum / n;
        sum = n = 0;
    }
}

static esp_err_t start(void)
{
    // I2S0 is the only one that receives PDM; its other half may be sending S/PDIF, with a clock of its own
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = 6;
    chan.dma_frame_num = PIECE;
    esp_err_t err = i2s_new_channel(&chan, NULL, &s_rx);
    if (err != ESP_OK) {
        s_rx = NULL;
        return err;
    }
    const i2s_pdm_rx_config_t cfg = {
        .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),   // left: its SEL is at ground
        .gpio_cfg = {.clk = CONFIG_ARIA_MIC_CLK_GPIO, .din = CONFIG_ARIA_MIC_DATA_GPIO},
    };
    s_running = true;                 // the light comes first
    err = i2s_channel_init_pdm_rx_mode(s_rx, &cfg);
    if (err == ESP_OK) err = i2s_channel_enable(s_rx);
    if (err != ESP_OK) {
        i2s_del_channel(s_rx);
        s_rx = NULL;
        s_running = false;
    }
    return err;
}

static void stop(void)
{
    if (s_rx) {
        i2s_channel_disable(s_rx);
        i2s_del_channel(s_rx);
        s_rx = NULL;
    }
    s_running = false;
}

// 100 ms: the power within the band, and that of the test tone alone. False: the microphone says nothing.
static bool listen(float *power, float *tone)
{
    static int16_t pcm[PIECE];
    static band_t b;
    const float turn = 2 * cosf(2 * (float)M_PI * TONE_HZ / RATE);
    float sum = 0, one = 0, two = 0;
    int least = INT16_MAX, most = INT16_MIN;
    for (int k = 0; k < STEP; k++) {
        size_t bytes;
        if (i2s_channel_read(s_rx, pcm, sizeof(pcm), &bytes, 500) != ESP_OK) return false;
        for (int i = 0; i < PIECE; i++) {
            const float x = band(&b, pcm[i] / 32768.0f, RATE), next = x + turn * one - two;
            two = one;
            one = next;
            sum += x * x;
            if (pcm[i] < least) least = pcm[i];
            if (pcm[i] > most) most = pcm[i];
        }
    }
    const float n = STEP * PIECE;
    *power = sum / n;
    *tone = (one * one + two * two - turn * one * two) * 2 / (n * n);
    return least != most;             // always the same number: no microphone
}

static void check(void)
{
    float power, tone, before = 0, after = 0;
    bool alive = true;
    for (int i = 0; i < 8 && alive; i++) {
        alive = listen(&power, &tone);
        if (i >= 3) before = fmaxf(before, tone);   // it wakes up during the first ones
    }
    if (alive) audio_play_tone(TONE_HZ, TONE_MS);
    for (int i = 0; i < TONE_MS / 100 + 5 && alive; i++) {
        alive = listen(&power, &tone);
        // In four pieces in a row, or a cough would do: the least of the last four counts
        static float last[4];
        if (i == 0) last[0] = last[1] = last[2] = last[3] = 0;
        last[i % 4] = tone;
        after = fmaxf(after, fminf(fminf(last[0], last[1]), fminf(last[2], last[3])));
    }
    s_tone_db = noise_db(after) - noise_db(before);
    s_result = !alive ? BROKEN : s_tone_db > CHECK_DB ? HEARD : SILENT;
    ESP_LOGI(TAG, "check: %s, the tone stands out by %.0f dB", !alive ? "no microphone" : s_result == HEARD ? "heard" : "not heard", s_tone_db);
}

static void mic_task(void *arg)
{
    static noise_t noise;
    int volume = -1, failed = 0;
    for (;;) {
        if (!s_follow && !s_check) {
            stop();
            s_lift = 0;
            audio_set_lift(0);
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        if (!s_rx) {
            const esp_err_t err = start();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "does not start: %s", esp_err_to_name(err));
                if (s_check) s_result = BROKEN;
                s_check = false;
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
            float power, tone;
            for (int i = 0; i < 3; i++) listen(&power, &tone);
            noise_init(&noise);
            volume = audio_get_volume();
        }
        if (s_check) {
            check();
            s_check = false;
            noise_init(&noise);
            continue;
        }
        float power, tone;
        if (!listen(&power, &tone)) {
            if (failed++ == 0) ESP_LOGW(TAG, "says nothing");
            s_heard_db = -120;
            continue;
        }
        failed = 0;
        s_heard_db = noise_db(power);
        if (audio_get_volume() != volume) {
            volume = audio_get_volume();
            noise_volume_set(&noise);
        }
        // Headphones over Bluetooth do not hear the room
        s_lift = audio_dac_silenced() ? 0 : noise_step(&noise, s_played, power, 0.1f);
        audio_set_lift(s_lift);
    }
}

bool mic_running(void)
{
    return s_running;
}

bool mic_follows_noise(void)
{
    return s_follow;
}

esp_err_t mic_set_follows_noise(bool on)
{
    s_follow = on;
    if (s_task) xTaskNotifyGive(s_task);
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "room_noise", on);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    return err;
}

esp_err_t mic_check(void)
{
    audio_stats_t st;
    audio_get_stats(&st);
    if (!s_task || s_check || audio_dac_silenced() || (st.state != AUDIO_IDLE && !st.paused)) return ESP_ERR_INVALID_STATE;
    s_result = LISTENING;
    s_check = true;
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

int mic_json(char *out, size_t size)
{
    static const char *const results[] = {"", "listening", "heard", "silent", "broken"};
    return snprintf(out, size, "\"mic\":{\"on\":%s,\"follow\":%s,\"room_db\":%.0f,\"lift_db\":%.1f,\"check\":\"%s\"},", s_running ? "true" : "false",
                    s_follow ? "true" : "false", s_running ? s_heard_db : -120.0f, s_lift, results[s_result]);
}

esp_err_t mic_start(void)
{
    uint8_t on = 0;
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "room_noise", &on);
        nvs_close(h);
    }
    s_follow = on;
    return xTaskCreatePinnedToCore(mic_task, "mic", 4096, NULL, 2, &s_task, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

#endif
