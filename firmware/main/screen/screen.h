#pragma once

// Everything the display shows, as plain C without hardware: display.c feeds it, and
// test/screen_preview.c runs it on a PC.

#include <stdbool.h>
#include <stdint.h>
#include "spectrum.h"

#define SCREEN_W 128
#define SCREEN_H 32

typedef enum { SCREEN_NO_ACTION = 0, SCREEN_PLAY, SCREEN_PAUSE, SCREEN_NEXT, SCREEN_PREVIOUS, SCREEN_UNAVAILABLE } screen_action_t;

typedef struct {
    bool playing;              // sound is coming out
    bool paused;               // a source is there, but silent
    const char *source;        // for people, e.g. "AirPlay"; "" = none
    const char *title, *artist;   // UTF-8, "" = unknown
    const char *detail;        // about the sound, e.g. "24/48 kHz"
    uint32_t pos_ms, dur_ms;   // dur_ms 0 = unknown
    int volume;                // 0..100
    bool muted;
    int brightness;            // 1..100
    const char *name;          // of the speaker
    const char *ip;            // "" = not connected
    int rssi;
    const char *setup_ap;      // name of the setup network while it is open, else ""
    screen_action_t action;    // answer to a touch, shown for a moment
    uint32_t actions;          // counts them, so that the same one shows again
    uint32_t volume_shows;     // counts up to show the volume without a change
    uint32_t wakes;            // counts up to light the screen
    bool quiet;                // started by itself: stay dark until something happens
    bool updating;             // new firmware is being installed
    int update_percent;        // 100: about to restart
    const float *bars;         // SPECTRUM_BARS heights, 0..1
} screen_state_t;

typedef struct {
    uint32_t col[SCREEN_W];    // the picture, one word per column, bit 0 on top
    bool on;                   // false: switch the display off
    bool moving;               // the next picture is due soon (else a few per second are enough)
    uint8_t contrast;
} screen_out_t;

// The picture at now_ms (any clock that starts near 0 when the display does).
void screen_render(const screen_state_t *s, uint32_t now_ms, screen_out_t *out);

// The same picture for a display that is mounted upside down. to and from must be two arrays.
void screen_turn(uint32_t to[SCREEN_W], const uint32_t from[SCREEN_W]);
