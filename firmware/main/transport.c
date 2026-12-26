#include "transport.h"

#include <string.h>
#include "airplay.h"
#include "audio.h"
#include "bluetooth.h"
#include "dlna.h"
#include "sdkconfig.h"
#include "usb_audio.h"

#define QUIET_MS 1500   // a sender that keeps streaming silence is paused

bool transport_only_line(audio_stats_t *st, transport_t *t)
{
    bool sounding = st->state == AUDIO_BUFFERING || (st->state == AUDIO_PLAYING && st->quiet_ms < QUIET_MS);
    if (!st->mixing || (!st->paused && (sounding || t->playing))) return false;
    st->source = "linein";
    st->state = AUDIO_PLAYING;
    st->bits = 24;
    st->paused = false;
    st->quiet_ms = st->buffered_ms = st->target_ms = 0;
    *t = (transport_t){.source = ""};
    return true;
}

void transport_get(transport_t *t)
{
    *t = (transport_t){.source = ""};
    audio_stats_t st;
    audio_get_stats(&st);
    bool sounding = st.state == AUDIO_PLAYING && !st.paused && st.quiet_ms < QUIET_MS;
    // After playback ends the controls stay with its source while that can still resume.
    const char *src = st.last_source;
#if CONFIG_ARIA_AIRPLAY
    if (!strcmp(src, "airplay") && airplay_has_remote()) {
        t->source = src;
        t->playing = sounding;
        t->next = t->prev = true;
    }
#endif
#if CONFIG_ARIA_DLNA
    dlna_transport_t d;
    if (!strcmp(src, "dlna") && dlna_transport(&d)) {
        t->source = src;
        t->playing = d.playing;
        t->next = d.next;
        t->prev = d.active;
        t->seek = d.seek;
        t->pos_ms = d.pos_ms;
        t->dur_ms = d.dur_ms;
    }
#endif
#if CONFIG_ARIA_BLUETOOTH
    if (!strcmp(src, "bluetooth") && bluetooth_has_remote(&t->pos_ms, &t->dur_ms)) {
        t->source = src;
        t->playing = sounding;
        t->next = t->prev = true;
    }
#endif
    if (!strcmp(src, "usb") && usb_audio_has_keys()) {
        t->source = src;
        t->playing = sounding;
        t->next = t->prev = true;
    }
}

esp_err_t transport_command(transport_cmd_t cmd, uint32_t seek_ms, char *err, size_t err_size)
{
    transport_t t;
    transport_get(&t);
    strlcpy(err, "Not available for this source", err_size);
#if CONFIG_ARIA_AIRPLAY
    if (!strcmp(t.source, "airplay") && cmd != TRANSPORT_SEEK) {
        return airplay_remote(cmd == TRANSPORT_NEXT ? "nextitem" : cmd == TRANSPORT_PREV ? "previtem" : "playpause",
                              err, err_size);
    }
#endif
#if CONFIG_ARIA_DLNA
    if (!strcmp(t.source, "dlna")) {
        return dlna_control(cmd == TRANSPORT_NEXT ? "Next" : cmd == TRANSPORT_PREV ? "Previous" :
                            cmd == TRANSPORT_SEEK ? "Seek" : t.playing ? "Pause" : "Play",
                            seek_ms, err, err_size);
    }
#endif
#if CONFIG_ARIA_BLUETOOTH
    if (!strcmp(t.source, "bluetooth") && cmd != TRANSPORT_SEEK) {
        if (bluetooth_key(cmd == TRANSPORT_NEXT ? BLUETOOTH_NEXT : cmd == TRANSPORT_PREV ? BLUETOOTH_PREV : t.playing ? BLUETOOTH_PAUSE : BLUETOOTH_PLAY)) {
            return ESP_OK;
        }
        strlcpy(err, "The phone did not take the key", err_size);
    }
#endif
    if (!strcmp(t.source, "usb") && cmd != TRANSPORT_SEEK) {
        if (usb_audio_key(cmd == TRANSPORT_NEXT ? USB_KEY_NEXT : cmd == TRANSPORT_PREV ? USB_KEY_PREV : USB_KEY_PLAYPAUSE)) {
            return ESP_OK;
        }
        strlcpy(err, "The computer did not take the key", err_size);
    }
    return ESP_FAIL;
}
