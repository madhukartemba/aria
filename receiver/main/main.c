// WiFi audio receiver: AirPlay 1, DLNA/UPnP or raw PCM over TCP -> ESP32-S3 -> I2S -> PCM5102 DAC.

#include "airplay.h"
#include "audio.h"
#include "control.h"
#include "dlna.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "leds.h"
#include "name.h"
#include "net.h"
#include "nvs_flash.h"
#include "stream_rx.h"

static const char *TAG = "main";

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    name_init();
    leds_init();
    ESP_ERROR_CHECK(audio_init());

#if CONFIG_WA_BOOT_CHIME
    audio_play_tone(660, 120);
    audio_play_tone(880, 180);
#endif

    if (net_init() == ESP_OK) {
        ESP_ERROR_CHECK(stream_rx_start());
        ESP_ERROR_CHECK(control_start());
#if CONFIG_WA_AIRPLAY
        if (airplay_start() != ESP_OK) {
            ESP_LOGE(TAG, "AirPlay failed to start");
        }
#endif
#if CONFIG_WA_DLNA
        if (dlna_start() != ESP_OK) {
            ESP_LOGE(TAG, "DLNA failed to start");
        }
#endif
    }

    ESP_LOGI(TAG, "running from %s", esp_ota_get_running_partition()->label);
}
