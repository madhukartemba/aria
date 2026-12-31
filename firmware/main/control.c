// Control server on port 80: the web app (web/index.html), its JSON API, and OTA.

#include "control.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "airplay.h"
#include "airplay_rtp.h"
#include "bluetooth.h"
#if CONFIG_ARIA_BLUETOOTH
#include "bt_codec.h"
#endif
#include "mic.h"
#include "display.h"
#include "dlna.h"
#include "dlna_player.h"
#include "eq.h"
#include "group.h"
#include "home.h"
#include "linein.h"
#include "link_test.h"
#include "live.h"
#include "optical.h"
#include "output_delay.h"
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
#include "saved_groups.h"
#include "senses.h"
#include "sleep.h"
#include "nvs_flash.h"
#include "sync.h"
#include "tcp_stream.h"
#include "touch.h"
#include "transport.h"
#include "update.h"
#include "usb_audio.h"

static const char *TAG = "control";

#define ASSET(sym) extern const uint8_t _binary_##sym##_start[], _binary_##sym##_end[]
ASSET(index_html_gz);
ASSET(all_html_gz);
ASSET(manifest_json);
#if CONFIG_ARIA_TOUCH
ASSET(touch_html);
#endif
ASSET(icon_svg);
ASSET(icon_180_png);
ASSET(icon_512_png);

typedef struct {
    const uint8_t *start, *end;
    const char *type;
    bool cache, gzip;
} asset_t;

static const asset_t A_INDEX = {_binary_index_html_gz_start, _binary_index_html_gz_end, "text/html; charset=utf-8", false, true};
static const asset_t A_ALL = {_binary_all_html_gz_start, _binary_all_html_gz_end, "text/html; charset=utf-8", false, true};
static const asset_t A_MANIFEST = {_binary_manifest_json_start, _binary_manifest_json_end, "application/manifest+json", true, false};
#if CONFIG_ARIA_TOUCH
static const asset_t A_TOUCH = {_binary_touch_html_start, _binary_touch_html_end, "text/html; charset=utf-8", false, false};
#endif
static const asset_t A_SVG = {_binary_icon_svg_start, _binary_icon_svg_end, "image/svg+xml", true, false};
static const asset_t A_180 = {_binary_icon_180_png_start, _binary_icon_180_png_end, "image/png", true, false};
static const asset_t A_512 = {_binary_icon_512_png_start, _binary_icon_512_png_end, "image/png", true, false};

static esp_err_t asset_send(httpd_req_t *req, const asset_t *a)
{
    // The assets change only with the firmware: a browser that has them gets "304".
    // At / there is one of two pages, hence the address of the asset.
    char tag[32], have[32] = "";
    snprintf(tag, sizeof(tag), "\"%.16s%x\"", esp_app_get_elf_sha256_str(), (unsigned)(uintptr_t)a->start);
    httpd_resp_set_hdr(req, "ETag", tag);
    httpd_req_get_hdr_value_str(req, "If-None-Match", have, sizeof(have));
    if (!strcmp(have, tag)) {
        httpd_resp_set_status(req, "304 Not Modified");
        return httpd_resp_send(req, NULL, 0);
    }
    if (a->gzip) httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_type(req, a->type);
    httpd_resp_set_hdr(req, "Cache-Control", a->cache ? "max-age=86400" : "no-cache");
    return httpd_resp_send(req, (const char *)a->start, a->end - a->start);
}

static esp_err_t asset_get(httpd_req_t *req)
{
    return asset_send(req, req->user_ctx);
}

// There is one website for all speakers. A speaker's own name leads to it; its IP address shows it as well, for
// devices that cannot find aria.local. Without a Wi-Fi network there is the setup instead.
static esp_err_t root_get(httpd_req_t *req)
{
    char host[72] = "";
    httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));
    if (!net_is_connected() || !strncmp(host, "192.168.4.1", 11)) return asset_send(req, &A_INDEX);
    if (strcasestr(host, ".local") && !home_is_shared_host(host)) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://" CONFIG_ARIA_HOSTNAME ".local/");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_send(req, NULL, 0);
    }
    return asset_send(req, &A_ALL);
}

// The website sends new firmware to a speaker other than the one it came from: the browser asks first.
static esp_err_t ota_options(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "POST");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type");
    return httpd_resp_send(req, NULL, 0);
}

// ---- helpers --------------------------------------------------------------------------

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

// Reads the request body (at most n-1 bytes) into buf; -1 if it is empty or too long.
static int read_body(httpd_req_t *req, char *buf, size_t n)
{
    if (req->content_len <= 0 || req->content_len >= (int)n) {
        return -1;
    }
    int got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) return -1;
        got += r;
    }
    buf[got] = '\0';
    return got;
}

static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '+') {
            *o++ = ' ';
        } else if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char h[3] = {s[1], s[2], 0};
            *o++ = (char)strtol(h, NULL, 16);
            s += 2;
        } else {
            *o++ = *s;
        }
    }
    *o = '\0';
}

static esp_err_t send_json(httpd_req_t *req, const char *json)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(500));
    if (arg) {
        nvs_flash_erase();   // factory reset
    }
    esp_restart();
}

// ---- status ---------------------------------------------------------------------------

static const char *CHANNELS[AUDIO_CHANNELS] = {"stereo", "left", "right", "mono"};
static const char *JOIN_NAMES[] = {"idle", "trying", "ok", "failed"};

// Of the music as it comes to the speaker; 0 = not known
static unsigned source_kbps(const audio_stats_t *st)
{
#if CONFIG_ARIA_AIRPLAY
    if (!strcmp(st->source, "airplay")) {
        rtp_stats_t r;
        rtp_get_stats(&r);
        return (unsigned)(r.kbps + .5f);
    }
#endif
#if CONFIG_ARIA_DLNA
    if (!strcmp(st->source, "dlna")) return dlna_player_kbps();
#endif
#if CONFIG_ARIA_BLUETOOTH
    if (!strcmp(st->source, "bluetooth")) return bt_codec_kbps();
#endif
    return !st->source[0] || !strcmp(st->source, "sync") ? 0 : st->sample_rate * st->bits * 2 / 1000;
}

// How long after it comes in it is heard, for sources for which that matters; 0 = not known. Others
// are sent seconds ahead.
static float source_delay_ms(const audio_stats_t *st)
{
#if CONFIG_ARIA_LINE_IN
    const bool line = !strcmp(st->source, "linein");
#else
    const bool line = false;
#endif
    if (!strcmp(st->source, "phone")) return live_delay_ms();
    if (!line && strcmp(st->source, "usb")) return 0;
#if CONFIG_ARIA_SYNC
    const float group = group_delay_ms();
    if (group > 0) return group;
#endif
#if CONFIG_ARIA_LINE_IN
    if (line) return linein_delay_ms();
#endif
    return st->sample_rate ? st->buffered_ms + 6 * 240 * 1000.0f / st->sample_rate : 0;   // and what the output has
}

static esp_err_t status_get(httpd_req_t *req)
{
    audio_stats_t st;
    audio_get_stats(&st);
    transport_t tr;
    transport_get(&tr);
    transport_only_line(&st, &tr);
    rtp_stats_t rs = {0};
#if CONFIG_ARIA_AIRPLAY
    rtp_get_stats(&rs);
    const char *ap_client = airplay_client();
#else
    const char *ap_client = "";
#endif
    enum { META = 128, META_JS = 2 * META + 8, STATUS_SIZE = 4352 };
    char *m = malloc(3 * META + 4 * META_JS + 2 * (2 * NAME_MAX_LEN + 8));
    char *json = malloc(STATUS_SIZE);
    if (!m || !json) {
        free(m);
        free(json);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    }
    char *title = m, *artist = title + META, *album = artist + META;
    char *title_js = album + META, *artist_js = title_js + META_JS, *album_js = artist_js + META_JS;
    char *ssid_js = album_js + META_JS, *name_js = ssid_js + META_JS;
    title[0] = artist[0] = album[0] = '\0';
#if CONFIG_ARIA_DLNA
    const char *dlna = dlna_state(), *dlna_fmt = dlna_player_format();
    dlna_track(title, artist, album, META);
#else
    const char *dlna = "", *dlna_fmt = "";
#endif
#if CONFIG_ARIA_AIRPLAY
    if (!strcmp(st.source, "airplay")) {
        airplay_track(title, artist, album, META);
    }
#endif
#if CONFIG_ARIA_BLUETOOTH
    if (!strcmp(st.source, "bluetooth") || !strcmp(tr.source, "bluetooth")) {
        bluetooth_track(title, artist, album, META);
    }
#endif
    char ap_name[64] = "", ap_name_js[136];
#if CONFIG_ARIA_AIRPLAY
    airplay_client_name(ap_name, sizeof(ap_name));
#endif
    json_esc(ap_name_js, sizeof(ap_name_js), ap_name);
    json_esc(title_js, META_JS, title);
    json_esc(artist_js, META_JS, artist);
    json_esc(album_js, META_JS, album);
    json_esc(ssid_js, META_JS, net_ssid());
    sync_stats_t sy = {0};
#if CONFIG_ARIA_SYNC
    sync_get_stats(&sy);
    if (!strcmp(st.source, "sync")) st.buffered_ms = st.target_ms = sy.buffered_ms;
#endif
    int group = 0;   // other speakers that play along with this one
#if CONFIG_ARIA_SYNC
    group = group_count();
#endif
#if CONFIG_ARIA_SYNC
    const int group_volume = group_get_volume();
#else
    const int group_volume = st.volume;
#endif
    char live[320];
    live_json(live, sizeof(live));
    char linein[192] = "";
#if CONFIG_ARIA_LINE_IN
    snprintf(linein, sizeof(linein), "\"linein\":{\"enabled\":%s,\"mix\":%s,\"state\":\"%s\",\"level_db\":%.1f,"
             "\"delay_ms\":%.1f},",
             linein_enabled() ? "true" : "false", linein_mix() ? "true" : "false", linein_state(), linein_level(),
             linein_delay_ms());
#endif
#if CONFIG_ARIA_OPTICAL
    size_t used = strlen(linein);
    snprintf(linein + used, sizeof(linein) - used, "\"optical\":%s,\"optical_gaps\":%lu,", optical_enabled() ? "true" : "false",
             (unsigned long)optical_gaps());
#endif
    char senses[176];
    senses_json(senses, sizeof(senses));
    char bluetooth[900] = "";
#if CONFIG_ARIA_BLUETOOTH
    char phone[64], phone_js[136];
    bluetooth_device(phone, sizeof(phone));
    json_esc(phone_js, sizeof(phone_js), phone);
    int bt = bluetooth_json(bluetooth, sizeof(bluetooth));
    snprintf(bluetooth + bt, sizeof(bluetooth) - bt, "\"bluetooth_name\":\"%s\",", phone_js);
#endif
#if CONFIG_ARIA_TOUCH_ROW
    const size_t before = strlen(bluetooth);
    snprintf(bluetooth + before, sizeof(bluetooth) - before, "\"touch\":{\"enabled\":%s,\"turned\":%s},", touch_enabled() ? "true" : "false",
             touch_turned() ? "true" : "false");
#endif
#if CONFIG_ARIA_MIC
    const size_t so_far = strlen(bluetooth);
    mic_json(bluetooth + so_far, sizeof(bluetooth) - so_far);
#endif
    char name[NAME_MAX_LEN + 1];
    name_get(name, sizeof(name));
    json_esc(name_js, 2 * NAME_MAX_LEN + 8, name);
    int join_reason;
    net_join_t join = net_join_state(&join_reason);

    char update[80];
    update_short_json(update, sizeof(update));
    snprintf(json, STATUS_SIZE,
             "{\"name\":\"%s\",\"id\":\"%s\",\"state\":\"%s\",\"source\":\"%s\",\"volume\":%d,"
             "\"buffered_ms\":%lu,\"target_ms\":%lu,\"underruns\":%lu,"
             "\"drift_drops\":%lu,\"drift_repeats\":%lu,\"bytes_played\":%llu,"
             "\"tcp_client\":\"%s\",\"airplay_client\":\"%s\",\"airplay_name\":\"%s\","
             "\"airplay\":{\"packets\":%lu,\"resend_requests\":%lu,\"resent\":%lu,"
             "\"lost\":%lu,\"decode_errors\":%lu},"
             "\"dlna\":{\"state\":\"%s\",\"format\":\"%s\"},"
             "\"sync\":{\"leader\":\"%s\",\"error_us\":%ld,\"ppm\":%.2f,\"clock_error_us\":%lu,"
             "\"received\":%lu,\"recovered\":%lu,\"lost\":%lu,\"resyncs\":%lu},"
             "\"group\":%d,\"group_volume\":%d,\"delay_ms\":%d,\"volume_limit\":%d,\"channel\":\"%s\","
             "\"track\":{\"title\":\"%s\",\"artist\":\"%s\",\"album\":\"%s\"},"
             "\"sample_rate\":%lu,\"bits\":%u,\"kbps\":%u,\"heard_ms\":%.0f,\"paused\":%s,\"muted\":%s,"
             "\"ip\":\"%s\",\"ssid\":\"%s\",\"hostname\":\"%s\",\"setup_ap\":\"%s\","
             "\"join\":\"%s\",\"join_reason\":%d,\"rssi\":%d,\"uptime_s\":%lld,"
             "\"usb\":{\"enabled\":%s,\"state\":\"%s\",\"host\":\"%s\",\"lost\":%lu},"
             "\"live\":%s,%s%s%s\"sleep_s\":%d,\"chime\":%s,\"eq\":%s,\"display\":{\"present\":%s,\"brightness\":%d,\"turned\":%s},"
             "\"control\":{\"source\":\"%s\",\"playing\":%s,\"next\":%s,\"prev\":%s,\"seek\":%s,"
             "\"pos_ms\":%lu,\"dur_ms\":%lu},"
             "\"free_internal\":%u,\"free_psram\":%u,\"update\":%s,\"version\":\"%s\"}",
             name_js, name_id(), audio_state_name(st.state), st.source, st.volume,
             (unsigned long)st.buffered_ms, (unsigned long)st.target_ms,
             (unsigned long)st.underruns, (unsigned long)st.drift_drops,
             (unsigned long)st.drift_repeats, (unsigned long long)st.bytes_played,
             tcp_stream_client(), ap_client, ap_name_js,
             (unsigned long)rs.packets, (unsigned long)rs.resend_requests,
             (unsigned long)rs.resent_received, (unsigned long)rs.lost,
             (unsigned long)rs.decode_errors,
             dlna, dlna_fmt,
             sy.leader, (long)sy.error_us, sy.ppm, (unsigned long)sy.clock_error_us,
             (unsigned long)sy.received, (unsigned long)sy.recovered, (unsigned long)sy.lost,
             (unsigned long)sy.resyncs, group, group_volume, output_delay_ms(),
             audio_get_volume_limit(), CHANNELS[audio_get_channel()],
             title_js, artist_js, album_js,
             (unsigned long)st.sample_rate, (unsigned)st.bits, source_kbps(&st), source_delay_ms(&st),
             st.paused ? "true" : "false", st.muted ? "true" : "false",
             net_ip(), ssid_js, net_hostname(), net_setup_ap(),
             JOIN_NAMES[join], join_reason, net_rssi(), esp_timer_get_time() / 1000000,
             usb_audio_enabled() ? "true" : "false", usb_audio_state(), usb_audio_host(),
             (unsigned long)usb_audio_lost(),
             live, linein, senses, bluetooth, sleep_left_s(), audio_chime_enabled() ? "true" : "false", eq_enabled() ? "true" : "false",
             display_present() ? "true" : "false", display_get_brightness(), display_turned() ? "true" : "false",
             tr.source, tr.playing ? "true" : "false", tr.next ? "true" : "false",
             tr.prev ? "true" : "false", tr.seek ? "true" : "false",
             (unsigned long)tr.pos_ms, (unsigned long)tr.dur_ms,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), update,
             esp_app_get_description()->version);
    esp_err_t err = send_json(req, json);
    free(m);
    free(json);
    return err;
}

// ---- sound ----------------------------------------------------------------------------

static esp_err_t volume_get(httpd_req_t *req)
{
    int level = query_int(req, "level", -1);
    if (level >= 0) {
        audio_set_volume(level, true);
    }
    char out[32];
    snprintf(out, sizeof(out), "{\"volume\":%d}", audio_get_volume());
    return send_json(req, out);
}

// POST /api/limit?volume=10 to 100: it never gets louder than this.
static esp_err_t limit_post(httpd_req_t *req)
{
    int limit = query_int(req, "volume", -1);
    if (limit < AUDIO_LIMIT_MIN || limit > 100) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "volume=10 to 100");
    audio_set_volume_limit(limit);
    char out[40];
    snprintf(out, sizeof(out), "{\"volume_limit\":%d}", audio_get_volume_limit());
    return send_json(req, out);
}

// POST /api/channel?play=stereo, left, right or mono (audio_set_channel())
static esp_err_t channel_post(httpd_req_t *req)
{
    char q[64], v[16];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK && httpd_query_key_value(q, "play", v, sizeof(v)) == ESP_OK) {
        for (int i = 0; i < AUDIO_CHANNELS; i++) {
            if (strcmp(v, CHANNELS[i])) continue;
            audio_set_channel((audio_channel_t)i);
            char out[32];
            snprintf(out, sizeof(out), "{\"channel\":\"%s\"}", CHANNELS[i]);
            return send_json(req, out);
        }
    }
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "play=stereo, left, right or mono");
}

static esp_err_t mute_get(httpd_req_t *req)
{
    int on = query_int(req, "on", -1);
    if (on >= 0) {
        audio_set_mute(on != 0);
    }
    return send_json(req, audio_get_mute() ? "{\"muted\":true}" : "{\"muted\":false}");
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

// POST /api/control?cmd=playpause|next|prev, or cmd=seek&ms=90000
static esp_err_t control_post(httpd_req_t *req)
{
    char q[64] = "", cmd[16] = "", err[96] = "cmd=playpause, next, prev or seek";
    httpd_req_get_url_query_str(req, q, sizeof(q));
    httpd_query_key_value(q, "cmd", cmd, sizeof(cmd));
    static const char *const CMDS[] = {[TRANSPORT_PLAYPAUSE] = "playpause", [TRANSPORT_NEXT] = "next",
                                       [TRANSPORT_PREV] = "prev", [TRANSPORT_SEEK] = "seek"};
    int ms = query_int(req, "ms", -1);
    for (int i = 0; i < 4; i++) {
        if (strcmp(cmd, CMDS[i]) || (i == TRANSPORT_SEEK && ms < 0)) {
            continue;
        }
        if (transport_command(i, ms, err, sizeof(err)) == ESP_OK) {
            return send_json(req, "{\"ok\":true}");
        }
        httpd_resp_set_status(req, "409 Conflict");
        return httpd_resp_sendstr(req, err);
    }
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, err);
}

#if CONFIG_FREERTOS_USE_TRACE_FACILITY && CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
// GET /api/tasks (development builds): CPU share since the last call, and unused stack.
static esp_err_t tasks_get(httpd_req_t *req)
{
    enum { MAX = 48 };
    static struct { TaskHandle_t h; uint32_t t; } last[MAX];
    static uint32_t last_total;
    TaskStatus_t *st = malloc(MAX * sizeof(*st));
    if (!st) return ESP_ERR_NO_MEM;
    uint32_t total;
    int n = uxTaskGetSystemState(st, MAX, &total);
    uint32_t span = total - last_total;
    last_total = total;
    char line[96];
    for (int i = 0; i < n; i++) {
        uint32_t before = 0;
        for (int k = 0; k < MAX; k++) if (last[k].h == st[i].xHandle) before = last[k].t;
        snprintf(line, sizeof(line), "%-16s core %d prio %2d cpu %5.2f%% stack left %u\n", st[i].pcTaskName,
                 xTaskGetCoreID(st[i].xHandle) == tskNO_AFFINITY ? -1 : (int)xTaskGetCoreID(st[i].xHandle), (int)st[i].uxCurrentPriority,
                 span ? 100.0 * (st[i].ulRunTimeCounter - before) / span : 0.0, (unsigned)st[i].usStackHighWaterMark);
        httpd_resp_sendstr_chunk(req, line);
    }
    memset(last, 0, sizeof(last));
    for (int i = 0; i < n; i++) {
        last[i].h = st[i].xHandle;
        last[i].t = st[i].ulRunTimeCounter;
    }
    free(st);
    return httpd_resp_sendstr_chunk(req, NULL);
}
#endif

// GET /api/eq: settings as JSON. POST /api/eq: new settings as text (see eq.h), so an
// AutoEq or REW file works as is: curl --data-binary @ParametricEQ.txt http://aria.local/api/eq
static esp_err_t eq_get(httpd_req_t *req)
{
    enum { SIZE = 1536 };
    char *json = malloc(SIZE);
    if (!json) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    }
    eq_json(json, SIZE);
    esp_err_t err = send_json(req, json);
    free(json);
    return err;
}

static esp_err_t eq_post(httpd_req_t *req)
{
    enum { SIZE = 4096 };
    char *body = malloc(SIZE), err[128] = "settings must be 1-4095 bytes of text";
    if (!body) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    }
    bool ok = read_body(req, body, SIZE) >= 0 && eq_set_text(body, err, sizeof(err)) == ESP_OK;
    free(body);
    return ok ? eq_get(req) : httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, err);
}

#if CONFIG_ARIA_SYNC
// GET /api/group: the speakers that play along with this one. POST /api/group with their IP
// addresses as the body; an empty body ends the group:
//   curl --data-binary '192.168.0.51 192.168.0.52' http://aria.local/api/group
static esp_err_t group_get(httpd_req_t *req)
{
    char *json = heap_caps_malloc(GROUP_JSON_SIZE, MALLOC_CAP_SPIRAM);
    if (!json) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    group_json(json, GROUP_JSON_SIZE);
    esp_err_t err = send_json(req, json);
    free(json);
    return err;
}

// POST /api/group?low=1: line-in with a low delay (group_set_low_delay()); ?volume=0 to 100 and ?mute=1: of all
// (group_set_volume()). The members stay as they are.
static esp_err_t group_post(httpd_req_t *req)
{
    int low = query_int(req, "low", -1);
    const int volume = query_int(req, "volume", -1), mute = query_int(req, "mute", -1);
    if (volume >= 0) group_set_volume(volume);
    if (mute >= 0) group_set_mute(mute != 0);
    if (volume >= 0 || mute >= 0) return group_get(req);
    if (low >= 0) {
        if (group_set_low_delay(low) != ESP_OK) {
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "This speaker cannot do that");
        }
        return group_get(req);
    }
    char body[32 + 18 * GROUP_MAX] = "", err[96] = "This is too long for a list of IP addresses";
    if ((req->content_len > 0 && read_body(req, body, sizeof(body)) < 0) ||
        group_set(body, err, sizeof(err)) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, err);
    }
    return group_get(req);
}
#endif

// Diagnostics: /i2s?bck=4&ws=5&dout=6
static esp_err_t i2s_get(httpd_req_t *req)
{
    int bck = query_int(req, "bck", CONFIG_ARIA_I2S_BCK_GPIO);
    int ws = query_int(req, "ws", CONFIG_ARIA_I2S_WS_GPIO);
    int dout = query_int(req, "dout", CONFIG_ARIA_I2S_DOUT_GPIO);
    esp_err_t err = audio_i2s_reconfig(bck, ws, dout);
    char out[96];
    snprintf(out, sizeof(out), "bck=%d ws=%d dout=%d: %s\n", bck, ws, dout, esp_err_to_name(err));
    return httpd_resp_sendstr(req, out);
}

// ---- all speakers ---------------------------------------------------------------------

// GET /api/speakers -> [{"id","name","address"}]: this one and the others on the network (home.h)
static esp_err_t speakers_get(httpd_req_t *req)
{
    char *json = heap_caps_malloc(HOME_JSON_SIZE, MALLOC_CAP_SPIRAM);
    if (!json) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    home_json(json, HOME_JSON_SIZE);
    esp_err_t err = send_json(req, json);
    free(json);
    return err;
}

// GET /api/groups: the saved groups as text (saved_groups.h). POST a newer list; 409 and ours if ours counts.
static esp_err_t groups_send(httpd_req_t *req, char *buf)
{
    saved_groups_get(buf, SAVED_GROUPS_SIZE);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t groups_handler(httpd_req_t *req)
{
    char *buf = heap_caps_malloc(SAVED_GROUPS_SIZE, MALLOC_CAP_SPIRAM);
    if (!buf) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    esp_err_t set = ESP_OK, err;
    if (req->method == HTTP_POST) {
        set = read_body(req, buf, SAVED_GROUPS_SIZE) < 0 ? ESP_ERR_INVALID_ARG : saved_groups_set(buf);
    }
    if (set == ESP_ERR_INVALID_ARG) {
        err = httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "This is not a list of groups, or it is too long");
    } else if (set != ESP_OK && set != ESP_ERR_INVALID_VERSION) {
        err = httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "The groups could not be saved");
    } else {
        if (set != ESP_OK) httpd_resp_set_status(req, "409 Conflict");
        err = groups_send(req, buf);
    }
    free(buf);
    return err;
}

// ---- name -----------------------------------------------------------------------------

// GET /name -> {"name":"..."}; POST /name with the new name as the body (UTF-8 text):
//   curl --data-binary 'Living Room' http://aria.local/name
static esp_err_t name_send(httpd_req_t *req)
{
    char name[NAME_MAX_LEN + 1], esc[2 * NAME_MAX_LEN + 8], out[sizeof(esc) + 16];
    name_get(name, sizeof(name));
    json_esc(esc, sizeof(esc), name);
    snprintf(out, sizeof(out), "{\"name\":\"%s\"}", esc);
    return send_json(req, out);
}

static esp_err_t name_post(httpd_req_t *req)
{
    char body[NAME_MAX_LEN * 2 + 1];
    int got = read_body(req, body, sizeof(body));
    if (got < 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "name must be 1-48 bytes");
    }
    // Tolerate a trailing newline from `echo name | curl --data-binary @-`.
    while (got && (body[got - 1] == '\n' || body[got - 1] == '\r')) body[--got] = '\0';
    if (name_set(body) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                   "name must be 1-48 bytes without control characters");
    }
    return name_send(req);
}

// ---- Wi-Fi ----------------------------------------------------------------------------

static esp_err_t scan_get(httpd_req_t *req)
{
    enum { MAX_APS = 20 };
    net_ap_t *aps = calloc(MAX_APS, sizeof(*aps));
    char *json = malloc(MAX_APS * 120 + 8);
    if (!aps || !json) {
        free(aps);
        free(json);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    }
    int n = 0;
    esp_err_t err = net_scan(aps, MAX_APS, &n);
    if (err != ESP_OK) {
        free(aps);
        free(json);
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_sendstr(req, "Wi-Fi is busy, try again in a moment");
    }
    size_t o = 0;
    json[o++] = '[';
    for (int i = 0; i < n; i++) {
        char esc[80];
        json_esc(esc, sizeof(esc), aps[i].ssid);
        o += snprintf(json + o, MAX_APS * 120 + 8 - o, "%s{\"ssid\":\"%s\",\"rssi\":%d,\"secure\":%s}",
                      i ? "," : "", esc, aps[i].rssi, aps[i].secure ? "true" : "false");
    }
    json[o++] = ']';
    json[o] = '\0';
    err = send_json(req, json);
    free(aps);
    free(json);
    return err;
}

static struct {
    char ssid[33];
    char pass[65];
} s_pending_wifi;

// Switch networks after the HTTP reply has gone out: if the browser reached us over
// the network we are leaving, it would otherwise never hear back.
static void wifi_switch_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(400));
    net_set_wifi(s_pending_wifi.ssid, s_pending_wifi.pass);
    memset(&s_pending_wifi, 0, sizeof(s_pending_wifi));
    vTaskDelete(NULL);
}

// POST /api/wifi, form-encoded: ssid=...&password=...
static esp_err_t wifi_post(httpd_req_t *req)
{
    char body[512], ssid[100] = "", pass[200] = "";
    if (read_body(req, body, sizeof(body)) < 0 ||
        httpd_query_key_value(body, "ssid", ssid, sizeof(ssid)) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ssid missing");
    }
    httpd_query_key_value(body, "password", pass, sizeof(pass));
    url_decode(ssid);
    url_decode(pass);
    size_t sl = strlen(ssid), pl = strlen(pass);
    if (sl == 0 || sl > 32) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Network names are 1-32 bytes");
    }
    if (pl > 0 && (pl < 8 || pl > 63)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Wi-Fi passwords are 8-63 characters");
    }
    strlcpy(s_pending_wifi.ssid, ssid, sizeof(s_pending_wifi.ssid));
    strlcpy(s_pending_wifi.pass, pass, sizeof(s_pending_wifi.pass));
    memset(pass, 0, sizeof(pass));
    memset(body, 0, sizeof(body));
    xTaskCreate(wifi_switch_task, "wifi_switch", 3072, NULL, 5, NULL);
    return send_json(req, "{\"ok\":true}");
}

// ---- system ---------------------------------------------------------------------------

#if CONFIG_ARIA_TOUCH
static esp_err_t touch_get(httpd_req_t *req)
{
    char out[1100];
    touch_status_json(out, sizeof(out));
    return send_json(req, out);
}

// POST /api/touch?on=0|1: the touch points (off until they are connected); dry=1: only recognize gestures, for tests;
// turned=0|1 (TTP224): left and right are swapped
static esp_err_t touch_post(httpd_req_t *req)
{
    int on = query_int(req, "on", -1), dry = query_int(req, "dry", -1);
    if (dry >= 0) {
        touch_set_dry(dry != 0);
        if (on < 0) return send_json(req, dry ? "{\"dry\":true}" : "{\"dry\":false}");
    }
#if CONFIG_ARIA_TOUCH_ROW
    const int turned = query_int(req, "turned", -1);
    if (turned >= 0) {
        if (touch_set_turned(turned != 0) != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not save");
        if (on < 0) return send_json(req, turned ? "{\"turned\":true}" : "{\"turned\":false}");
    }
#endif
    if (on < 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "on=0 or on=1");
    }
    if (touch_set_enabled(on != 0) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "touch sensor failed");
    }
    return send_json(req, on ? "{\"touch\":true}" : "{\"touch\":false}");
}
#endif

// POST /api/display?brightness=1..100, ?auto=0|1 (follow the light in the room; a brightness set then is remembered
// for that light), ?forget=1 (what it has learned), ?turned=0|1 (mounted upside down)
static esp_err_t display_post(httpd_req_t *req)
{
    if (query_int(req, "forget", -1) == 1) {
        senses_forget_brightness();
        return send_json(req, "{\"forgotten\":true}");
    }
    const int turned = query_int(req, "turned", -1);
    if (turned >= 0) {
        if (display_set_turned(turned != 0) != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not save");
        return send_json(req, turned ? "{\"turned\":true}" : "{\"turned\":false}");
    }
    int automatic = query_int(req, "auto", -1);
    if (automatic >= 0) {
        senses_set_auto_brightness(automatic != 0);
        return send_json(req, automatic ? "{\"auto\":true}" : "{\"auto\":false}");
    }
    int percent = query_int(req, "brightness", -1);
    if (percent < 1 || percent > 100) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "brightness=1 to 100");
    }
    display_set_brightness(percent);
    char out[32];
    snprintf(out, sizeof(out), "{\"brightness\":%d}", percent);
    return send_json(req, out);
}

// POST /api/chime?on=0|1: the welcome chime at startup; turning it on plays it
// POST /api/sleep?minutes=30: fade out and pause then; 0 = off
static esp_err_t sleep_post(httpd_req_t *req)
{
    int minutes = query_int(req, "minutes", -1);
    if (minutes < 0 || minutes > SLEEP_MAX_MIN) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "minutes=0 to 600");
    }
    sleep_set(minutes);
    char json[32];
    snprintf(json, sizeof(json), "{\"sleep_s\":%d}", sleep_left_s());
    return send_json(req, json);
}

static esp_err_t chime_post(httpd_req_t *req)
{
    int on = query_int(req, "on", -1);
    if (on < 0 || audio_set_chime_enabled(on != 0) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "on=0 or on=1");
    }
    if (on) {
        audio_play_chime();
    }
    return send_json(req, on ? "{\"chime\":true}" : "{\"chime\":false}");
}

// POST /api/usb?on=0|1: turn USB audio on or off (takes effect after a restart)
static esp_err_t usb_post(httpd_req_t *req)
{
    int on = query_int(req, "on", -1);
    if (on < 0 || usb_audio_set_enabled(on != 0) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "on=0 or on=1");
    }
    return send_json(req, on ? "{\"enabled\":true}" : "{\"enabled\":false}");
}

#if CONFIG_ARIA_LINE_IN
// POST /api/linein?on=0|1 and ?mix=0|1 (always added to what plays)
static esp_err_t linein_post(httpd_req_t *req)
{
    int on = query_int(req, "on", -1), mix = query_int(req, "mix", -1);
    if ((on < 0 && mix < 0) || (mix >= 0 && linein_set_mix(mix != 0) != ESP_OK) || (on >= 0 && linein_set_enabled(on != 0) != ESP_OK)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "on or mix = 0 or 1");
    }
    char json[48];
    snprintf(json, sizeof(json), "{\"enabled\":%s,\"mix\":%s}", linein_enabled() ? "true" : "false", linein_mix() ? "true" : "false");
    return send_json(req, json);
}
#endif

#if CONFIG_ARIA_BLUETOOTH
// GET /api/bluetooth: headphones and speakers to send to, the remembered ones first
static esp_err_t bluetooth_get(httpd_req_t *req)
{
    enum { MAX = 20, LINE = 200 };
    bluetooth_sink_t *sinks = calloc(MAX, sizeof(*sinks));
    char *json = malloc(MAX * LINE + 16);
    if (!sinks || !json) {
        free(sinks);
        free(json);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    }
    const int n = bluetooth_sinks(sinks, MAX);
    int len = sprintf(json, "{\"sinks\":[");
    for (int i = 0; i < n; i++) {
        const uint8_t *a = sinks[i].addr;
        char name[2 * sizeof(sinks[i].name)];
        json_esc(name, sizeof(name), sinks[i].name);
        len += snprintf(json + len, LINE, "%s{\"id\":\"%02x%02x%02x%02x%02x%02x\",\"name\":\"%s\",\"saved\":%s,\"connected\":%s}", i ? "," : "",
                        a[0], a[1], a[2], a[3], a[4], a[5], name, sinks[i].saved ? "true" : "false", sinks[i].connected ? "true" : "false");
    }
    strcpy(json + len, "]}");
    const esp_err_t err = send_json(req, json);
    free(sinks);
    free(json);
    return err;
}

// POST /api/bluetooth?on=0|1; ?sends=0|1 (the direction); ?forget=1 (everything paired)
// Receiving: ?pair=0|1 (open to new phones for three minutes)
// Sending: ?search=1, ?connect=<id>, ?connect=none, ?here=0|1 (this speaker plays as well)
static esp_err_t bluetooth_post(httpd_req_t *req)
{
    int on = query_int(req, "on", -1), pair = query_int(req, "pair", -1), forget = query_int(req, "forget", -1);
    int sends = query_int(req, "sends", -1), here = query_int(req, "here", -1), search = query_int(req, "search", -1);
    char q[96], id[16] = "";
    uint8_t addr[6];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) httpd_query_key_value(q, "connect", id, sizeof(id));
    const bool leave = !strcmp(id, "none");
    if (id[0] && !leave && (strlen(id) != 12 || sscanf(id, "%2hhx%2hhx%2hhx%2hhx%2hhx%2hhx", &addr[0], &addr[1], &addr[2], &addr[3], &addr[4], &addr[5]) != 6)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "connect = an id from GET /api/bluetooth, or none");
    }
    if (on < 0 && pair < 0 && forget != 1 && sends < 0 && here < 0 && search != 1 && !id[0]) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "on, sends, pair or here = 0 or 1, search=1, connect=<id>, or forget=1");
    }
    if (!bluetooth_there()) return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "No Bluetooth: the ESP32 is missing");
    if ((sends >= 0 && bluetooth_set_sends(sends != 0) != ESP_OK) || (here >= 0 && bluetooth_set_plays_here(here != 0) != ESP_OK)) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not save it");
    }
    if (on >= 0 && bluetooth_set_enabled(on != 0) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not save it");
    }
    esp_err_t err = ESP_OK;
    if (forget == 1) bluetooth_forget();
    if (search == 1) err = bluetooth_search();
    if (leave) err = bluetooth_disconnect();
    else if (id[0]) err = bluetooth_connect(addr);
    if (pair >= 0 && (pair || bluetooth_enabled())) err = bluetooth_pair(pair != 0);
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not save it");
    return send_json(req, "{\"ok\":true}");
}
#endif

#if CONFIG_ARIA_MIC
// POST /api/mic?follow=0|1 (the volume follows the noise in the room), ?check=1 (plays a tone and listens for it)
static esp_err_t mic_post(httpd_req_t *req)
{
    const int follow = query_int(req, "follow", -1), check = query_int(req, "check", -1);
    if (follow < 0 && check != 1) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "follow = 0 or 1, or check=1");
    if (follow >= 0 && mic_set_follows_noise(follow != 0) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not save it");
    }
    if (check == 1 && mic_check() != ESP_OK) {
        httpd_resp_set_status(req, "409 Conflict");
        return httpd_resp_sendstr(req, "Only while nothing plays here");
    }
    return send_json(req, "{\"ok\":true}");
}
#endif

#if CONFIG_ARIA_OPTICAL
// POST /api/optical?on=0|1
static esp_err_t optical_post(httpd_req_t *req)
{
    int on = query_int(req, "on", -1);
    if (on < 0) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "on=0 or on=1");
    const esp_err_t err = optical_set_enabled(on != 0);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, err == ESP_ERR_NO_MEM ?
                                   "The optical output does not start: too little memory is free" : "The optical output does not start");
    }
    return send_json(req, on ? "{\"enabled\":true}" : "{\"enabled\":false}");
}
#endif

#if CONFIG_ARIA_SYNC
// POST /api/delay?ms=0 to 500: what is connected to this speaker is that late; a group makes up for it
static esp_err_t delay_post(httpd_req_t *req)
{
    if (output_delay_set(query_int(req, "ms", -1)) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ms=0 to 500");
    }
    char json[32];
    snprintf(json, sizeof(json), "{\"delay_ms\":%d}", output_delay_ms());
    return send_json(req, json);
}
#endif

// GET /api/update; POST /api/update?cmd=check, ?cmd=install (now, whatever plays) or ?auto=0|1
static esp_err_t update_handler(httpd_req_t *req)
{
    if (req->method == HTTP_POST) {
        char q[32], cmd[12] = "";
        if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) httpd_query_key_value(q, "cmd", cmd, sizeof(cmd));
        const int on = query_int(req, "auto", -1);
        if (on >= 0) {
            update_set_auto(on != 0);
        } else if (!strcmp(cmd, "check")) {
            update_check();
        } else if (!strcmp(cmd, "install")) {
            if (update_install() == ESP_ERR_NOT_FOUND) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "There is nothing newer");
        } else {
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "cmd=check, cmd=install or auto=0|1");
        }
    }
    char *json = malloc(UPDATE_JSON_SIZE);
    if (!json) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    update_json(json, UPDATE_JSON_SIZE);
    esp_err_t err = send_json(req, json);
    free(json);
    return err;
}

static esp_err_t reboot_post(httpd_req_t *req)
{
    httpd_resp_sendstr(req, "restarting\n");
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    return ESP_OK;
}

static esp_err_t reset_post(httpd_req_t *req)
{
    ESP_LOGW(TAG, "factory reset");
    httpd_resp_sendstr(req, "resetting\n");
    xTaskCreate(restart_task, "restart", 3072, (void *)1, 5, NULL);
    return ESP_OK;
}

// curl --data-binary @build/aria.bin http://aria.local/ota
static esp_err_t ota_post(httpd_req_t *req)
{
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    esp_ota_handle_t ota;
    if (!part || esp_ota_begin(part, req->content_len, &ota) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota begin failed");
    }
    ESP_LOGI(TAG, "OTA: %d bytes -> %s", req->content_len, part->label);

    EXT_RAM_BSS_ATTR static char buf[4096];
    int remaining = req->content_len;
    update_show(0);
    while (remaining > 0) {
        int n = httpd_req_recv(req, buf, remaining < (int)sizeof(buf) ? remaining : (int)sizeof(buf));
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (n <= 0 || esp_ota_write(ota, buf, n) != ESP_OK) {
            esp_ota_abort(ota);
            update_show(-1);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota write failed");
        }
        remaining -= n;
        update_show((int)(100 - 100LL * remaining / req->content_len));
    }
    if (esp_ota_end(ota) != ESP_OK || esp_ota_set_boot_partition(part) != ESP_OK) {
        update_show(-1);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "image invalid");
    }
    update_try(part, "", false);
    httpd_resp_sendstr(req, "OTA ok, rebooting\n");
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    return ESP_OK;
}

// While the setup access point is open, send every unknown URL (phones probing for a
// captive portal) to the setup page.
static esp_err_t not_found(httpd_req_t *req, httpd_err_code_t code)
{
    if (net_setup_ap()[0]) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
        return httpd_resp_send(req, NULL, 0);
    }
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    return ESP_FAIL;
}

// The page for all speakers comes from one of them and talks to each. Browsers allow that only if the others say so:
// for pages from this network, not from the internet.
static bool is_home_origin(const char *origin)
{
    if (strncmp(origin, "http://", 7)) return false;
    const char *host = origin + 7;
    const size_t n = strcspn(host, ":/");
    if (n > 6 && !strncmp(host + n - 6, ".local", 6)) return true;
    unsigned a, b, c, d;
    int len = 0;
    if (sscanf(host, "%3u.%3u.%3u.%3u%n", &a, &b, &c, &d, &len) != 4 || (size_t)len != n) return false;
    return a == 10 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) || (a == 169 && b == 254);
}

static esp_err_t any_request(httpd_req_t *req)
{
    static char origin[80];   // sent with the answer; the server handles one request at a time
    const httpd_uri_t *u = req->user_ctx;
    if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) == ESP_OK && is_home_origin(origin)) {
        httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", origin);
        httpd_resp_set_hdr(req, "Vary", "Origin");
    }
    req->user_ctx = u->user_ctx;
    return u->handler(req);
}

static httpd_handle_t s_server;

typedef struct {
    void (*what)(void *);
    void *arg;
    TaskHandle_t from;
} run_t;

static void run_it(void *arg)
{
    run_t *r = arg;
    const TaskHandle_t from = r->from;
    r->what(r->arg);
    xTaskNotifyGive(from);   // r is gone now
}

esp_err_t control_run(void (*what)(void *), void *arg)
{
    run_t r = {what, arg, xTaskGetCurrentTaskHandle()};
    const esp_err_t err = httpd_queue_work(s_server, run_it, &r);
    if (err == ESP_OK) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    return err;
}

esp_err_t control_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.recv_wait_timeout = 15;
    cfg.max_uri_handlers = 48;
    cfg.lru_purge_enable = true;   // phones open many sockets while probing a portal
    httpd_handle_t server;
    esp_err_t err = httpd_start(&server, &cfg);
    if (err != ESP_OK) {
        return err;
    }
    s_server = server;
    static const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = root_get},
        {.uri = "/speaker", .method = HTTP_GET, .handler = asset_get, .user_ctx = (void *)&A_INDEX},
        {.uri = "/api/speakers", .method = HTTP_GET, .handler = speakers_get},
        {.uri = "/api/groups", .method = HTTP_GET, .handler = groups_handler},
        {.uri = "/api/groups", .method = HTTP_POST, .handler = groups_handler},
        {.uri = "/manifest.json", .method = HTTP_GET, .handler = asset_get, .user_ctx = (void *)&A_MANIFEST},
        {.uri = "/icon.svg", .method = HTTP_GET, .handler = asset_get, .user_ctx = (void *)&A_SVG},
        {.uri = "/icon-180.png", .method = HTTP_GET, .handler = asset_get, .user_ctx = (void *)&A_180},
        {.uri = "/icon-512.png", .method = HTTP_GET, .handler = asset_get, .user_ctx = (void *)&A_512},
        {.uri = "/status", .method = HTTP_GET, .handler = status_get},
        {.uri = "/volume", .method = HTTP_GET, .handler = volume_get},
        {.uri = "/mute", .method = HTTP_GET, .handler = mute_get},
        {.uri = "/tone", .method = HTTP_GET, .handler = tone_get},
        {.uri = "/i2s", .method = HTTP_GET, .handler = i2s_get},
        {.uri = "/name", .method = HTTP_GET, .handler = name_send},
        {.uri = "/name", .method = HTTP_POST, .handler = name_post},
        {.uri = "/api/wifi/scan", .method = HTTP_GET, .handler = scan_get},
        {.uri = "/api/wifi", .method = HTTP_POST, .handler = wifi_post},
        {.uri = "/api/usb", .method = HTTP_POST, .handler = usb_post},
#if CONFIG_ARIA_TOUCH
        {.uri = "/touch", .method = HTTP_GET, .handler = asset_get, .user_ctx = (void *)&A_TOUCH},
        {.uri = "/api/touch", .method = HTTP_GET, .handler = touch_get},
        {.uri = "/api/touch", .method = HTTP_POST, .handler = touch_post},
#endif
        {.uri = "/api/display", .method = HTTP_POST, .handler = display_post},
#if CONFIG_ARIA_OPTICAL
        {.uri = "/api/optical", .method = HTTP_POST, .handler = optical_post},
#endif
#if CONFIG_ARIA_LINE_IN
        {.uri = "/api/linein", .method = HTTP_POST, .handler = linein_post},
#endif
#if CONFIG_ARIA_BLUETOOTH
        {.uri = "/api/bluetooth", .method = HTTP_GET, .handler = bluetooth_get},
        {.uri = "/api/bluetooth", .method = HTTP_POST, .handler = bluetooth_post},
#endif
#if CONFIG_ARIA_MIC
        {.uri = "/api/mic", .method = HTTP_POST, .handler = mic_post},
#endif
        {.uri = "/api/chime", .method = HTTP_POST, .handler = chime_post},
        {.uri = "/api/sleep", .method = HTTP_POST, .handler = sleep_post},
        {.uri = "/api/control", .method = HTTP_POST, .handler = control_post},
        {.uri = "/api/eq", .method = HTTP_GET, .handler = eq_get},
        {.uri = "/api/eq", .method = HTTP_POST, .handler = eq_post},
#if CONFIG_ARIA_SYNC
        {.uri = "/api/channel", .method = HTTP_POST, .handler = channel_post},
        {.uri = "/api/group", .method = HTTP_GET, .handler = group_get},
        {.uri = "/api/group", .method = HTTP_POST, .handler = group_post},
        {.uri = "/api/delay", .method = HTTP_POST, .handler = delay_post},
#endif
#if CONFIG_FREERTOS_USE_TRACE_FACILITY && CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
        {.uri = "/api/tasks", .method = HTTP_GET, .handler = tasks_get},
#endif
        {.uri = "/api/limit", .method = HTTP_POST, .handler = limit_post},
        {.uri = "/api/update", .method = HTTP_GET, .handler = update_handler},
        {.uri = "/api/update", .method = HTTP_POST, .handler = update_handler},
        {.uri = "/api/reboot", .method = HTTP_POST, .handler = reboot_post},
        {.uri = "/api/reset", .method = HTTP_POST, .handler = reset_post},
        {.uri = "/ota", .method = HTTP_POST, .handler = ota_post},
        {.uri = "/ota", .method = HTTP_OPTIONS, .handler = ota_options},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_uri_t u = uris[i];
        u.handler = any_request;
        u.user_ctx = (void *)&uris[i];
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &u));
    }
    link_test_register(server);
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, not_found);
    return ESP_OK;
}
