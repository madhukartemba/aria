// Checks the equalizer (main/eq_dsp.c) on a PC:
//   gcc -O2 -Wall -I../main eq_test.c ../main/eq_dsp.c -lm -o /tmp/eq_test && /tmp/eq_test

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "eq_dsp.h"

#define PI 3.14159265358979323846
static int s_failed;
#define CHECK(cond, ...) do { bool ok_ = (cond); printf("%s  ", ok_ ? "ok  " : "FAIL"); \
    printf(__VA_ARGS__); printf("\n"); if (!ok_) s_failed++; } while (0)

static const char *NAMES[] = {"peak", "low shelf", "high shelf", "low pass", "high pass", "notch"};
static const int RATES[] = {44100, 48000, 96000};

static double rnd(double a, double b) { return a + (b - a) * rand() / RAND_MAX; }

static eq_coef_t fixed_to_coef(const eq_fix_t *f)
{
    double k = ldexp(1, -f->shift);
    return (eq_coef_t){f->c[0] * k, f->c[1] * k, f->c[2] * k, -f->c[3] * k, -f->c[4] * k};
}

// Textbook filter, for comparison only.
static eq_coef_t cookbook(const eq_band_t *b, double fs)
{
    double A = pow(10, b->gain / 40), w = 2 * PI * b->freq / fs, c = cos(w), al = sin(w) / (2 * b->q);
    double a0 = 1 + al / A;
    return (eq_coef_t){(1 + al * A) / a0, -2 * c / a0, (1 - al * A) / a0, -2 * c / a0, (1 - al / A) / a0};
}

// Largest deviation from the analog curve, dB, where the curve is above -30 dB.
static double deviation(const eq_band_t *b, const eq_coef_t *c, double fs, double top)
{
    double worst = 0;
    for (double f = 20; f <= top; f *= 1.01) {
        double want = eq_target_db(b, f);
        if (want > -30) worst = fmax(worst, fabs(eq_coef_db(c, fs, f) - want));
    }
    return worst;
}

// How fast the slowest root of c0 + c1 x + c2 x^2 dies away: analog in s, digital in z.
static double slowest(double c0, double c1, double c2, bool digital)
{
    double q = c1 * c1 - 4 * c0 * c2, re = -c1 / (2 * c2), d = sqrt(fabs(q)) / (2 * c2);
    if (!digital) return q > 0 ? 2 * c0 / (c1 + sqrt(q)) : -re;
    return -log(q > 0 ? fabs(re) + d : hypot(re, d));
}

// A filter must not ring much longer than the analog one, even if its curve is right.
static void test_decay(void)
{
    puts("-- how fast filters fall silent, compared with the analog ones");
    static const int rates[] = {44100, 48000, 88200, 96000};
    int tried = 0, slow = 0;
    double worst = 0;
    eq_band_t wb = {0};
    int wr = 0;
    for (int r = 0; r < 4; r++) for (int t = 0; t < EQ_TYPES; t++)
        for (double f = 20; f <= 20000; f *= f < 4000 ? 1.25 : 1.035) for (double q = 0.1; q <= 20; q *= 1.12)
            for (double g = -15; g <= 15; g += 5) {
                if ((t > EQ_HIGH_SHELF) != (g == 0)) continue;
                if ((t == EQ_LOW_SHELF || t == EQ_HIGH_SHELF) && q > EQ_MAX_SHELF_Q) continue;
                eq_band_t b = {t, 1, f, g, q};
                eq_coef_t c;
                if (!eq_design(&b, rates[r], &c)) { slow++; continue; }
                double A = pow(10, g / 40), k = sqrt(A) / q, w0 = 2 * PI * f / rates[r];
                double analog = w0 * (t == EQ_LOW_SHELF ? slowest(1, k, A, false) : t == EQ_HIGH_SHELF ? slowest(A, k, 1, false) :
                                      t == EQ_PEAK ? slowest(1, 1 / (A * q), 1, false) : slowest(1, 1 / q, 1, false));
                double samples = 1 / slowest(c.a2, c.a1, 1, true);
                tried++;
                if (samples > 10 && samples * analog > 2.5) slow++;
                if (samples > 10 && samples * analog > worst) { worst = samples * analog; wb = b; wr = rates[r]; }
            }
    CHECK(slow == 0, "%d filters, %d of them slow; longest %.2f x analog (%s %.0f Hz %+.0f dB Q %.2f at %d Hz)", tried, slow, worst,
          NAMES[wb.type], wb.freq, wb.gain, wb.q, wr);
}

static void test_response(void)
{
    puts("-- frequency response vs the analog curve, 20 Hz - 20 kHz (with the final 32-bit coefficients)");
    for (int r = 0; r < 3; r++) {
        for (int t = 0; t < EQ_TYPES; t++) {
            double worst = 0;
            eq_band_t wb = {0};
            for (double f = 20; f <= 20000; f *= 1.25) for (double q = 0.3; q < 9; q *= 1.8)
                for (double g = -12; g <= 12; g += 4) {
                    if (g == 0 || (t > EQ_HIGH_SHELF && g > -12) || (t <= EQ_HIGH_SHELF && t > 0 && q > 1.5)) continue;
                    eq_config_t cfg = {.on = 1, .bands = 1, .band[0] = {t, 1, f, g, q}};
                    eq_plan_t p;
                    eq_make_plan(&cfg, RATES[r], &p);
                    if (!p.band[0].active) { printf("inactive %s %g\n", NAMES[t], f); s_failed++; continue; }
                    eq_coef_t c = fixed_to_coef(&p.band[0]);
                    double d = deviation(&cfg.band[0], &c, RATES[r], 20000);
                    if (d > worst) { worst = d; wb = cfg.band[0]; }
                }
            printf("      %6d Hz %-10s worst %.2f dB (at %.0f Hz, %+.0f dB, Q %.2f)\n", RATES[r], NAMES[t],
                   worst, wb.freq, wb.gain, wb.q);
        }
    }
    // Random bands on a grid fine enough for the narrowest: no hidden spikes.
    double worst = 0;
    eq_band_t wb = {0};
    int wr = 0, tried = 0, close = 0;
    for (int n = 0; n < 6000; n++) {
        eq_band_t b = {rand() % 3, 1, 20 * pow(1000, rnd(0, 1)), rnd(-15, 15), 0.1 * pow(200, rnd(0, 1))};
        if (b.type != EQ_PEAK) b.q = fmin(b.q, EQ_MAX_SHELF_Q);
        int rate = RATES[rand() % 3];
        eq_coef_t c;
        if (!eq_design(&b, rate, &c)) continue;
        double dev = 0;
        for (double f = 20; f < 0.5 * rate && f < 20000; f *= 1.004) {
            dev = fmax(dev, fabs(eq_coef_db(&c, rate, f) - eq_target_db(&b, f)));
        }
        if (dev > worst) { worst = dev; wb = b; wr = rate; }
        tried++;
        close += dev < 0.25;
    }
    CHECK(worst < 5 && close > 0.9 * tried, "%d random peaks and shelves: %.1f%% within 0.25 dB, worst %.2f dB (%s %.0f Hz %+.1f dB Q %.2f at %d Hz)", tried, 100.0 * close / tried, worst,
          NAMES[wb.type], wb.freq, wb.gain, wb.q, wr);
    static const eq_band_t typical[] = {{EQ_PEAK, 1, 10000, 6, 1.41}, {EQ_PEAK, 1, 14000, -6, 2},
                                        {EQ_PEAK, 1, 30, 6, 1}, {EQ_PEAK, 1, 1000, 12, 0.7}};
    for (size_t i = 0; i < 4; i++) {
        eq_config_t cfg = {.on = 1, .bands = 1, .band[0] = typical[i]};
        eq_plan_t p;
        eq_make_plan(&cfg, 44100, &p);
        eq_coef_t c = fixed_to_coef(&p.band[0]), rbj = cookbook(&typical[i], 44100);
        double d = deviation(&typical[i], &c, 44100, 20000), t = deviation(&typical[i], &rbj, 44100, 20000);
        CHECK(d < 0.35, "peak %5.0f Hz %+3.0f dB Q %.2f at 44.1 kHz: off by %.3f dB (textbook filter: %.2f dB)",
              typical[i].freq, typical[i].gain, typical[i].q, d, t);
    }
}

typedef struct { long double x1, x2, y1, y2; } ref_t;

static long double ref_run(ref_t *h, const eq_plan_t *p, long double x)
{
    x *= (long double)p->preamp / (1 << 30);
    for (int i = 0; i < EQ_MAX_BANDS; i++) {
        const eq_fix_t *f = &p->band[i];
        if (!f->active) continue;
        long double y = (f->c[0] * x + f->c[1] * h[i].x1 + f->c[2] * h[i].x2 +
                         f->c[3] * h[i].y1 + f->c[4] * h[i].y2) / (1LL << f->shift);
        h[i].x2 = h[i].x1; h[i].x1 = x; h[i].y2 = h[i].y1; h[i].y1 = y;
        x = y;
    }
    return x;
}

static void test_noise(void)
{
    puts("-- error of the fixed-point processing vs an 80-bit reference");
    eq_config_t full = {.on = 1, .auto_preamp = 1, .bands = 10, .band = {
        {EQ_HIGH_PASS, 1, 20, 0, 0.71}, {EQ_LOW_SHELF, 1, 80, 6, 0.71}, {EQ_PEAK, 1, 45, -5, 4}, {EQ_PEAK, 1, 120, 4, 1},
        {EQ_PEAK, 1, 300, -3, 1.4}, {EQ_PEAK, 1, 1000, 2, 1}, {EQ_PEAK, 1, 3000, -4, 2}, {EQ_PEAK, 1, 6000, 3, 3},
        {EQ_PEAK, 1, 9000, -2, 2}, {EQ_HIGH_SHELF, 1, 10000, 4, 0.71}}};
    for (int r = 0; r < 3; r++) {
        eq_plan_t p;
        eq_make_plan(&full, RATES[r], &p);
        static eq_state_t s;
        eq_reset(&s, &p);
        ref_t h[EQ_MAX_BANDS] = {0};
        long double e2 = 0, peak = 0;
        long cnt = 0;
        for (long n = 0; n < RATES[r] * 4L; n += 256) {
            int32_t b[512];
            for (int i = 0; i < 256; i++) {   // 24-bit input, two tones, full scale
                double t = (double)(n + i) / RATES[r];
                double v = 0.5 * sin(2 * PI * 41.3 * t) + 0.49 * sin(2 * PI * 997.1 * t);
                b[2 * i] = b[2 * i + 1] = (int32_t)lround(v * 8388607) * 256;
            }
            int32_t in[256];
            for (int i = 0; i < 256; i++) in[i] = b[2 * i];
            eq_run(&s, b, 256);
            for (int i = 0; i < 256; i++) {
                long double y = ref_run(h, &p, in[i] / 2147483648.0L), g = b[2 * i] / 134217728.0L;
                peak = fmaxl(peak, fabsl(g));
                if (n > RATES[r]) { e2 += (g - y) * (g - y); cnt++; }
            }
        }
        double db = 10 * log10((double)(e2 / cnt));
        CHECK(db < -150, "10 bands, %5d Hz: error %.1f dBFS (a 24-bit file's own noise: -149), peak %.2f, preamp %.1f dB",
              RATES[r], db, (double)peak, p.preamp_db);
    }
}

static void test_bypass(void)
{
    puts("-- off means untouched");
    static eq_state_t s;
    eq_plan_t p;
    eq_config_t cfg = {.on = 0, .bands = 1, .band[0] = {EQ_PEAK, 1, 1000, 6, 1}};
    eq_make_plan(&cfg, 48000, &p);
    eq_reset(&s, &p);
    int32_t a[512], b[512];
    for (int i = 0; i < 512; i++) a[i] = b[i] = (int32_t)((uint32_t)rand() << 1 ^ (uint32_t)rand());
    CHECK(eq_run(&s, b, 256) == 0 && !memcmp(a, b, sizeof a), "off: bit-exact");
    cfg.on = 1;
    cfg.band[0].gain = 0;
    eq_make_plan(&cfg, 48000, &p);
    eq_reset(&s, &p);
    CHECK(eq_run(&s, b, 256) == 0 && !memcmp(a, b, sizeof a), "on but flat: bit-exact");
}

// A click is energy far above the tone being played: high-pass the output and take the peak.
static double click_db(const eq_config_t *a, const eq_config_t *b, double tone, bool smooth, double *steady)
{
    enum { FS = 48000 };
    eq_plan_t pa, pb;
    eq_make_plan(a, FS, &pa);
    eq_make_plan(b, FS, &pb);
    static eq_state_t s;
    eq_reset(&s, &pa);
    eq_band_t hb = {EQ_HIGH_PASS, 1, 6000, 0, 0.71};
    eq_coef_t hc;
    eq_design(&hb, FS, &hc);
    double st[3][4] = {{0}}, worst = 0;
    *steady = 0;
    for (long n = 0; n < FS * 2L; n += 256) {
        int32_t buf[512];
        for (int i = 0; i < 256; i++) buf[2 * i] = buf[2 * i + 1] =
            (int32_t)lround(0.5 * sin(2 * PI * tone * (n + i) / FS) * 8388607) * 256;
        if (n == 256 * 188) {
            if (smooth) eq_ramp_to(&s, &pb, 1024);
            else { memcpy(s.cur, pb.band, sizeof s.cur); s.pre_cur = pb.preamp; }
        }
        int sh = eq_run(&s, buf, 256);
        for (int i = 0; i < 256; i++) {
            double x = ldexp(buf[2 * i], sh - 31);
            for (int k = 0; k < 3; k++) {
                double y = hc.b0 * x + hc.b1 * st[k][0] + hc.b2 * st[k][1] - hc.a1 * st[k][2] - hc.a2 * st[k][3];
                st[k][1] = st[k][0]; st[k][0] = x; st[k][3] = st[k][2]; st[k][2] = y;
                x = y;
            }
            if (n > FS / 2 && n < 256 * 188) *steady = fmax(*steady, fabs(x));
            else if (n >= 256 * 188) worst = fmax(worst, fabs(x));
        }
    }
    *steady = 20 * log10(*steady + 1e-12);
    return 20 * log10(worst + 1e-12);
}

static void test_clicks(void)
{
    puts("-- changes while a 60 Hz tone plays: loudest content above 6 kHz");
    eq_config_t off = {.on = 0, .auto_preamp = 1, .bands = 3, .band = {
        {EQ_LOW_SHELF, 1, 90, 8, 0.71}, {EQ_PEAK, 1, 60, -9, 3}, {EQ_PEAK, 1, 3000, 6, 1}}};
    eq_config_t on = off, moved = off, other = {.on = 1, .auto_preamp = 1, .bands = 3, .band = {
        {EQ_PEAK, 1, 8000, 8, 0.7}, {EQ_HIGH_PASS, 1, 100, 0, 0.71}, {EQ_PEAK, 1, 40, 9, 6}}};
    on.on = moved.on = 1;
    moved.band[1].freq = 75;
    moved.band[0].gain = 5;
    struct { const char *name; eq_config_t *a, *b; } t[] = {
        {"turn on", &off, &on}, {"turn off", &on, &off}, {"drag a band", &on, &moved}, {"different preset", &on, &other}};
    for (int i = 0; i < 4; i++) {
        double steady, sm = click_db(t[i].a, t[i].b, 60, true, &steady), hard = click_db(t[i].a, t[i].b, 60, false, &steady);
        CHECK(sm < -80, "%-17s %.0f dBFS (a hard switch: %.0f, before: %.0f)", t[i].name, sm, hard, steady);
    }
}

static void test_fuzz(void)
{
    puts("-- random settings and changes");
    static eq_state_t s;
    eq_plan_t p = {.preamp = 1 << 30};
    eq_reset(&s, &p);
    int bad = 0, sat = 0, overflow = 0;
    double silence = 0;
    for (int round = 0; round < 12000; round++) {
        eq_config_t c = {.on = rand() % 8 != 0, .auto_preamp = 1, .bands = rand() % 11};
        int rate = RATES[rand() % 3];
        for (int i = 0; i < c.bands; i++) {
            c.band[i] = (eq_band_t){rand() % EQ_TYPES, rand() % 5 != 0, 20 * pow(1000, rnd(0, 1)), rnd(-15, 15), 0.1 * pow(200, rnd(0, 1))};
            if (c.band[i].type == EQ_LOW_SHELF || c.band[i].type == EQ_HIGH_SHELF) c.band[i].q = fmin(c.band[i].q, EQ_MAX_SHELF_Q);
        }
        eq_make_plan(&c, rate, &p);
        for (int i = 0; i < EQ_MAX_BANDS; i++) if (p.band[i].active) {
            eq_coef_t k = fixed_to_coef(&p.band[i]);
            if (!(fabs(k.a2) < 1 && fabs(k.a1) < 1 + k.a2)) bad++;
            double sum = 0, neutral = ldexp(1, p.band[i].shift);   // times 2^31 must fit 63 bits
            for (int j = 0; j < 5; j++) sum += fabs((double)p.band[i].c[j]);
            for (int j = 3; j < 5; j++) neutral += 2 * fabs((double)p.band[i].c[j]);
            if (fmax(sum, neutral) >= 4294967000.0) overflow++;
        }
        eq_ramp_to(&s, &p, 1024);
        for (int n = 0; n < 12; n++) {   // ramps are sometimes cut short by the next change
            int32_t b[514];
            int len = rand() % 3 ? 256 : 255 + 2 * (rand() % 2);
            for (int i = 0; i < 2 * len; i++) b[i] = rand() % 2 ? INT32_MAX / 4 : INT32_MIN / 4;
            eq_run(&s, b, len);
            for (int i = 0; i < 2 * len; i++) sat += b[i] == INT32_MAX || b[i] == INT32_MIN;
            if (rand() % 6 == 0) break;
        }
        if (round % 40 == 0) {   // must die away in silence
            int32_t b[512];
            for (int n = 0; n < 4000; n++) { memset(b, 0, sizeof b); eq_run(&s, b, 256); }
            for (int i = 0; i < 512; i++) silence = fmax(silence, fabs(b[i] / 134217728.0));
        }
    }
    CHECK(bad == 0, "every filter is stable");
    CHECK(overflow == 0, "no 64-bit sum can overflow");
    CHECK(20 * log10(silence + 1e-12) < -130, "silence stays silent (%.0f dBFS)", 20 * log10(silence + 1e-12));
    printf("      samples at the internal limit: %d\n", sat);
}

int main(void)
{
    test_response();
    test_decay();
    test_noise();
    test_bypass();
    test_clicks();
    test_fuzz();
    printf(s_failed ? "%d FAILED\n" : "all passed\n", s_failed);
    return s_failed != 0;
}
