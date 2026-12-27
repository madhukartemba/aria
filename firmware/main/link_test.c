#include "link_test.h"
#include "link_codec.h"
#include <math.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_now.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

#if CONFIG_ARIA_LINK_TEST

static const char *TAG = "link";

#define PORT    7779
#define LOG_MAX 32768
#define MAGIC   0x4b4e4c41   // "ALNK"

typedef struct __attribute__((packed)) {
    uint32_t magic, run, seq;
    int64_t tx_us;                    // the sender's clock, just before sending
} pkt_t;

typedef struct __attribute__((packed)) {
    uint32_t seq;
    int32_t rssi;
    int64_t tx_us, rx_us;
} rec_t;

static rec_t *s_log;                  // what arrived, in PSRAM
static volatile uint32_t s_n, s_run;
static bool s_now, s_udp;
static volatile uint32_t s_bad;       // arrived with other content
static volatile int s_len;

static struct {
    bool udp;
    uint8_t mac[6];
    struct sockaddr_in to;
    int size, gap_us, n, rate;
    bool raw;                         // build the ESP-NOW frame here and bypass esp_now_send
    bool one;                         // at most one packet in the driver
} T;
static TaskHandle_t s_tx_task;
static volatile bool s_sending;
static volatile uint32_t s_tx_refused, s_tx_ok, s_tx_failed, s_tx_late;
static volatile uint32_t s_tx_worst_us;   // the longest a send call took

static void on_arrival(const uint8_t *data, int len, int rssi)
{
    int64_t now = esp_timer_get_time();
    pkt_t p;
    if (len < (int)sizeof(p)) return;
    memcpy(&p, data, sizeof(p));
    if (p.magic != MAGIC || !s_log) return;
    for (int i = sizeof(p); i < len; i++) {
        if (data[i] != (uint8_t)(i * 31)) {
            s_bad++;
            return;
        }
    }
    s_len = len;
    if (p.run != s_run) {
        s_run = p.run;
        s_n = 0;
    }
    if (s_n < LOG_MAX) s_log[s_n++] = (rec_t){p.seq, rssi, p.tx_us, now};
}

static void on_now(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    on_arrival(data, len, info->rx_ctrl->rssi);
}

static volatile int s_flying;         // given to the driver, not confirmed yet
static volatile uint32_t s_given, s_skipped;

static void on_sent(const esp_now_send_info_t *info, esp_now_send_status_t status)
{
    s_flying--;
    if (status == ESP_NOW_SEND_SUCCESS) s_tx_ok++;
    else s_tx_failed++;
}

static void udp_task(void *arg)
{
    static uint8_t buf[1500];
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
    bind(fd, (struct sockaddr *)&a, sizeof(a));
    for (;;) {
        int n = recv(fd, buf, sizeof(buf), 0);
        if (n > 0) on_arrival(buf, n, 0);
    }
}

static esp_err_t listen_start(void)
{
    if (!s_log) s_log = heap_caps_malloc(LOG_MAX * sizeof(rec_t), MALLOC_CAP_SPIRAM);
    if (!s_log) return ESP_ERR_NO_MEM;
    if (!s_now) {
        ESP_RETURN_ON_ERROR(esp_now_init(), TAG, "init");
        esp_now_register_recv_cb(on_now);
        esp_now_register_send_cb(on_sent);
        s_now = true;
    }
    if (!s_udp) {
        s_udp = xTaskCreatePinnedToCoreWithCaps(udp_task, "link_rx", 3072, NULL, 15, NULL, 0, MALLOC_CAP_SPIRAM) == pdPASS;
    }
    return ESP_OK;
}

static void on_raw_sent(const esp_80211_tx_info_t *info)
{
    s_flying--;
    if (info->tx_status == WIFI_SEND_SUCCESS) s_tx_ok++;
    else s_tx_failed++;
}

// The frame that esp_now_send makes: a vendor's action frame, with an element for every 250 bytes. All but
// the last one say that there is more (version 2).
#define RAW_MAX (1500 - 32 - 6 * 7)

static bool send_raw(const uint8_t *data, int len)
{
    static uint8_t f[1500] = {0xd0, 0};
    memcpy(f + 4, T.mac, 6);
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
    return esp_wifi_80211_tx(WIFI_IF_STA, f, o, true) == ESP_OK;
}

// Sending has been seen to stop for good, together with all other Wi-Fi: say so and start again.
static void watch(void *arg)
{
    static uint32_t before;
    static int stuck;
    uint32_t done = s_tx_ok + s_tx_failed;
    if (!s_sending || T.udp) {
        stuck = 0;
        before = done;
        return;
    }
    stuck = done == before ? stuck + 1 : 0;
    before = done;
    if (stuck) {
        wifi_ap_record_t ap = {0};
        esp_err_t e = esp_wifi_sta_get_ap_info(&ap);
        ESP_LOGW(TAG, "stuck %d s: given %lu, ok %lu, failed %lu, refused %lu, flying %d, ap %s %d, internal %u, arrived %lu", stuck,
                 (unsigned long)s_given, (unsigned long)s_tx_ok, (unsigned long)s_tx_failed, (unsigned long)s_tx_refused, s_flying,
                 esp_err_to_name(e), ap.rssi, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned long)s_n);
    }
    if (stuck == 6) esp_restart();
}

static void tick(void *arg)
{
    xTaskNotifyGive(s_tx_task);
}

static void tx_task(void *arg)
{
    static uint8_t buf[ESP_NOW_MAX_DATA_LEN_V2];
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int tos = 0xB8;
    setsockopt(fd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
    esp_timer_handle_t timer;
    const esp_timer_create_args_t ta = {.callback = tick, .name = "link"};
    esp_timer_create(&ta, &timer);
    esp_timer_handle_t w;
    const esp_timer_create_args_t wa = {.callback = watch, .name = "link_watch"};
    esp_timer_create(&wa, &w);
    esp_timer_start_periodic(w, 1000000);
    for (;;) {
        while (!s_sending) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (int i = 0; i < (int)sizeof(buf); i++) buf[i] = (uint8_t)(i * 31);
        pkt_t p = {.magic = MAGIC, .run = esp_random()};
        s_flying = s_given = s_skipped = 0;
        s_tx_refused = s_tx_ok = s_tx_failed = s_tx_late = s_tx_worst_us = 0;
        esp_timer_start_periodic(timer, T.gap_us);
        while ((int)p.seq < T.n) {
            uint32_t due = ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            if (due > 1) s_tx_late += due - 1;
            for (; due && (int)p.seq < T.n; due--, p.seq++) {
                p.tx_us = esp_timer_get_time();
                memcpy(buf, &p, sizeof(p));
                if (!T.udp && T.one && s_flying > 0) {
                    s_skipped++;
                    continue;
                }
                if (!T.udp) s_flying++;
                bool ok = T.udp ? sendto(fd, buf, T.size, 0, (struct sockaddr *)&T.to, sizeof(T.to)) == T.size
                        : T.raw ? send_raw(buf, T.size) : esp_now_send(T.mac, buf, T.size) == ESP_OK;
                if (ok) s_given++;
                else s_tx_refused++, s_flying--;
                uint32_t took = (uint32_t)(esp_timer_get_time() - p.tx_us);
                if (took > s_tx_worst_us) s_tx_worst_us = took;
            }
        }
        esp_timer_stop(timer);
        s_sending = false;
    }
}

static int query(const char *q, const char *key, int def)
{
    char v[16];
    return httpd_query_key_value(q, key, v, sizeof(v)) == ESP_OK ? atoi(v) : def;
}

// POST /api/link?do=listen            on every speaker first
// POST /api/link?do=send&mac=ffffffffffff&rate=9&size=250&gap=5000&n=4000     directly
// POST /api/link?do=send&ip=192.0.2.5&size=250&gap=5000&n=4000                 through the router
// How long the codec takes, on something between music and noise
static struct { volatile bool done; int enc, enc_most, dec, dec_most, gap, bytes, stack, enc_least, dec_least, mdct; } C;

static void codec_task(void *arg)
{
    enum { PACKETS = 300 };
    link_enc_t *e = heap_caps_malloc(sizeof(*e), MALLOC_CAP_INTERNAL);
    link_dec_t *d = heap_caps_malloc(sizeof(*d), MALLOC_CAP_INTERNAL);
    float *pcm = heap_caps_malloc(2 * LINK_CODEC_FRAMES * sizeof(float), MALLOC_CAP_INTERNAL);
    if (e && d && pcm) {
        link_enc_init(e, 48000);
        link_dec_init(d);
        int64_t enc = 0, dec = 0;
        float noise[2] = {0};
        for (int p = 0; p < PACKETS; p++) {
            for (int i = 0; i < LINK_CODEC_FRAMES; i++) {
                int t = p * LINK_CODEC_FRAMES + i;
                float tone = 0.2f * sinf(t * 0.03f) + 0.1f * sinf(t * 0.171f) + 0.05f * sinf(t * 0.52f);
                for (int ch = 0; ch < 2; ch++) {
                    noise[ch] += 0.2f * ((int32_t)esp_random() * (0.2f / 2147483648.0f) - noise[ch]);
                    pcm[2 * i + ch] = tone + noise[ch];
                }
            }
            uint8_t packet[230];
            int64_t t0 = esp_timer_get_time();
            int n = link_encode(e, pcm, packet, sizeof(packet));
            int64_t t1 = esp_timer_get_time();
            bool lost = p == PACKETS - 1;
            link_decode(d, lost ? NULL : packet, n, pcm);
            int64_t t2 = esp_timer_get_time();
            enc += t1 - t0;
            if (!C.enc_least || t1 - t0 < C.enc_least) C.enc_least = t1 - t0;
            if (!lost && (!C.dec_least || t2 - t1 < C.dec_least)) C.dec_least = t2 - t1;
            if (t1 - t0 > C.enc_most) C.enc_most = t1 - t0;
            if (lost) {
                C.gap = t2 - t1;
            } else {
                dec += t2 - t1;
                if (t2 - t1 > C.dec_most) C.dec_most = t2 - t1;
            }
            C.bytes = n;
            if (p % 4 == 3) vTaskDelay(1);
        }
        for (int i = 0; i < 20; i++) {          // silence: the transform only
            uint8_t nothing = 0;
            int64_t t0 = esp_timer_get_time();
            link_decode(d, &nothing, 1, pcm);
            int t = esp_timer_get_time() - t0;
            if (!i || t < C.mdct) C.mdct = t;
        }
        C.enc = enc / PACKETS;
        C.dec = dec / (PACKETS - 1);
        C.stack = uxTaskGetStackHighWaterMark(NULL);
    }
    free(e);
    free(d);
    free(pcm);
    C.done = true;
    vTaskDelete(NULL);
}

static esp_err_t codec_get(httpd_req_t *req)
{
    char out[200];
    memset(&C, 0, sizeof(C));
    if (xTaskCreatePinnedToCore(codec_task, "codec", 14336, NULL, 6, NULL, 0) != pdPASS) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    }
    while (!C.done) vTaskDelay(10);
    snprintf(out, sizeof(out), "encode %d us (%d to %d), decode %d (%d to %d), its transform %d, fill a gap %d; %d bytes, stack left %d\n",
             C.enc, C.enc_least, C.enc_most, C.dec, C.dec_least, C.dec_most, C.mdct, C.gap, C.bytes, C.stack);
    return httpd_resp_sendstr(req, out);
}

static esp_err_t link_post(httpd_req_t *req)
{
    char q[160] = "", what[8] = "", mac[16] = "", ip[16] = "";
    httpd_req_get_url_query_str(req, q, sizeof(q));
    httpd_query_key_value(q, "do", what, sizeof(what));
    esp_err_t err = listen_start();
    if (err == ESP_OK && !strcmp(what, "send")) {
        if (s_sending) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "still sending");
        httpd_query_key_value(q, "mac", mac, sizeof(mac));
        T.udp = httpd_query_key_value(q, "ip", ip, sizeof(ip)) == ESP_OK;
        T.size = query(q, "size", 250);
        T.gap_us = query(q, "gap", 5000);
        T.n = query(q, "n", 2000);
        if (T.size < (int)sizeof(pkt_t) || T.size > ESP_NOW_MAX_DATA_LEN_V2 || T.gap_us < 500 || T.n < 1 || T.n > LOG_MAX) {
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "size, gap or n");
        }
        if (T.udp) {
            T.to = (struct sockaddr_in){.sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = inet_addr(ip)};
        } else {
            unsigned m[6];
            if (sscanf(mac, "%2x%2x%2x%2x%2x%2x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) != 6) {
                return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "mac");
            }
            uint8_t to[6];
            for (int i = 0; i < 6; i++) to[i] = (uint8_t)m[i];
            int rate = query(q, "rate", WIFI_PHY_RATE_24M);
            T.raw = query(q, "raw", 0) != 0;
            if (T.raw && T.size > RAW_MAX) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "size");
            bool same = !memcmp(to, T.mac, 6) && rate == T.rate && !T.raw && esp_now_is_peer_exist(to);
            memcpy(T.mac, to, 6);
            T.rate = rate;
            T.one = query(q, "one", 0) != 0;
            if (!same) {
            if (esp_now_is_peer_exist(T.mac)) esp_now_del_peer(T.mac);
            esp_now_peer_info_t peer = {.ifidx = WIFI_IF_STA};
            memcpy(peer.peer_addr, T.mac, 6);
            err = esp_now_add_peer(&peer);
            esp_now_rate_config_t rc = {
                .phymode = rate < 8 ? WIFI_PHY_MODE_11B : rate < 16 ? WIFI_PHY_MODE_11G : WIFI_PHY_MODE_HT20, .rate = rate,
            };
            if (T.raw) {
                esp_wifi_register_80211_tx_cb(on_raw_sent);
                err = esp_wifi_config_80211_tx(WIFI_IF_STA, &rc);
            } else if (err == ESP_OK && rate != 99) err = esp_now_set_peer_rate_config(T.mac, &rc);
            }
            if (query(q, "prepare", 0)) return httpd_resp_sendstr(req, "ok");
        }
        if (err == ESP_OK && !s_tx_task && xTaskCreatePinnedToCoreWithCaps(tx_task, "link_tx", 4096, NULL, 18, &s_tx_task, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
            err = ESP_ERR_NO_MEM;
        }
        if (err == ESP_OK) {
            s_sending = true;
            xTaskNotifyGive(s_tx_task);
        }
    }
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    return httpd_resp_sendstr(req, "ok");
}

// GET /api/link: counters; GET /api/link?log=1: everything that arrived in the last run, as rec_t
static esp_err_t link_get(httpd_req_t *req)
{
    char q[32] = "", json[320];
    httpd_req_get_url_query_str(req, q, sizeof(q));
    if (query(q, "log", 0)) {
        httpd_resp_set_type(req, "application/octet-stream");
        return httpd_resp_send(req, (const char *)s_log, s_log ? s_n * sizeof(rec_t) : 0);
    }
    uint32_t version = 0;
    uint8_t channel = 0;
    wifi_second_chan_t second = 0;
    if (s_now) esp_now_get_version(&version);
    esp_wifi_get_channel(&channel, &second);
    snprintf(json, sizeof(json), "{\"sending\":%s,\"refused\":%lu,\"ok\":%lu,\"failed\":%lu,\"skipped\":%lu,\"late\":%lu,\"worst_us\":%lu,\"arrived\":%lu,"
             "\"version\":%lu,\"channel\":%d,\"second\":%d,\"bad\":%lu,\"len\":%d}",
             s_sending ? "true" : "false", (unsigned long)s_tx_refused, (unsigned long)s_tx_ok, (unsigned long)s_tx_failed,
             (unsigned long)s_skipped, (unsigned long)s_tx_late, (unsigned long)s_tx_worst_us, (unsigned long)s_n, (unsigned long)version, channel, second, (unsigned long)s_bad, s_len);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

void link_test_register(httpd_handle_t server)
{
    const httpd_uri_t get = {.uri = "/api/link", .method = HTTP_GET, .handler = link_get};
    const httpd_uri_t post = {.uri = "/api/link", .method = HTTP_POST, .handler = link_post};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &get));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &post));
    const httpd_uri_t codec = {.uri = "/api/codec", .method = HTTP_GET, .handler = codec_get};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &codec));
}

#else
void link_test_register(httpd_handle_t server) {}
#endif
