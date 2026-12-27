// Touch controls with a TTP224 board: four pads in a row, an output each, high while touched. touch_row.h makes sense of them.

#include "touch.h"
#include "sdkconfig.h"

#if CONFIG_ARIA_TOUCH_ROW

#include <stdio.h>
#include "controls.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "nvs.h"
#include "touch_row.h"

static const char *TAG = "touch";

static const int PINS[ROW_PADS] = {CONFIG_ARIA_TOUCH_1_GPIO, CONFIG_ARIA_TOUCH_2_GPIO, CONFIG_ARIA_TOUCH_3_GPIO, CONFIG_ARIA_TOUCH_4_GPIO};
static volatile bool s_on, s_dry, s_turned;
static volatile uint8_t s_pads;          // as they are wired
static volatile gesture_t s_last;
static volatile uint32_t s_count;

static void touch_task(void *arg)
{
    static touch_row_t row;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(10));
        uint8_t pads = 0, seen = 0;
        for (int i = 0; i < ROW_PADS; i++) {
            if (!gpio_get_level(PINS[i])) continue;
            pads |= 1 << i;
            seen |= 1 << (s_turned ? ROW_PADS - 1 - i : i);
        }
        s_pads = pads;
        float step;
        const gesture_t g = touch_row_feed(&row, s_on ? seen : 0, esp_timer_get_time() / 1000, &step);
        if (g == GESTURE_NONE || !s_on) continue;
        s_last = g;
        s_count++;
        if (g != GESTURE_SLIDE) ESP_LOGI(TAG, "%s", gesture_name(g));
        if (!s_dry) controls_gesture(g, step);
    }
}

esp_err_t touch_start(void)
{
    uint8_t on = 1, turned = 0;          // on by default: without the board the pins are held low
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "touch", &on);
        nvs_get_u8(h, "touch_turned", &turned);
        nvs_close(h);
    }
    s_on = on;
    s_turned = turned;
    for (int i = 0; i < ROW_PADS; i++) {
        gpio_reset_pin(PINS[i]);
        gpio_set_direction(PINS[i], GPIO_MODE_INPUT);
        gpio_set_pull_mode(PINS[i], GPIO_PULLDOWN_ONLY);
    }
    if (xTaskCreatePinnedToCoreWithCaps(touch_task, "touch", 3072, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}

bool touch_enabled(void)
{
    return s_on;
}

static esp_err_t save(const char *key, bool value)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, key, value);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    return err;
}

esp_err_t touch_set_enabled(bool on)
{
    s_on = on;
    return save("touch", on);
}

bool touch_turned(void)
{
    return s_turned;
}

esp_err_t touch_set_turned(bool turned)
{
    s_turned = turned;
    return save("touch_turned", turned);
}

void touch_set_dry(bool dry)
{
    s_dry = dry;
}

int touch_status_json(char *out, size_t size)
{
    // Like the six pads on the chip's own inputs (touch.c), so that the test page can show both
    int n = snprintf(out, size, "{\"on\":%s,\"dry\":%s,\"row\":true,\"turned\":%s,\"down\":false,\"x\":0,\"y\":0,\"gesture\":\"%s\",\"count\":%lu,\"pads\":[",
                     s_on ? "true" : "false", s_dry ? "true" : "false", s_turned ? "true" : "false", gesture_name(s_last), (unsigned long)s_count);
    for (int k = 0; k < ROW_PADS && n < (int)size; k++) {
        const int i = s_turned ? ROW_PADS - 1 - k : k;
        n += snprintf(out + n, size - n, "%s{\"gpio\":%d,\"x\":%.1f,\"y\":0,\"value\":0,\"base\":0,\"noise\":0,\"threshold\":0,\"strength\":%d}", k ? "," : "",
                      PINS[i], (k - 1.5f) * 11, s_pads >> i & 1);
    }
    if (n < (int)size) n += snprintf(out + n, size - n, "]}");
    return n;
}

#endif
