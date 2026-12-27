#include "senses.h"

#include <math.h>
#include <stdio.h>
#include "ambient.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "i2c_bus.h"
#include "nvs.h"
#include "sdkconfig.h"
#if CONFIG_ARIA_PLUGS
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#endif

static const char *TAG = "senses";

#define STEP_MS     100
// Two kinds of light sensor. Both go far beyond what a room ever has.
#define VEML7700    0x10
#define VEML_LUX    0.0672f      // per count: gain 1, 100 ms
#define BH1750      0x23         // on a GY-302 board, its ADDR pin to GND
#define BH_TIME     254          // of 69 as usual: the longest, since little light gets through the hole in the case. 0.45 s
#define BH_LUX      (69.0f / BH_TIME / 1.2f / 2)      // per count, in its finer mode

static ambient_curve_t s_curve;           // with s_lock
static ambient_t s_shown;                 // with s_lock
static volatile float s_percent, s_lux;   // brightness by the light in the room
static volatile bool s_chosen;            // the owner is moving the slider
static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_learn_timer;
static volatile bool s_auto = true, s_has_light;
static i2c_master_dev_handle_t s_sensor;
static uint8_t s_kind;                    // its address
static int64_t s_ready_at;

static bool light_start(void)
{
    s_kind = i2c_bus_has(VEML7700) ? VEML7700 : i2c_bus_has(BH1750) ? BH1750 : 0;
    if (!s_kind) return false;
    const i2c_device_config_t dev = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = s_kind, .scl_speed_hz = 400000};
    if (i2c_master_bus_add_device(i2c_bus_get(), &dev, &s_sensor) != ESP_OK) return false;
    if (s_kind == VEML7700) {
        const uint8_t on[] = {0, 0, 0};   // gain 1, 100 ms, on
        if (i2c_master_transmit(s_sensor, on, sizeof(on), 50) != ESP_OK) return false;
    } else {                              // on, the time in two parts, measure all the time in the finer mode
        const uint8_t commands[] = {0x01, 0x40 | BH_TIME >> 5, 0x60 | (BH_TIME & 31), 0x11};
        for (int i = 0; i < 4; i++) {
            if (i2c_master_transmit(s_sensor, &commands[i], 1, 50) != ESP_OK) return false;
        }
        s_ready_at = esp_timer_get_time() + 700000;
    }
    ESP_LOGI(TAG, "light sensor %s", s_kind == BH1750 ? "BH1750" : "VEML7700");
    return true;
}

#define SHARE       (CONFIG_ARIA_LIGHT_SHARE / 100.0f)       // of the light the first curve expects, what this case lets in

static bool read_lux(float *lux)
{
    uint8_t v[2];
    if (s_kind == BH1750) {
        if (esp_timer_get_time() < s_ready_at) return false;   // nothing measured yet, which would look like darkness
        if (i2c_master_receive(s_sensor, v, 2, 50) != ESP_OK) return false;
        *lux = (v[0] << 8 | v[1]) * BH_LUX;
        return true;
    }
    const uint8_t reg = 4;
    if (i2c_master_transmit_receive(s_sensor, &reg, 1, v, 2, 50) != ESP_OK) return false;
    *lux = (v[0] | v[1] << 8) * VEML_LUX;
    return true;
}

static void light_step(float dt)
{
    float lux;
    if (!read_lux(&lux)) return;          // the next one will do
    s_lux = ambient_smooth(s_lux, lux / SHARE, (s_kind == BH1750 ? BH_LUX : VEML_LUX) / SHARE, dt);
    if (s_chosen) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_percent = ambient_step(&s_shown, ambient_brightness(&s_curve, s_lux), dt);
    xSemaphoreGive(s_lock);
}

static void save_curve(void)              // not on the senses task, whose stack is in PSRAM
{
    nvs_handle_t h;
    if (nvs_open("device", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "bright_curve", &s_curve, sizeof(s_curve)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static void learn(void *arg)              // the slider has been still for a while: that is what was wanted
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ambient_learn(&s_curve, s_lux, s_percent);
    s_shown = (ambient_t){.now = s_percent};
    xSemaphoreGive(s_lock);
    s_chosen = false;
    save_curve();
    ESP_LOGI(TAG, "learned: %.0f %% at %.1f lux", s_percent, s_lux);
}

#if CONFIG_ARIA_PLUGS
// The switches in the sockets: high with a plug in it, by the chip's own pull-up.
static struct {
    const int gpio;
    int count;                            // readings in a row that differ from `in`
    volatile bool in;
} s_plug[] = {{.gpio = CONFIG_ARIA_PLUG_IN_GPIO}, {.gpio = CONFIG_ARIA_PLUG_OUT_GPIO}};
static volatile bool s_plugs_known;
static volatile float s_volts, s_cc;      // 0 = not measured
static adc_oneshot_unit_handle_t s_adc;

static void plugs_start(void)
{
    for (int i = 0; i < 2; i++) {
        gpio_reset_pin(s_plug[i].gpio);   // an input with pull-up
        gpio_set_direction(s_plug[i].gpio, GPIO_MODE_INPUT);
        gpio_set_pull_mode(s_plug[i].gpio, GPIO_PULLUP_ONLY);
    }
    const adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    if (adc_oneshot_new_unit(&unit, &s_adc) != ESP_OK) {
        ESP_LOGE(TAG, "no voltages");
        s_adc = NULL;
    }
}

static void plugs_step(void)
{
    for (int i = 0; i < 2; i++) {
        const bool in = gpio_get_level(s_plug[i].gpio);
        s_plug[i].count = in != s_plug[i].in ? s_plug[i].count + 1 : 0;
        if (s_plug[i].count < 4) continue;   // 0.4 s: a plug goes over the contacts, and line-out charges 2.2 uF
        s_plug[i].in = in;
        s_plug[i].count = 0;
        ESP_LOGI(TAG, "line-%s: %s", i ? "out" : "in", in ? "plug" : "no plug");
    }
}

// The converter counts from -2 to 2 V, half of its pins the other way round. ESP-IDF 6.1 has no calibration for it yet: a few per cent off.
static float volts(int gpio)
{
    adc_unit_t unit;
    adc_channel_t channel;
    int raw, sum = 0;
    const adc_oneshot_chan_cfg_t cfg = {.atten = ADC_ATTEN_DB_0, .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (!s_adc || adc_oneshot_io_to_channel(gpio, &unit, &channel) != ESP_OK || unit != ADC_UNIT_1 ||
        adc_oneshot_config_channel(s_adc, channel, &cfg) != ESP_OK) return 0;
    for (int i = 0; i < 8; i++) {
        if (adc_oneshot_read(s_adc, channel, &raw) != ESP_OK) return 0;
        sum += raw;
    }
    return fabsf(sum / 8.0f - 2196) / 1098;
}

static void supply_step(void)
{
    s_volts = volts(CONFIG_ARIA_SUPPLY_GPIO) * 3.2f;      // 22 and 10 kohm
    s_cc = fmaxf(volts(CONFIG_ARIA_CC1_GPIO), volts(CONFIG_ARIA_CC2_GPIO));
}

static int offered_ma(void)               // USB-C: what the voltage at the plug's CC contact says; 0 = no USB-C source
{
    return s_cc > 1.23f ? 3000 : s_cc > 0.66f ? 1500 : s_cc > 0.2f ? 500 : 0;
}
#endif

static void senses_task(void *arg)
{
#if CONFIG_ARIA_PLUGS
    plugs_start();
#endif
    TickType_t wake = xTaskGetTickCount();
    for (int n = 0;; n++) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(STEP_MS));
        if (s_has_light) light_step(STEP_MS / 1000.0f);
#if CONFIG_ARIA_PLUGS
        plugs_step();
        if (n == 10) s_plugs_known = true;
        if (n % 20 == 0) supply_step();
#endif
    }
}

esp_err_t senses_start(void)
{
    uint8_t on = 1;
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "auto_bright", &on);
        size_t size = sizeof(s_curve);
        if (nvs_get_blob(h, "bright_curve", &s_curve, &size) != ESP_OK || size != sizeof(s_curve)) s_curve.at[0] = 0;
        nvs_close(h);
    }
    if (!ambient_valid(&s_curve)) ambient_default(&s_curve);
    s_auto = on;
    s_lock = xSemaphoreCreateMutex();
    const esp_timer_create_args_t timer = {.callback = learn, .name = "brightness"};
    if (!s_lock || esp_timer_create(&timer, &s_learn_timer) != ESP_OK) return ESP_ERR_NO_MEM;
    s_has_light = light_start();
#if !CONFIG_ARIA_PLUGS
    if (!s_has_light) return ESP_OK;
#endif
    if (xTaskCreatePinnedToCoreWithCaps(senses_task, "senses", 3072, NULL, 2, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool senses_has_light(void)
{
    return s_has_light;
}

int senses_brightness(int fixed)
{
    const int percent = s_percent + 0.5f;
    return s_has_light && s_auto && percent > 0 ? percent : fixed;
}

bool senses_learn_brightness(int percent)
{
    if (!s_has_light || !s_auto) return false;
    s_chosen = true;
    s_percent = percent;
    esp_timer_stop(s_learn_timer);
    esp_timer_start_once(s_learn_timer, 2000000);
    return true;
}

void senses_forget_brightness(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ambient_default(&s_curve);
    xSemaphoreGive(s_lock);
    save_curve();
}

bool senses_auto_brightness(void)
{
    return s_auto;
}

esp_err_t senses_set_auto_brightness(bool on)
{
    s_auto = on;
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "auto_bright", on);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    return err;
}

bool senses_line_in_empty(void)
{
#if CONFIG_ARIA_PLUGS
    return s_plugs_known && !s_plug[0].in;
#else
    return false;
#endif
}

bool senses_supply_low(void)
{
#if CONFIG_ARIA_PLUGS
    return s_volts > 1 && s_volts < 4.3f;   // line-in needs 4.4 at the chip, the measurement is a few per cent off
#else
    return false;
#endif
}

int senses_json(char *out, size_t size)
{
    int n = 0;
    out[0] = '\0';
    if (s_has_light) {
        ambient_curve_t untouched;
        ambient_default(&untouched);
        n = snprintf(out, size, "\"light\":{\"lux\":%.1f,\"auto\":%s,\"learned\":%s},", s_lux, s_auto ? "true" : "false",
                     memcmp(&untouched, &s_curve, sizeof(untouched)) ? "true" : "false");
    }
#if CONFIG_ARIA_PLUGS
    if (n < (int)size) {
        n += snprintf(out + n, size - n, "\"plugs\":{\"line_in\":%s,\"line_out\":%s},\"supply\":{\"volts\":%.2f,\"offers_ma\":%d},",
                      s_plug[0].in ? "true" : "false", s_plug[1].in ? "true" : "false", s_volts, offered_ma());
    }
#endif
    return n;
}
