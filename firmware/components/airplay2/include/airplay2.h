// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// AirPlay 2 (and classic AirPlay 1) receiver. The application supplies the callbacks
// below and pulls the audio with airplay2_render().

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char title[128], artist[128], album[128];
    uint32_t position_s, duration_s;   // duration 0 = unknown
} airplay2_track_t;

typedef struct {
    void (*get_name)(char *out, size_t n);
    float (*get_volume_db)(void);              // 0 .. -30, -144 = mute
    void (*set_volume_db)(float db);
    void (*playing)(bool playing);             // started or resumed / paused
    void (*ended)(void);                       // the sender has gone
    void (*rate)(uint32_t hz);                 // before playing(true)
    void (*track)(const airplay2_track_t *t);
    void (*client)(uint32_t ip, int version, const char *name);   // name may be NULL
    void (*remote)(const char *dacp_id, const char *token);       // "" when gone
    int64_t (*playout_us)(void);               // esp_timer time at which the next
                                               // rendered sample will be heard
} airplay2_port_t;

typedef struct {
    uint32_t packets, decoded, dropped, decrypt_errors, late;
    bool clock_locked;                         // synchronised with the sender
} airplay2_stats_t;

esp_err_t airplay2_start(const airplay2_port_t *port);   // after Wi-Fi and mDNS are up
void airplay2_name_changed(void);
// Up to `frames` s16 stereo frames due now; 0 = nothing to play. From one task only.
size_t airplay2_render(int16_t *out, size_t frames);
// AirPlay 2 only (AirPlay 1 senders have DACP, see port.remote): messages to the sender.
// They wait for its answer and return its status (200 = OK, 0 = none).
typedef enum { AIRPLAY2_PLAYPAUSE = 2, AIRPLAY2_NEXT = 4, AIRPLAY2_PREVIOUS = 5 } airplay2_cmd_t;
bool airplay2_can_command(void);
int airplay2_command(airplay2_cmd_t cmd);
int airplay2_notify_volume(float volume);   // 0..1: moves the sender's volume slider
void airplay2_get_stats(airplay2_stats_t *out);
