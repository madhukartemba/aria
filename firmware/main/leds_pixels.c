// Three NeoPixels (WS2812B) behind the front of the case for hardware/s3-modules, on the pin of the former white LED. As on
// the S31 board (leds_rgb.c), white says that all is well, only what needs somebody has a colour. From left to right:
//
//   network     white = in the Wi-Fi, breathing = looking for it, blue = the setup network is open, red = no Wi-Fi
//   source      white = playing
//   Bluetooth   white = a phone or headphones are connected, blue and breathing = a phone can be paired
//
// The data goes in at the right end of the strip, so the first pixel is the right one.

#include "leds.h"

#include "sdkconfig.h"

#if CONFIG_ARIA_PIXELS

#include <math.h>
#include <string.h>
#include "bluetooth.h"
#include "display.h"
#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "net.h"
#include "soc/soc_caps.h"

static const char *TAG = "lights";

#define STEP_MS     20
#define OFFLINE_US  30000000LL           // no Wi-Fi for this long: red
#define PIXELS      3
#define SYMBOLS     (PIXELS * 24)
#define PEAK        120                  // of 255: they are very bright, and three at 255 would take 0.18 A

typedef struct { float r, g, b; } color_t;
// A guess, to be set by eye on a real board
static const color_t DARK = {0, 0, 0}, WHITE = {1, 0.9f, 0.8f}, RED = {1, 0, 0}, BLUE = {0, 0.1f, 1};

static volatile bool s_wifi, s_playing;
static rmt_channel_handle_t s_channel;
static rmt_encoder_handle_t s_encoder;

static void show(const uint8_t (*rgb)[3])          // from left to right
{
    static rmt_symbol_word_t symbols[SYMBOLS];
    static uint8_t last[PIXELS][3];
    static bool sent;
    if (!s_channel || (sent && !memcmp(last, rgb, sizeof(last)))) return;
    if (rmt_tx_wait_all_done(s_channel, 10) != ESP_OK) return;
    rmt_symbol_word_t *s = symbols;
    for (int i = PIXELS - 1; i >= 0; i--) {
        const uint32_t grb = rgb[i][1] << 16 | rgb[i][0] << 8 | rgb[i][2];
        for (int bit = 23; bit >= 0; bit--) {      // in 0.1 us: 1 is long and short, 0 short and long
            const bool one = grb >> bit & 1;
            *s++ = (rmt_symbol_word_t){.level0 = 1, .duration0 = one ? 8 : 3, .level1 = 0, .duration1 = one ? 4 : 9};
        }
    }
    const rmt_transmit_config_t cfg = {.loop_count = 0};      // low afterwards, which makes them show it
    if (rmt_transmit(s_channel, s_encoder, symbols, sizeof(symbols), &cfg) != ESP_OK) return;
    memcpy(last, rgb, sizeof(last));
    sent = true;
}

void leds_init(void)
{
    if (CONFIG_ARIA_LED_WIFI_GPIO >= 0) {          // the S3-PRO's own light would only shine through the USB ports
        gpio_reset_pin(CONFIG_ARIA_LED_WIFI_GPIO);
        gpio_set_direction(CONFIG_ARIA_LED_WIFI_GPIO, GPIO_MODE_OUTPUT);
        gpio_set_level(CONFIG_ARIA_LED_WIFI_GPIO, 0);
    }
    const rmt_tx_channel_config_t channel = {
        .gpio_num = CONFIG_ARIA_LED_PLAY_GPIO, .clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = 10000000,
        .mem_block_symbols = 2 * SOC_RMT_MEM_WORDS_PER_CHANNEL,       // room for all three, so no interrupt can come too late
        .trans_queue_depth = 1,
    };
    const rmt_copy_encoder_config_t copy = {};
    esp_err_t err = rmt_new_tx_channel(&channel, &s_channel);
    if (err == ESP_OK) err = rmt_new_copy_encoder(&copy, &s_encoder);
    if (err == ESP_OK) err = rmt_enable(s_channel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "do not start: %s", esp_err_to_name(err));
        s_channel = NULL;
        return;
    }
    show((const uint8_t[PIXELS][3]){});            // they keep their colours through a restart
}

void leds_set_wifi(bool on)
{
    s_wifi = on;
}

void leds_set_playing(bool on)
{
    s_playing = on;
}

static color_t scaled(color_t c, float by)
{
    return (color_t){c.r * by, c.g * by, c.b * by};
}

static uint8_t level(float v)
{
    // Squared: the eye sees dark steps better than bright ones. What should be lit stays lit in a dark room
    return v < 0.02f ? 0 : (uint8_t)fmaxf(1, lroundf(v * v * PEAK));
}

static void lights_task(void *arg)
{
    color_t now[PIXELS] = {DARK, DARK, DARK};
    int64_t online = esp_timer_get_time();
    TickType_t wake = xTaskGetTickCount();
    bool pairing = false, connected = false;
    for (unsigned step = 0;; step++) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(STEP_MS));
        const int64_t us = esp_timer_get_time();
        if (s_wifi) online = us;
        const float breath = 0.55f + 0.45f * sinf(2 * (float)M_PI * (us % 3000000) / 3e6f);
#if CONFIG_ARIA_BLUETOOTH
        if (step % 25 == 0) {                      // twice a second will do
            char name[8];
            pairing = bluetooth_there() && bluetooth_pairing();
            bluetooth_device(name, sizeof(name));
            connected = bluetooth_there() && name[0];
        }
#endif
        const color_t want[PIXELS] = {
            s_wifi ? scaled(WHITE, 0.4f) : net_setup_ap()[0] ? scaled(BLUE, breath) : us - online > OFFLINE_US ? RED : scaled(WHITE, 0.6f * breath),
            s_playing ? scaled(WHITE, 0.7f) : DARK,
            pairing ? scaled(BLUE, breath) : connected ? scaled(WHITE, 0.4f) : DARK,
        };
        // As bright as the display; a square root, since level() squares
        const float all = sqrtf(display_get_brightness() / 100.0f);
        uint8_t rgb[PIXELS][3];
        for (int i = 0; i < PIXELS; i++) {         // glides within a third of a second
            now[i].r += (want[i].r * all - now[i].r) * 0.15f;
            now[i].g += (want[i].g * all - now[i].g) * 0.15f;
            now[i].b += (want[i].b * all - now[i].b) * 0.15f;
            rgb[i][0] = level(now[i].r);
            rgb[i][1] = level(now[i].g);
            rgb[i][2] = level(now[i].b);
        }
        show(rgb);
    }
}

void leds_start(void)
{
    if (!s_channel) return;
    if (xTaskCreatePinnedToCoreWithCaps(lights_task, "lights", 3072, NULL, 1, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) ESP_LOGE(TAG, "no memory");
}

#endif
