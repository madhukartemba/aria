// Sums for the sound tests. Plain C, checked by board_check.c. 0 dB is the loudest sine that fits.
#pragma once

#include <math.h>
#include <stdint.h>

static float sound_db(double power)      // power: mean square, full scale = 1
{
    return (float)(10 * log10(2 * power + 1e-16));
}

// Everything but the constant part. pcm: interleaved, 32 bits.
static float sound_level(const int32_t *pcm, int channels, int frames)
{
    double mean = 0, sum = 0;
    for (int i = 0; i < frames; i++) mean += pcm[i * channels];
    mean /= frames;
    for (int i = 0; i < frames; i++) {
        const double v = (pcm[i * channels] - mean) / 2147483648.0;
        sum += v * v;
    }
    return sound_db(sum / frames);
}

// How much of one frequency is in it, through a Hann window
static float sound_tone(const int32_t *pcm, int channels, int frames, float freq, float rate)
{
    const double w = 2 * M_PI * freq / rate, c = 2 * cos(w);
    double s1 = 0, s2 = 0;
    for (int i = 0; i < frames; i++) {
        const double s = pcm[i * channels] / 2147483648.0 * (0.5 - 0.5 * cos(2 * M_PI * i / frames)) + c * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    const double amplitude = 4 * sqrt(fmax(s1 * s1 + s2 * s2 - c * s1 * s2, 0)) / frames;   // the window halves it
    return sound_db(amplitude * amplitude / 2);
}

// A chip that is not there, or gets no clock, gives the same number over and over
static int sound_alive(const int32_t *pcm, int channels, int frames)
{
    int changes = 0;
    for (int i = 1; i < frames; i++) changes += pcm[i * channels] != pcm[(i - 1) * channels];
    return changes > frames / 10;
}
