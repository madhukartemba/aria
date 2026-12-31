// Checks the filter that halves the rate of 88.2 and 96 kHz music (main/halve.h) on a PC.
//   cc -O2 -Wall -I../main halve_test.c -lm -o /tmp/halve_test && /tmp/halve_test
#include <stdio.h>
#include <stdlib.h>
#include "halve.h"

static int s_failed;
#define CHECK(cond, ...) do { int ok_ = (cond); printf("%s  ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); s_failed += !ok_; } while (0)
#define N 96000
static halve_t h;
static int32_t s_in[2 * N], s_out[2 * N];

// Level of a tone after halving, and what else there is, dB of full scale. The right channel has the opposite sign.
static void tone(double hz, double *level, double *rest)
{
    halve_reset(&h);
    size_t out = 0;
    for (int i = 0; i < N; i++) {
        s_in[2 * i] = (int32_t)lrint(0.5 * 2147483647 * sin(2 * M_PI * hz / 96000 * i));
        s_in[2 * i + 1] = -s_in[2 * i];
    }
    for (size_t at = 0; at < N;) {             // in pieces of any size
        size_t n = 1 + rand() % 3000;
        if (n > N - at) n = N - at;
        const size_t got = halve_run(&h, s_in + 2 * at, n);
        memcpy(s_out + 2 * out, s_in + 2 * at, got * 8);
        out += got;
        at += n;
    }
    double a = 0, b = 0, xx = 0, wrong = 0;
    const int from = 1000, n = 40000;
    for (int i = from; i < from + n; i++) {
        const double v = s_out[2 * i] / 2147483648.0, w = 2 * M_PI * hz / 48000 * i;
        a += v * sin(w);
        b += v * cos(w);
        xx += v * v;
        wrong = fmax(wrong, abs(s_out[2 * i] + s_out[2 * i + 1]));
    }
    a *= 2.0 / n;
    b *= 2.0 / n;
    *level = 20 * log10(sqrt(a * a + b * b) / 0.5 + 1e-12);
    *rest = 10 * log10(fabs(xx / n * 2 - a * a - b * b) + 1e-16);
    if (abs((int)out - N / 2) > 40 || wrong > 128) CHECK(0, "%.0f Hz: %zu frames, channels differ by %.0f", hz, out, wrong);
    if (hz < 20000 && fabs(b) > 1e-3) CHECK(0, "%.0f Hz: late", hz);
}

int main(void)
{
    double level, rest;
    halve_init(&h);
    for (double hz = 300; hz <= 20100; hz += 3300) {
        tone(hz, &level, &rest);
        CHECK(fabs(level) < 0.01 && rest < -120, "%5.0f Hz: %+.4f dB, everything else at %.0f dB", hz, level, rest);
    }
    for (double hz = 28100; hz < 48000; hz += 3300) {
        double sum = 0;
        tone(hz, &level, &rest);
        for (int i = 2000; i < 42000; i++) sum += pow(s_out[i] / 2147483648.0, 2);
        CHECK(sum / 40000 < 1e-10, "%5.0f Hz: %.0f dB come back", hz, 10 * log10(sum / 40000 + 1e-20));
    }
    halve_reset(&h);                           // the loudest there can be
    for (int i = 0; i < 2000; i++) s_in[2 * i] = s_in[2 * i + 1] = i / 3 % 2 ? INT32_MAX : INT32_MIN;
    size_t n = halve_run(&h, s_in, 2000);
    int bad = 0;
    for (size_t i = 100; i < n; i++) {
        const int at = 2 * i / 3 % 2, edge = 2 * i % 3 != 1;
        bad += !edge && (at ? s_in[2 * i] < 0 : s_in[2 * i] > 0);
    }
    CHECK(!bad, "full scale does not turn over");
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
