// The four RGB lights of the S31 board. White says that all is well, only what needs somebody has a colour, as on the display
// and in the apps:
//
//   network     white = in the Wi-Fi, breathing = looking for it, blue = the setup network is open, red = no Wi-Fi
//   source      white = playing, blue and breathing = a phone can be paired
//   power       white, red = the 5 V supply is too weak
//   microphone  on = the microphone is on. Like the power light, whose channels it shares
//
// The driver of ESP-IDF 6.1 has eight PWM channels: three each for network and source, two for power (red, and green with
// blue).

#include "leds.h"

#include "sdkconfig.h"

#if CONFIG_ARIA_RGB_LIGHTS

#include <math.h>
#include "bluetooth.h"
#include "display.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "mic.h"
#include "net.h"
#include "senses.h"
#include "soc/gpio_sig_map.h"

static const char *TAG = "lights";

#define FULL        1024
#define STEP_MS     20
#define OFFLINE_US  30000000LL           // no Wi-Fi for this long: red

// hardware/s31/design.py; on when the pin is low
enum { NET_R, NET_G, NET_B, SRC_R, SRC_G, SRC_B, POW_R, POW_GB, CHANNELS };
static const int PINS[CHANNELS] = {53, 52, 55, 51, 54, 50, 4, 3};
#define POWER_BLUE 2                     // on the same channel as the power light's green
static const int MIC[3] = {46, 44, 42};   // red, green, blue

typedef struct { float r, g, b; } color_t;
// Behind equal resistors green and blue look much brighter than red. A guess, to be set by eye on a real board.
static const color_t DARK = {0, 0, 0}, WHITE = {1, 0.55f, 0.45f}, RED = {1, 0, 0}, BLUE = {0, 0.1f, 1};

static volatile bool s_wifi, s_playing;

void leds_init(void)
{
    for (int i = 0; i < CHANNELS + 1 + 3; i++) {
        const int gpio = i < CHANNELS ? PINS[i] : i == CHANNELS ? POWER_BLUE : MIC[i - CHANNELS - 1];
        gpio_reset_pin(gpio);
        gpio_set_level(gpio, 1);
        gpio_set_direction(gpio, GPIO_MODE_OUTPUT);
    }
}

void leds_set_wifi(bool on)
{
    s_wifi = on;
}

void leds_set_playing(bool on)
{
    s_playing = on;
}

static void set(int channel, float level)
{
    static int last[CHANNELS];
    // Squared: the eye sees dark steps better than bright ones
    const int duty = (int)lroundf(level * level * FULL);
    if (duty == last[channel]) return;
    last[channel] = duty;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
}

static color_t scaled(color_t c, float by)
{
    return (color_t){c.r * by, c.g * by, c.b * by};
}

static void mic_light(bool on)
{
    static bool is;
    if (on == is) return;
    is = on;
    for (int i = 0; i < 3; i++) {
        if (on) esp_rom_gpio_connect_out_signal(MIC[i], LEDC0_LS_SIG_OUT_PAD_OUT0_IDX + (i ? POW_GB : POW_R), true, false);
        else esp_rom_gpio_connect_out_signal(MIC[i], SIG_GPIO_OUT_IDX, false, false);   // as set in leds_init(): dark
    }
}

static void lights_task(void *arg)
{
    color_t now[3] = {DARK, DARK, DARK};
    int64_t online = esp_timer_get_time();
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(STEP_MS));
        const int64_t us = esp_timer_get_time();
        if (s_wifi) online = us;
        const float breath = 0.55f + 0.45f * sinf(2 * (float)M_PI * (us % 3000000) / 3e6f);
        bool pairing = false;
#if CONFIG_ARIA_BLUETOOTH
        pairing = bluetooth_pairing();
#endif
        const color_t want[3] = {
            s_wifi ? scaled(WHITE, 0.4f) : net_setup_ap()[0] ? scaled(BLUE, breath) : us - online > OFFLINE_US ? RED : scaled(WHITE, 0.6f * breath),
            pairing ? scaled(BLUE, breath) : s_playing ? scaled(WHITE, 0.7f) : DARK,
            senses_supply_low() ? RED : scaled(WHITE, 0.4f),
        };
        // As bright as the display; a square root, since set() squares
        const float all = sqrtf(display_get_brightness() / 100.0f);
        for (int i = 0; i < 3; i++) {    // glides within a third of a second
            now[i].r += (want[i].r * all - now[i].r) * 0.15f;
            now[i].g += (want[i].g * all - now[i].g) * 0.15f;
            now[i].b += (want[i].b * all - now[i].b) * 0.15f;
        }
#if CONFIG_ARIA_MIC
        mic_light(mic_running());
#endif
        set(NET_R, now[0].r);
        set(NET_G, now[0].g);
        set(NET_B, now[0].b);
        set(SRC_R, now[1].r);
        set(SRC_G, now[1].g);
        set(SRC_B, now[1].b);
        set(POW_R, now[2].r);
        set(POW_GB, now[2].g);
    }
}

void leds_start(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .timer_num = LEDC_TIMER_0, .duty_resolution = LEDC_TIMER_10_BIT,
        .freq_hz = 78125,                // far above hearing: a slower one gets into the line-in through the supply
        .clk_cfg = LEDC_AUTO_CLK,
    };
    esp_err_t err = ledc_timer_config(&timer);
    for (int i = 0; i < CHANNELS && err == ESP_OK; i++) {
        const ledc_channel_config_t channel = {
            .gpio_num = PINS[i], .speed_mode = LEDC_LOW_SPEED_MODE, .channel = i, .timer_sel = LEDC_TIMER_0, .duty = 0, .flags.output_invert = true,
        };
        err = ledc_channel_config(&channel);
    }
    if (err == ESP_OK) {
        esp_rom_gpio_connect_out_signal(POWER_BLUE, LEDC0_LS_SIG_OUT_PAD_OUT0_IDX + POW_GB, true, false);
        if (xTaskCreatePinnedToCoreWithCaps(lights_task, "lights", 3072, NULL, 1, NULL, 0, MALLOC_CAP_SPIRAM) == pdPASS) return;
    }
    ESP_LOGE(TAG, "do not start: %s", esp_err_to_name(err));
}

#endif
