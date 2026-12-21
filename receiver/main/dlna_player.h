#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// Streams a URL over HTTP(S), decodes MP3 / AAC / M4A / FLAC / WAV / OGG / L16
// and plays it through audio.c. Used by the DLNA renderer.

typedef enum {
    DLNA_PLAYER_PLAYING,        // first audio of a play request is starting
    DLNA_PLAYER_TRACK_CHANGED,  // the queued next URL is now audible (url = that URL)
    DLNA_PLAYER_ENDED,          // ran out of tracks and played everything out
    DLNA_PLAYER_FAILED,         // could not fetch or decode
    DLNA_PLAYER_PREEMPTED,      // another source (AirPlay, TCP) took the speaker
} dlna_player_event_t;

// Called from the player task.
typedef void (*dlna_player_cb_t)(dlna_player_event_t ev, const char *url);

esp_err_t dlna_player_init(dlna_player_cb_t cb);
void dlna_player_start(const char *url);       // stop whatever plays, play url
void dlna_player_set_next(const char *url);    // queue url to follow (NULL clears)
void dlna_player_pause(bool pause);
void dlna_player_stop(void);
uint32_t dlna_player_position_ms(void);        // within the audible track
uint32_t dlna_player_duration_ms(void);        // 0 if unknown
const char *dlna_player_format(void);          // "mp3", "flac", ... of the current track
