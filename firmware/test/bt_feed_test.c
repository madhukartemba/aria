// Checks the sound for Bluetooth headphones (main/bt_feed.h) on a PC: quality at every rate, clocks that differ, breaks.
//   cc -O2 -Wall -I../main bt_feed_test.c -lm -o /tmp/bt_feed_test && /tmp/bt_feed_test
#include <stdio.h>
#include <stdlib.h>
#include "bt_feed.h"

static int s_failed;
#define CHECK(cond, ...) do { int ok_ = (cond); printf("%s  ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); s_failed += !ok_; } while (0)

static int32_t s_ring[FEED_FRAMES * 2];
static float s_table[FEED_TABLE];
static feed_t f;
static double s_low, s_high;    // ppm, the first 20 s left out
static int16_t *s_out;
static int s_got;

// Plays a tone for some seconds: 240 frames at a time in, and out as bt_codec.c does it for AAC, 1024 at once
static double s_in_t, s_out_t, s_due, s_phase, s_now;
static void run(double hz, int rate, double ppm, double seconds, bool sound, bool ask)
{
    int32_t pcm[480];
    const double end = s_now + seconds;
    if (s_in_t < s_now) s_in_t = s_now;
    if (s_out_t < s_now) s_out_t = s_now;
    while (s_now < end) {
        if (s_in_t <= s_out_t) {
            s_now = s_in_t;
            s_in_t += 240 / (rate * (1 + ppm * 1e-6));
            if (!sound) continue;
            for (int i = 0; i < 240; i++) {
                pcm[2 * i] = pcm[2 * i + 1] = (int32_t)(0.5 * 2147483647 * sin(s_phase));
                s_phase = fmod(s_phase + 2 * M_PI * hz / rate, 2 * M_PI);
            }
            feed_write(&f, pcm, 240, rate);
        } else {
            s_now = s_out_t;
            if (s_due < s_now - 0.15) s_due = s_now;                          // as bt_codec.c after a standstill
            s_due += 1024.0 / FEED_OUT_RATE;
            s_out_t = fmax(s_now, s_due + 0.004 * pow(rand() / (double)RAND_MAX, 4));   // mostly on time, seldom 4 ms late
            if (ask) feed_read(&f, s_out + 2 * s_got, 1024), s_got += 1024;
            if (s_now > 20) s_low = fmin(s_low, f.ppm), s_high = fmax(s_high, f.ppm);
        }
    }
}

static void fresh(void)
{
    feed_init(&f, s_ring, s_table);
    s_got = 0;
    s_in_t = s_out_t = s_due = s_phase = s_now = 0;
    s_low = 1e9;
    s_high = -1e9;
}

// What is left of 50 ms without the tone, dB below it. The frequency is fitted too, since the clock differs: how much is
// checked apart from this.
static double noise_at(double hz, int from, double *gain_db)
{
    const int n = FEED_OUT_RATE / 20;
    const int16_t *x = s_out + 2 * from;
    double best = 1e30, level = 0, w0 = 2 * M_PI * hz / FEED_OUT_RATE, span = 3e-3;
    for (int pass = 0; pass < 12; pass++, span /= 6) {
        double at = w0;
        for (int k = -8; k <= 8; k++) {
            const double w = w0 * (1 + span * k / 8);
            double ss = 0, cc = 0, sc = 0, xs = 0, xc = 0, xx = 0;
            for (int i = 0; i < n; i++) {
                const double s = sin(w * i), c = cos(w * i), v = x[2 * i];
                ss += s * s; cc += c * c; sc += s * c; xs += v * s; xc += v * c; xx += v * v;
            }
            const double det = ss * cc - sc * sc, a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det, rest = xx - a * xs - b * xc;
            if (rest < best) best = rest, at = w, level = sqrt(a * a + b * b);
        }
        w0 = at;
    }
    *gain_db = 20 * log10(level / 16384);
    return 10 * log10(level * level / 2 * n / fmax(best, 1));
}

static double noise(double hz, double *gain_db)   // the worst of 20 pieces of the last two seconds
{
    double worst = 999, gain = 0;
    for (int i = 1; i <= 20; i++) {
        const double snr = noise_at(hz, s_got - i * FEED_OUT_RATE / 10, &gain);
        if (snr < worst) worst = snr, *gain_db = gain;
    }
    return worst;
}


static double level_db(int from, int n)
{
    double sum = 0;
    for (int i = from; i < from + n; i++) sum += (double)s_out[2 * i] * s_out[2 * i];
    return 10 * log10(sum / n / 16384 / 16384 * 2 + 1e-12);
}

int main(void)
{
    s_out = calloc(FEED_OUT_RATE * 400, 4);
    static const int rates[] = {44100, 48000, 88200, 96000, 32000};
    for (int r = 0; r < 5; r++) {
        static const double tones[] = {1000, 10000, 15000};
        for (int t = 0; t < (rates[r] < 44100 ? 2 : 3); t++) {   // 15 kHz is too close to the limit of 32 kHz sound
            fresh();
            run(tones[t], rates[r], 0, 40, true, true);
            double gain;
            const double snr = noise(tones[t], &gain);
            const double want = t == 0 ? 80 : 65;
            CHECK(snr > want && fabs(gain) < (rates[r] < 44100 ? 1 : 0.2) && !f.gaps && s_high - s_low < 200, "%5d Hz, tone of %5.0f: noise %.0f dB below, level %+.2f dB, pitch within %.0f ppm", rates[r], tones[t], snr, gain, s_high - s_low);
        }
    }
    fresh();
    run(30000, 96000, 0, 5, true, true);
    CHECK(level_db(s_got - 44100, 44100) < -70, "30 kHz at 96 kHz does not come back as something audible: %.0f dB", level_db(s_got - 44100, 44100));
    for (int ppm = -1000; ppm <= 1000; ppm += 1000) {
        fresh();
        run(1000, 48000, ppm, 180, true, true);
        CHECK(!f.gaps && !f.waiting && fabs(f.ppm - ppm) < 200 && abs(feed_level_ms(&f) - FEED_TARGET_MS) < 25, "source %+d ppm for 3 minutes: no gap, follows with %+.0f ppm, level %d ms",
              ppm, f.ppm, feed_level_ms(&f));
    }
    fresh();
    run(1000, 48000, 0, 5, true, true);
    run(1000, 48000, 0, 3, false, true);
    CHECK(f.waiting && !f.gaps && level_db(s_got - 44100, 44100) < -100, "the music ends: silence, no gap counted");
    run(1000, 96000, 0, 2, true, true);
    CHECK(!f.waiting && !f.gaps && level_db(s_got - 22050, 22050) > -0.3, "goes on at another rate");
    run(1000, 96000, 0, 0.6, true, false);
    run(1000, 96000, 0, 2, true, true);
    CHECK(!f.waiting && f.gaps == 1 && level_db(s_got - 22050, 22050) > -0.3, "the link stood still for 0.6 s: one gap, then as before");
    run(1000, 96000, 0, 0.3, false, true);
    run(1000, 96000, 0, 2, true, true);
    CHECK(!f.waiting && f.gaps == 2 && level_db(s_got - 22050, 22050) > -0.3, "nothing came for 0.3 s: one more");
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
