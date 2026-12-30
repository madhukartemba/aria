// Wi-Fi. Joins the network saved by the setup page (NVS), or the one built in through
// Kconfig. Without a working network Aria opens its own open access point,
// "Aria-Setup-XXXX", with a captive portal so a phone can set it up; it closes again
// a minute after Aria has joined a network.

#include "net.h"

#include <stdlib.h>
#include <string.h>
#include "captive.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "leds.h"
#include "mdns.h"
#include "name.h"
#include "nvs.h"
#include "sdkconfig.h"

static const char *TAG = "net";

#define AP_OPEN_AFTER_US    (300 * 1000000LL)  // not connected this long: open the setup AP. A router needs minutes to start
#define AP_CLOSE_AFTER_US   (60 * 1000000LL)   // connected this long: close it again
#define AP_RETRY_US         (120 * 1000000LL)  // between attempts while a phone is on the setup AP
#define JOIN_ATTEMPTS       3

static esp_netif_t *s_sta;
static volatile bool s_connected;
static char s_ip[16];
static char s_ap_ssid[33];
static volatile bool s_ap_on;
static volatile int s_ap_clients;
static esp_timer_handle_t s_ap_open_timer, s_ap_close_timer, s_retry_timer;

// The network Aria uses, and while a new one is being tried, the one to fall back to.
static wifi_config_t s_cfg, s_prev_cfg;
static bool s_have_cfg, s_have_prev;
static bool s_built_in;   // s_cfg is from sdkconfig.secrets and not saved yet
static volatile net_join_t s_join;
static int s_join_attempts;
static volatile int s_join_reason;

static bool load_saved(wifi_config_t *cfg)
{
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t sl = sizeof(cfg->sta.ssid), pl = sizeof(cfg->sta.password);
    bool ok = nvs_get_str(h, "ssid", (char *)cfg->sta.ssid, &sl) == ESP_OK &&
              nvs_get_str(h, "pass", (char *)cfg->sta.password, &pl) == ESP_OK &&
              cfg->sta.ssid[0];
    nvs_close(h);
    return ok;
}

static void save(const wifi_config_t *cfg)
{
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_str(h, "ssid", (const char *)cfg->sta.ssid);
    nvs_set_str(h, "pass", (const char *)cfg->sta.password);
    nvs_commit(h);
    nvs_close(h);
}

static void sta_config(wifi_config_t *cfg)
{
    cfg->sta.threshold.authmode = WIFI_AUTH_OPEN;
    cfg->sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    cfg->sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    esp_wifi_set_config(WIFI_IF_STA, cfg);
}

static void ap_open(void)
{
    if (s_ap_on) {
        return;
    }
    wifi_config_t ap = {0};
    strlcpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = strlen(s_ap_ssid);
    ap.ap.channel = 1;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    ap.ap.max_connection = 4;
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &ap);
    captive_dns_start();
    s_ap_on = true;
    ESP_LOGW(TAG, "setup access point \"%s\" open: http://192.168.4.1/", s_ap_ssid);
}

static void ap_close(void)
{
    if (!s_ap_on) {
        return;
    }
    captive_dns_stop();
    esp_wifi_set_mode(WIFI_MODE_STA);
    s_ap_on = false;
    s_ap_clients = 0;
    ESP_LOGI(TAG, "setup access point closed");
}

static void ap_open_cb(void *arg)
{
    if (!s_connected) {
        ap_open();
    }
}

static void ap_close_cb(void *arg)
{
    if (s_connected) {
        ap_close();
    }
}

static void connect(void)
{
    if (s_have_cfg) {
        esp_wifi_connect();
    }
}

static void retry_cb(void *arg)
{
    if (!s_connected && s_join != NET_JOIN_TRYING) {
        connect();
    }
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    switch (id) {
    case WIFI_EVENT_STA_START:
        connect();
        break;
    case WIFI_EVENT_STA_DISCONNECTED: {
        const wifi_event_sta_disconnected_t *d = data;
        if (s_connected) {
            ESP_LOGW(TAG, "disconnected (reason %d), reconnecting", d->reason);
        }
        s_connected = false;
        s_ip[0] = '\0';
        leds_set_wifi(false);
        esp_timer_stop(s_ap_close_timer);
        if (!s_ap_on && !esp_timer_is_active(s_ap_open_timer)) {
            esp_timer_start_once(s_ap_open_timer, AP_OPEN_AFTER_US);
        }
        // ASSOC_LEAVE is our own esp_wifi_disconnect() when switching networks.
        if (s_join == NET_JOIN_TRYING && d->reason != WIFI_REASON_ASSOC_LEAVE &&
            ++s_join_attempts >= JOIN_ATTEMPTS) {
            s_join = NET_JOIN_FAILED;
            s_join_reason = d->reason;
            ESP_LOGW(TAG, "could not join \"%s\" (reason %d)", (char *)s_cfg.sta.ssid, d->reason);
            if (s_have_prev) {   // go back to the network that worked
                s_cfg = s_prev_cfg;
                sta_config(&s_cfg);
            } else {
                s_have_cfg = false;
            }
            s_have_prev = false;
        }
        // While a phone is on the setup AP, don't let station scans drag the AP's
        // channel around all the time, unless the phone asked us to try a network. But do
        // try: phones join open networks by themselves and stay.
        if (s_ap_clients == 0 || s_join == NET_JOIN_TRYING) {
            connect();
        } else if (!esp_timer_is_active(s_retry_timer)) {
            esp_timer_start_once(s_retry_timer, AP_RETRY_US);
        }
        break;
    }
    case WIFI_EVENT_AP_STACONNECTED:
        s_ap_clients++;
        break;
    case WIFI_EVENT_AP_STADISCONNECTED:
        if (s_ap_clients > 0 && --s_ap_clients == 0 && !s_connected) {
            connect();
        }
        break;
    default:
        break;
    }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id != IP_EVENT_STA_GOT_IP) {
        return;
    }
    const ip_event_got_ip_t *e = data;
    snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
    s_connected = true;
    leds_set_wifi(true);
    esp_timer_stop(s_ap_open_timer);
    if (s_join == NET_JOIN_TRYING) {
        s_join = NET_JOIN_OK;
        s_have_prev = false;
        save(&s_cfg);
    } else if (s_built_in) {   // a release does not have it built in
        save(&s_cfg);
    }
    s_built_in = false;
    if (s_ap_on) {
        esp_timer_stop(s_ap_close_timer);
        esp_timer_start_once(s_ap_close_timer, AP_CLOSE_AFTER_US);
    }
    ESP_LOGI(TAG, "connected to \"%s\": %s  (%s.local)", (char *)s_cfg.sta.ssid, s_ip,
             net_hostname());
}

// The speaker's name as an address: "Küche 1" is kuche-1.local. A name without a usable letter
// gives CONFIG_ARIA_HOSTNAME and the end of the ID.
static void hostname_from(const char *name, char *out, size_t size)
{
    // U+00C0 to U+00FF without their accents
    static const char PLAIN[] = "aaaaaaaceeeeiiiidnooooo-ouuuuytsaaaaaaaceeeeiiiidnooooo-ouuuuyty";
    size_t n = 0;
    for (const uint8_t *p = (const uint8_t *)name; *p && n + 1 < size; p++) {
        int c = *p;
        if (c == 0xc3 && p[1] >= 0x80 && p[1] < 0xc0) c = PLAIN[*++p - 0x80];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[n++] = (char)c;
        else if (c < 0x80 && c != '\'' && n && out[n - 1] != '-') out[n++] = '-';
    }
    while (n && out[n - 1] == '-') n--;
    out[n] = '\0';
    // All speakers share aria.local (home.c): one that is called just "Aria" is aria-34b0.
    if (!n || !strcmp(out, CONFIG_ARIA_HOSTNAME)) {
        n = snprintf(out, size, "%s-%s", CONFIG_ARIA_HOSTNAME, name_id() + 8);
        for (char *c = out; *c; c++) {
            if (*c >= 'A' && *c <= 'Z') *c += 'a' - 'A';
        }
    }
}

void net_name_changed(void)
{
    char name[NAME_MAX_LEN + 1], host[NAME_MAX_LEN + 1];
    name_get(name, sizeof(name));
    hostname_from(name, host, sizeof(host));
    esp_netif_set_hostname(s_sta, host);   // the router shows it from the next time it asks for an address
    mdns_hostname_set(host);
    mdns_instance_name_set(name);   // _aria and _http
}

static void mdns_start(void)
{
    if (mdns_init() != ESP_OK) {
        ESP_LOGW(TAG, "mDNS init failed");
        return;
    }
    net_name_changed();
    mdns_txt_item_t txt[] = {
        {"format", "s16le"},
        {"channels", "2"},
        {"rate", "44100"},
        {"id", name_id()},
    };
    mdns_service_add(NULL, "_aria", "_tcp", CONFIG_ARIA_STREAM_PORT, txt, 4);
    mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
}

// Without pauses the Wi-Fi driver ends the program as soon as Bluetooth is on.
void net_share_antenna(bool with_bluetooth)
{
    esp_wifi_set_ps(with_bluetooth ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
}

esp_err_t net_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta = esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();   // 192.168.4.1, DHCP server; used only for setup

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip_event, NULL));

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "Aria-Setup-%02X%02X", mac[4], mac[5]);

    const esp_timer_create_args_t open_args = {.callback = ap_open_cb, .name = "ap_open"};
    const esp_timer_create_args_t close_args = {.callback = ap_close_cb, .name = "ap_close"};
    ESP_ERROR_CHECK(esp_timer_create(&open_args, &s_ap_open_timer));
    ESP_ERROR_CHECK(esp_timer_create(&close_args, &s_ap_close_timer));
    const esp_timer_create_args_t retry_args = {.callback = retry_cb, .name = "wifi_retry"};
    ESP_ERROR_CHECK(esp_timer_create(&retry_args, &s_retry_timer));

    s_have_cfg = load_saved(&s_cfg);
    if (!s_have_cfg && strlen(CONFIG_ARIA_WIFI_SSID) > 0) {
        strlcpy((char *)s_cfg.sta.ssid, CONFIG_ARIA_WIFI_SSID, sizeof(s_cfg.sta.ssid));
        strlcpy((char *)s_cfg.sta.password, CONFIG_ARIA_WIFI_PASSWORD, sizeof(s_cfg.sta.password));
        s_have_cfg = s_built_in = true;
    }

    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    sta_config(&s_cfg);
    ESP_ERROR_CHECK(esp_wifi_start());
    // Modem sleep adds latency spikes that starve the audio buffer.
    esp_wifi_set_ps(WIFI_PS_NONE);

    mdns_start();
    if (s_have_cfg) {
        ESP_LOGI(TAG, "connecting to \"%s\"", (char *)s_cfg.sta.ssid);
        esp_timer_start_once(s_ap_open_timer, AP_OPEN_AFTER_US);
    } else {
        ESP_LOGW(TAG, "no Wi-Fi network set up yet");
        ap_open();
    }
    return ESP_OK;
}

esp_err_t net_set_wifi(const char *ssid, const char *password)
{
    size_t sl = strlen(ssid), pl = strlen(password);
    if (sl == 0 || sl > 32 || (pl > 0 && (pl < 8 || pl > 63))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_have_cfg && s_join != NET_JOIN_TRYING) {
        s_prev_cfg = s_cfg;
        s_have_prev = true;
    }
    memset(&s_cfg, 0, sizeof(s_cfg));
    memcpy(s_cfg.sta.ssid, ssid, sl);
    memcpy(s_cfg.sta.password, password, pl);
    s_have_cfg = true;
    s_join = NET_JOIN_TRYING;
    s_join_attempts = 0;
    s_join_reason = 0;
    ESP_LOGI(TAG, "trying \"%s\"", ssid);

    esp_wifi_disconnect();
    sta_config(&s_cfg);
    esp_wifi_connect();
    return ESP_OK;
}

esp_err_t net_scan(net_ap_t *out, int max, int *count)
{
    *count = 0;
    wifi_scan_config_t sc = {.show_hidden = false};
    esp_err_t err = esp_wifi_scan_start(&sc, true);
    if (err != ESP_OK) {
        return err;
    }
    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    wifi_ap_record_t *recs = calloc(n ? n : 1, sizeof(*recs));
    if (!recs) {
        esp_wifi_clear_ap_list();
        return ESP_ERR_NO_MEM;
    }
    esp_wifi_scan_get_ap_records(&n, recs);   // strongest first
    for (int i = 0; i < n && *count < max; i++) {
        if (!recs[i].ssid[0]) {
            continue;
        }
        bool dup = false;
        for (int k = 0; k < *count && !dup; k++) {
            dup = strcmp(out[k].ssid, (char *)recs[i].ssid) == 0;
        }
        if (dup) {
            continue;
        }
        net_ap_t *a = &out[(*count)++];
        strlcpy(a->ssid, (char *)recs[i].ssid, sizeof(a->ssid));
        a->rssi = recs[i].rssi;
        a->secure = recs[i].authmode != WIFI_AUTH_OPEN;
    }
    free(recs);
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

bool net_is_neighbour(uint32_t ip)
{
    esp_netif_ip_info_t me;
    if (!s_connected || esp_netif_get_ip_info(s_sta, &me) != ESP_OK) {
        return false;
    }
    uint32_t mask = me.netmask.addr, host = ip & ~mask;
    return (ip & mask) == (me.ip.addr & mask) && ip != me.ip.addr && host != 0 && host != ~mask;
}

const char *net_ssid(void)
{
    return s_have_cfg ? (const char *)s_cfg.sta.ssid : "";
}

const char *net_setup_ap(void)
{
    return s_ap_on ? s_ap_ssid : "";
}

net_join_t net_join_state(int *reason)
{
    if (reason) {
        *reason = s_join_reason;
    }
    return s_join;
}

const char *net_hostname(void)
{
    static char host[64];   // with a number added if another device has the same name
    return mdns_hostname_get(host) == ESP_OK && host[0] ? host : CONFIG_ARIA_HOSTNAME;
}
