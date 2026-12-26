#pragma once

#include <stdbool.h>
#include <stdint.h>

// The buffer for sound that has to be heard at once (live.c). Plain C without ESP-IDF; tested on a PC by
// test/live_test.c. It keeps as little as the Wi-Fi allows: the margin is what is left at the worst moment.
// It grows when something came too late, and shrinks again slowly. The level is held there by running the
// output's clock slightly faster or slower. Frames are stereo and counted from a number the sender chose.

#define LIVE_RATE       48000
#define LIVE_RING       16384                  // frames, a power of two: 341 ms
#define LIVE_BLOCK      240                    // frames that live_get() gives
#define LIVE_MS(ms)     ((ms) * LIVE_RATE / 1000)
#define LIVE_MARGIN_MIN LIVE_MS(2)
#define LIVE_MARGIN_MAX LIVE_MS(20)
#define LIVE_PPM_MAX    1000                   // 1.7 cents: nobody hears it, and optical receivers follow
#define LIVE_PAST       480                    // frames kept to cover up a gap

typedef struct {
    int16_t *ring;           // LIVE_RING stereo frames
    uint8_t *have;           // one for each: it has arrived
    uint32_t read, end;      // frames: next one to play, first one that has not arrived
    bool started;            // something has arrived
    bool running;            // playing
    int margin;              // frames
    int low;                 // least left in this window, may be negative
    int blocks, clean;       // of this window; windows without a gap
    int held;                // frames of the present gap
    int hidden;              // frames of the present gap played from the past, 0 = none
    int blend;               // frames of the way back to the sound still to go
    int skip;                // frames to leave out, to catch up after a hold-up
    float ppm;               // how much faster the output should run
    float level;             // frames there before a block is taken, smoothed
    int16_t past[LIVE_PAST][2], cover[LIVE_PAST][2];
    int past_at;
    uint32_t gaps, lost, late, skips;   // hold-ups; frames that never came, came too late, were left out
} live_core_t;

void live_core_reset(live_core_t *l, int16_t *ring, uint8_t *have);
void live_core_put(live_core_t *l, uint32_t frame, const int16_t *pcm, int frames);
// LIVE_BLOCK frames, s32 left-justified. False: not playing (yet, or any more).
bool live_core_get(live_core_t *l, int32_t *out);
