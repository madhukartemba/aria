#pragma once

// Play/pause and track controls for whatever is playing. DLNA is controlled here; an
// AirPlay sender is asked over its remote-control service (DACP), and a computer on USB
// gets media keys; a phone on Bluetooth is asked over AVRCP. Raw TCP has no controls.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "audio.h"
#include "esp_err.h"

typedef struct {
    const char *source;     // what the controls act on ("airplay", "dlna", "usb", "bluetooth"), "" = nothing
    bool playing;           // sound is coming out (else paused or stopped)
    bool next, prev, seek;  // available besides play/pause
    uint32_t pos_ms, dur_ms;   // DLNA and Bluetooth only; dur_ms 0 = unknown
} transport_t;

typedef enum { TRANSPORT_PLAYPAUSE, TRANSPORT_NEXT, TRANSPORT_PREV, TRANSPORT_SEEK } transport_cmd_t;

void transport_get(transport_t *out);
// seek_ms is for TRANSPORT_SEEK. May take a few seconds if an AirPlay sender does not
// answer. On failure err says why (for people).
esp_err_t transport_command(transport_cmd_t cmd, uint32_t seek_ms, char *err, size_t err_size);

// Line-in that is mixed in (audio_mix()) is no source of its own. When nothing else sounds, because it is
// paused or there is nothing, this makes both say that line-in plays, for showing it: the controls of
// what is paused do not belong to it. t: from transport_get().
bool transport_only_line(audio_stats_t *st, transport_t *t);
