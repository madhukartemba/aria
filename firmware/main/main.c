// Aria: a network speaker. AirPlay 1, DLNA/UPnP, raw PCM over TCP, USB audio and (S31) Bluetooth -> ESP32-S3 or S31 -> I2S -> PCM5102 DAC.

#include "airplay.h"
#include "audio.h"
#include "bluetooth.h"
#include "mic.h"
#include "control.h"
#include "display.h"
#include "dlna.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "group.h"
#include "home.h"
#include "knob.h"
#include "leds.h"
#include "linein.h"
#include "live.h"
#include "name.h"
#include "net.h"
#include "nvs_flash.h"
#include "output_delay.h"
#include "saved_groups.h"
#include "senses.h"
#include "sync.h"
#include "tcp_stream.h"
#include "touch.h"
#include "update.h"
#include "usb_audio.h"

static const char *TAG = "main";

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    update_boot();

    name_init();
    output_delay_init();
    leds_init();
    ESP_ERROR_CHECK(audio_init());

    if (update_quiet_start()) {
        ESP_LOGI(TAG, "updated by itself: no chime, dark display");
    } else if (audio_chime_enabled()) {
        audio_play_chime();
    }

    if (display_start() != ESP_OK) {
        ESP_LOGI(TAG, "running without a display");
    }
    if (senses_start() != ESP_OK) {
        ESP_LOGE(TAG, "light sensor and plug detection failed to start");
    }

#if CONFIG_ARIA_KNOB
    if (knob_start() != ESP_OK) {
        ESP_LOGE(TAG, "knob failed to start");
    }
#endif

#if CONFIG_ARIA_TOUCH
    if (touch_start() != ESP_OK) {
        ESP_LOGE(TAG, "touch controls failed to start");
    }
#endif

    if (usb_audio_start() != ESP_OK) {   // works without Wi-Fi too
        ESP_LOGE(TAG, "USB audio failed to start");
    }

#if CONFIG_ARIA_LINE_IN
    if (linein_start() != ESP_OK) {
        ESP_LOGE(TAG, "line-in failed to start");
    }
#endif

#if CONFIG_ARIA_MIC
    if (mic_start() != ESP_OK) {
        ESP_LOGE(TAG, "microphone failed to start");
    }
#endif

    if (net_init() == ESP_OK) {
        ESP_ERROR_CHECK(tcp_stream_start());
        if (live_start() != ESP_OK) {
            ESP_LOGE(TAG, "low-delay sound failed to start");
        }
        ESP_ERROR_CHECK(saved_groups_init());
        ESP_ERROR_CHECK(home_start());
#if CONFIG_ARIA_BLUETOOTH
        if (bluetooth_start() != ESP_OK) {
            ESP_LOGE(TAG, "Bluetooth failed to start");
        }
#endif
        ESP_ERROR_CHECK(control_start());
        if (update_start() != ESP_OK) {
            ESP_LOGE(TAG, "looking for new firmware failed to start");
        }
#if CONFIG_ARIA_SYNC
        if (sync_start() != ESP_OK) {
            ESP_LOGE(TAG, "multi-speaker sync failed to start");
        }
        if (group_start() != ESP_OK) {
            ESP_LOGE(TAG, "leading a group failed to start");
        }
#endif
#if CONFIG_ARIA_AIRPLAY
        if (airplay_start() != ESP_OK) {
            ESP_LOGE(TAG, "AirPlay failed to start");
        }
#endif
#if CONFIG_ARIA_DLNA
        if (dlna_start() != ESP_OK) {
            ESP_LOGE(TAG, "DLNA failed to start");
        }
#endif
    }
    leds_start();

    ESP_LOGI(TAG, "running from %s", esp_ota_get_running_partition()->label);
}
