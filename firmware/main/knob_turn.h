// What a rotary knob with a push switch means. Plain C, test/knob_test.c checks it. Called every KNOB_MS.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define KNOB_MS         10
#define KNOB_SETTLE     3        // calls for which the switch has to stay the same
#define KNOB_AGAIN_MS   350      // another press within this time belongs to the last one
#define KNOB_HOLD_MS    1500

typedef struct {
    int count;                   // of the last rest
    uint32_t turned_at;
    bool turned, raw, down, used, free;   // used: this press was a hold, or the knob was turned meanwhile; free: was seen open
    uint8_t same, presses;
    uint32_t since;              // of the press or the release
} knob_t;

typedef enum { KNOB_NONE, KNOB_ONCE, KNOB_TWICE, KNOB_THRICE, KNOB_HOLD } knob_press_t;

static inline void knob_init(knob_t *k, int count)
{
    memset(k, 0, sizeof(*k));
    k->count = count;
}

// count: four per click of the knob, as the pulse counter has it; resting: both contacts are open, which they are at every
// click and only there. Counting from one rest to the next makes a lost or doubled edge harmless. Returns the change of the
// volume: one step per click, more when it is turned fast.
static inline int knob_turn(knob_t *k, int count, bool resting, uint32_t now)
{
    if (!resting) return 0;
    const int d = count - k->count, clicks = (d + (d < 0 ? -2 : 2)) / 4;
    k->count = count;
    if (!clicks) return 0;
    const int n = clicks < 0 ? -clicks : clicks;
    const uint32_t each = k->turned ? (now - k->turned_at) / n : 1000;
    k->turned = true;
    k->turned_at = now;
    if (k->down) k->used = true;
    return clicks * (each < 30 ? 4 : each < 60 ? 2 : 1);
}

static inline knob_press_t knob_press(knob_t *k, bool closed, uint32_t now)
{
    k->same = closed == k->raw ? k->same + (k->same < 255) : 1;
    k->raw = closed;
    if (k->same < KNOB_SETTLE) return KNOB_NONE;
    if (!closed) k->free = true;
    if (!k->free) return KNOB_NONE;          // closed since the start: a wire that touches, not a finger
    if (closed != k->down) {
        k->down = closed;
        k->since = now;
        if (closed) k->used = false;
        else if (!k->used && k->presses < 3) k->presses++;
    }
    if (k->down) {
        if (k->used || now - k->since < KNOB_HOLD_MS) return KNOB_NONE;
        k->used = true;
        k->presses = 0;
        return KNOB_HOLD;
    }
    if (!k->presses || now - k->since < KNOB_AGAIN_MS) return KNOB_NONE;
    const knob_press_t p = (knob_press_t)(KNOB_NONE + k->presses);
    k->presses = 0;
    return p;
}
