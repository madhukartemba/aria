#pragma once
// The arithmetic of playing in time with other speakers. Plain C without ESP-IDF, so
// test/sync_test.c can run it on a PC.

#include <stdbool.h>
#include <stdint.h>

// ---- the leader's clock ---------------------------------------------------------------
//
// NTP-style exchanges give the difference between the leader's clock and ours; half of
// any extra time a packet spent waiting ends up as error. A two-state Kalman filter
// (offset and its drift) trusts an exchange less the longer its round trip took.

#define SYNC_RTT_WINDOW 64

typedef struct {
    int n;                  // exchanges used since the reset
    int64_t ref;            // our time the state is valid for, us
    int64_t base;           // leader - ours, whole part, us
    double off;             // leader - ours - base, us
    double skew;            // drift of the leader against us, ppm (us per s)
    double p00, p01, p11;   // covariance
    int32_t rtt[SYNC_RTT_WINDOW];
    int32_t rtt_min;
    int outliers;           // in a row
} sync_clock_t;

void sync_clock_reset(sync_clock_t *c);
// t1: request sent (our clock), t2: received, t3: answered (leader's clock), t4: answer
// received (our clock).
void sync_clock_add(sync_clock_t *c, int64_t t1, int64_t t2, int64_t t3, int64_t t4);
double sync_clock_error(const sync_clock_t *c);           // standard deviation, us
bool sync_clock_ready(const sync_clock_t *c);
int64_t sync_clock_to_leader(const sync_clock_t *c, int64_t local);

// ---- following it -----------------------------------------------------------------------
//
// How much faster the DAC clock must run (ppm): as much as the leader's clock does, plus
// what removes `err_us` (> 0: we play late) within some seconds.

#define SYNC_MAX_PPM 800.0      // about a cent and a half: inaudible

typedef struct {
    double integral;        // ppm
} sync_pll_t;

void sync_pll_reset(sync_pll_t *p);
double sync_pll_update(sync_pll_t *p, double err_us, double skew_ppm, double dt_s);

// ---- leading ----------------------------------------------------------------------------
//
// When each frame of what the leader itself plays is heard. The output tells the time of
// every buffer, some microseconds off each time; this line through them is smooth, so the
// times sent ahead to the followers fit what the leader does when they come round.

typedef struct {
    double frame, at;       // frame `frame` is heard at `at`, us
    double us_per_frame;
} sync_line_t;

void sync_line_start(sync_line_t *l, int64_t frame, int64_t at, uint32_t rate);
// Frame `frame` is really heard at `at`, the DAC clock running `ppm` fast from here on.
// Returns how far off the line was, us (> 0: heard later than it said).
double sync_line_add(sync_line_t *l, int64_t frame, int64_t at, uint32_t rate, double ppm);
int64_t sync_line_time(const sync_line_t *l, int64_t frame);

// How much faster the DAC must run (ppm) to bring the buffer back to its level, for a source
// with a clock of its own. Slow: the followers have to do the same.
#define SYNC_LEVEL_MAX_PPM 300.0
double sync_level_ppm(double excess_ms);

// ---- the DAC clock -----------------------------------------------------------------------

// The fraction b/a (0 < b < a <= 511) closest to f, for a clock divider N + b/a.
void sync_best_fraction(double f, uint32_t *b, uint32_t *a);
