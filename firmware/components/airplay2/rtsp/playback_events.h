// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Session events, passed on to the application by port.c.

#include <stdbool.h>
#include <stdint.h>

typedef enum { PLAYBACK_SOURCE_AIRPLAY } playback_source_t;

typedef enum {
    PLAYBACK_EVENT_CONNECTED,
    PLAYBACK_EVENT_PLAYING,
    PLAYBACK_EVENT_PAUSED,
    PLAYBACK_EVENT_DISCONNECTED,
    PLAYBACK_EVENT_METADATA,
} playback_event_t;

#define METADATA_STRING_MAX 128

typedef struct {
    char title[METADATA_STRING_MAX], artist[METADATA_STRING_MAX];
    char album[METADATA_STRING_MAX], genre[METADATA_STRING_MAX];
    uint32_t duration_secs, position_secs;
    bool has_artwork;
} playback_metadata_t;

typedef union { playback_metadata_t metadata; } playback_event_data_t;

void playback_events_emit(playback_source_t source, playback_event_t event,
                          const playback_event_data_t *data);
void port_client(uint32_t ip, int version, const char *name);
