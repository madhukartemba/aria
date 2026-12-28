#include "direct.h"

#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_now.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

#if CONFIG_ARIA_LOW_DELAY

static const char *TAG = "direct";
static void (*volatile s_fn[2])(const uint8_t *data, int len);
static uint8_t *s_frame;
static SemaphoreHandle_t s_mx;

static void on_receive(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    for (int i = 0; i < 2 && s_fn[i]; i++) s_fn[i](data, len);
}

esp_err_t direct_listen(void (*fn)(const uint8_t *data, int len))
{
    static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    int i = 0;
    taskENTER_CRITICAL(&lock);
    while (i < 2 && s_fn[i] && s_fn[i] != fn) i++;
    if (i < 2) s_fn[i] = fn;
    taskEXIT_CRITICAL(&lock);
    if (i) return i < 2 ? ESP_OK : ESP_ERR_NO_MEM;
    esp_err_t err = esp_now_init();
    if (err == ESP_OK) err = esp_now_register_recv_cb(on_receive);
    if (err != ESP_OK) ESP_LOGE(TAG, "cannot listen: %s", esp_err_to_name(err));
    return err;
}

esp_err_t direct_prepare(void)
{
    if (!s_frame && !(s_frame = heap_caps_malloc(1500, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT))) return ESP_ERR_NO_MEM;
    if (!s_mx && !(s_mx = xSemaphoreCreateMutex())) return ESP_ERR_NO_MEM;
    // The fastest rate lost no more than the slow ones, and keeps the air free
    esp_now_rate_config_t rate = {.phymode = WIFI_PHY_MODE_11G, .rate = WIFI_PHY_RATE_54M};
    esp_err_t err = esp_wifi_config_80211_tx(WIFI_IF_STA, &rate);
    if (err != ESP_OK) ESP_LOGW(TAG, "rate: %s", esp_err_to_name(err));
    return err;
}

// Builds the frame that esp_now_send() would: a vendor's action frame, with an element for every 250 bytes, all
// but the last of which say that there is more. esp_now_send() itself stops all of this speaker's Wi-Fi
// for good after a while (IDF v6.1; docs/link.md), esp_wifi_80211_tx() does not.
bool direct_send(const uint8_t *data, int len)
{
    uint8_t *f = s_frame;
    if (!f || !s_mx || len < 1 || len > DIRECT_MAX) return false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    memset(f, 0, 32);
    f[0] = 0xd0;
    memset(f + 4, 0xff, 6);
    esp_wifi_get_mac(WIFI_IF_STA, f + 10);
    memset(f + 16, 0xff, 6);
    uint32_t r = esp_random();
    memcpy(f + 24, "\x7f\x18\xfe\x34", 4);
    memcpy(f + 28, &r, 4);
    int o = 32;
    const int version = len > 250 ? 2 : 1;
    while (len > 0) {
        int n = len > 250 ? 250 : len;
        const uint8_t element[] = {0xdd, (uint8_t)(5 + n), 0x18, 0xfe, 0x34, 4, (uint8_t)(version | (len > n ? 0x10 : 0))};
        memcpy(f + o, element, 7);
        memcpy(f + o + 7, data, n);
        o += 7 + n;
        data += n;
        len -= n;
    }
    esp_err_t err = esp_wifi_80211_tx(WIFI_IF_STA, f, o, true);
    xSemaphoreGive(s_mx);
    return err == ESP_OK;
}

#endif
