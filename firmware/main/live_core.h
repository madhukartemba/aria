#pragma once

#include <stdbool.h>
#include <stdint.h>

// The buffer for sound that has to be heard at once (live.c). Plain C without ESP-IDF; tested on a PC by
// test/live_test.c. It keeps as little as the Wi-Fi allows: it measures how far packets fall behind in each
// second and keeps enough for the second worst of the last minute. The level is held there by running the
// output's clock slightly faster or slower. Where that is not enough it leaves some sound out, and where
// there is none it repeats some, both in step with the waves. Frames are stereo and counted from a number
// the sender chose.

#define LIVE_RATE       48000
#define LIVE_RING       16384                  // frames, a power of two: 341 ms
#define LIVE_BLOCK      240                    // frames that live_core_get() gives
#define LIVE_MS(ms)     ((ms) * LIVE_RATE / 1000)
#define LIVE_SPREAD_MAX LIVE_MS(60)            // Wi-Fi that hangs for longer than this is heard
#define LIVE_PPM_MAX    1000                   // 1.7 cents: nobody hears it, and optical receivers follow
#define LIVE_PERIOD_MIN 120                    // 400 Hz; shorter ones fit in several times
#define LIVE_PERIOD_MAX 720                    // 67 Hz
#define LIVE_PAST       (LIVE_PERIOD_MAX + 256)   // frames kept to cover up a gap
#define LIVE_SECONDS    60

typedef struct {
    int16_t *ring;           // LIVE_RING stereo frames
    uint8_t *have;           // one for each: it has arrived
    uint32_t read, end;      // frames: next one to play, first one that has not arrived
    bool started;            // something has arrived
    bool running;            // playing
    int spread[LIVE_SECONDS];   // frames: how far the worst moment of each second was below its average
    int spread_at;
    int margin;              // frames: what is kept for such moments
    uint32_t time;           // frames given since the start of this second
    int64_t sum;             // in this second: of what had arrived, compared to `time`
    int low, blocks;
    int64_t levels;          // in this second: of the frames there
    int held;                // frames of the present gap
    int hidden;              // frames of the present gap played from the past, 0 = none
    int blend;               // frames of the way back to the sound still to go
    int skip;                // frames to leave out, to catch up after a hold-up
    float ppm;               // how much faster the output should run
    float level;             // frames there before a block is taken, smoothed
    int16_t past[LIVE_PAST][2], cover[LIVE_PERIOD_MAX][2];
    int past_at, period;
    int32_t step[2];         // between the sound and what covers the gap; fades away
    int step_left;
    uint32_t gaps, lost, late, skips;   // hold-ups; frames that never came, came too late; times some were left out
} live_core_t;

void live_core_init(live_core_t *l, int16_t *ring, uint8_t *have);
void live_core_reset(live_core_t *l);          // a new sender; what is known about the Wi-Fi stays
void live_core_put(live_core_t *l, uint32_t frame, const int16_t *pcm, int frames);
// LIVE_BLOCK frames, s32 left-justified. False: not playing (yet, or any more).
bool live_core_get(live_core_t *l, int32_t *out);
