// Does an ordinary red LED drive an optical audio cable (TOSLINK)? For the optical output of hardware/s31, tried on the S3:
//
//   3.3 V -- LED (long leg here) -- 100 ohm -- GPIO 17, the LED's tip straight into the cable, the other end in a receiver
//
// Plays the chime, then one beep at 44.1 kHz, two at 48, three at 96, over and over. Before that it reads its own pin
// back and decodes it: if that is right and the receiver stays silent, it is the light, not the signal.
//
// It takes the place of Aria's firmware only until the next restart, see app_main(), or for half an hour.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/rmt_rx.h"
#include "esp_ota_ops.h"
#include "esp_rom_gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/gpio_sig_map.h"
#include "spdif.h"

#define PIN      17
#define ONBOARD  40              // the orange LED of the S3-PRO gets the same: dimmer and not quite red, but there
#define TICK_HZ  80000000
#define BLOCK    192             // frames
#define CHECKED  16              // of them, read back

extern const int16_t chime[] asm("_binary_chime_raw_start");
extern const int16_t chime_end[] asm("_binary_chime_raw_end");

static i2s_chan_handle_t s_tx;
static spdif_t s_enc;
static uint32_t s_out[BLOCK * 4];

static void start(int rate)
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    chan.dma_desc_num = 8;
    chan.dma_frame_num = 2 * BLOCK;
    ESP_ERROR_CHECK(i2s_new_channel(&chan, &s_tx, NULL));
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(2 * rate),
        .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = I2S_GPIO_UNUSED, .ws = I2S_GPIO_UNUSED, .dout = PIN, .din = I2S_GPIO_UNUSED},
    };
    cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_128;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &cfg));
    gpio_set_drive_capability(PIN, GPIO_DRIVE_CAP_3);
    gpio_input_enable(PIN);
    gpio_set_direction(ONBOARD, GPIO_MODE_OUTPUT);
    gpio_set_drive_capability(ONBOARD, GPIO_DRIVE_CAP_3);
    esp_rom_gpio_connect_out_signal(ONBOARD, I2S1O_SD_OUT_IDX, false, false);
    spdif_init(&s_enc, rate);
}

static void stop(void)
{
    i2s_channel_disable(s_tx);
    i2s_del_channel(s_tx);
}

// ---- reading the pin back ----

static rmt_channel_handle_t s_rx;
static rmt_symbol_word_t s_edges[1536];
static volatile size_t s_edge_count;

static bool IRAM_ATTR on_edges(rmt_channel_handle_t ch, const rmt_rx_done_event_data_t *ev, void *ctx)
{
    s_edge_count = ev->num_symbols;
    return false;
}

static int32_t pattern(int i) { return (int32_t)((uint32_t)(i + 1) * 0x9e3779b1u); }

static void check(int rate)
{
    static uint8_t cell[2 * 4096 * 3];
    start(rate);
    memset(s_out, 0, sizeof(s_out));
    for (int f = 0; f < CHECKED; f++) spdif_frame(&s_enc, pattern(2 * f), pattern(2 * f + 1), s_out + 4 * f);
    size_t n;
    i2s_channel_preload_data(s_tx, s_out, sizeof(s_out), &n);
    s_edge_count = 0;
    const rmt_receive_config_t rc = {.signal_range_min_ns = 0, .signal_range_max_ns = 20000};
    ESP_ERROR_CHECK(rmt_receive(s_rx, s_edges, sizeof(s_edges), &rc));
    i2s_channel_enable(s_tx);
    vTaskDelay(pdMS_TO_TICKS(30));       // the block, then silence: that ends the recording
    stop();
    // Durations to half bits
    double unit = (double)TICK_HZ / (128.0 * rate), worst = 0, sum = 0;
    int cells = 0, odd = 0, count = 0, far = 0, where = 0;
    for (size_t i = 0; i < 2 * s_edge_count && cells < (int)sizeof(cell) - 4; i++) {
        int t = i & 1 ? s_edges[i / 2].duration1 : s_edges[i / 2].duration0, l = i & 1 ? s_edges[i / 2].level1 : s_edges[i / 2].level0;
        int k = (int)lround(t / unit);
        if (!t || k > 8) break;
        if (k < 1 || k > 3) odd++;
        double off = fabs(t - k * unit) * 1e9 / TICK_HZ;
        if (i) {                         // the first one begins before the clock runs evenly
            sum += off * off;
            count++;
            if (off > 25) far++;
            if (off > worst) worst = off, where = i;
        }
        while (k--) cell[cells++] = l;
    }
    // Halves of frames, against what was sent
    int right = 0, wrong = 0;
    for (int at = 1; at + 64 <= cells;) {
        int pre = 0;
        for (int i = 0; i < 8; i++) pre = pre << 1 | cell[at + i];
        if (cell[at - 1]) pre ^= 0xff;
        if (pre != 0xe8 && pre != 0xe2 && pre != 0xe4) {
            at++;
            continue;
        }
        uint32_t v = 0;
        for (int b = 0; b < 24; b++) v |= (uint32_t)(cell[at + 8 + 2 * b] != cell[at + 9 + 2 * b]) << b;
        bool known = false;
        for (int i = pre == 0xe4; i < 2 * CHECKED && !known; i += 2) known = v == (uint32_t)pattern(i) >> 8;
        known ? right++ : wrong++;
        at += 64;
    }
    printf("CHECK %d Hz: %u edges, %d of 32 half frames right, %d wrong, %d odd lengths, a half bit is %.0f ns; off by %.1f ns rms, %d by more than 25, at most %.0f (edge %d)\n",
           rate, (unsigned)(2 * s_edge_count), right, wrong, odd, 1e9 / (128.0 * rate), sqrt(sum / (count + 1e-9)), far, worst, where);
}

// ---- sound ----

static void play(int rate, int beeps)
{
    start(rate);
    i2s_channel_enable(s_tx);
    size_t frames = (chime_end - chime) / 2, n;
    int64_t len = (int64_t)frames * rate / 44100, pause = rate / 4, beep = rate / 8, total = len + pause + beeps * 2 * beep + rate;
    for (int64_t at = 0; at < total;) {
        for (int i = 0; i < BLOCK; i++, at++) {
            float l = 0, r = 0;
            int64_t b = at - len - pause;
            if (at < len) {
                double p = (double)at * 44100 / rate;
                size_t k = (size_t)p;
                float x = p - k;
                if (k + 1 < frames) {
                    l = (chime[2 * k] * (1 - x) + chime[2 * k + 2] * x) / 32768;
                    r = (chime[2 * k + 1] * (1 - x) + chime[2 * k + 3] * x) / 32768;
                }
            } else if (b >= 0 && b < beeps * 2 * beep && b / beep % 2 == 0) {
                float e = (float)(b % beep) / beep;
                l = r = .05f * sinf(2 * (float)M_PI * 880 * (b % beep) / rate) * (e < .1f ? e * 10 : e > .9f ? (1 - e) * 10 : 1);
            }
            spdif_frame(&s_enc, (int32_t)(l * 2147483000.f), (int32_t)(r * 2147483000.f), s_out + 4 * i);
        }
        i2s_channel_write(s_tx, s_out, sizeof(s_out), &n, 1000);
    }
    stop();
}

void app_main(void)
{
    // First of all, the way back
    const esp_partition_t *aria = esp_ota_get_next_update_partition(NULL);
    esp_err_t err = aria ? esp_ota_set_boot_partition(aria) : ESP_ERR_NOT_FOUND;
    printf("next start: %s (%s)\n", aria ? aria->label : "?", esp_err_to_name(err));

    const rmt_rx_channel_config_t rx = {
        .gpio_num = PIN, .clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = TICK_HZ, .mem_block_symbols = 2048, .flags.with_dma = true,
    };
    ESP_ERROR_CHECK(rmt_new_rx_channel(&rx, &s_rx));
    const rmt_rx_event_callbacks_t cbs = {.on_recv_done = on_edges};
    ESP_ERROR_CHECK(rmt_rx_register_event_callbacks(s_rx, &cbs, NULL));
    ESP_ERROR_CHECK(rmt_enable(s_rx));
    static const int rates[] = {44100, 48000, 96000};
    for (int i = 0; i < 3; i++) check(rates[i]);
    rmt_disable(s_rx);
    rmt_del_channel(s_rx);

    while (esp_timer_get_time() < 1800 * 1000000LL) {
        for (int i = 0; i < 3; i++) {
            printf("playing at %d Hz\n", rates[i]);
            play(rates[i], i + 1);
        }
    }
    esp_restart();
}
