// Checks the multi-speaker timing (main/sync_core.c) on a PC, by simulating a leader and
// two followers with imperfect clocks on a jittery network:
//   gcc -O2 -Wall -I../main sync_test.c ../main/sync_core.c -lm -o /tmp/sync_test && /tmp/sync_test

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "sync_core.h"

static int s_failed;
#define CHECK(cond, ...) do { bool ok_ = (cond); printf("%s  ", ok_ ? "ok  " : "FAIL"); \
    printf(__VA_ARGS__); printf("\n"); if (!ok_) s_failed++; } while (0)

static double rnd(void) { return (rand() + 0.5) / (RAND_MAX + 1.0); }

// One way through the router: a fixed part, exponential waiting, now and then a long stall.
static double delay_us(double jitter)
{
    double d = 700 - jitter * log(rnd());
    if (rnd() < 0.03) d += 20000 * rnd();
    return d;
}

typedef struct {
    double ppm, at, ours;      // clock error; our clock reads `ours` at true time `at`
    double dac_ppm;            // fixed error of the DAC divider
    sync_clock_t clk;
    sync_pll_t pll;
    double pos;                // true position played, in us of leader time
    double trim, next_req;
    int reqs;
    double max_err, sum2;
    int cnt;
} follower_t;

static double ours(const follower_t *f, double t) { return f->ours + (t - f->at) * (1 + f->ppm * 1e-6); }

// Runs both followers for `secs` and reports how far apart they play after `settle`.
static void simulate(const char *name, double jitter, double secs, double settle, double limit)
{
    follower_t f[2] = {{.ours = 5e6, .ppm = 18, .dac_ppm = 1}, {.ours = 9e8, .ppm = -14, .dac_ppm = -1}};
    double ready[2] = {0}, worst = 0, sum2 = 0;
    int cnt = 0;
    const double step = 100000;   // the controller runs every 100 ms
    for (double t = 0; t < secs * 1e6; t += step) {
        for (int i = 0; i < 2; i++) {
            follower_t *x = &f[i];
            while (x->next_req < t + step) {
                double t0 = x->next_req, d1 = delay_us(jitter), d2 = delay_us(jitter), work = 50 + 100 * rnd();
                sync_clock_add(&x->clk, (int64_t)ours(x, t0), (int64_t)(t0 + d1), (int64_t)(t0 + d1 + work),
                               (int64_t)ours(x, t0 + d1 + d2 + work));
                x->next_req += ++x->reqs < 25 ? 20000 : x->reqs < 45 ? 50000 : 200000;
            }
            double now = t + step;
            if (!ready[i] && !sync_clock_ready(&x->clk)) {
                x->ours = ours(x, now);
                x->at = now;
                continue;
            }
            double leader = (double)sync_clock_to_leader(&x->clk, (int64_t)ours(x, now));
            if (!ready[i]) {
                ready[i] = now;
                x->pos = leader;   // starts at the right sample
            } else {
                x->pos += step * (1 + x->ppm * 1e-6) * (1 + x->dac_ppm * 1e-6) * (1 + x->trim * 1e-6);
            }
            double err = leader - x->pos + 10 * (rnd() - 0.5);
            x->trim = sync_pll_update(&x->pll, err, x->clk.skew, step * 1e-6);
            x->ours = ours(x, now);
            x->at = now;
            x->ppm += 0.02 * (rnd() - 0.5);   // temperature
        }
        if (ready[0] && ready[1] && t > settle * 1e6) {
            double apart = fabs(f[0].pos - f[1].pos);
            if (apart > worst) worst = apart;
            sum2 += apart * apart;
            cnt++;
        }
    }
    CHECK(ready[0] && ready[1] && ready[0] < 3e6 && ready[1] < 3e6, "%s: clocks ready after %.0f and %.0f ms",
          name, ready[0] / 1e3, ready[1] / 1e3);
    CHECK(worst < limit, "%s: speakers at most %.0f us apart, %.0f us rms (limit %.0f)", name, worst,
          sqrt(sum2 / cnt), limit);
}

int main(void)
{
    simulate("quiet network", 200, 1800, 30, 60);
    simulate("busy network", 3000, 1800, 30, 250);
    simulate("bad network", 10000, 1800, 60, 1000);

    // The leader restarts and its clock jumps.
    sync_clock_t c = {0};
    int64_t t = 0;
    for (int i = 0; i < 50; i++, t += 100000) sync_clock_add(&c, t, t + 1000 + 777, t + 1050 + 777, t + 2050);
    CHECK(llabs(sync_clock_to_leader(&c, t) - t - 777) < 5, "offset found: %lld us (777)",
          (long long)(sync_clock_to_leader(&c, t) - t));
    for (int i = 0; i < 20; i++, t += 100000) sync_clock_add(&c, t, t + 9001000, t + 9001050, t + 2050);
    CHECK(llabs(sync_clock_to_leader(&c, t) - t - 9000000) < 5, "found again after a jump: %lld us (9000000)",
          (long long)(sync_clock_to_leader(&c, t) - t));

    // The DAC clock can be set finely enough at every sample rate.
    static const int RATES[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000};
    for (int r = 0; r < (int)(sizeof(RATES) / sizeof(RATES[0])); r++) {
        double d = 160e6 / (256.0 * RATES[r]), worst = 0;
        int whole = (int)d;
        bool ok = true;
        for (double ppm = -SYNC_MAX_PPM; ppm <= SYNC_MAX_PPM; ppm += 0.37) {
            double want = d / (1 + ppm * 1e-6);
            uint32_t b, a;
            if ((int)want != whole) { ok = false; break; }
            sync_best_fraction(want - whole, &b, &a);
            double e = fabs((whole + (double)b / a) / want - 1) * 1e6;
            if (e > worst) worst = e;
        }
        CHECK(ok && worst < 15, "%d Hz: divider within %.1f ppm of the wanted rate", RATES[r], worst);
    }
    printf(s_failed ? "%d FAILED\n" : "all passed\n", s_failed);
    return s_failed != 0;
}
