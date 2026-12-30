#pragma once

// Is there still music on the line-in, or only the noise of what is plugged in? Plain C, for test/line_quiet_test.c.
// Single blocks of noise are now and then far above its level, so it goes by the mean of half a second. And noise is
// steady, music is not: a very quiet sound only counts when it gets louder. The noise's level cannot tell: on one speaker it was
// -70 and an hour later -57.

#include <stdbool.h>
#include <stdint.h>

#define QUIET_KEEP    2.5e-7f     // -66 dBFS, mean square: below this it is silence in any case
#define QUIET_STEADY  1e-5f       // -50 dBFS, as linein.c needs to start: above this it is sound, however steady
#define QUIET_RISE    2           // 3 dB

typedef struct {
    float sum, low;               // low: the quietest half second since the last sound, 0 = none yet
    uint32_t frames;
} line_quiet_t;

// p: mean square of a block. True: there was sound. Forget (= {0}) when listening starts.
static inline bool line_quiet_sound(line_quiet_t *q, float p, uint32_t frames, uint32_t rate)
{
    q->sum += p * frames;
    q->frames += frames;
    if (q->frames < rate / 2) return false;
    const float mean = q->sum / q->frames;
    q->sum = 0;
    q->frames = 0;
    const bool rise = q->low > 0 && mean > q->low * QUIET_RISE;
    if (rise || q->low <= 0 || mean < q->low) q->low = mean;
    return mean > QUIET_STEADY || (rise && mean > QUIET_KEEP);
}
