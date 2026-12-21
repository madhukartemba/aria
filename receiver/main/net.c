#include "net.h"

#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "leds.h"
#include "mdns.h"
#include "name.h"
#include "sdkconfig.h"

static const char *TAG = "net";

static esp_netif_t *s_netif;
static volatile bool s_connected;
static char s_ip[16];

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        if (s_connected) {
            ESP_LOGW(TAG, "disconnected (reason %d), reconnecting", d->reason);
        }
        s_connected = false;
        s_ip[0] = '\0';
        leds_set_wifi(false);
        esp_wifi_connect();
    }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_connected = true;
        leds_set_wifi(true);
        ESP_LOGI(TAG, "connected: %s  (%s.local)  stream port %d", s_ip,
                 CONFIG_WA_HOSTNAME, CONFIG_WA_STREAM_PORT);
    }
}

void net_name_changed(void)
{
    char name[NAME_MAX_LEN + 1];
    name_get(name, sizeof(name));
    mdns_instance_name_set(name);   // _wifiaudio and _http
}

static void mdns_start(void)
{
    if (mdns_init() != ESP_OK) {
        ESP_LOGW(TAG, "mDNS init failed");
        return;
    }
    mdns_hostname_set(CONFIG_WA_HOSTNAME);
    net_name_changed();
    mdns_txt_item_t txt[] = {
        {"format", "s16le"},
        {"channels", "2"},
        {"rate", "44100"},
    };
    mdns_service_add(NULL, "_wifiaudio", "_tcp", CONFIG_WA_STREAM_PORT, txt, 3);
    mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
}

esp_err_t net_init(void)
{
    if (strlen(CONFIG_WA_WIFI_SSID) == 0) {
        ESP_LOGE(TAG, "No Wi-Fi SSID set: create receiver/sdkconfig.secrets (see README)");
        return ESP_ERR_INVALID_STATE;
    }

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(s_netif, CONFIG_WA_HOSTNAME);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip_event, NULL));

    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, CONFIG_WA_WIFI_SSID, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, CONFIG_WA_WIFI_PASSWORD, sizeof(wc.sta.password));
    wc.sta.threshold.authmode = WIFI_AUTH_OPEN;
    wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    // Modem sleep adds latency spikes that starve the audio buffer.
    esp_wifi_set_ps(WIFI_PS_NONE);

    mdns_start();
    ESP_LOGI(TAG, "connecting to \"%s\"", CONFIG_WA_WIFI_SSID);
    return ESP_OK;
}

bool net_is_connected(void)
{
    return s_connected;
}

int net_rssi(void)
{
    wifi_ap_record_t ap;
    if (s_connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        return ap.rssi;
    }
    return 0;
}

const char *net_ip(void)
{
    return s_ip;
}
