// The pulse counter follows the two contacts by itself; a task looks at it and at the switch a hundred times a second.

#include "knob.h"
#include "sdkconfig.h"

#if CONFIG_ARIA_KNOB

#include "bluetooth.h"
#include "controls.h"
#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "knob_turn.h"

static const char *TAG = "knob";

static pcnt_unit_handle_t s_unit;

static void knob_task(void *arg)
{
    knob_t k;
    int count = 0;
    pcnt_unit_get_count(s_unit, &count);
    knob_init(&k, count);
    for (TickType_t wake = xTaskGetTickCount();;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(KNOB_MS));
        const uint32_t now = esp_timer_get_time() / 1000;
        // First the contacts: if the knob moves on in between, the count is newer and the next rest makes up for it
        const bool resting = gpio_get_level(CONFIG_ARIA_KNOB_A_GPIO) && gpio_get_level(CONFIG_ARIA_KNOB_B_GPIO);
        pcnt_unit_get_count(s_unit, &count);
        const int by = knob_turn(&k, count, resting, now);
        if (by) controls_volume(by);
        switch (knob_press(&k, !gpio_get_level(CONFIG_ARIA_KNOB_PUSH_GPIO), now)) {
        case KNOB_ONCE:   controls_act(TRANSPORT_PLAYPAUSE); break;
        case KNOB_TWICE:  controls_act(TRANSPORT_NEXT); break;
        case KNOB_THRICE: controls_act(TRANSPORT_PREV); break;
        case KNOB_HOLD:
#if CONFIG_ARIA_BLUETOOTH
            ESP_LOGI(TAG, "held: a phone can be paired");
            controls_pair();
#endif
            break;
        default: break;
        }
    }
}

esp_err_t knob_start(void)
{
    const gpio_config_t push = {.pin_bit_mask = 1ULL << CONFIG_ARIA_KNOB_PUSH_GPIO, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    ESP_RETURN_ON_ERROR(gpio_config(&push), TAG, "push");
    const pcnt_unit_config_t unit = {.low_limit = -10000, .high_limit = 10000, .flags.accum_count = true};
    ESP_RETURN_ON_ERROR(pcnt_new_unit(&unit, &s_unit), TAG, "counter");
    const pcnt_glitch_filter_config_t filter = {.max_glitch_ns = 1000};
    ESP_RETURN_ON_ERROR(pcnt_unit_set_glitch_filter(s_unit, &filter), TAG, "filter");
    // Every edge of both contacts counts. Turned to the right, A closes first
    const int pins[2] = {CONFIG_ARIA_KNOB_A_GPIO, CONFIG_ARIA_KNOB_B_GPIO};
    for (int i = 0; i < 2; i++) {
        const pcnt_chan_config_t cfg = {.edge_gpio_num = pins[i], .level_gpio_num = pins[!i]};
        pcnt_channel_handle_t ch;
        ESP_RETURN_ON_ERROR(pcnt_new_channel(s_unit, &cfg, &ch), TAG, "channel");
        const pcnt_channel_edge_action_t rise = i ? PCNT_CHANNEL_EDGE_ACTION_INCREASE : PCNT_CHANNEL_EDGE_ACTION_DECREASE;
        const pcnt_channel_edge_action_t fall = i ? PCNT_CHANNEL_EDGE_ACTION_DECREASE : PCNT_CHANNEL_EDGE_ACTION_INCREASE;
        ESP_RETURN_ON_ERROR(pcnt_channel_set_edge_action(ch, rise, fall), TAG, "edges");
        ESP_RETURN_ON_ERROR(pcnt_channel_set_level_action(ch, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE), TAG, "levels");
        gpio_pullup_en(pins[i]);
    }
    ESP_RETURN_ON_ERROR(pcnt_unit_add_watch_point(s_unit, unit.low_limit), TAG, "limit");    // for counting beyond them
    ESP_RETURN_ON_ERROR(pcnt_unit_add_watch_point(s_unit, unit.high_limit), TAG, "limit");
    ESP_RETURN_ON_ERROR(pcnt_unit_enable(s_unit), TAG, "enable");
    ESP_RETURN_ON_ERROR(pcnt_unit_clear_count(s_unit), TAG, "clear");
    ESP_RETURN_ON_ERROR(pcnt_unit_start(s_unit), TAG, "start");
    return xTaskCreatePinnedToCoreWithCaps(knob_task, "knob", 3072, NULL, 4, NULL, 0, MALLOC_CAP_SPIRAM) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

#endif
