// From the light in the room to the brightness of display and lights, learning from the owner: whoever moves the slider says
// how bright it should be in *this* light. Plain C, test/ambient_test.c checks it.
#pragma once

#include <math.h>

// Brightness in percent at nine levels of light, evenly spaced for the eye, which works in ratios: 0 to 1000 lux.
#define AMBIENT_POINTS  9
#define AMBIENT_MAX_LUX 1000.0f
#define AMBIENT_REACH   1.6f      // points: how far a correction spreads to similar light

typedef struct { float at[AMBIENT_POINTS]; } ambient_curve_t;

static inline float ambient_x(float lux)
{
    if (!(lux > 0)) return 0;     // also for "not a number"
    const float x = (AMBIENT_POINTS - 1) * logf(1 + lux) / logf(1 + AMBIENT_MAX_LUX);
    return x < AMBIENT_POINTS - 1 ? x : AMBIENT_POINTS - 1;
}

// Before anybody has corrected it: 11 % in the dark, 90 % by day (150 lux behind a 5 mm hole above the sensor;
// CONFIG_ARIA_LIGHT_SHARE is for cases that let in less)
static inline void ambient_default(ambient_curve_t *c)
{
    for (int i = 0; i < AMBIENT_POINTS; i++) c->at[i] = fminf(90, 11 + 79 * i / 5.8f);
}

static inline int ambient_valid(const ambient_curve_t *c)
{
    for (int i = 0; i < AMBIENT_POINTS; i++) {
        if (!(c->at[i] >= 1 && c->at[i] <= 100) || (i && c->at[i] < c->at[i - 1])) return 0;
    }
    return 1;
}

static inline float ambient_brightness(const ambient_curve_t *c, float lux)
{
    const float x = ambient_x(lux);
    int i = (int)x;
    if (i > AMBIENT_POINTS - 2) i = AMBIENT_POINTS - 2;
    return c->at[i] + (c->at[i + 1] - c->at[i]) * (x - i);
}

// The owner wants `percent` in this light. Similar light follows, very different light stays as it was, and more light
// never makes it darker.
static inline void ambient_learn(ambient_curve_t *c, float lux, float percent)
{
    const float x = ambient_x(lux);
    const int near = (int)(x + 0.5f);
    percent = fminf(100, fmaxf(1, percent));
    for (int turn = 0; turn < 30; turn++) {
        const float off = percent - ambient_brightness(c, lux);
        if (fabsf(off) < 0.2f) break;
        for (int i = 0; i < AMBIENT_POINTS; i++) {
            const float d = (i - x) / AMBIENT_REACH;
            c->at[i] = fminf(100, fmaxf(1, c->at[i] + off * expf(-d * d)));
        }
        for (int i = near - 1; i >= 0; i--) c->at[i] = fminf(c->at[i], c->at[i + 1]);
        for (int i = near + 1; i < AMBIENT_POINTS; i++) c->at[i] = fmaxf(c->at[i], c->at[i - 1]);
    }
}

// Behind a small hole the sensor's single counts are steps one can see, and at the edge between two of them it jumps to and
// fro. So changes of about one count (`count`, in lux) are averaged over some seconds; all others count at once.
static inline float ambient_smooth(float before, float lux, float count, float dt)
{
    return fabsf(lux - before) > 1.5f * count ? lux : before + (lux - before) * (1 - expf(-dt / 8));
}

// One step from the brightness shown now to the wanted one, dt seconds later. Small changes are ignored, or a passing cloud
// would make the display breathe; brighter comes faster than darker, since a display that is too dark cannot be read.
typedef struct {
    float now;                    // percent, 0 = nothing shown yet
    int moving;
} ambient_t;

static inline float ambient_step(ambient_t *a, float target, float dt)
{
    if (a->now <= 0) a->now = target;
    const float d = target - a->now;
    if (fabsf(d) > fmaxf(2, 0.12f * a->now)) a->moving = 1;
    if (a->moving) {
        a->now += d * (1 - expf(-dt / (d > 0 ? 0.7f : 4.0f)));
        if (fabsf(target - a->now) < 0.5f) a->moving = 0;
    }
    return a->now;
}
