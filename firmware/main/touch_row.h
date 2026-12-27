#pragma once

// Gestures on four touch pads in a row that only say on or off (a TTP224 board), as plain C without hardware: touch_row.c
// feeds it, test/touch_row_test.c runs it on a PC with made-up fingers.
//   tap                     play/pause
//   swipe over 3 pads or 4  previous, next
//   hold                    the volume moves until the finger goes: up on the right half, down on the left, faster at the ends

#include <stdbool.h>
#include <stdint.h>
#include "touch_gesture.h"

#define ROW_PADS       4
#define ROW_STEADY     2            // readings in a row, 10 ms apart, until a change counts
#define ROW_GAP_MS     120          // the chip is slow: in a quick swipe one pad may go off before the next one is on
#define ROW_HAND_MS    25           // three pads within this time: a hand or a cloth
#define ROW_HOLD_MS    450
#define ROW_STUCK_MS   15000        // something lies there; also as long as the way from 0 to 100 takes
#define ROW_SLOW_MS    110          // one step of the volume, on the inner pads
#define ROW_FAST_MS    55           // ...and on the outer ones

typedef struct {
    uint8_t steady[ROW_PADS];       // readings in a row that differ from `on`
    uint8_t on;                     // pads, one bit each, 0 is on the left
    bool down, holding, ignore;
    uint8_t first, last, seen;      // pad where it began, the newest one, all of them
    uint32_t since, moved, gone, stepped;
} touch_row_t;

// Every 10 ms. step: +1 or -1 with GESTURE_SLIDE.
static inline gesture_t touch_row_feed(touch_row_t *r, uint8_t pads, uint32_t now, float *step)
{
    *step = 0;
    for (int i = 0; i < ROW_PADS; i++) {
        const uint8_t bit = 1 << i;
        r->steady[i] = (pads ^ r->on) & bit ? r->steady[i] + 1 : 0;
        if (r->steady[i] < ROW_STEADY) continue;
        r->steady[i] = 0;
        r->on ^= bit;
        if (!(r->on & bit)) continue;
        if (!r->down) {
            const uint8_t on = r->on;
            *r = (touch_row_t) {.on = on, .down = true, .first = i, .since = now};
        }
        r->last = i;
        r->moved = now;
        r->seen |= bit;
        if (now - r->since <= ROW_HAND_MS && __builtin_popcount(r->seen) >= 3) r->ignore = true;
    }
    if (!r->down) return GESTURE_NONE;

    if (!r->on) {
        if (!r->gone) r->gone = now | 1;
        if (now - r->gone < ROW_GAP_MS) return GESTURE_NONE;
        const touch_row_t end = *r;
        *r = (touch_row_t) {0};
        if (end.ignore || end.holding) return GESTURE_NONE;
        const int way = end.last - end.first;
        return way >= 2 ? GESTURE_RIGHT : way <= -2 ? GESTURE_LEFT : GESTURE_TAP;
    }
    r->gone = 0;
    if (now - r->since > ROW_STUCK_MS) r->ignore = true;
    if (r->ignore) return GESTURE_NONE;
    if (!r->holding) {
        if (now - r->moved < ROW_HOLD_MS) return GESTURE_NONE;
        r->holding = true;
        r->stepped = now;
        return GESTURE_HOLD;
    }
    // Where the finger is now: between two pads both are on, and the one it came to last counts
    int at = r->last;
    if (!(r->on >> at & 1)) at = __builtin_ctz(r->on);
    if (now - r->stepped < (at == 0 || at == ROW_PADS - 1 ? ROW_FAST_MS : ROW_SLOW_MS)) return GESTURE_NONE;
    r->stepped = now;
    *step = at >= ROW_PADS / 2 ? 1 : -1;
    return GESTURE_SLIDE;
}
