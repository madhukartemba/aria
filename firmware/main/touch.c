// Touch controls. A task reads the six pads 500 times a second and lets touch_gesture.c make sense of them; controls.c does
// what they ask for.

#include "touch.h"
#include "sdkconfig.h"

#if CONFIG_ARIA_TOUCH

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "audio.h"
#include "controls.h"
#include "display.h"
#include "driver/touch_sens.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "nvs.h"
#include "touch_gesture.h"

#define SAMPLE_MS   10         // = PAD_READINGS * READ_MS
#define READ_MS     (SAMPLE_MS / PAD_READINGS)
#define VOLUME_STEP 5          // per swipe; a slide changes 1 per millimetre

static const char *TAG = "touch";

// In the order of touch_gesture.h, seen from the front: the row from left to right, back, front. (TOUCH 4, 3, 2, 1, 6, 5 on
// the boards, whose drawings have the front edge on top.)
#if CONFIG_IDF_TARGET_ESP32S31
static const int PINS[TOUCH_PADS] = {10, 8, 13, 12, 9, 11};
#define CHANNEL(gpio) ((gpio) - 6)
#define READING TOUCH_CHAN_DATA_TYPE_SMOOTH      // the raw one: its filter is off
#else
static const int PINS[TOUCH_PADS] = {8, 7, 2, 1, 14, 3};
#define CHANNEL(gpio) (gpio)
#define READING TOUCH_CHAN_DATA_TYPE_RAW
#endif

static touch_sensor_handle_t s_sensor;
static touch_channel_handle_t s_channel[TOUCH_PADS];
static volatile bool s_on, s_dry;
static pad_t s_pad[TOUCH_PADS];
static float s_strength[TOUCH_PADS];
static gesture_state_t s_state;
static volatile gesture_t s_last;
static volatile uint32_t s_count;

static void act(gesture_t g, float mm)
{
    static float rest;         // part of a volume step left over from the last slide
    switch (g) {
    case GESTURE_TAP:   controls_act(TRANSPORT_PLAYPAUSE); break;
    case GESTURE_LEFT:  controls_act(TRANSPORT_PREV); break;
    case GESTURE_RIGHT: controls_act(TRANSPORT_NEXT); break;
    case GESTURE_UP:    controls_volume(VOLUME_STEP); break;
    case GESTURE_DOWN:  controls_volume(-VOLUME_STEP); break;
    case GESTURE_HOLD:
        rest = 0;
        display_show_volume();
        break;
    case GESTURE_SLIDE: {
        rest += mm;
        const int by = (int)rest;
        rest -= by;
        if (by) controls_volume(by);
        break;
    }
    default: break;
    }
}

static void touch_task(void *arg)
{
    TickType_t wake = xTaskGetTickCount();
    bool clocks = false;
    for (int turn = 0;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(READ_MS));
        if (!s_on) {
            vTaskDelay(pdMS_TO_TICKS(200));
            wake = xTaskGetTickCount();
            memset(s_pad, 0, sizeof(s_pad));   // learn the resting levels anew
            memset(&s_state, 0, sizeof(s_state));
            continue;
        }
        for (int i = 0; i < TOUCH_PADS; i++) {
            uint32_t raw[TOUCH_SAMPLE_CFG_NUM] = {0};
            if (touch_channel_read_data(s_channel[i], READING, raw) == ESP_OK) pad_add(&s_pad[i], raw[0]);
        }
        if (++turn < PAD_READINGS) continue;
        turn = 0;
        if (clocks != audio_clocks_running()) {      // they shift the readings of the pins nearby
            clocks = !clocks;
            for (int i = 0; i < TOUCH_PADS; i++) pad_relearn(&s_pad[i]);
        }
        uint32_t now = esp_timer_get_time() / 1000;
        for (int i = 0; i < TOUCH_PADS; i++) {
            s_strength[i] = pad_feed(&s_pad[i], CONFIG_ARIA_TOUCH_MIN_CHANGE / 10000.0f, s_state.down, now);
        }
        float mm;
        const gesture_t g = gesture_feed(&s_state, s_strength, now, &mm);
        if (g != GESTURE_NONE) {
            s_last = g;
            s_count++;
            if (g != GESTURE_SLIDE) ESP_LOGI(TAG, "%s", gesture_name(g));
            if (!s_dry) act(g, mm);
        }
    }
}

static esp_err_t hardware_start(void)
{
#if CONFIG_IDF_TARGET_ESP32S31
    // One of the sensor's three frequencies, the first of Espressif's example. Not tried on a board yet: which one is the
    // quietest beside the audio lines, and how many charges fit into READ_MS for six pads, has to be measured.
    touch_sensor_sample_config_t sample[] = {TOUCH_SENSOR_V3_DEFAULT_SAMPLE_CONFIG2(3, 29, 8, 3)};
    touch_sensor_config_t cfg = TOUCH_SENSOR_DEFAULT_BASIC_CONFIG(1, sample);
    const touch_channel_config_t channel = {.active_thresh = {0x7fff}};   // the comparison is ours, not the hardware's
#else
    touch_sensor_sample_config_t sample[TOUCH_SAMPLE_CFG_NUM] = {
        // 150 charges per reading: 340 rounds a second. Longer is steadier in silence, but leaves the filter too few readings
        // to sort out interference (with 500 seven times worse beside the display's lines).
        TOUCH_SENSOR_V2_DEFAULT_SAMPLE_CONFIG(150, TOUCH_VOLT_LIM_L_0V5, TOUCH_VOLT_LIM_H_2V2),
    };
    touch_sensor_config_t cfg = TOUCH_SENSOR_DEFAULT_BASIC_CONFIG(TOUCH_SAMPLE_CFG_NUM, sample);
    const touch_channel_config_t channel = {
        .active_thresh = {0x7fff},             // the comparison is ours, not the hardware's
        .charge_speed = TOUCH_CHARGE_SPEED_7,
        .init_charge_volt = TOUCH_INIT_CHARGE_VOLT_DEFAULT,
    };
#endif
    ESP_RETURN_ON_ERROR(touch_sensor_new_controller(&cfg, &s_sensor), TAG, "controller");
    for (int i = 0; i < TOUCH_PADS; i++) {
        ESP_RETURN_ON_ERROR(touch_sensor_new_channel(s_sensor, CHANNEL(PINS[i]), &channel, &s_channel[i]), TAG, "GPIO %d", PINS[i]);
    }
    touch_sensor_filter_config_t filter = TOUCH_SENSOR_DEFAULT_FILTER_CONFIG();
#if CONFIG_IDF_TARGET_ESP32S31
    filter.data.smooth_filter = TOUCH_SMOOTH_NO_FILTER;
#endif
    ESP_RETURN_ON_ERROR(touch_sensor_config_filter(s_sensor, &filter), TAG, "filter");
    ESP_RETURN_ON_ERROR(touch_sensor_enable(s_sensor), TAG, "enable");
    return touch_sensor_start_continuous_scanning(s_sensor);
}

static esp_err_t turn_on(void)
{
    static bool started;
    if (!started) {
        ESP_RETURN_ON_ERROR(hardware_start(), TAG, "touch sensor");
        started = true;
        if (xTaskCreatePinnedToCoreWithCaps(touch_task, "touch", 4096, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) return ESP_ERR_NO_MEM;
    }
    s_on = true;
    ESP_LOGI(TAG, "on");
    return ESP_OK;
}

esp_err_t touch_start(void)
{
    uint8_t on = 0;
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "touch", &on);
        nvs_close(h);
    }
    return on ? turn_on() : ESP_OK;
}

bool touch_enabled(void)
{
    return s_on;
}

esp_err_t touch_set_enabled(bool on)
{
    if (on) ESP_RETURN_ON_ERROR(turn_on(), TAG, "start");
    s_on = on;
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "touch", on);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    return err;
}

void touch_set_dry(bool dry)
{
    s_dry = dry;
}

int touch_status_json(char *out, size_t size)
{
    int n = snprintf(out, size, "{\"on\":%s,\"dry\":%s,\"down\":%s,\"x\":%.1f,\"y\":%.1f,\"gesture\":\"%s\",\"count\":%lu,\"pads\":[", s_on ? "true" : "false",
                     s_dry ? "true" : "false",
                     s_state.down ? "true" : "false", s_state.x, s_state.y, gesture_name(s_last), (unsigned long)s_count);
    for (int i = 0; i < TOUCH_PADS && n < (int)size; i++) {
        const pad_t *p = &s_pad[i];
        n += snprintf(out + n, size - n, "%s{\"gpio\":%d,\"x\":%.1f,\"y\":%.1f,\"value\":%.0f,\"base\":%.0f,\"noise\":%.1f,\"threshold\":%.0f,\"strength\":%.2f}", i ? "," : "",
                      PINS[i], PAD_X[i], PAD_Y[i], p->value, p->base, p->noise, pad_threshold(p, CONFIG_ARIA_TOUCH_MIN_CHANGE / 10000.0f), s_strength[i]);
    }
    if (n < (int)size) n += snprintf(out + n, size - n, "]}");
    return n;
}

#endif
