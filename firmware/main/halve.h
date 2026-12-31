// Halves the sample rate of 88.2 and 96 kHz music, 32 bits stereo: a half-band filter, flat to 20 kHz at 96 kHz, and what would come
// back below 20 kHz is 100 dB down. Plain C, test/halve_test.c checks it.
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define HALVE_PAIRS  20                    // of samples beside the middle; every second one of a half-band filter is 0
#define HALVE_PAST   (4 * HALVE_PAIRS - 2)
#define HALVE_BLOCK  256

typedef struct {
    int32_t c[HALVE_PAIRS];                // from the middle outwards, 1 = 2^31
    int32_t in[2 * (HALVE_PAST + HALVE_BLOCK)];   // half as loud, so that two of them can be added
    int have;                              // frames in `in`
} halve_t;

static inline void halve_reset(halve_t *h)
{
    memset(h->in, 0, sizeof(h->in));
    h->have = HALVE_PAST / 2;              // so that the first sample out is the first one in
}

static inline double halve_bessel(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 40; k++) sum += term *= x * x / (4.0 * k * k);
    return sum;
}

static inline void halve_init(halve_t *h)
{
    const double pi = 3.14159265358979, beta = 10.0, half = 2 * HALVE_PAIRS;
    double c[HALVE_PAIRS], sum = 0;
    for (int i = 0; i < HALVE_PAIRS; i++) {
        const double t = 2 * i + 1;
        c[i] = sin(pi * t / 2) / (pi * t) * halve_bessel(beta * sqrt(1 - t * t / half / half)) / halve_bessel(beta);
        sum += c[i];
    }
    for (int i = 0; i < HALVE_PAIRS; i++) h->c[i] = (int32_t)lrint(c[i] / sum / 4 * 2147483648.0);   // with the middle, 0.5, it makes 1
    halve_reset(h);
}

// In place. Returns how many frames are left: half of them, one more or less now and then.
static inline size_t halve_run(halve_t *h, int32_t *pcm, size_t frames)
{
    size_t out = 0;
    for (size_t done = 0; done < frames;) {
        const size_t room = HALVE_PAST + HALVE_BLOCK - h->have, n = frames - done < room ? frames - done : room;
        for (size_t i = 0; i < 2 * n; i++) h->in[2 * h->have + i] = pcm[2 * done + i] >> 1;
        done += n;
        h->have += n;
        int at = 0;
        for (; at + HALVE_PAST < h->have; at += 2) {
            for (int ch = 0; ch < 2; ch++) {
                const int32_t *mid = h->in + 2 * (at + HALVE_PAST / 2) + ch, *a = mid - 2, *b = mid + 2;
                int32_t sum = HALVE_PAIRS / 2; // 1 = 2^29: room for two bits more. Each product below is rounded down
                for (int i = 0; i < HALVE_PAIRS; i++, a -= 4, b += 4) sum += ((int64_t)(*a + *b) * h->c[i]) >> 32;
                sum += mid[0] >> 2;
                pcm[2 * out + ch] = sum >= 1 << 29 ? INT32_MAX : sum < -(1 << 29) ? INT32_MIN : sum * 4;
            }
            out++;
        }
        memmove(h->in, h->in + 2 * at, (h->have - at) * 8);
        h->have -= at;
    }
    return out;
}
