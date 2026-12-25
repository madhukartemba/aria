#include "sync_core.h"

#include <math.h>
#include <string.h>

// ---- the leader's clock ---------------------------------------------------------------

#define BASE_SIGMA    20.0     // us, noise of an exchange without any waiting
#define WAIT_SIGMA    0.3      // per us of extra round trip: it was spent on either leg, evenly spread
#define OFFSET_NOISE  1.0      // us^2 per s
#define SKEW_NOISE    4e-4     // ppm^2 per s: crystals change slowly, with temperature
#define SKEW_SIGMA0   40.0     // ppm, before anything is known
#define READY_COUNT   20       // neighbouring exchanges share their delays: spread them out
#define READY_ERROR   500.0    // us
#define ENOUGH_COUNT  40       // on a bad network, start with what there is after so many
#define ENOUGH_ERROR  5000.0
#define OUTLIER_US    5000.0   // more than the round trip can explain
#define OUTLIER_COUNT 5        // so often in a row: the leader's clock has jumped

void sync_clock_reset(sync_clock_t *c)
{
    memset(c, 0, sizeof(*c));
}

static void predict(const sync_clock_t *c, int64_t local, double *off, double *p00, double *p01, double *p11)
{
    double dt = (double)(local - c->ref) * 1e-6;
    double adt = fabs(dt);
    *off = c->off + c->skew * dt;
    *p00 = c->p00 + 2 * dt * c->p01 + dt * dt * c->p11 + OFFSET_NOISE * adt;
    *p01 = c->p01 + dt * c->p11;
    *p11 = c->p11 + SKEW_NOISE * adt;
}

void sync_clock_add(sync_clock_t *c, int64_t t1, int64_t t2, int64_t t3, int64_t t4)
{
    int64_t rtt = (t4 - t1) - (t3 - t2);
    if (rtt < 0 || rtt > 1000000 || t4 < t1) {
        return;
    }
    c->rtt[c->n % SYNC_RTT_WINDOW] = (int32_t)rtt;
    int filled = c->n + 1 < SYNC_RTT_WINDOW ? c->n + 1 : SYNC_RTT_WINDOW;
    c->rtt_min = (int32_t)rtt;
    double mean = 0;
    for (int i = 0; i < filled; i++) {
        if (c->rtt[i] < c->rtt_min) c->rtt_min = c->rtt[i];
        mean += c->rtt[i];
    }
    mean /= filled;
    int64_t twice = (t2 - t1) + (t3 - t4);   // 2 * (leader - ours)
    int64_t at = t1 + (t4 - t1) / 2;
    // Even the fastest round trip seen may have waited, the more so the fewer there were.
    double wait = (double)(rtt - c->rtt_min) + 1.3 * (mean - c->rtt_min) / sqrt(filled);
    if (filled < 4) wait += (double)c->rtt_min;
    double sigma = BASE_SIGMA + WAIT_SIGMA * wait;
    double r = sigma * sigma;

    if (c->n == 0) {
        c->base = twice / 2;
        c->off = 0;
        c->skew = 0;
        c->ref = at;
        c->p00 = r;
        c->p01 = 0;
        c->p11 = SKEW_SIGMA0 * SKEW_SIGMA0;
        c->n = 1;
        return;
    }
    double off, p00, p01, p11;
    predict(c, at, &off, &p00, &p01, &p11);
    double innov = 0.5 * (double)(twice - 2 * c->base) - off;
    if (fabs(innov) > OUTLIER_US + 0.5 * (double)rtt + 4 * sqrt(p00)) {
        if (++c->outliers >= OUTLIER_COUNT) {
            sync_clock_reset(c);
        }
        return;
    }
    c->outliers = 0;
    double s = p00 + r, k0 = p00 / s, k1 = p01 / s;
    c->ref = at;
    c->off = off + k0 * innov;
    c->skew += k1 * innov;
    c->p00 = (1 - k0) * p00;
    c->p01 = (1 - k0) * p01;
    c->p11 = p11 - k1 * p01;
    c->n++;
    if (c->n > 1 << 30) c->n -= 1 << 29;   // keeps n % SYNC_RTT_WINDOW going
}

double sync_clock_error(const sync_clock_t *c)
{
    return c->n ? sqrt(c->p00) : 1e6;
}

bool sync_clock_ready(const sync_clock_t *c)
{
    double e = sync_clock_error(c);
    return (c->n >= READY_COUNT && e < READY_ERROR) || (c->n >= ENOUGH_COUNT && e < ENOUGH_ERROR);
}

int64_t sync_clock_to_leader(const sync_clock_t *c, int64_t local)
{
    double off = c->off + c->skew * ((double)(local - c->ref) * 1e-6);
    return local + c->base + (int64_t)llround(off);
}

// ---- following it -----------------------------------------------------------------------

#define KP 0.2                 // per s: errors fade with a time constant of 5 s
#define KI 0.002
#define MAX_INTEGRAL 5.0       // ppm: the drift is known from the clock filter, little is left

void sync_pll_reset(sync_pll_t *p)
{
    p->integral = 0;
}

static double clamp(double v, double limit)
{
    return v > limit ? limit : v < -limit ? -limit : v;
}

double sync_pll_update(sync_pll_t *p, double err_us, double skew_ppm, double dt_s)
{
    p->integral = clamp(p->integral + KI * err_us * dt_s, MAX_INTEGRAL);
    return clamp(skew_ppm + KP * err_us + p->integral, SYNC_MAX_PPM);
}

// ---- leading ----------------------------------------------------------------------------

#define LINE_GAIN      (1.0 / 32)   // per buffer: averages over some 0.2 s
#define LEVEL_PPM      10.0         // per ms: errors fade with a time constant of 100 s

void sync_line_start(sync_line_t *l, int64_t frame, int64_t at, uint32_t rate)
{
    l->frame = (double)frame;
    l->at = (double)at;
    l->us_per_frame = 1e6 / rate;
}

double sync_line_add(sync_line_t *l, int64_t frame, int64_t at, uint32_t rate, double ppm)
{
    double expected = l->at + ((double)frame - l->frame) * l->us_per_frame;
    double err = (double)at - expected;
    l->frame = (double)frame;
    l->at = expected + LINE_GAIN * err;
    l->us_per_frame = 1e6 / (rate * (1 + ppm * 1e-6));
    return err;
}

int64_t sync_line_time(const sync_line_t *l, int64_t frame)
{
    return llround(l->at + ((double)frame - l->frame) * l->us_per_frame);
}

double sync_level_ppm(double excess_ms)
{
    return clamp(LEVEL_PPM * excess_ms, SYNC_LEVEL_MAX_PPM);
}

// ---- the DAC clock -----------------------------------------------------------------------

void sync_best_fraction(double f, uint32_t *b_out, uint32_t *a_out)
{
    // err = |f - b/a|, compared as |f*a - b| / a in fixed point (Q32).
    uint64_t q = (uint64_t)llround(ldexp(f, 32));
    uint64_t best_e = UINT64_MAX;
    uint32_t best_a = 1, best_b = 0;
    for (uint32_t a = 2; a <= 511; a++) {
        uint64_t x = q * a;
        uint32_t b = (uint32_t)((x + (1ULL << 31)) >> 32);
        if (b == 0 || b >= a) continue;
        uint64_t y = (uint64_t)b << 32;
        uint64_t e = x > y ? x - y : y - x;            // < 2^32
        if (best_b == 0 || e * best_a < best_e * a) {  // e/a < best_e/best_a
            best_e = e;
            best_a = a;
            best_b = b;
        }
    }
    *b_out = best_b;
    *a_out = best_a;
}
