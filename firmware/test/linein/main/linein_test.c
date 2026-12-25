// How much noise does Wi-Fi leave in the line-in? Records a PCM1808 module on the S3 into PSRAM while Wi-Fi is off,
// idle, receiving or sending; test/linein/run.py controls it and does the sums.
//
// It takes the place of Aria's firmware only until the next restart: the first thing it does is to make the other
// app slot the one to start from. It also restarts by itself without Wi-Fi for a minute, or after half an hour.
#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "driver/i2s_std.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "linein";

#define RATE         48000
#define FRAME_BYTES  8                       // two 32-bit slots, the ADC's 24 bits on top
#define MAX_SECS     10
#define SETTLE_MS    1500                    // after Wi-Fi went off or traffic began
#define SINK_PORT    7779                    // reads and forgets
#define SOURCE_PORT  7780                    // sends as fast as it can

// docs/wiring.md
#define PIN_BCK  4
#define PIN_WS   5
#define PIN_DOUT 6
#define PIN_MCLK 18
#define PIN_DIN  39

static i2s_chan_handle_t s_tx, s_rx;
static uint8_t *s_rec;
static volatile size_t s_rec_len;
static volatile bool s_busy;
static atomic_uint s_overflows, s_rx_bytes, s_tx_bytes;
static unsigned s_gaps, s_received, s_sent;  // during the last recording
static volatile bool s_want_wifi = true;
static EventGroupHandle_t s_net;
#define ONLINE BIT0

static bool IRAM_ATTR on_overflow(i2s_chan_handle_t h, i2s_event_data_t *ev, void *ctx)
{
    atomic_fetch_add(&s_overflows, 1);
    return false;
}

static void i2s_init(void)
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = 12;
    chan.dma_frame_num = 480;
    chan.auto_clear = true;                  // silence for the DAC
    ESP_ERROR_CHECK(i2s_new_channel(&chan, &s_tx, &s_rx));
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),     // MCLK = 256 x the sample rate
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = PIN_MCLK, .bclk = PIN_BCK, .ws = PIN_WS, .dout = PIN_DOUT, .din = PIN_DIN},
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &cfg));
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_rx, &cfg));
    const i2s_event_callbacks_t cbs = {.on_recv_q_ovf = on_overflow};
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(s_rx, &cbs, NULL));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
    ESP_ERROR_CHECK(i2s_channel_enable(s_rx));
}

// ---- Wi-Fi ----

static void on_net(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "online: " IPSTR, IP2STR(&((ip_event_got_ip_t *)data)->ip_info.ip));
        xEventGroupSetBits(s_net, ONLINE);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_net, ONLINE);
        if (s_want_wifi) {
            esp_wifi_connect();
        }
    }
}

static void wifi_init(void)
{
    s_net = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_net, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_net, NULL));

    wifi_config_t cfg = {0};                 // the network Aria has saved
    size_t sl = sizeof(cfg.sta.ssid), pl = sizeof(cfg.sta.password);
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_str(h, "ssid", (char *)cfg.sta.ssid, &sl);
        nvs_get_str(h, "pass", (char *)cfg.sta.password, &pl);
        nvs_close(h);
    }
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);           // as Aria does
}

// One client after the other. arg: the port, which says in which direction the data goes.
static void traffic_task(void *arg)
{
    int port = (int)(intptr_t)arg;
    char *buf = heap_caps_calloc(1, 8192, MALLOC_CAP_INTERNAL);
    int srv = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
    if (!buf || srv < 0 || bind(srv, (struct sockaddr *)&a, sizeof(a)) || listen(srv, 1)) {
        ESP_LOGE(TAG, "port %d: errno %d", port, errno);
        vTaskDelete(NULL);
    }
    while (1) {
        int s = accept(srv, NULL, NULL);
        if (s < 0) {
            vTaskDelay(100);
            continue;
        }
        const struct timeval tv = {.tv_sec = 5};
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        int n;
        if (port == SINK_PORT) {
            while ((n = recv(s, buf, 8192, 0)) > 0) atomic_fetch_add(&s_rx_bytes, n);
        } else {
            while ((n = send(s, buf, 8192, 0)) > 0) atomic_fetch_add(&s_tx_bytes, n);
        }
        close(s);
    }
}

// ---- recording ----

typedef struct { bool off; int secs; } job_t;

static void record_task(void *arg)
{
    static uint8_t drop[4096];
    job_t job = *(job_t *)arg;
    free(arg);
    size_t n, want = (size_t)job.secs * RATE * FRAME_BYTES;
    vTaskDelay(pdMS_TO_TICKS(300));          // the answer to the request goes out first
    if (job.off) {
        s_want_wifi = false;
        esp_wifi_stop();
    }
    for (int64_t end = esp_timer_get_time() + SETTLE_MS * 1000; esp_timer_get_time() < end;) {
        i2s_channel_read(s_rx, drop, sizeof(drop), &n, 1000);
    }
    atomic_store(&s_overflows, 0);
    atomic_store(&s_rx_bytes, 0);
    atomic_store(&s_tx_bytes, 0);
    size_t have = 0;
    while (have < want) {
        size_t part = want - have < 3840 ? want - have : 3840;
        if (i2s_channel_read(s_rx, s_rec + have, part, &n, 1000) != ESP_OK) {
            break;
        }
        have += n;
    }
    s_gaps = atomic_load(&s_overflows);      // now: the client's traffic goes on for a while
    s_received = atomic_load(&s_rx_bytes);
    s_sent = atomic_load(&s_tx_bytes);
    s_rec_len = have;
    if (job.off) {
        s_want_wifi = true;
        esp_wifi_start();
        esp_wifi_set_ps(WIFI_PS_NONE);
    }
    s_busy = false;
    vTaskDelete(NULL);
}

static int query_int(httpd_req_t *req, const char *key, int def)
{
    char q[64], v[16];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK ||
        httpd_query_key_value(q, key, v, sizeof(v)) != ESP_OK) {
        return def;
    }
    return atoi(v);
}

// POST /record?secs=8&off=1
static esp_err_t record_post(httpd_req_t *req)
{
    int secs = query_int(req, "secs", 8);
    if (s_busy || secs < 1 || secs > MAX_SECS) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "busy, or not 1 to 10 seconds");
    }
    job_t *job = malloc(sizeof(*job));
    if (!job) {
        return httpd_resp_send_500(req);
    }
    *job = (job_t){.off = query_int(req, "off", 0), .secs = secs};
    s_busy = true;
    s_rec_len = 0;
    if (xTaskCreatePinnedToCore(record_task, "record", 4096, job, 20, NULL, 1) != pdPASS) {
        free(job);
        s_busy = false;
        return httpd_resp_send_500(req);
    }
    return httpd_resp_sendstr(req, "ok\n");
}

static esp_err_t state_get(httpd_req_t *req)
{
    char s[200];
    wifi_ap_record_t ap = {0};
    esp_wifi_sta_get_ap_info(&ap);
    snprintf(s, sizeof(s), "{\"test\":\"linein\",\"busy\":%s,\"bytes\":%u,\"rate\":%d,\"overflows\":%u,"
             "\"received\":%u,\"sent\":%u,\"rssi\":%d}\n", s_busy ? "true" : "false", (unsigned)s_rec_len, RATE,
             s_gaps, s_received, s_sent, ap.rssi);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, s);
}

static esp_err_t data_get(httpd_req_t *req)
{
    if (s_busy) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "still recording");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    for (size_t at = 0; at < s_rec_len;) {
        size_t n = s_rec_len - at < 16384 ? s_rec_len - at : 16384;
        if (httpd_resp_send_chunk(req, (char *)s_rec + at, n) != ESP_OK) {
            return ESP_FAIL;
        }
        at += n;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

static void restart(void *arg)
{
    esp_restart();
}

static esp_err_t back_post(httpd_req_t *req)
{
    httpd_resp_sendstr(req, "restarting into Aria\n");
    esp_timer_handle_t t;
    const esp_timer_create_args_t a = {.callback = restart, .name = "back"};
    if (esp_timer_create(&a, &t) != ESP_OK || esp_timer_start_once(t, 500000) != ESP_OK) {
        esp_restart();
    }
    return ESP_OK;
}

void app_main(void)
{
    // First of all, the way back
    const esp_partition_t *aria = esp_ota_get_next_update_partition(NULL);
    esp_err_t err = aria ? esp_ota_set_boot_partition(aria) : ESP_ERR_NOT_FOUND;
    ESP_LOGI(TAG, "next start: %s (%s)", aria ? aria->label : "?", esp_err_to_name(err));

    ESP_ERROR_CHECK(nvs_flash_init());       // no erasing on an error: Aria's settings are in there
    s_rec = heap_caps_malloc(MAX_SECS * RATE * FRAME_BYTES, MALLOC_CAP_SPIRAM);
    ESP_ERROR_CHECK(s_rec ? ESP_OK : ESP_ERR_NO_MEM);
    i2s_init();
    wifi_init();

    xTaskCreatePinnedToCore(traffic_task, "sink", 4096, (void *)SINK_PORT, 5, NULL, 0);
    xTaskCreatePinnedToCore(traffic_task, "source", 4096, (void *)SOURCE_PORT, 5, NULL, 0);
    httpd_handle_t srv;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.lru_purge_enable = true;
    ESP_ERROR_CHECK(httpd_start(&srv, &cfg));
    const httpd_uri_t uris[] = {
        {.uri = "/state", .method = HTTP_GET, .handler = state_get},
        {.uri = "/record", .method = HTTP_POST, .handler = record_post},
        {.uri = "/data", .method = HTTP_GET, .handler = data_get},
        {.uri = "/back", .method = HTTP_POST, .handler = back_post},
    };
    for (int i = 0; i < 4; i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(srv, &uris[i]));
    }

    for (int offline = 0, up = 0; offline < 60 && up < 1800; up++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        offline = (xEventGroupGetBits(s_net) & ONLINE) || !s_want_wifi ? 0 : offline + 1;
    }
    ESP_LOGW(TAG, "no Wi-Fi, or half an hour is over: back to Aria");
    esp_restart();
}
