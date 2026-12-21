#include "control.h"

#include <stdlib.h>
#include <string.h>
#include "airplay.h"
#include "airplay_rtp.h"
#include "dlna.h"
#include "dlna_player.h"
#include "audio.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "name.h"
#include "net.h"
#include "stream_rx.h"

static const char *TAG = "control";

static const char PAGE[] =
    "<!DOCTYPE html><html><head><meta name=viewport content='width=device-width'>"
    "<title>Aria</title><style>body{font-family:system-ui;max-width:28em;margin:2em auto;padding:0 1em}"
    "input[type=range]{width:100%}pre{background:#f4f4f4;padding:1em;border-radius:6px}</style></head><body>"
    "<h2 id=h>Aria</h2>"
    "<p><input id=nm maxlength=48 style='width:60%'> <button onclick=rn()>Rename</button> <span id=nr></span></p>"
    "<label>Volume <b id=v></b></label>"
    "<input type=range id=vol min=0 max=100 oninput=\"v.textContent=this.value\" "
    "onchange=\"fetch('/volume?level='+this.value)\">"
    "<p><button onclick=\"fetch('/tone?freq=440&ms=1000')\">Test tone</button></p><pre id=s></pre>"
    "<script>async function r(){try{let j=await(await fetch('/status')).json();s.textContent=JSON.stringify(j,null,1);"
    "if(document.activeElement!==vol){vol.value=j.volume;v.textContent=j.volume}"
    "h.textContent=document.title=j.name;if(document.activeElement!==nm)nm.value=j.name}catch(e){}}"
    "async function rn(){let x=await fetch('/name',{method:'POST',body:nm.value});"
    "nr.textContent=x.ok?'saved':await x.text();nm.blur();r()}"
    "nm.onkeydown=e=>{if(e.key=='Enter')rn()};r();setInterval(r,1000)</script>"
    "</body></html>";

static int query_int(httpd_req_t *req, const char *key, int def)
{
    char q[64], val[16];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, key, val, sizeof(val)) == ESP_OK) {
        return atoi(val);
    }
    return def;
}

// JSON string contents for s (without the quotes); truncates rather than overflow.
#define NAME_JSON_LEN (2 * NAME_MAX_LEN + 8)   // names hold no control characters
static void json_esc(char *out, size_t n, const char *s)
{
    size_t o = 0;
    for (; *s && o + 7 < n; s++) {
        unsigned char c = *s;
        if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = c;
        } else if (c < 0x20) {
            o += snprintf(out + o, n - o, "\\u%04x", c);
        } else {
            out[o++] = c;
        }
    }
    out[o] = '\0';
}

static esp_err_t page_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, PAGE, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t status_get(httpd_req_t *req)
{
    audio_stats_t st;
    audio_get_stats(&st);
    rtp_stats_t rs = {0};
#if CONFIG_WA_AIRPLAY
    rtp_get_stats(&rs);
    const char *ap_client = airplay_client();
#else
    const char *ap_client = "";
#endif
#if CONFIG_WA_DLNA
    const char *dlna = dlna_state(), *dlna_fmt = dlna_player_format();
#else
    const char *dlna = "", *dlna_fmt = "";
#endif
    char name[NAME_MAX_LEN + 1], name_js[NAME_JSON_LEN];
    name_get(name, sizeof(name));
    json_esc(name_js, sizeof(name_js), name);
    char json[1000];
    snprintf(json, sizeof(json),
             "{\"name\":\"%s\",\"state\":\"%s\",\"source\":\"%s\",\"volume\":%d,"
             "\"buffered_ms\":%lu,\"target_ms\":%lu,\"underruns\":%lu,"
             "\"drift_drops\":%lu,\"drift_repeats\":%lu,\"bytes_played\":%llu,"
             "\"tcp_client\":\"%s\",\"airplay_client\":\"%s\","
             "\"airplay\":{\"packets\":%lu,\"resend_requests\":%lu,\"resent\":%lu,"
             "\"lost\":%lu,\"decode_errors\":%lu},"
             "\"dlna\":{\"state\":\"%s\",\"format\":\"%s\"},"
             "\"sample_rate\":%lu,\"paused\":%s,\"muted\":%s,"
             "\"ip\":\"%s\",\"rssi\":%d,\"uptime_s\":%lld,\"free_internal\":%u,"
             "\"free_psram\":%u,\"version\":\"%s\"}",
             name_js, audio_state_name(st.state), st.source, st.volume,
             (unsigned long)st.buffered_ms, (unsigned long)st.target_ms,
             (unsigned long)st.underruns, (unsigned long)st.drift_drops,
             (unsigned long)st.drift_repeats, (unsigned long long)st.bytes_played,
             stream_rx_client(), ap_client,
             (unsigned long)rs.packets, (unsigned long)rs.resend_requests,
             (unsigned long)rs.resent_received, (unsigned long)rs.lost,
             (unsigned long)rs.decode_errors,
             dlna, dlna_fmt, (unsigned long)st.sample_rate,
             st.paused ? "true" : "false", st.muted ? "true" : "false",
             net_ip(), net_rssi(), esp_timer_get_time() / 1000000,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             esp_app_get_description()->version);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t volume_get(httpd_req_t *req)
{
    int level = query_int(req, "level", -1);
    if (level >= 0) {
        audio_set_volume(level, true);
    }
    char out[32];
    snprintf(out, sizeof(out), "{\"volume\":%d}", audio_get_volume());
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, out, HTTPD_RESP_USE_STRLEN);
}

// GET /name -> {"name":"..."}; POST /name with the new name as the body (UTF-8 text):
//   curl --data-binary 'Living Room' http://wifi-speaker.local/name
static esp_err_t name_send(httpd_req_t *req)
{
    char name[NAME_MAX_LEN + 1], esc[NAME_JSON_LEN], out[sizeof(esc) + 16];
    name_get(name, sizeof(name));
    json_esc(esc, sizeof(esc), name);
    snprintf(out, sizeof(out), "{\"name\":\"%s\"}", esc);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, out, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t name_post(httpd_req_t *req)
{
    char body[NAME_MAX_LEN * 2 + 1];
    if (req->content_len <= 0 || req->content_len >= (int)sizeof(body)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "name must be 1-48 bytes");
    }
    int got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, body + got, req->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return ESP_FAIL;
        got += n;
    }
    body[got] = '\0';
    // Tolerate a trailing newline from `echo name | curl --data-binary @-`.
    while (got && (body[got - 1] == '\n' || body[got - 1] == '\r')) body[--got] = '\0';
    if (name_set(body) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                   "name must be 1-48 bytes without control characters");
    }
    return name_send(req);
}

static esp_err_t tone_get(httpd_req_t *req)
{
    int freq = query_int(req, "freq", 440);
    int ms = query_int(req, "ms", 1000);
    if (freq < 20 || freq > 20000 || ms < 1 || ms > 10000) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "freq 20-20000, ms 1-10000");
    }
    audio_play_tone(freq, ms);
    return httpd_resp_sendstr(req, "ok\n");
}

// Diagnostics: /i2s?bck=4&ws=5&dout=6
static esp_err_t i2s_get(httpd_req_t *req)
{
    int bck = query_int(req, "bck", CONFIG_WA_I2S_BCK_GPIO);
    int ws = query_int(req, "ws", CONFIG_WA_I2S_WS_GPIO);
    int dout = query_int(req, "dout", CONFIG_WA_I2S_DOUT_GPIO);
    esp_err_t err = audio_i2s_reconfig(bck, ws, dout);
    char out[96];
    snprintf(out, sizeof(out), "bck=%d ws=%d dout=%d: %s\n", bck, ws, dout, esp_err_to_name(err));
    return httpd_resp_sendstr(req, out);
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

// curl --data-binary @build/wifi_audio_receiver.bin http://wifi-speaker.local/ota
static esp_err_t ota_post(httpd_req_t *req)
{
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    esp_ota_handle_t ota;
    if (!part || esp_ota_begin(part, req->content_len, &ota) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota begin failed");
    }
    ESP_LOGI(TAG, "OTA: %d bytes -> %s", req->content_len, part->label);

    static char buf[4096];
    int remaining = req->content_len;
    while (remaining > 0) {
        int n = httpd_req_recv(req, buf, remaining < (int)sizeof(buf) ? remaining : (int)sizeof(buf));
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (n <= 0 || esp_ota_write(ota, buf, n) != ESP_OK) {
            esp_ota_abort(ota);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota write failed");
        }
        remaining -= n;
    }
    if (esp_ota_end(ota) != ESP_OK || esp_ota_set_boot_partition(part) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "image invalid");
    }
    httpd_resp_sendstr(req, "OTA ok, rebooting\n");
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    return ESP_OK;
}

esp_err_t control_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.recv_wait_timeout = 15;
    cfg.max_uri_handlers = 12;
    httpd_handle_t server;
    esp_err_t err = httpd_start(&server, &cfg);
    if (err != ESP_OK) {
        return err;
    }
    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = page_get},
        {.uri = "/status", .method = HTTP_GET, .handler = status_get},
        {.uri = "/volume", .method = HTTP_GET, .handler = volume_get},
        {.uri = "/tone", .method = HTTP_GET, .handler = tone_get},
        {.uri = "/name", .method = HTTP_GET, .handler = name_send},
        {.uri = "/name", .method = HTTP_POST, .handler = name_post},
        {.uri = "/ota", .method = HTTP_POST, .handler = ota_post},
        {.uri = "/i2s", .method = HTTP_GET, .handler = i2s_get},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(server, &uris[i]);
    }
    return ESP_OK;
}
