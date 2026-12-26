#include "name.h"

#include <stdio.h>
#include <string.h>
#include "airplay.h"
#include "bluetooth.h"
#include "dlna.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "net.h"
#include "nvs.h"

static const char *TAG = "name";

static char s_name[NAME_MAX_LEN + 1] = CONFIG_ARIA_DEVICE_NAME;
static char s_id[13];
static SemaphoreHandle_t s_lock;

void name_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_name);
        char buf[sizeof(s_name)];
        if (nvs_get_str(h, "name", buf, &len) == ESP_OK && buf[0]) {
            strlcpy(s_name, buf, sizeof(s_name));
        }
        nvs_close(h);
    }
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_BASE);
    snprintf(s_id, sizeof(s_id), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    ESP_LOGI(TAG, "\"%s\" (%s)", s_name, s_id);
}

const char *name_id(void)
{
    return s_id;
}

void name_get(char *out, size_t n)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(out, s_name, n);
    xSemaphoreGive(s_lock);
}

esp_err_t name_set(const char *name)
{
    while (*name == ' ') name++;
    size_t len = strlen(name);
    while (len && name[len - 1] == ' ') len--;
    if (len == 0 || len > NAME_MAX_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = name[i];
        if (c < 0x20 || c == 0x7f) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    char clean[NAME_MAX_LEN + 1];
    memcpy(clean, name, len);
    clean[len] = '\0';

    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool same = strcmp(clean, s_name) == 0;
    strlcpy(s_name, clean, sizeof(s_name));
    xSemaphoreGive(s_lock);
    if (same) {
        return ESP_OK;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, "name", clean);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "saving name failed: %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "renamed to \"%s\"", clean);

    net_name_changed();
#if CONFIG_ARIA_AIRPLAY
    airplay_name_changed();
#endif
#if CONFIG_ARIA_DLNA
    dlna_name_changed();
#endif
#if CONFIG_ARIA_BLUETOOTH
    bluetooth_name_changed();
#endif
    return ESP_OK;
}
