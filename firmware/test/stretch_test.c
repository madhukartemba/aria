// The sound for speakers that are hard to reach (main/stretch.c) on a PC: is what comes out in its place, whatever
// arrived before it, and how large is it?
//
//   gcc -O2 -Wall -Wextra -o /tmp/stretch_test test/stretch_test.c main/stretch.c main/link_codec.c -lm && /tmp/stretch_test
#include "../main/stretch.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT 60
static float *s_sound;
static int64_t s_frames;
static int s_failed;

static void check(bool ok, const char *what, int rate, double value)
{
    printf("%s %d Hz: %s (%.1f)\n", ok ? "ok  " : "FAIL", rate, what, value);
    s_failed += !ok;
}

static void sound(int64_t from, float *pcm, int n)
{
    for (int i = 0; i < n; i++) {
        const bool there = from + i >= 0 && from + i < s_frames;
        pcm[2 * i] = there ? s_sound[2 * (from + i)] : 0;
        pcm[2 * i + 1] = there ? s_sound[2 * (from + i) + 1] : 0;
    }
}

// dB of the difference below the sound, from frame `from` on
static double below(const float *a, const float *b, int64_t from, int64_t to)
{
    double s = 1e-20, d = 1e-20;
    for (int64_t i = 2 * from; i < 2 * to; i++) {
        s += (double)a[i] * a[i];
        d += ((double)a[i] - b[i]) * ((double)a[i] - b[i]);
    }
    return 10 * log10(s / d);
}

static void try_rate(int rate)
{
    const int n = STRETCH_FRAMES(rate);
    static stretch_enc_t e, again;
    static link_enc_t enc, enc2;
    static stretch_dec_t d;
    static uint8_t coded[COUNT][STRETCH_BYTES], other[STRETCH_BYTES];
    static float room[2 * 960];
    int len[COUNT], most = 0;
    s_frames = (int64_t)n * COUNT - 100;        // it ends within the last one
    s_sound = calloc(s_frames, 2 * sizeof(float));
    float *out = calloc((size_t)n * COUNT, 2 * sizeof(float)), *mixed = calloc((size_t)n * COUNT, 2 * sizeof(float));
    for (int64_t i = 0; i < s_frames; i++) {    // a chord that swells, another one on the right
        const double t = (double)i / rate, up = 0.5 + 0.4 * sin(2 * M_PI * 3 * t);
        s_sound[2 * i] = (float)(up * (0.3 * sin(2 * M_PI * 440 * t) + 0.2 * sin(2 * M_PI * 1234 * t) + 0.05 * sin(2 * M_PI * 9000 * t)));
        s_sound[2 * i + 1] = (float)(0.3 * sin(2 * M_PI * 550 * t) + 0.1 * sin(2 * M_PI * 3210 * t));
    }
    stretch_enc_init(&e, &enc, rate);
    stretch_dec_init(&d);
    for (int i = 0; i < COUNT; i++) {
        len[i] = stretch_encode(&e, i, sound, coded[i]);
        if (len[i] > most) most = len[i];
        if (!stretch_decode(&d, rate, coded[i], len[i], out + 2 * (int64_t)n * i, room)) check(false, "makes sense", rate, i);
    }
    const double good = below(s_sound, out, 0, s_frames);
    check(good > 30, "in its place, dB of difference below the sound", rate, good);
    double worst = 999;                         // no stretch, and no seam between two, may be worse
    for (int64_t at = 0; at + n / 4 <= s_frames; at += n / 4) {
        const double b = below(s_sound, out, at, at + n / 4);
        if (b < worst) worst = b;
    }
    check(worst > 20, "the worst quarter of a stretch", rate, worst);
    check(most <= STRETCH_BYTES, "bytes for each at most", rate, most);

    memset(&d.dec.tail, 0x3f, sizeof(d.dec.tail));
    for (int k = 0; k < COUNT; k++) {           // in any order, each one alone
        const int i = (k * 37 + 11) % COUNT;
        stretch_decode(&d, rate, coded[i], len[i], mixed + 2 * (int64_t)n * i, room);
    }
    check(!memcmp(out, mixed, (size_t)n * COUNT * 8), "the same in any order", rate, 0);

    stretch_enc_init(&again, &enc2, rate);             // begins in the middle, and leaves some out
    double seam = 999;
    for (int i = 20; i < COUNT; i += i % 5 == 4 ? 7 : 1) {
        const int l = stretch_encode(&again, i, sound, other);
        stretch_decode(&d, rate, other, l, mixed + 2 * (int64_t)n * i, room);
        const int64_t end = (int64_t)n * (i + 1) < s_frames ? (int64_t)n * (i + 1) : s_frames;
        const double b = below(s_sound, mixed, (int64_t)n * i, end);
        if (b < seam) seam = b;
    }
    check(seam > 25, "coding begins anywhere", rate, seam);

    int sense = 0;                              // damaged ones must not do any harm
    for (int k = 0; k < 20000; k++) {
        memcpy(other, coded[k % COUNT], sizeof(other));
        for (int j = 0; j < 4; j++) other[rand() % len[k % COUNT]] = (uint8_t)rand();
        sense += stretch_decode(&d, rate, other, rand() % (len[k % COUNT] + 1), mixed, room);
    }
    check(true, "damaged ones that were played", rate, sense);
    free(s_sound);
    free(out);
    free(mixed);
}

int main(void)
{
    try_rate(44100);
    try_rate(48000);
    try_rate(88200);
    try_rate(96000);
    try_rate(8000);
    printf(s_failed ? "%d failed\n" : "all ok\n", s_failed);
    return s_failed != 0;
}
