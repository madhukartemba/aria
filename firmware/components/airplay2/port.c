// SPDX-License-Identifier: GPL-3.0-or-later
//
// Connects the receiver to the application (airplay2.h): everything in this component
// that is not from airplay-esp32 is here and in the small headers it implements.

#include "airplay2.h"

#include <string.h>
#include "audio_output.h"
#include "audio_receiver.h"
#include "dacp_client.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "event_channel.h"
#include "hap.h"
#include "mdns_airplay.h"
#include "ntp_clock.h"
#include "playback_events.h"
#include "ptp_clock.h"
#include "rtsp_server.h"
#include "settings.h"

static const char *TAG = "airplay2";
static const airplay2_port_t *s_port;

esp_err_t airplay2_start(const airplay2_port_t *port)
{
    s_port = port;
    event_channel_init();
    ESP_RETURN_ON_ERROR(hap_init(), TAG, "pairing keys");
    ESP_RETURN_ON_ERROR(audio_receiver_init(), TAG, "receiver");
    ESP_RETURN_ON_ERROR(ptp_clock_init(), TAG, "clock");
    ESP_RETURN_ON_ERROR(rtsp_server_start(), TAG, "server");
    mdns_airplay_init();
    return ESP_OK;
}

void airplay2_name_changed(void)
{
    mdns_airplay_rename();
}

size_t airplay2_render(int16_t *out, size_t frames)
{
    return audio_receiver_read(out, frames);
}

bool airplay2_can_command(void)
{
    return event_channel_open();
}

int airplay2_command(airplay2_cmd_t cmd)
{
    return event_channel_media_command(cmd);
}

int airplay2_notify_volume(float volume)
{
    return event_channel_volume(volume);
}

void airplay2_get_stats(airplay2_stats_t *out)
{
    audio_stats_t s = {0};
    audio_receiver_get_stats(&s);
    *out = (airplay2_stats_t){
        .packets = s.packets_received, .decoded = s.packets_decoded, .dropped = s.packets_dropped,
        .decrypt_errors = s.decrypt_errors, .late = s.late_frames,
        .clock_locked = ptp_clock_is_locked() || ntp_clock_is_locked(),
    };
}

// ---- audio output -----------------------------------------------------------

void audio_output_flush(void)
{
    // The receiver has already dropped its audio; what is in the DMA is a few ms.
}

void audio_output_set_source_rate(int rate)
{
    if (rate > 0) s_port->rate(rate);
}

int64_t audio_output_get_next_playout_time_ns(int64_t now_us)
{
    (void)now_us;
    return s_port->playout_us() * 1000;
}

uint32_t audio_output_get_hardware_latency_us(void)
{
    int64_t ahead = s_port->playout_us() - esp_timer_get_time();
    return ahead > 0 ? (uint32_t)ahead : 0;
}

// ---- settings ---------------------------------------------------------------

esp_err_t settings_get_device_name(char *out, size_t n)
{
    s_port->get_name(out, n);
    return ESP_OK;
}

esp_err_t settings_get_volume(float *db)
{
    *db = s_port->get_volume_db();
    return ESP_OK;
}

esp_err_t settings_set_volume(float db)
{
    s_port->set_volume_db(db);
    return ESP_OK;
}

// ---- events -----------------------------------------------------------------

void playback_events_emit(playback_source_t source, playback_event_t event,
                          const playback_event_data_t *data)
{
    (void)source;
    switch (event) {
    case PLAYBACK_EVENT_CONNECTED:
        break;
    case PLAYBACK_EVENT_PLAYING:
        s_port->playing(true);
        break;
    case PLAYBACK_EVENT_PAUSED:
        s_port->playing(false);
        break;
    case PLAYBACK_EVENT_DISCONNECTED:
        s_port->ended();
        break;
    case PLAYBACK_EVENT_METADATA: {
        const playback_metadata_t *m = &data->metadata;
        airplay2_track_t t = {.position_s = m->position_secs, .duration_s = m->duration_secs};
        strlcpy(t.title, m->title, sizeof(t.title));
        strlcpy(t.artist, m->artist, sizeof(t.artist));
        strlcpy(t.album, m->album, sizeof(t.album));
        s_port->track(&t);
        break;
    }
    }
}

void port_client(uint32_t ip, int version, const char *name)
{
    s_port->client(ip, version, name && name[0] ? name : NULL);
}

// ---- remote control ---------------------------------------------------------

void dacp_set_session(const char *dacp_id, const char *active_remote, uint32_t client_ip)
{
    (void)client_ip;
    s_port->remote(dacp_id ? dacp_id : "", active_remote ? active_remote : "");
}

void dacp_clear_session(void)
{
    s_port->remote("", "");
}

bool dacp_probe_service(void)
{
    return false;   // a classic session that closed has ended; its sender will reconnect
}
