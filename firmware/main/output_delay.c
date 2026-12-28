#include "output_delay.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"

static const char *TAG = "delay";
static volatile int s_ms;
static esp_timer_handle_t s_save_timer;

static void save(void *arg)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u16(h, "delay_ms", (uint16_t)s_ms);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "saving failed: %s", esp_err_to_name(err));
}

int output_delay_ms(void)
{
    return s_ms;
}

esp_err_t output_delay_set(int ms)
{
    if (ms < 0 || ms > OUTPUT_DELAY_MAX_MS) return ESP_ERR_INVALID_ARG;
    if (ms == s_ms) return ESP_OK;
    s_ms = ms;
    esp_timer_stop(s_save_timer);
    return esp_timer_start_once(s_save_timer, 2000 * 1000);
}

void output_delay_init(void)
{
    uint16_t ms = 0;
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u16(h, "delay_ms", &ms);
        nvs_close(h);
    }
    s_ms = ms <= OUTPUT_DELAY_MAX_MS ? ms : 0;
    const esp_timer_create_args_t ta = {.callback = save, .name = "delay_save"};
    ESP_ERROR_CHECK(esp_timer_create(&ta, &s_save_timer));
}
