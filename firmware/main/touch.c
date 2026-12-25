// Touch controls. A task reads the six pads 500 times a second and lets touch_gesture.c make sense of them; a second one
// carries out the commands, which may take seconds when a sender does not answer.

#include "touch.h"
#include "sdkconfig.h"

#if CONFIG_ARIA_TOUCH

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "audio.h"
#include "display.h"
#include "driver/touch_sens.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "touch_gesture.h"
#include "transport.h"

#define SAMPLE_MS   10         // = PAD_READINGS * READ_MS
#define READ_MS     (SAMPLE_MS / PAD_READINGS)
#define VOLUME_STEP 5          // per swipe; a slide changes 1 per millimetre

static const char *TAG = "touch";

// In the order of touch_gesture.h, seen from the front: the row from left to right, back, front. (TOUCH 4, 3, 2, 1, 6, 5 on
// the board, whose drawing has the front edge on top.) On the ESP32-S3 the touch channel is the GPIO's number.
static const int PINS[TOUCH_PADS] = {8, 7, 2, 1, 14, 3};

static touch_sensor_handle_t s_sensor;
static touch_channel_handle_t s_channel[TOUCH_PADS];
static QueueHandle_t s_commands;
static volatile bool s_on, s_dry;
static pad_t s_pad[TOUCH_PADS];
static float s_strength[TOUCH_PADS];
static gesture_state_t s_state;
static volatile gesture_t s_last;
static volatile uint32_t s_count;

typedef struct {
    gesture_t gesture;
    float mm;
} command_t;

static void change_volume(int by)
{
    int v = audio_get_volume() + by;
    if (by > 0 && audio_get_mute()) audio_set_mute(false);
    audio_set_volume(v < 0 ? 0 : v > 100 ? 100 : v, true);
    display_show_volume();     // also when it is at its end already
}

static void command_task(void *arg)
{
    float rest = 0;            // part of a volume step left over from the last slide
    for (command_t c;;) {
        xQueueReceive(s_commands, &c, portMAX_DELAY);
        transport_t t;
        char err[64];
        switch (c.gesture) {
        case GESTURE_TAP:
        case GESTURE_LEFT:
        case GESTURE_RIGHT:
            transport_get(&t);
            if (!t.source[0]) {
                display_wake();
                break;
            }
            if (c.gesture == GESTURE_TAP) display_show_action(t.playing ? DISPLAY_PAUSE : DISPLAY_PLAY);
            else display_show_action(c.gesture == GESTURE_RIGHT ? DISPLAY_NEXT : DISPLAY_PREVIOUS);
            if (transport_command(c.gesture == GESTURE_TAP ? TRANSPORT_PLAYPAUSE : c.gesture == GESTURE_RIGHT ? TRANSPORT_NEXT : TRANSPORT_PREV,
                                  0, err, sizeof(err)) != ESP_OK) {
                ESP_LOGW(TAG, "%s: %s", gesture_name(c.gesture), err);
                display_show_action(DISPLAY_UNAVAILABLE);
            }
            break;
        case GESTURE_UP:   change_volume(VOLUME_STEP); break;
        case GESTURE_DOWN: change_volume(-VOLUME_STEP); break;
        case GESTURE_HOLD:
            rest = 0;
            display_show_volume();
            break;
        case GESTURE_SLIDE: {
            rest += c.mm;
            int by = (int)rest;
            rest -= by;
            if (by) change_volume(by);
            break;
        }
        default: break;
        }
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
            if (touch_channel_read_data(s_channel[i], TOUCH_CHAN_DATA_TYPE_RAW, raw) == ESP_OK) pad_add(&s_pad[i], raw[0]);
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
        command_t c;
        c.gesture = gesture_feed(&s_state, s_strength, now, &c.mm);
        if (c.gesture != GESTURE_NONE) {
            s_last = c.gesture;
            s_count++;
            if (c.gesture != GESTURE_SLIDE) ESP_LOGI(TAG, "%s", gesture_name(c.gesture));
            if (!s_dry) xQueueSend(s_commands, &c, 0);
        }
    }
}

static esp_err_t hardware_start(void)
{
    touch_sensor_sample_config_t sample[TOUCH_SAMPLE_CFG_NUM] = {
        // 150 charges per reading: 340 rounds a second. Longer is steadier in silence, but leaves the filter too few readings
        // to sort out interference (with 500 seven times worse beside the display's lines).
        TOUCH_SENSOR_V2_DEFAULT_SAMPLE_CONFIG(150, TOUCH_VOLT_LIM_L_0V5, TOUCH_VOLT_LIM_H_2V2),
    };
    touch_sensor_config_t cfg = TOUCH_SENSOR_DEFAULT_BASIC_CONFIG(TOUCH_SAMPLE_CFG_NUM, sample);
    ESP_RETURN_ON_ERROR(touch_sensor_new_controller(&cfg, &s_sensor), TAG, "controller");
    const touch_channel_config_t channel = {
        .active_thresh = {0x7fff},             // the comparison is ours, not the hardware's
        .charge_speed = TOUCH_CHARGE_SPEED_7,
        .init_charge_volt = TOUCH_INIT_CHARGE_VOLT_DEFAULT,
    };
    for (int i = 0; i < TOUCH_PADS; i++) {
        ESP_RETURN_ON_ERROR(touch_sensor_new_channel(s_sensor, PINS[i], &channel, &s_channel[i]), TAG, "GPIO %d", PINS[i]);
    }
    touch_sensor_filter_config_t filter = TOUCH_SENSOR_DEFAULT_FILTER_CONFIG();
    ESP_RETURN_ON_ERROR(touch_sensor_config_filter(s_sensor, &filter), TAG, "filter");
    ESP_RETURN_ON_ERROR(touch_sensor_enable(s_sensor), TAG, "enable");
    return touch_sensor_start_continuous_scanning(s_sensor);
}

static esp_err_t turn_on(void)
{
    if (!s_commands) {
        ESP_RETURN_ON_ERROR(hardware_start(), TAG, "touch sensor");
        QueueHandle_t q = xQueueCreate(16, sizeof(command_t));
        if (!q) return ESP_ERR_NO_MEM;
        s_commands = q;
        if (xTaskCreatePinnedToCoreWithCaps(command_task, "touch_cmd", 6144, NULL, 4, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS ||
            xTaskCreatePinnedToCoreWithCaps(touch_task, "touch", 3072, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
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
        n += snprintf(out + n, size - n, "%s{\"gpio\":%d,\"value\":%.0f,\"base\":%.0f,\"noise\":%.1f,\"threshold\":%.0f,\"strength\":%.2f}", i ? "," : "",
                      PINS[i], p->value, p->base, p->noise, pad_threshold(p, CONFIG_ARIA_TOUCH_MIN_CHANGE / 10000.0f), s_strength[i]);
    }
    if (n < (int)size) n += snprintf(out + n, size - n, "]}");
    return n;
}

#endif
