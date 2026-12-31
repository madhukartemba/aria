#include "bluetooth.h"

#if CONFIG_ARIA_BLUETOOTH

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "bt_codec.h"
#include "bt_radio.h"
#include "bt_send.h"
#include "esp_a2dp_api.h"
#include "esp_avrc_api.h"
#include "esp_bt_device.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "group.h"
#include "name.h"
#include "net.h"
#include "nvs.h"

static const char *TAG = "bluetooth";

#define PAIR_US        180000000LL
#define WIFI_FIRST_US  45000000LL    // joining a Wi-Fi goes first for this long after the start
#define TICK_MS        300
#define ASK_US         5000000LL     // how often the phone is asked for the position in the song
#define SOUND_LEVEL    4             // of 32768
#define GAP_US         500000LL      // sound with shorter gaps than this is one stretch...
#define INSIST_US      3000000LL     // ...which has to last this long to interrupt another source, unless the phone says it plays
#define UNBLOCK_US     2000000LL     // silent for this long after an interruption: a new start
#define RELEASE_US     5000000LL     // sends nothing but silence: let go of the speaker
#define PREBUFFER_MS   200           // Wi-Fi and Bluetooth share the antenna, so packets come in bursts
#define OUTPUT_MS      30            // from the buffer to the DAC
#define PHONES         16
#define OPEN_IF_ALONE  -1            // s_pair_until, for when the stack is up: open pairing if nothing is paired yet...
#define OPEN_ANYWAY    -2            // ...or in any case
#define TEXT           128

typedef enum { OFF, STARTING, FAILED, ON, STOPPING } state_t;

static volatile state_t s_state;
static volatile bool s_want, s_make_room, s_forget, s_renamed, s_scan_changed;
static volatile bool s_want_send, s_send;   // direction: chosen, and what the stack is up for
static volatile int64_t s_pair_until;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_gone;     // a profile has been taken down

static SemaphoreHandle_t s_lock;     // for everything below
static uint8_t s_known[PHONES][ESP_BD_ADDR_LEN];
static int s_known_count;
static char s_title[TEXT], s_artist[TEXT], s_album[TEXT], s_phone[64];
static uint32_t s_sess, s_cut_off;
static bool s_blocked;
static int64_t s_sound_since, s_last_sound;
static uint32_t s_pos_ms, s_dur_ms;
static int64_t s_pos_at;

static volatile bool s_connected, s_remote, s_phone_plays, s_streams;
static volatile enum {UNLINKED, LINKING, LINKED} s_linked;   // with a phone or headphones, whoever that is
static esp_bd_addr_t s_other;                 // its address
static volatile int s_told = -1;     // the volume the phone knows, 0..100
static volatile bool s_tell;         // it wants to hear of the next change
static volatile bool s_ask_track, s_ask_events;
static esp_avrc_rn_evt_cap_mask_t s_events;

static void lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

void bluetooth_wake(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}

bool bluetooth_pairing(void)
{
    return s_state == ON && !s_send && esp_timer_get_time() < s_pair_until;
}

// ---- sound --------------------------------------------------------------------

static bool has_sound(const int16_t *pcm, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (pcm[i] > SOUND_LEVEL || pcm[i] < -SOUND_LEVEL) return true;
    }
    return false;
}

static bool other_source_playing(void)
{
    audio_stats_t st;
    audio_get_stats(&st);
    return st.state == AUDIO_PLAYING && !st.paused && strcmp(st.source, "bluetooth");
}

static void end_session(bool play_out)       // with the lock
{
    if (s_sess) {
        if (play_out) audio_stream_end(s_sess);
        else audio_stream_stop(s_sess);
    }
    s_sess = 0;
}

// Called by the decoder's task
static void on_sound(const int16_t *pcm, size_t samples, uint32_t rate, bool mono)
{
    static uint32_t playing_rate;
    const int64_t now = esp_timer_get_time();
    const bool sound = has_sound(pcm, samples);

    lock();
    if (!s_streams) {                // the rest of a stream that has ended
        unlock();
        return;
    }
    if (s_sess && rate != playing_rate) end_session(true);
    if (sound) {
        if (now - s_last_sound > GAP_US) s_sound_since = now;
        s_last_sound = now;
    }
    if (s_sess && !audio_stream_active(s_sess)) {   // the newest source wins
        s_cut_off = s_sess;
        s_sess = 0;
        s_blocked = true;
        ESP_LOGI(TAG, "another source took over");
    }
    if (s_blocked && (now - s_last_sound > UNBLOCK_US || (sound && audio_stream_may_resume(s_cut_off)))) s_blocked = false;
    // Phones send the sounds of messages and keys as well; those must not cut off music.
    if (!s_sess && sound && !s_blocked && (now - s_sound_since > (s_phone_plays ? GAP_US : INSIST_US) || !other_source_playing())) {
        const audio_stream_cfg_t cfg = {
            .source = "bluetooth", .prebuffer_ms = PREBUFFER_MS, .max_fill_ms = 1000, .drift_correct = true,
            .sample_rate = rate, .format = AUDIO_FMT_S16, .bits = 16,
        };
        s_sess = audio_stream_begin(&cfg);
        playing_rate = rate;
        ESP_LOGI(TAG, "playing");
    }
    if (s_sess) {
        if (mono) {
            int16_t both[2 * 128];
            for (size_t i = 0; i < samples;) {
                size_t n = 0;
                for (; n < 128 && i < samples; n++, i++) both[2 * n] = both[2 * n + 1] = pcm[i];
                audio_write(s_sess, both, n * 4, 0);
            }
        } else {
            audio_write(s_sess, pcm, samples * 2, 0);
        }
        if (now - s_last_sound > RELEASE_US) {
            end_session(true);
            ESP_LOGI(TAG, "silent, released the speaker");
        }
    }
    unlock();
}

// ---- who may connect ----------------------------------------------------------

static bool known(const uint8_t *phone)
{
    bool found = false;
    lock();
    for (int i = 0; i < s_known_count; i++) found |= !memcmp(s_known[i], phone, ESP_BD_ADDR_LEN);
    unlock();
    return found;
}

static void read_known(void)
{
    int n = PHONES, phones = 0;
    lock();
    if (esp_bt_gap_get_bond_device_list(&n, s_known) != ESP_OK) n = 0;
    for (int i = 0; i < n; i++) {
        if (!bt_send_remembers(s_known[i])) memmove(s_known[phones++], s_known[i], ESP_BD_ADDR_LEN);   // the others are headphones
    }
    s_known_count = phones;
    unlock();
}

static void set_scan_mode(void)
{
    if (s_send) {
        esp_bt_gap_set_scan_mode(bt_send_connectable() ? ESP_BT_CONNECTABLE : ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
        return;
    }
    // One phone at a time. Without a paired one and with pairing closed, nobody gets an answer at all.
    const bool pairing = bluetooth_pairing();
    esp_bt_gap_set_scan_mode(!s_connected && (pairing || s_known_count) ? ESP_BT_CONNECTABLE : ESP_BT_NON_CONNECTABLE,
                             !s_connected && pairing ? ESP_BT_GENERAL_DISCOVERABLE : ESP_BT_NON_DISCOVERABLE);
}

static void copy_text(char *out, size_t size, const void *text, size_t len)
{
    if (len >= size) {
        len = size - 1;
        while (len && ((const uint8_t *)text)[len] >> 6 == 2) len--;   // not in the middle of a character
    }
    memcpy(out, text, len);
    out[len] = '\0';
}

static void on_gap(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *p)
{
    if (s_send) {
        bt_send_gap(event, p);
        return;
    }
    switch (event) {
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        if (p->auth_cmpl.stat != ESP_BT_STATUS_SUCCESS) {
            ESP_LOGW(TAG, "pairing failed (%d)", p->auth_cmpl.stat);
        } else if (known(p->auth_cmpl.bda)) {
            break;
        } else if (bluetooth_pairing()) {
            lock();
            if (s_known_count == PHONES) memmove(s_known[0], s_known[1], (PHONES - 1) * ESP_BD_ADDR_LEN), s_known_count--;
            memcpy(s_known[s_known_count++], p->auth_cmpl.bda, ESP_BD_ADDR_LEN);
            unlock();
            s_pair_until = 0;
            s_scan_changed = true;
            ESP_LOGI(TAG, "paired with a new phone");
        } else {
            // Without buttons and digits the stack says yes to everybody who knows the address, so the no comes here
            ESP_LOGW(TAG, "refused a phone: pairing is closed");
            esp_bt_gap_remove_bond_device(p->auth_cmpl.bda);
        }
        break;
    case ESP_BT_GAP_READ_REMOTE_NAME_EVT:
        if (p->read_rmt_name.stat == ESP_BT_STATUS_SUCCESS) {
            lock();
            const char *name = (const char *)p->read_rmt_name.rmt_name;
            copy_text(s_phone, sizeof(s_phone), name, strlen(name));
            unlock();
        }
        break;
    default:
        break;
    }
}

static void on_a2dp(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *p)
{
    if (event == ESP_A2D_CONNECTION_STATE_EVT) {
        // While one is connected, another one may try in vain: that ends nothing
        const bool same = !memcmp(s_other, p->conn_stat.remote_bda, sizeof(s_other));
        const esp_a2d_connection_state_t state = p->conn_stat.state;
        if (state == ESP_A2D_CONNECTION_STATE_CONNECTED || (state == ESP_A2D_CONNECTION_STATE_CONNECTING && s_linked != LINKED)) {
            memcpy(s_other, p->conn_stat.remote_bda, sizeof(s_other));
            s_linked = state == ESP_A2D_CONNECTION_STATE_CONNECTED ? LINKED : LINKING;
        } else if (state == ESP_A2D_CONNECTION_STATE_DISCONNECTED && same) {
            s_linked = UNLINKED;
        }
    }
    if (s_send && event != ESP_A2D_PROF_STATE_EVT) {
        if (event == ESP_A2D_CONNECTION_STATE_EVT) s_scan_changed = true;
        bt_send_a2dp(event, p);
        return;
    }
    switch (event) {
    case ESP_A2D_CONNECTION_STATE_EVT:
        if (p->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
            if (!known(p->conn_stat.remote_bda)) {
                ESP_LOGW(TAG, "refused a phone that is not paired");
                esp_a2d_sink_disconnect(p->conn_stat.remote_bda);
                break;
            }
            s_connected = true;
            esp_bt_gap_read_remote_name(p->conn_stat.remote_bda);
            ESP_LOGI(TAG, "connected");
        } else if (p->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
            if (s_connected) ESP_LOGI(TAG, "disconnected");
            s_connected = s_phone_plays = false;
            lock();
            s_streams = false;
            end_session(true);
            s_blocked = false;
            s_phone[0] = '\0';
            unlock();
        }
        s_scan_changed = true;
        bluetooth_wake();
        break;
    case ESP_A2D_AUDIO_STATE_EVT:
        lock();
        s_streams = p->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED;
        if (!s_streams) {
            end_session(true);
            s_blocked = false;
        }
        unlock();
        break;
    case ESP_A2D_AUDIO_CFG_EVT:
        bt_codec_agreed(&p->audio_cfg.mcc);
        break;
    case ESP_A2D_PROF_STATE_EVT:
        if (p->a2d_prof_stat.init_state == ESP_A2D_DEINIT_SUCCESS) xSemaphoreGive(s_gone);
        break;
    default:
        break;
    }
}

// ---- remote control -----------------------------------------------------------

static uint8_t label(void)
{
    static uint8_t n;
    return n++ & 15;
}

static void watch(uint8_t event)
{
    if (esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_TEST, &s_events, event)) {
        esp_avrc_ct_send_register_notification_cmd(label(), event, 0);
    }
}

static void set_position(uint32_t pos_ms)
{
    lock();
    s_pos_ms = pos_ms == UINT32_MAX ? 0 : pos_ms;   // all ones: the phone does not know
    s_pos_at = esp_timer_get_time();
    unlock();
}

// Buttons and song of the phone: Aria is the remote control
static void on_control(esp_avrc_ct_cb_event_t event, esp_avrc_ct_cb_param_t *p)
{
    switch (event) {
    case ESP_AVRC_CT_CONNECTION_STATE_EVT:
        s_remote = p->conn_stat.connected && !s_send;   // headphones have no songs
        s_events.bits = 0;
        lock();
        s_title[0] = s_artist[0] = s_album[0] = '\0';
        s_dur_ms = 0;
        unlock();
        set_position(0);
        s_ask_events = p->conn_stat.connected;
        s_ask_track = s_remote;
        if (s_send) bt_send_has_volume(false);
        bluetooth_wake();
        break;
    case ESP_AVRC_CT_GET_RN_CAPABILITIES_RSP_EVT:
        s_events = p->get_rn_caps_rsp.evt_set;
        if (s_send) {
            watch(ESP_AVRC_RN_VOLUME_CHANGE);
            bt_send_has_volume(esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_TEST, &s_events, ESP_AVRC_RN_VOLUME_CHANGE));
            bluetooth_wake();
            break;
        }
        watch(ESP_AVRC_RN_TRACK_CHANGE);
        watch(ESP_AVRC_RN_PLAY_STATUS_CHANGE);
        break;
    case ESP_AVRC_CT_SET_ABSOLUTE_VOLUME_RSP_EVT:   // only if they have said yes
        if (s_send) bt_send_volume_set();
        bluetooth_wake();
        break;
    case ESP_AVRC_CT_CHANGE_NOTIFY_EVT:
        if (s_send) {
            if (p->change_ntf.event_id == ESP_AVRC_RN_VOLUME_CHANGE) bt_send_volume(p->change_ntf.event_parameter.volume);
            watch(p->change_ntf.event_id);
            bluetooth_wake();
            break;
        }
        if (p->change_ntf.event_id == ESP_AVRC_RN_PLAY_STATUS_CHANGE) {
            s_phone_plays = p->change_ntf.event_parameter.playback == ESP_AVRC_PLAYBACK_PLAYING;
        }
        watch(p->change_ntf.event_id);       // each is told only once
        s_ask_track = true;
        bluetooth_wake();
        break;
    case ESP_AVRC_CT_METADATA_RSP_EVT: {
        const uint8_t id = p->meta_rsp.attr_id;
        char *const to = id == ESP_AVRC_MD_ATTR_TITLE ? s_title : id == ESP_AVRC_MD_ATTR_ARTIST ? s_artist : id == ESP_AVRC_MD_ATTR_ALBUM ? s_album : NULL;
        if (to && p->meta_rsp.attr_length >= 0) {
            lock();
            copy_text(to, TEXT, p->meta_rsp.attr_text ? (const void *)p->meta_rsp.attr_text : "", p->meta_rsp.attr_text ? p->meta_rsp.attr_length : 0);
            unlock();
        }
        break;
    }
    case ESP_AVRC_CT_PLAY_STATUS_RSP_EVT:
        s_phone_plays = p->play_status_rsp.play_status == ESP_AVRC_PLAYBACK_PLAYING;
        set_position(p->play_status_rsp.song_position);
        lock();
        s_dur_ms = p->play_status_rsp.song_length == UINT32_MAX ? 0 : p->play_status_rsp.song_length;
        unlock();
        break;
    case ESP_AVRC_CT_PROF_STATE_EVT:
        if (p->avrc_ct_init_stat.state == ESP_AVRC_DEINIT_SUCCESS) xSemaphoreGive(s_gone);
        break;
    default:
        break;
    }
}

static void answer_volume(esp_avrc_rn_rsp_t kind)
{
    const int volume = group_get_volume();
    esp_avrc_rn_param_t rn = {.volume = (volume * 127 + 50) / 100};
    s_told = volume;
    esp_avrc_tg_send_rn_rsp(ESP_AVRC_RN_VOLUME_CHANGE, kind, &rn);
}

// The phone's volume keys: the phone is the remote control
static void on_target(esp_avrc_tg_cb_event_t event, esp_avrc_tg_cb_param_t *p)
{
    switch (event) {
    case ESP_AVRC_TG_CONNECTION_STATE_EVT:
        s_tell = false;
        break;
    case ESP_AVRC_TG_PASSTHROUGH_CMD_EVT:
        if (s_send && p->psth_cmd.key_state == ESP_AVRC_PT_CMD_STATE_PRESSED) bt_send_button(p->psth_cmd.key_code);
        break;
    case ESP_AVRC_TG_SET_ABSOLUTE_VOLUME_CMD_EVT: {
        // As with USB only while it plays: phones also send a volume when they connect
        lock();
        const bool ours = s_sess && audio_stream_active(s_sess);
        unlock();
        const int volume = (p->set_abs_vol.volume * 100 + 63) / 127;
        if (ours) group_set_volume(volume);
        s_told = ours ? volume : -1;         // if not taken over, the next tick tells the phone the real one
        break;
    }
    case ESP_AVRC_TG_REGISTER_NOTIFICATION_EVT:
        if (p->reg_ntf.event_id == ESP_AVRC_RN_VOLUME_CHANGE) {
            answer_volume(ESP_AVRC_RN_RSP_INTERIM);
            s_tell = true;
        }
        break;
    case ESP_AVRC_TG_PROF_STATE_EVT:
        if (p->avrc_tg_init_stat.state == ESP_AVRC_DEINIT_SUCCESS) xSemaphoreGive(s_gone);
        break;
    default:
        break;
    }
}

// ---- on and off ---------------------------------------------------------------

#define TRY(call) do { const esp_err_t e_ = (call); if (e_ != ESP_OK) { ESP_LOGE(TAG, "%s: %s", #call, esp_err_to_name(e_)); return e_; } } while (0)

static void set_name(void)
{
    char name[NAME_MAX_LEN + 1];
    name_get(name, sizeof(name));
    esp_bt_gap_set_device_name(name);
}

static esp_err_t stack_up(void)
{
    TRY(bt_radio_up());
    esp_bluedroid_config_t host = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    host.ssp_en = true;
    TRY(esp_bluedroid_init_with_cfg(&host));
    TRY(esp_bluedroid_enable());

    TRY(esp_bt_gap_register_callback(on_gap));
    esp_bt_io_cap_t none = ESP_BT_IO_CAP_NONE;   // nothing to show or type digits on: see on_gap()
    TRY(esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &none, sizeof(uint8_t)));
    esp_bt_pin_code_t no_pin = {0};
    TRY(esp_bt_gap_set_pin(ESP_BT_PIN_TYPE_VARIABLE, 0, no_pin));   // phones from before 2007 stay outside
    s_send = s_want_send;
    esp_bt_cod_t speaker = {.major = ESP_BT_COD_MAJOR_DEV_AV, .minor = 5, .service = ESP_BT_COD_SRVC_AUDIO | ESP_BT_COD_SRVC_RENDERING};
    esp_bt_gap_set_cod(speaker, ESP_BT_SET_COD_ALL);         // a loudspeaker, for the picture in the phone's list
    set_name();
    read_known();

    // The remote control before the sound, as Bluedroid asks for
    TRY(esp_avrc_ct_register_callback(on_control));
    TRY(esp_avrc_ct_init());
    TRY(esp_avrc_tg_register_callback(on_target));
    TRY(esp_avrc_tg_init());
    TRY(esp_a2d_register_callback(on_a2dp));
    if (s_send) {
        static const uint8_t buttons[] = {ESP_AVRC_PT_CMD_PLAY, ESP_AVRC_PT_CMD_STOP, ESP_AVRC_PT_CMD_PAUSE, ESP_AVRC_PT_CMD_FORWARD,
                                          ESP_AVRC_PT_CMD_BACKWARD, ESP_AVRC_PT_CMD_VOL_UP, ESP_AVRC_PT_CMD_VOL_DOWN};
        esp_avrc_psth_bit_mask_t set = {0};
        for (size_t i = 0; i < sizeof(buttons); i++) esp_avrc_psth_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &set, buttons[i]);
        TRY(esp_avrc_tg_set_psth_cmd_filter(ESP_AVRC_PSTH_FILTER_SUPPORTED_CMD, &set));
        return bt_send_up();
    }
    esp_avrc_rn_evt_cap_mask_t volume = {0};
    esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &volume, ESP_AVRC_RN_VOLUME_CHANGE);
    TRY(esp_avrc_tg_set_rn_evt_cap(&volume));
    TRY(esp_a2d_sink_init());
    TRY(esp_a2d_sink_register_audio_data_callback(bt_codec_received));
    static const bt_codec_cb_t sound = {.heard = on_sound};
    TRY(bt_codec_open(&sound));
    TRY(bt_codec_offer(false));
    esp_a2d_sink_set_delay_value((PREBUFFER_MS + OUTPUT_MS) * 10);   // so that the phone holds back the picture of a film
    return ESP_OK;
}

// Bluedroid may not go down with a phone or headphones connected: it cleans up at once, and what still arrives about the
// connection's end then crashes it
static void hang_up(void)
{
    bool told = false;
    int quiet = 0;                           // a call may just be coming in, and the remote control's connection ends after that of the sound
    for (int i = 0; i < 80 && quiet < 3 && !bt_radio_lost(); i++) {      // calling somebody who is not there takes 5 s
        if (s_linked == LINKED && !told) {
            told = true;
            if (s_send) esp_a2d_source_disconnect(s_other);
            else esp_a2d_sink_disconnect(s_other);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
        quiet = s_linked ? 0 : quiet + 1;
    }
}

static void stack_down(void)
{
    if (bt_radio_lost()) {
        if (s_send && s_want) bt_send_radio_lost();
        s_linked = UNLINKED;                 // bt_radio.c has told the stack, long enough ago
        bt_radio_revive();
    }
    s_remote = false;
    if (s_send) bt_send_down();
    bt_codec_close();
    lock();
    s_streams = false;
    end_session(false);
    unlock();
    // Each says when it is done; one that was never up says nothing
    if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_ENABLED) {
        esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
        hang_up();
        esp_err_t (*const down[])(void) = {esp_avrc_tg_deinit, esp_avrc_ct_deinit, s_send ? esp_a2d_source_deinit : esp_a2d_sink_deinit};
        xSemaphoreTake(s_gone, 0);
        for (int i = 0; i < 3; i++) {
            if (down[i]() == ESP_OK) xSemaphoreTake(s_gone, pdMS_TO_TICKS(2000));
        }
        esp_bluedroid_disable();
    }
    if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_INITIALIZED) esp_bluedroid_deinit();
    bt_radio_down();
    s_connected = s_remote = s_phone_plays = s_tell = s_make_room = false;
    if (s_pair_until > 0) s_pair_until = 0;
    lock();
    s_phone[0] = s_title[0] = s_artist[0] = s_album[0] = '\0';
    unlock();
}

static void tick(void)
{
    static bool pairing;
    static int64_t asked;
    if (s_forget) {
        s_forget = false;
        esp_bd_addr_t all[PHONES];
        int n = PHONES;
        if (esp_bt_gap_get_bond_device_list(&n, all) != ESP_OK) n = 0;
        lock();
        s_known_count = 0;
        unlock();
        for (int i = 0; i < n; i++) {
            if (s_connected) esp_a2d_sink_disconnect(all[i]);
            esp_bt_gap_remove_bond_device(all[i]);
        }
        s_scan_changed = true;
    }
    if (s_make_room) {
        s_make_room = false;
        esp_bd_addr_t phones[PHONES];
        lock();
        const int n = s_known_count;
        memcpy(phones, s_known, sizeof(phones));
        unlock();
        for (int i = 0; i < n && s_connected && !s_send; i++) esp_a2d_sink_disconnect(phones[i]);
    }
    if (s_renamed) {
        s_renamed = false;
        set_name();
    }
    bt_radio_avoid_wifi();
    static bool open;
    if (s_send) bt_send_tick();
    if (s_scan_changed || pairing != bluetooth_pairing() || open != (s_send && bt_send_connectable())) {
        s_scan_changed = false;
        pairing = bluetooth_pairing();
        open = s_send && bt_send_connectable();
        set_scan_mode();
    }
    if (s_ask_events) {
        s_ask_events = false;
        esp_avrc_ct_send_get_rn_capabilities_cmd(label());
    }
    if (!s_remote) return;
    const int64_t now = esp_timer_get_time();
    if (s_ask_track) {
        s_ask_track = false;
        esp_avrc_ct_send_metadata_cmd(label(), ESP_AVRC_MD_ATTR_TITLE | ESP_AVRC_MD_ATTR_ARTIST | ESP_AVRC_MD_ATTR_ALBUM);
        asked = 0;
    }
    if (!asked || (s_phone_plays && now - asked > ASK_US)) {
        asked = now;
        esp_avrc_ct_send_get_play_status_cmd(label());
    }
    if (s_tell && s_told != group_get_volume()) {
        s_tell = false;                      // the phone asks again after each answer
        answer_volume(ESP_AVRC_RN_RSP_CHANGED);
    }
}

static void bluetooth_task(void *arg)
{
    bool prepared = false;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, s_state == ON || s_state == STARTING || !prepared ? pdMS_TO_TICKS(TICK_MS) : portMAX_DELAY);
        const bool may_start = net_is_connected() || esp_timer_get_time() > WIFI_FIRST_US;
        if (!prepared && may_start) {
            prepared = true;
            if (!s_want) bt_radio_prepare();      // after an update, so that nobody has to wait for it later
        }
        if (!s_want) {
            if (s_state == ON) {
                s_state = STOPPING;   // other tasks leave the stack alone from here on
                stack_down();
                ESP_LOGI(TAG, "off");
            }
            s_state = OFF;
        } else if (s_state == ON && s_send != s_want_send) {
            s_state = STARTING;       // and up again the other way round
            stack_down();
            bluetooth_wake();
        } else if (s_state == ON && bt_radio_lost()) {
            s_state = STARTING;
            stack_down();
            bluetooth_wake();
        } else if (s_state == ON) {
            tick();
        } else if (may_start) {
            s_state = STARTING;
            if (stack_up() == ESP_OK) {
                s_state = ON;
                s_scan_changed = true;
                bluetooth_wake();
                if (s_pair_until < 0) {
                    const bool open = !s_send && (s_pair_until == OPEN_ANYWAY || !s_known_count);
                    s_pair_until = open ? esp_timer_get_time() + PAIR_US : 0;
                }
                ESP_LOGI(TAG, "on, %d paired", s_known_count);
            } else {
                stack_down();
                s_want = false;
                s_state = FAILED;
            }
        } else {
            s_state = STARTING;
        }
    }
}

// ---- for the others -----------------------------------------------------------

bool bluetooth_there(void)
{
    return s_task;
}

bool bluetooth_enabled(void)
{
    return s_want;
}

esp_err_t bluetooth_set_enabled(bool on)
{
    if (!s_task) return ESP_ERR_INVALID_STATE;
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "bluetooth", on);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (on && !s_want && s_pair_until >= 0) s_pair_until = OPEN_IF_ALONE;
    s_want = on;
    bluetooth_wake();
    return err;
}

bool bluetooth_sends(void)
{
    return s_want_send;
}

esp_err_t bluetooth_set_sends(bool send)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "bt_send", send);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (send) s_pair_until = 0;
    else if (s_want_send && s_pair_until >= 0) s_pair_until = OPEN_IF_ALONE;
    s_want_send = send;
    bluetooth_wake();
    return err;
}

// Whoever chooses something in the app should not have to turn Bluetooth on or round first
static esp_err_t make_ready(bool send)
{
    if (s_want && s_want_send == send) return ESP_OK;
    const esp_err_t err = s_want_send == send ? ESP_OK : bluetooth_set_sends(send);
    return err == ESP_OK && !s_want ? bluetooth_set_enabled(true) : err;
}

esp_err_t bluetooth_search(void)
{
    bt_send_search();
    return make_ready(true);
}

esp_err_t bluetooth_connect(const uint8_t *addr)
{
    bt_send_connect(addr);
    return make_ready(true);
}

esp_err_t bluetooth_disconnect(void)
{
    if (!s_want_send) return ESP_OK;
    const esp_err_t err = bluetooth_set_sends(false);   // this speaker plays again, and phones find it
    s_pair_until = 0;
    return err;
}

esp_err_t bluetooth_pair(bool open)
{
    if (open && (s_state != ON || s_send || s_want_send)) {
        s_pair_until = OPEN_ANYWAY;
        const esp_err_t err = make_ready(false);
        bluetooth_wake();
        return err;
    }
    s_pair_until = open ? esp_timer_get_time() + PAIR_US : 0;
    if (open && s_connected) s_make_room = true;   // one phone at a time, so the one that is connected has to go
    s_scan_changed = true;
    bluetooth_wake();
    return ESP_OK;
}

void bluetooth_forget(void)
{
    bt_send_forget();
    s_forget = true;
    bluetooth_wake();
}

void bluetooth_name_changed(void)
{
    s_renamed = true;
    bluetooth_wake();
}

void bluetooth_device(char *out, size_t size)
{
    if (s_send) {
        bluetooth_sink_t sink;
        strlcpy(out, bluetooth_sinks(&sink, 1) && sink.connected ? sink.name : "", size);
        return;
    }
    lock();
    strlcpy(out, s_connected ? s_phone : "", size);
    unlock();
}

void bluetooth_track(char *title, char *artist, char *album, size_t size)
{
    lock();
    strlcpy(title, s_title, size);
    strlcpy(artist, s_artist, size);
    strlcpy(album, s_album, size);
    unlock();
}

bool bluetooth_has_remote(uint32_t *pos_ms, uint32_t *dur_ms)
{
    if (!s_remote) return false;
    lock();
    *dur_ms = s_dur_ms;
    *pos_ms = s_pos_ms + (s_phone_plays && s_pos_at ? (esp_timer_get_time() - s_pos_at) / 1000 : 0);
    if (s_dur_ms && *pos_ms > s_dur_ms) *pos_ms = s_dur_ms;
    unlock();
    return true;
}

bool bluetooth_key(bluetooth_key_t key)
{
    if (!s_remote) return false;
    const uint8_t code = key == BLUETOOTH_NEXT ? ESP_AVRC_PT_CMD_FORWARD : key == BLUETOOTH_PREV ? ESP_AVRC_PT_CMD_BACKWARD
                       : key == BLUETOOTH_PAUSE ? ESP_AVRC_PT_CMD_PAUSE : ESP_AVRC_PT_CMD_PLAY;
    return esp_avrc_ct_send_passthrough_cmd(label(), code, ESP_AVRC_PT_CMD_STATE_PRESSED) == ESP_OK &&
           esp_avrc_ct_send_passthrough_cmd(label(), code, ESP_AVRC_PT_CMD_STATE_RELEASED) == ESP_OK;
}

int bluetooth_json(char *out, size_t size)
{
    out[0] = '\0';
    if (!s_task) return 0;
    lock();
    const bool playing = s_sess && audio_stream_active(s_sess);
    unlock();
    const int left = bluetooth_pairing() ? (int)((s_pair_until - esp_timer_get_time()) / 1000000) + 1 : 0;
    return snprintf(out, size, "\"bluetooth\":{\"enabled\":%s,\"sends\":%s,\"state\":\"%s\",\"pairing_s\":%d,\"paired\":%d,"
                    "\"here\":%s,\"delay_ms\":%d,\"gaps\":%lu,\"codec\":\"%s\",\"kbps\":%d,\"lost\":%lu,\"note\":\"%s\"},", s_want ? "true" : "false", s_want_send ? "true" : "false",
                    s_state == OFF && !s_want ? "off" : s_state == OFF || s_state == STARTING || s_send != s_want_send ? "starting" : s_state == FAILED ? "failed"
                    : s_send ? bt_send_state() : playing ? "playing" : s_connected ? "connected" : "waiting", left, s_known_count,
                    bluetooth_plays_here() ? "true" : "false", s_send ? bt_send_delay_ms() : 0, (unsigned long)bt_send_gaps(),
                    bt_codec_name(), bt_codec_kbps(), (unsigned long)bt_codec_lost(), bt_radio_note());
}

esp_err_t bluetooth_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_gone = xSemaphoreCreateBinary();
    if (!s_lock || !s_gone) return ESP_ERR_NO_MEM;
    bt_send_init();
    if (!bt_radio_there()) return ESP_OK;    // then there is no Bluetooth, and nobody says a word about it
    uint8_t on = 0, send = 0;
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "bluetooth", &on);
        nvs_get_u8(h, "bt_send", &send);
        nvs_close(h);
    }
    s_want = on;
    s_want_send = s_send = send;
    if (on) s_state = STARTING;
    if (xTaskCreatePinnedToCore(bluetooth_task, "bluetooth", 6144, NULL, 4, &s_task, 0) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}

#endif
