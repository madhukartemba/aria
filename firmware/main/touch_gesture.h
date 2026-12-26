#pragma once

// Taps, swipes and slides on six touch points in a cross, as plain C without hardware: touch.c
// feeds it, test/touch_test.c runs it on a PC with simulated fingers.
//
// Seen by somebody in front of the device:
//
//              4                y
//      0    1     2    3        ^
//              5                +--> x

#include <stdbool.h>
#include <stdint.h>

#define TOUCH_PADS 6

#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif

// Where the pads are, in mm from the middle of the row. On the S31 board the rear one is nearer: behind it are the sockets.
static const float PAD_X[TOUCH_PADS] = {-16.5f, -5.5f, 5.5f, 16.5f, 0, 0};
#if CONFIG_IDF_TARGET_ESP32S31
static const float PAD_Y[TOUCH_PADS] = {0, 0, 0, 0, 6.8f, -10.0f};
#else
static const float PAD_Y[TOUCH_PADS] = {0, 0, 0, 0, 9.8f, -9.8f};
#endif

typedef enum {
    GESTURE_NONE = 0,
    GESTURE_TAP,
    GESTURE_LEFT, GESTURE_RIGHT, GESTURE_UP, GESTURE_DOWN,   // quick swipes
    GESTURE_HOLD,                                            // finger rests: slides follow
    GESTURE_SLIDE,                                           // moved by `mm` (right or up is positive)
} gesture_t;

typedef struct {
    bool down;                 // a finger is there
    float x, y;                // where, in mm from the middle
    // internal
    bool ignore, holding;
    uint8_t on, off;           // samples in a row
    uint32_t since;
    float x0, y0, far, best;
} gesture_state_t;

// strength: signal of every pad in units of its threshold (1 = just touched). Call it for every
// sample, about 100 times a second. mm is set for GESTURE_SLIDE.
gesture_t gesture_feed(gesture_state_t *g, const float strength[TOUCH_PADS], uint32_t now_ms, float *mm);

// Turns raw readings of one pad into strengths: follows its slow drift and measures its noise. Audio and display lines near
// the pins spoil single readings by up to 2.5 %, more than a touch through plastic makes: the middle one of several counts.
#define PAD_READINGS 5         // new ones per pad_feed()
#define PAD_HISTORY  15

typedef struct {
    float history[PAD_HISTORY];
    int next;
    float base, noise, value;  // resting level, typical deviation from it, smoothed reading
    int settled;
    uint32_t high_since, low_since, touched_at;
} pad_t;

void pad_add(pad_t *p, float raw);
void pad_relearn(pad_t *p);    // something else than a finger has just changed the readings

// min_change: smallest change that may count as a touch, as a fraction of the resting level.
float pad_feed(pad_t *p, float min_change, bool touched, uint32_t now_ms);
float pad_threshold(const pad_t *p, float min_change);
const char *gesture_name(gesture_t g);
