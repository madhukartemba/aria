#include "bluetooth.h"

#if CONFIG_ARIA_BLUETOOTH

#include <stdio.h>
#include <string.h>
#include "audio.h"
#include "bt_codec.h"
#include "bt_feed.h"
#include "bt_send.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "transport.h"

static const char *TAG = "bt send";

#define SAVED         8               // headphones that are remembered
#define FOUND         12
#define SEARCH_UNITS  8               // of 1.28 s
#define CONNECT_US    15000000LL      // then they are not there
#define RETRY_US      60000000LL      // calling takes seconds of the antenna, so seldom, and only when there is something to hear
#define COMMAND_US    5000000LL       // no answer to a command: ask again
#define REST_US       10000000LL      // silent for this long: let the headphones save power
#define SOUND_LEVEL   (4 << 16)
#define VOLUME_STEP   3
#define FIRST_VOLUME  40              // of headphones, at most; -30 dB
#define HEADPHONES_MS 60              // of delay, if they do not say
#define OUTPUT_MS     30              // a packet, and its way through the air

static SemaphoreHandle_t s_lock;      // the lists, addresses and names
static bluetooth_sink_t s_saved[SAVED], s_found[FOUND];
static int s_saved_n, s_found_n;
static uint8_t s_peer[ESP_BD_ADDR_LEN], s_wanted[ESP_BD_ADDR_LEN];

static volatile enum { NONE, CONNECTING, CONNECTED } s_link;
static volatile enum { REST, ASKED, READY, STARTING, PLAYING, STOPPING } s_media;
static volatile int64_t s_command_at, s_connect_at, s_heard_at;
static volatile bool s_up, s_search, s_searching, s_connect, s_leave, s_leaving, s_lost, s_no_answer, s_save, s_here, s_again;
static volatile int s_button, s_sink_delay;
static int s_volume = -1, s_room = -1;   // of headphones, and what the speaker goes back to; -1: none
static volatile uint16_t s_mtu;
static volatile esp_a2d_conn_hdl_t s_conn;
static feed_t s_feed;

static void lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

static int find(const bluetooth_sink_t *list, int n, const uint8_t *addr)
{
    for (int i = 0; i < n; i++) {
        if (!memcmp(list[i].addr, addr, ESP_BD_ADDR_LEN)) return i;
    }
    return -1;
}

// ---- sound ----------------------------------------------------------------------

void bt_send_write(const int32_t *pcm, uint32_t frames, uint32_t rate)
{
    if (!s_up || s_link != CONNECTED) return;
    if (!pcm) return;
    for (uint32_t i = 0; i < 2 * frames; i += 3) {
        if (pcm[i] > SOUND_LEVEL || pcm[i] < -SOUND_LEVEL) {
            const int64_t now = esp_timer_get_time();
            if (now - s_heard_at > REST_US) bluetooth_wake();   // else the task looks soon enough by itself
            s_heard_at = now;
            break;
        }
    }
    feed_write(&s_feed, pcm, frames, rate);
}

// 128 to 1024 frames for the encoder
static void on_need(int16_t *pcm, size_t frames)
{
    feed_read(&s_feed, pcm, frames);
}

// ---- events, from the stack's task ------------------------------------------------

static void take_name(char *out, size_t size, const void *name, size_t len)
{
    if (len >= size) {
        len = size - 1;
        while (len && ((const uint8_t *)name)[len] >> 6 == 2) len--;   // not in the middle of a character
    }
    memcpy(out, name, len);
    out[len] = '\0';
}

static void found(esp_bt_gap_cb_param_t *p)
{
    uint32_t kind = 0;
    bluetooth_sink_t sink = {0};
    memcpy(sink.addr, p->disc_res.bda, ESP_BD_ADDR_LEN);
    for (int i = 0; i < p->disc_res.num_prop; i++) {
        const esp_bt_gap_dev_prop_t *prop = &p->disc_res.prop[i];
        if (prop->type == ESP_BT_GAP_DEV_PROP_COD) {
            memcpy(&kind, prop->val, sizeof(kind));
        } else if (prop->type == ESP_BT_GAP_DEV_PROP_BDNAME && prop->len > 0) {
            take_name(sink.name, sizeof(sink.name), prop->val, strnlen(prop->val, prop->len));
        } else if (prop->type == ESP_BT_GAP_DEV_PROP_EIR && !sink.name[0]) {
            uint8_t len = 0, *name = esp_bt_gap_resolve_eir_data(prop->val, ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, &len);
            if (!name) name = esp_bt_gap_resolve_eir_data(prop->val, ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, &len);
            if (name) take_name(sink.name, sizeof(sink.name), name, len);
        }
    }
    const bool plays = esp_bt_gap_is_valid_cod(kind) && (esp_bt_gap_get_cod_srvc(kind) & ESP_BT_COD_SRVC_RENDERING);
    lock();
    int at = find(s_found, s_found_n, sink.addr);
    if (at < 0 && plays && s_found_n < FOUND) {
        at = s_found_n++;
        s_found[at] = sink;
    }
    if (at >= 0 && sink.name[0]) strlcpy(s_found[at].name, sink.name, sizeof(sink.name));   // may come later
    unlock();
}

void bt_send_gap(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *p)
{
    switch (event) {
    case ESP_BT_GAP_DISC_RES_EVT:
        found(p);
        break;
    case ESP_BT_GAP_DISC_STATE_CHANGED_EVT:
        s_searching = p->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STARTED;
        break;
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        // Only who was chosen in the app may pair: without digits to compare the stack itself lets anybody in
        lock();
        const bool ours = !memcmp(p->auth_cmpl.bda, s_wanted, ESP_BD_ADDR_LEN) || find(s_saved, s_saved_n, p->auth_cmpl.bda) >= 0;
        unlock();
        if (!ours) esp_bt_gap_remove_bond_device(p->auth_cmpl.bda);
        break;
    case ESP_BT_GAP_PIN_REQ_EVT: {    // headphones from before 2007
        lock();
        const bool asked = !memcmp(p->pin_req.bda, s_wanted, ESP_BD_ADDR_LEN);
        unlock();
        esp_bt_pin_code_t zeros = {'0', '0', '0', '0'};
        esp_bt_gap_pin_reply(p->pin_req.bda, asked && !p->pin_req.min_16_digit, 4, zeros);
        break;
    }
    case ESP_BT_GAP_READ_REMOTE_NAME_EVT:
        if (p->read_rmt_name.stat == ESP_BT_STATUS_SUCCESS && s_link == CONNECTED) {
            const char *name = (const char *)p->read_rmt_name.rmt_name;
            lock();
            const int at = find(s_saved, s_saved_n, s_peer);
            if (at >= 0 && strncmp(s_saved[at].name, name, sizeof(s_saved[at].name) - 1)) {
                take_name(s_saved[at].name, sizeof(s_saved[at].name), name, strlen(name));
                s_save = true;
            }
            unlock();
        }
        break;
    default:
        break;
    }
    bluetooth_wake();
}

static void connected(const uint8_t *addr)
{
    lock();
    int at = find(s_saved, s_saved_n, addr);
    const bool chosen = !memcmp(addr, s_wanted, ESP_BD_ADDR_LEN);
    const bool welcome = at >= 0 || chosen;
    if (welcome) {                    // to the front of the list
        bluetooth_sink_t sink = {0};
        if (at >= 0) {
            sink = s_saved[at];
        } else {
            memcpy(sink.addr, addr, ESP_BD_ADDR_LEN);
            const int seen = find(s_found, s_found_n, addr);
            if (seen >= 0) strlcpy(sink.name, s_found[seen].name, sizeof(sink.name));
            if (s_saved_n < SAVED) s_saved_n++;
            at = s_saved_n - 1;
        }
        memmove(s_saved + 1, s_saved, at * sizeof(s_saved[0]));
        s_saved[0] = sink;
        memcpy(s_peer, addr, ESP_BD_ADDR_LEN);
        s_save = true;
    }
    unlock();
    esp_bd_addr_t to;
    memcpy(to, addr, sizeof(to));
    if (!welcome) {
        ESP_LOGW(TAG, "refused somebody who was not chosen");
        esp_a2d_source_disconnect(to);
        return;
    }
    s_media = REST;
    s_leaving = s_no_answer = false;
    s_sink_delay = 0;
    s_heard_at = 0;
    s_link = CONNECTED;
    esp_bt_gap_read_remote_name(to);
    ESP_LOGI(TAG, "connected");
}

void bt_send_a2dp(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *p)
{
    switch (event) {
    case ESP_A2D_CONNECTION_STATE_EVT:
        if (p->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
            s_conn = p->conn_stat.conn_hdl;
            s_mtu = p->conn_stat.audio_mtu;
            connected(p->conn_stat.remote_bda);
        } else if (p->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
            if (s_link == CONNECTED && !memcmp(p->conn_stat.remote_bda, s_peer, ESP_BD_ADDR_LEN)) {
                ESP_LOGI(TAG, "disconnected");
                s_lost = !s_leaving;
                s_link = NONE;
            } else if (s_link == CONNECTING) {
                ESP_LOGI(TAG, "no answer");
                s_no_answer = !s_leaving;
                s_link = NONE;
            }
            if (s_link == NONE) {     // else it was a call to somebody else that failed
                s_media = REST;
                bt_codec_pause();
            }
        }
        break;
    case ESP_A2D_AUDIO_STATE_EVT:     // the headphones may stop as well
        if (p->audio_stat.state != ESP_A2D_AUDIO_STATE_STARTED && s_media == PLAYING) {
            bt_codec_pause();
            s_media = REST;
            s_command_at = esp_timer_get_time();
        }
        break;
    case ESP_A2D_AUDIO_CFG_EVT:
        bt_codec_agreed(&p->audio_cfg.mcc);
        break;
    case ESP_A2D_MEDIA_CTRL_ACK_EVT: {
        const bool ok = p->media_ctrl_stat.status == ESP_A2D_MEDIA_CTRL_ACK_SUCCESS;
        if (s_media == ASKED) s_media = ok ? READY : REST;
        else if (s_media == STARTING) {
            s_media = ok ? PLAYING : REST;
            if (ok) bt_codec_send(s_conn, s_mtu);
        } else if (s_media == STOPPING) {
            s_media = REST;
        }
        if (!ok) ESP_LOGW(TAG, "command %d: %d", p->media_ctrl_stat.cmd, p->media_ctrl_stat.status);
        break;
    }
    case ESP_A2D_REPORT_SNK_DELAY_VALUE_EVT:
        s_sink_delay = p->a2d_report_delay_value_stat.delay_value / 10;
        break;
    default:
        break;
    }
    bluetooth_wake();
}

void bt_send_button(int code)
{
    s_button = code;                  // may take a while to pass on, so not here
    bluetooth_wake();
}

// ---- from the Bluetooth task --------------------------------------------------------

static void save(void)
{
    bluetooth_sink_t list[SAVED];
    lock();
    const int n = s_saved_n;
    memcpy(list, s_saved, sizeof(list));
    unlock();
    nvs_handle_t h;
    if (nvs_open("device", NVS_READWRITE, &h) != ESP_OK) return;
    const esp_err_t err = n ? nvs_set_blob(h, "bt_sinks", list, n * sizeof(list[0])) : nvs_erase_key(h, "bt_sinks");
    if (s_volume >= 0) nvs_set_u8(h, "bt_volume", s_volume);
    if (s_room >= 0) nvs_set_u8(h, "bt_room", s_room);    // the power may go while headphones are in use
    else nvs_erase_key(h, "bt_room");
    if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) nvs_commit(h);
    nvs_close(h);
}

static void press(int code)
{
    if (code == ESP_AVRC_PT_CMD_VOL_UP || code == ESP_AVRC_PT_CMD_VOL_DOWN) {
        const int volume = audio_get_volume() + (code == ESP_AVRC_PT_CMD_VOL_UP ? VOLUME_STEP : -VOLUME_STEP);
        audio_set_volume(volume < 0 ? 0 : volume > 100 ? 100 : volume, true);
        return;
    }
    transport_t t;
    transport_get(&t);
    transport_cmd_t cmd = TRANSPORT_PLAYPAUSE;
    if (code == ESP_AVRC_PT_CMD_FORWARD) cmd = TRANSPORT_NEXT;
    else if (code == ESP_AVRC_PT_CMD_BACKWARD) cmd = TRANSPORT_PREV;
    else if ((code == ESP_AVRC_PT_CMD_PLAY) == t.playing) return;   // it is that already
    char err[96];
    if (transport_command(cmd, 0, err, sizeof(err)) != ESP_OK) ESP_LOGW(TAG, "button: %s", err);
}

// Out of reach or switched off: the music pauses, as on a phone, instead of going on aloud in the room.
static void pause_music(void)
{
    transport_t t;
    transport_get(&t);
    if (!t.playing) return;
    press(ESP_AVRC_PT_CMD_PAUSE);
    for (int i = 0; i < 20 && t.playing; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        transport_get(&t);
    }
}

static void command(esp_a2d_media_ctrl_t cmd, int next)
{
    s_media = next;                   // before the answer can come
    s_command_at = esp_timer_get_time();
    if (esp_a2d_media_ctrl(cmd) != ESP_OK) s_media = REST;
}

// What is right for a room is far too loud in ears, so headphones have a volume of their own
static void use_volume(bool headphones)
{
    if (headphones == (s_room >= 0)) return;
    const int now = audio_get_volume();
    if (headphones) {
        s_room = now;
        audio_set_volume(s_volume >= 0 ? s_volume : now < FIRST_VOLUME ? now : FIRST_VOLUME, true);
    } else {
        s_volume = now;
        audio_set_volume(s_room, true);
        s_room = -1;
    }
    s_save = true;
}

static void run_media(int64_t now)
{
    const bool sound = s_heard_at && now - s_heard_at < REST_US, late = now - s_command_at > COMMAND_US;
    switch (s_media) {
    case REST:
        if (sound && now - s_command_at > COMMAND_US / 5) command(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY, ASKED);
        break;
    case READY:
        command(ESP_A2D_MEDIA_CTRL_START, STARTING);
        break;
    case PLAYING:
        if (!sound) bt_codec_pause(), command(ESP_A2D_MEDIA_CTRL_SUSPEND, STOPPING);
        break;
    default:
        if (late) s_media = REST;
        break;
    }
}

void bt_send_tick(void)
{
    const int64_t now = esp_timer_get_time();
    esp_bd_addr_t to;
    if (s_save) {
        s_save = false;
        save();
    }
    if (s_lost) {
        pause_music();
        s_lost = false;
    }
    use_volume(s_link == CONNECTED && !s_here);
    audio_silence_dac(s_link == CONNECTED && !s_here);
    if (s_button) {
        const int code = s_button;
        s_button = 0;
        press(code);
    }
    if (s_leave) {
        s_leave = false;
        s_connect = false;
        if (s_link != NONE) {
            s_leaving = true;
            lock();
            memcpy(to, s_link == CONNECTED ? s_peer : s_wanted, sizeof(to));
            unlock();
            esp_a2d_source_disconnect(to);
        }
    }
    if (s_search && s_link != CONNECTING) {
        s_search = false;
        lock();
        s_found_n = 0;
        unlock();
        s_searching = esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, SEARCH_UNITS, 0) == ESP_OK;
    }
    if (s_link == CONNECTING && now - s_connect_at > CONNECT_US) {
        s_no_answer = true;
        s_link = NONE;
    }
    if (s_link == NONE && !s_connect && !s_searching && !s_search && s_saved_n) {
        audio_stats_t st;
        audio_get_stats(&st);
        const bool sound = st.state == AUDIO_PLAYING && !st.paused && st.quiet_ms < 1500;
        if (!s_connect_at || (sound && now - s_connect_at > RETRY_US)) {
            lock();
            memcpy(s_wanted, s_saved[0].addr, sizeof(s_wanted));
            unlock();
            s_connect = true;
        }
    }
    if (s_connect && s_searching) {
        esp_bt_gap_cancel_discovery();   // goes on when that has ended
    } else if (s_connect && s_link == CONNECTED) {
        lock();
        memcpy(to, s_peer, sizeof(to));
        const bool same = !memcmp(s_peer, s_wanted, sizeof(s_peer));
        unlock();
        if (same) {
            s_connect = false;
        } else if (!s_leaving) {      // one at a time
            s_leaving = true;
            esp_a2d_source_disconnect(to);
        }
    } else if (s_connect && s_link == NONE) {
        s_connect = false;
        s_no_answer = false;
        s_connect_at = now;
        s_link = CONNECTING;
        lock();
        memcpy(to, s_wanted, sizeof(to));
        unlock();
        if (esp_a2d_source_connect(to) != ESP_OK) s_link = NONE;
    }
    if (s_link == CONNECTED) run_media(now);
}

esp_err_t bt_send_up(void)
{
    if (!s_feed.ring) {
        int32_t *ring = heap_caps_malloc(FEED_FRAMES * 8, MALLOC_CAP_SPIRAM);
        float *table = heap_caps_malloc(FEED_TABLE * sizeof(float), MALLOC_CAP_SPIRAM);
        if (!ring || !table) {
            heap_caps_free(ring);
            heap_caps_free(table);
            return ESP_ERR_NO_MEM;
        }
        feed_init(&s_feed, ring, table);
    }
    s_link = NONE;
    s_media = REST;
    s_connect_at = s_command_at = 0;
    s_searching = s_leave = s_leaving = s_lost = s_no_answer = false;   // s_search and s_connect may be waiting for this
    s_button = 0;
    esp_err_t err = esp_a2d_source_init();
    static const bt_codec_cb_t sound = {.need = on_need};
    if (err == ESP_OK) err = bt_codec_open(&sound);
    if (err == ESP_OK) err = bt_codec_offer(true);
    s_up = err == ESP_OK;
    if (s_up && !s_saved_n && !s_connect) s_search = true;   // nothing to connect to yet
    return err;
}

void bt_send_radio_lost(void)
{
    if (s_link == CONNECTED) pause_music();
    if (s_link == CONNECTING) s_connect = true;     // not their fault: call again
    s_again = true;
}

void bt_send_down(void)
{
    s_up = false;
    s_link = NONE;
    s_media = REST;
    s_searching = false;
    if (!s_again) s_search = s_connect = false;     // what somebody has just chosen is still wanted after a crash
    s_again = false;
    use_volume(false);
    if (s_save) save();
    s_save = false;
    audio_silence_dac(false);
}

// ---- for bluetooth.c and the web server ------------------------------------------------

bool bt_send_remembers(const uint8_t *addr)
{
    lock();
    const bool yes = find(s_saved, s_saved_n, addr) >= 0;
    unlock();
    return yes;
}

void bt_send_forget(void)
{
    lock();
    s_saved_n = s_found_n = 0;
    unlock();
    s_leave = s_save = true;
    if (!s_up) save();
    s_save = s_up;
}

bool bt_send_connectable(void)
{
    return s_link == NONE && s_saved_n;
}

const char *bt_send_state(void)
{
    return s_link == CONNECTED ? (s_media == PLAYING ? "playing" : "connected") : s_link == CONNECTING || s_connect ? "connecting"
         : s_searching || s_search ? "searching" : s_no_answer ? "no answer" : "waiting";
}

int bt_send_delay_ms(void)
{
    return s_media == PLAYING ? feed_level_ms(&s_feed) + OUTPUT_MS + (s_sink_delay ? s_sink_delay : HEADPHONES_MS) : 0;
}

uint32_t bt_send_gaps(void)
{
    return s_feed.gaps;
}

int bluetooth_sinks(bluetooth_sink_t *out, int max)
{
    int n = 0;
    lock();
    for (int i = 0; i < s_saved_n && n < max; i++) {
        out[n] = s_saved[i];
        out[n].saved = true;
        out[n++].connected = s_link == CONNECTED && !memcmp(s_peer, s_saved[i].addr, ESP_BD_ADDR_LEN);
    }
    for (int i = 0; i < s_found_n && n < max; i++) {
        if (find(s_saved, s_saved_n, s_found[i].addr) < 0) out[n++] = s_found[i];
    }
    unlock();
    return n;
}

void bt_send_search(void)
{
    s_search = true;
    bluetooth_wake();
}

void bt_send_connect(const uint8_t *addr)
{
    lock();
    memcpy(s_wanted, addr, sizeof(s_wanted));
    unlock();
    s_leave = s_no_answer = false;
    s_connect = true;
    bluetooth_wake();
}

bool bluetooth_plays_here(void)
{
    return s_here;
}

esp_err_t bluetooth_set_plays_here(bool on)
{
    s_here = on;
    bluetooth_wake();
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "bt_here", on);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    return err;
}

void bt_send_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) != ESP_OK) return;
    uint8_t here = 0, volume, room;
    if (nvs_get_u8(h, "bt_volume", &volume) == ESP_OK && volume <= 100) s_volume = volume;
    if (nvs_get_u8(h, "bt_room", &room) == ESP_OK && room <= 100) audio_set_volume(room, true);
    size_t size = sizeof(s_saved);
    nvs_get_u8(h, "bt_here", &here);
    if (nvs_get_blob(h, "bt_sinks", s_saved, &size) == ESP_OK && size % sizeof(s_saved[0]) == 0) s_saved_n = size / sizeof(s_saved[0]);
    for (int i = 0; i < s_saved_n; i++) s_saved[i].name[sizeof(s_saved[i].name) - 1] = '\0';
    s_here = here;
    nvs_close(h);
}

#endif
