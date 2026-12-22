#pragma once

// Parametric equalizer: filter design and processing. Plain C without ESP-IDF
// dependencies, so firmware/test/eq_test.c can check it on a PC.

#include <stdbool.h>
#include <stdint.h>

#define EQ_MAX_BANDS 10
#define EQ_MAX_GAIN  15.0f   // +- dB
#define EQ_MIN_Q     0.1f
#define EQ_MAX_Q     20.0f
#define EQ_MAX_SHELF_Q 2.0f  // shelves turn into resonances above
#define EQ_HEADROOM_BITS 4   // samples inside the EQ are s32 >> 4: 24 dB of headroom

typedef enum { EQ_PEAK = 0, EQ_LOW_SHELF, EQ_HIGH_SHELF, EQ_LOW_PASS, EQ_HIGH_PASS, EQ_NOTCH, EQ_TYPES } eq_type_t;

typedef struct {
    uint8_t type;            // eq_type_t
    uint8_t on;
    float freq, gain, q;     // Hz, dB, Q (as in the RBJ cookbook / Equalizer APO)
} eq_band_t;

typedef struct {
    uint8_t on;
    uint8_t auto_preamp;     // lower the level by the curve's highest point
    uint8_t bands;           // used entries of band[]
    float preamp;            // dB, <= 0; used when auto_preamp is off
    eq_band_t band[EQ_MAX_BANDS];
} eq_config_t;

typedef struct { double b0, b1, b2, a1, a2; } eq_coef_t;

// Fixed-point biquad: b0 b1 b2 -a1 -a2, scaled by 2^shift.
typedef struct { int32_t c[5]; uint8_t shift; uint8_t active; } eq_fix_t;

// Everything the audio task needs for one configuration at one sample rate.
typedef struct {
    eq_fix_t band[EQ_MAX_BANDS];
    int32_t preamp;          // Q30
    float preamp_db;
} eq_plan_t;

typedef struct {
    struct { int32_t x1, x2, y1, y2, e1, e2; } h[EQ_MAX_BANDS][2];
    eq_fix_t cur[EQ_MAX_BANDS], from[EQ_MAX_BANDS], to[EQ_MAX_BANDS];
    int32_t pre_cur, pre_from;
    eq_plan_t plan;          // where a running ramp ends
    int ramp_pos, ramp_len;  // frames; ramp_len 0 = no ramp running
} eq_state_t;

bool eq_design(const eq_band_t *b, double rate, eq_coef_t *out);   // false: no effect
double eq_target_db(const eq_band_t *b, double freq);              // analog curve
double eq_coef_db(const eq_coef_t *c, double rate, double freq);
void eq_make_plan(const eq_config_t *cfg, uint32_t rate, eq_plan_t *plan);

void eq_reset(eq_state_t *s, const eq_plan_t *plan);               // now, history cleared
void eq_ramp_to(eq_state_t *s, const eq_plan_t *plan, int frames); // smoothly
// Interleaved stereo s32, in place, at least 2 frames. Returns how far the result is
// shifted down: EQ_HEADROOM_BITS, or 0 if the EQ does nothing and pcm is untouched.
int eq_run(eq_state_t *s, int32_t *pcm, int frames);
