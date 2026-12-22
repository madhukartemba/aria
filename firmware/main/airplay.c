// AirPlay: connects the receiver in components/airplay2 (AirPlay 2 and 1) to the audio
// core, and controls the sender: AirPlay 2 over the session, AirPlay 1 over DACP.

#include "airplay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "airplay2.h"
#include "audio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include "name.h"

static const char *TAG = "airplay";

#define TICK_MS        250     // follow_task()
#define VOLUME_ECHO_MS 1500    // the sender repeats a volume we told it

static SemaphoreHandle_t s_lock;    // guards what follows
static uint32_t s_id;               // audio session, 0 = none
static uint32_t s_rate = 44100;
static bool s_playing;              // the sender is playing (even if we are cut off)
static bool s_connected;
static char s_ip[16], s_name[64];
static int s_version;
static airplay2_track_t s_track;
static int64_t s_track_us;          // when s_track.position_s was right
static char s_dacp[24], s_token[16];

// ---- receiver callbacks -----------------------------------------------------

static void begin(void)   // holds s_lock
{
    const audio_stream_cfg_t cfg = {
        .source = "airplay",
        .sample_rate = s_rate,
        .render = airplay2_render,
    };
    s_id = audio_stream_begin(&cfg);
}

static void dacp_lookup_task(void *arg);

static void on_playing(bool playing)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (playing && !audio_stream_active(s_id)) {
        // Repeated while playing (seek, next track): only a new play may take the
        // speaker from another source; otherwise check_resume() waits for it.
        if (!s_playing || !s_id) begin();
    } else if (s_id) {
        audio_stream_pause(s_id, !playing);
    }
    if (playing && !s_playing) s_track_us = esp_timer_get_time();
    s_playing = playing;
    s_connected = true;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "%s", playing ? "playing" : "paused");
}

static void on_ended(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    audio_stream_stop(s_id);
    s_id = 0;
    s_playing = s_connected = false;
    s_ip[0] = s_name[0] = '\0';
    memset(&s_track, 0, sizeof(s_track));
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "disconnected");
}

static void on_rate(uint32_t hz)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (hz != s_rate) {
        s_rate = hz;
        if (audio_stream_active(s_id)) begin();
    }
    xSemaphoreGive(s_lock);
}

static void on_track(const airplay2_track_t *t)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (t->title[0] || t->artist[0] || t->album[0]) {   // else it is only about progress
        strlcpy(s_track.title, t->title, sizeof(s_track.title));
        strlcpy(s_track.artist, t->artist, sizeof(s_track.artist));
        strlcpy(s_track.album, t->album, sizeof(s_track.album));
    }
    if (t->duration_s) {
        s_track.duration_s = t->duration_s;
        s_track.position_s = t->position_s;
        s_track_us = esp_timer_get_time();
    }
    xSemaphoreGive(s_lock);
}

static void on_client(uint32_t ip, int version, const char *name)
{
    struct in_addr a = {.s_addr = ip};
    xSemaphoreTake(s_lock, portMAX_DELAY);
    inet_ntoa_r(a, s_ip, sizeof(s_ip));
    if (name) strlcpy(s_name, name, sizeof(s_name));
    s_version = version;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "AirPlay %d from %s (%s)", version, name ? name : "?", s_ip);
}

static void on_remote(const char *dacp_id, const char *token)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool changed = strcmp(dacp_id, s_dacp) != 0;
    strlcpy(s_dacp, dacp_id, sizeof(s_dacp));
    strlcpy(s_token, token, sizeof(s_token));
    xSemaphoreGive(s_lock);
    if (changed && dacp_id[0]) {
        xTaskCreate(dacp_lookup_task, "airplay_dacp", 4096, NULL, 4, NULL);
    }
}

// AirPlay volume: 0 dB (max) .. -30 dB, -144 = mute. Map onto our 0..100 scale.
static volatile int s_sender_volume = -1;   // where the sender's slider is, 0..100
static volatile uint32_t s_told_ms;         // when we last moved it

static void on_volume(float db)
{
    int v = db > -30.0f ? (int)((db + 30.0f) / 30.0f * 100.0f + 0.5f) : 0;
    if (s_sender_volume >= 0 && abs(v - s_sender_volume) <= 2 &&
        esp_log_timestamp() - s_told_ms < VOLUME_ECHO_MS) {
        return;   // our own change coming back; Aria's volume may have moved on
    }
    s_sender_volume = v;
    audio_set_volume(v, true);
    ESP_LOGI(TAG, "volume %.2f dB -> %d", db, v);
}

static float get_volume_db(void)
{
    int v = audio_get_volume();
    return v > 0 ? v * 0.3f - 30.0f : -144.0f;
}

static void get_name(char *out, size_t n)
{
    name_get(out, n);
}

// AirPlay 2: move the sender's slider when the volume is changed here. In steps, as
// Shairport Sync does: a big jump makes Apple Music on macOS change its own volume.
static void tell_volume(int to)
{
    int v = s_sender_volume;
    while (v != to) {
        v = abs(to - v) <= 9 ? to : to > v ? v + 9 : v - 9;
        s_sender_volume = v;
        s_told_ms = esp_log_timestamp();
        if (airplay2_notify_volume(v / 100.0f) == 0) break;
    }
    s_sender_volume = to;   // even if it failed: do not keep trying
}

static void follow_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
        xSemaphoreTake(s_lock, portMAX_DELAY);
        // Another source cut us off, but the sender is still playing: carry on once it
        // is over.
        if (s_playing && audio_stream_may_resume(s_id)) {
            ESP_LOGI(TAG, "speaker is free again, resuming");
            begin();
        }
        bool follow = s_playing && s_version == 2 && audio_stream_active(s_id) && s_sender_volume >= 0;
        xSemaphoreGive(s_lock);
        int v = audio_get_volume();
        if (follow && v != s_sender_volume && airplay2_can_command()) {
            tell_volume(v);
        }
    }
}

// ---- state for the web app ----------------------------------------------------

void airplay_client(char *ip, size_t ip_size, char *name, size_t name_size)
{
    ip[0] = name[0] = '\0';
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_connected) {
        strlcpy(ip, s_ip, ip_size);
        strlcpy(name, s_name, name_size);
    }
    xSemaphoreGive(s_lock);
}

int airplay_version(void)
{
    return s_connected ? s_version : 0;
}

void airplay_track(char *title, char *artist, char *album, size_t n)
{
    title[0] = artist[0] = album[0] = '\0';
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(title, s_track.title, n);
    strlcpy(artist, s_track.artist, n);
    strlcpy(album, s_track.album, n);
    xSemaphoreGive(s_lock);
}

void airplay_position(uint32_t *pos_ms, uint32_t *dur_ms)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *dur_ms = s_track.duration_s * 1000;
    int64_t pos = (int64_t)s_track.position_s * 1000;
    if (s_playing) pos += (esp_timer_get_time() - s_track_us) / 1000;
    *pos_ms = pos > *dur_ms ? *dur_ms : (uint32_t)pos;
    xSemaphoreGive(s_lock);
}

// ---- DACP: an AirPlay 1 sender's remote-control service -----------------------
//
// The sender sends "DACP-ID: <hex>" and "Active-Remote: <token>" and advertises
// _dacp._tcp as "iTunes_Ctrl_<DACP-ID>". Requests carry the token. (macOS answers volume
// requests with 200 OK and ignores them, so volume is not sent back.)

static SemaphoreHandle_t s_dacp_lock;   // one lookup or request at a time; guards these:
static char s_dacp_id[24];
static uint16_t s_dacp_port;            // of s_dacp_id, 0 = unknown

typedef struct {
    char ip[16], id[24], token[16];
} remote_t;

static bool current_remote(remote_t *r)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool have = s_dacp[0] && s_token[0];
    strlcpy(r->ip, s_ip, sizeof(r->ip));
    strlcpy(r->id, s_dacp, sizeof(r->id));
    strlcpy(r->token, s_token, sizeof(r->token));
    xSemaphoreGive(s_lock);
    return have;
}

// Takes 3 s. (Asking for the one SRV record would be quicker but often gets no answer.)
// Caller holds s_dacp_lock.
static void dacp_lookup(const remote_t *r)
{
    static const char PREFIX[] = "iTunes_Ctrl_";
    mdns_result_t *res = NULL;
    s_dacp_port = 0;
    strlcpy(s_dacp_id, r->id, sizeof(s_dacp_id));
    if (mdns_query_ptr("_dacp", "_tcp", 3000, 16, &res) == ESP_OK) {
        for (mdns_result_t *m = res; m; m = m->next) {
            if (m->instance_name && !strncasecmp(m->instance_name, PREFIX, sizeof(PREFIX) - 1) &&
                strtoull(m->instance_name + sizeof(PREFIX) - 1, NULL, 16) == strtoull(r->id, NULL, 16)) {
                s_dacp_port = m->port;
            }
        }
    }
    mdns_query_results_free(res);
    ESP_LOGI(TAG, "remote control of %s: port %u", r->ip, s_dacp_port);
}

// Look the port up when a session starts, so the first button press is quick.
static void dacp_lookup_task(void *arg)
{
    remote_t r;
    xSemaphoreTake(s_dacp_lock, portMAX_DELAY);
    if (current_remote(&r) && (strcmp(r.id, s_dacp_id) != 0 || !s_dacp_port)) {
        dacp_lookup(&r);
    }
    xSemaphoreGive(s_dacp_lock);
    vTaskDelete(NULL);
}

// Returns the HTTP status, 0 if there was no answer.
static int dacp_get(const remote_t *r, uint16_t port, const char *cmd)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return 0;
    struct timeval tv = {.tv_sec = 2};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
    inet_pton(AF_INET, r->ip, &a.sin_addr);
    int status = 0;
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0) {
        char buf[256];
        int n = snprintf(buf, sizeof(buf), "GET /ctrl-int/1/%s HTTP/1.1\r\nHost: %s:%u\r\n"
                         "Active-Remote: %s\r\nConnection: close\r\n\r\n", cmd, r->ip, port, r->token);
        if (send(fd, buf, n, 0) == n && (n = recv(fd, buf, sizeof(buf) - 1, 0)) > 0) {
            buf[n] = '\0';
            sscanf(buf, "HTTP/%*s %d", &status);
        }
    }
    close(fd);
    return status;
}

bool airplay_has_remote(void)
{
    remote_t r;
    return s_lock && (s_version == 2 ? airplay2_can_command() : current_remote(&r));
}

esp_err_t airplay_remote(const char *cmd, char *err, size_t err_size)
{
    if (airplay_version() == 2) {
        int status = airplay2_command(!strcmp(cmd, "nextitem") ? AIRPLAY2_NEXT :
                                      !strcmp(cmd, "previtem") ? AIRPLAY2_PREVIOUS : AIRPLAY2_PLAYPAUSE);
        if (status >= 200 && status < 300) return ESP_OK;
        if (!status) strlcpy(err, "The AirPlay sender did not answer", err_size);
        else snprintf(err, err_size, "The AirPlay sender refused (%d)", status);
        return ESP_FAIL;
    }
    remote_t r;
    if (!current_remote(&r)) {
        strlcpy(err, "The AirPlay sender offers no remote control", err_size);
        return ESP_ERR_NOT_SUPPORTED;
    }
    xSemaphoreTake(s_dacp_lock, portMAX_DELAY);
    int status = 0;
    bool looked_up = strcmp(r.id, s_dacp_id) != 0 || !s_dacp_port;
    if (looked_up) dacp_lookup(&r);
    if (s_dacp_port) status = dacp_get(&r, s_dacp_port, cmd);
    if (!status && !looked_up) {   // the port may have changed
        dacp_lookup(&r);
        if (s_dacp_port) status = dacp_get(&r, s_dacp_port, cmd);
    }
    uint16_t port = s_dacp_port;
    xSemaphoreGive(s_dacp_lock);
    ESP_LOGI(TAG, "%s -> %d", cmd, status);
    if (status >= 200 && status < 300) {
        return ESP_OK;
    }
    if (!port) strlcpy(err, "Could not find the AirPlay sender's remote control", err_size);
    else if (!status) strlcpy(err, "The AirPlay sender did not answer", err_size);
    else snprintf(err, err_size, "The AirPlay sender refused (%d)", status);
    return ESP_FAIL;
}

// ---- start --------------------------------------------------------------------

void airplay_name_changed(void)
{
    airplay2_name_changed();
}

esp_err_t airplay_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_dacp_lock = xSemaphoreCreateMutex();
    static const airplay2_port_t port = {
        .get_name = get_name,
        .get_volume_db = get_volume_db,
        .set_volume_db = on_volume,
        .playing = on_playing,
        .ended = on_ended,
        .rate = on_rate,
        .track = on_track,
        .client = on_client,
        .remote = on_remote,
        .playout_us = audio_playout_us,
    };
    esp_err_t err = airplay2_start(&port);
    if (err != ESP_OK) {
        return err;
    }
    return xTaskCreate(follow_task, "airplay", 4096, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
