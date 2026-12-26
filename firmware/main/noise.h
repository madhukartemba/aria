// Lets the volume follow the noise in the room, from two numbers ten times a second: how loud Aria plays, and how loud it is
// at the microphone, which hears the music as well. What rises and falls with the music is music, the rest is the room.
// Plain C, test/noise_test.c checks it.
#pragma once

#include <math.h>
#include <stdbool.h>
#include <string.h>

#define NOISE_MAX_LIFT   8.0f     // dB
#define NOISE_IGNORE     4.0f     // dB of more noise that change nothing
#define NOISE_SHARE      0.5f     // of the rest that the volume follows
#define NOISE_RATE       0.4f     // dB per second
#define NOISE_MEMORY     25.0f    // seconds
#define NOISE_SETTLE     30.0f    // before the first judgement, and after the owner has changed the volume

typedef struct {
    float played, heard, mean;           // smoothed powers; mean: of what is played, over NOISE_MEMORY
    float playing;                       // s, for the mean
    double w, p, h, pp, ph;              // sums that fade with NOISE_MEMORY
    float coupling, room;                // heard = coupling * played + room
    float usual;                         // dB: the room when the owner last set the volume; 0 = not known yet
    float level;                         // dB: the room, as far as it can be told
    float settle, lift;                  // s, dB
} noise_t;

static inline void noise_init(noise_t *n)
{
    memset(n, 0, sizeof(*n));
    n->settle = NOISE_SETTLE;
}

// The owner has set the volume: what they hear now, a lift included, is right for the noise there is now.
static inline void noise_volume_set(noise_t *n)
{
    n->settle = NOISE_SETTLE / 3;
    n->usual = 0;
}

static inline float noise_db(float power) { return 10 * log10f(power + 1e-12f); }

// Both powers of the last dt seconds, full scale = 1. Returns the lift for the volume in dB.
static inline float noise_step(noise_t *n, float played, float heard, float dt)
{
    // The room answers late and echoes: smooth both in the same way
    const float a = 1 - expf(-dt / 0.4f);
    n->played += (played - n->played) * a;
    n->heard += (heard - n->heard) * a;

    // A line through the last half minute: its slope is the music's way to the microphone, what is left at zero the room. Loud
    // moments scatter most, so they weigh less: loud as played and for this music, or an old quiet minute would outweigh a new noisy one.
    if (played > 1e-9f) {                // not in breaks
        n->playing += dt;
        n->mean += (n->played - n->mean) * fminf(1, dt / fminf(NOISE_MEMORY, n->playing));
    }
    const double keep = exp(-dt / NOISE_MEMORY), p = n->played, h = n->heard, loud = 1 + p / (n->mean + 1e-12), weight = 1 / (loud * loud);
    n->w = n->w * keep + weight;
    n->p = n->p * keep + weight * p;
    n->h = n->h * keep + weight * h;
    n->pp = n->pp * keep + weight * p * p;
    n->ph = n->ph * keep + weight * p * h;
    const double det = n->w * n->pp - n->p * n->p;
    if (det > 0.02 * n->w * n->pp) n->coupling = fmax(0, (n->w * n->ph - n->p * n->h) / det);   // else the music is too even to tell
    n->room = fmax(1e-12, (n->h - n->coupling * n->p) / n->w);

    // Noise more than 5 dB below the music cannot be told from it, and does not matter either. So what counts is how far it is
    // above that or above the usual, whichever is louder: a louder song is no noise.
    const float music = noise_db(n->coupling * n->p / n->w) - n->lift, least = music - 5, now = fmaxf(noise_db(n->room), least);
    n->level = n->level ? n->level + (now - n->level) * dt / 8 : now;   // over some seconds
    if (n->settle > 0) {
        n->settle -= dt;
        return n->lift;
    }
    if (n->usual == 0) n->usual = n->level - (n->lift > 0 ? n->lift / NOISE_SHARE + NOISE_IGNORE : 0);
    float want = (n->level - fmaxf(n->usual, least) - NOISE_IGNORE) * NOISE_SHARE;
    want = fminf(NOISE_MAX_LIFT, fmaxf(0, want));
    n->lift += fminf(NOISE_RATE * dt, fmaxf(-NOISE_RATE * dt, want - n->lift));
    return n->lift;
}
