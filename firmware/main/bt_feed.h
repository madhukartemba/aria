// Takes what the DAC gets at its rate and hands it out as 16 bits at 44.1 kHz whenever the Bluetooth encoder asks, which it does
// in pieces of up to 23 ms and by another clock: a ring buffer, and a resampler that runs a little faster or slower to keep the ring's
// level. One writer, which never waits, and one reader. Plain C, test/bt_feed_test.c checks it.
#pragma once

#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define FEED_OUT_RATE  44100
#define FEED_FRAMES    16384          // 170 ms at 96 kHz
#define FEED_TARGET_MS 60             // the encoder takes 23 ms at once and may be late
#define FEED_TAPS      48
#define FEED_PHASES    128
#define FEED_TABLE     ((FEED_PHASES + 1) * FEED_TAPS)
#define FEED_MAX_PPM   2000.0
#define FEED_BLOCK     64             // calculated at once
#define FEED_BLOCK_IN  (FEED_BLOCK * 96000 / FEED_OUT_RATE + FEED_TAPS + 4)

typedef struct {
    int32_t *ring;                    // FEED_FRAMES stereo frames
    float *table;                     // FEED_TABLE
    // The writer's
    uint32_t written, rate;
    atomic_uint head, start, new_rate;   // start: where new_rate begins
    // The reader's
    uint32_t in_rate, begun, tail, waited;
    uint32_t frac;                    // of an input frame, in 2^-32
    uint64_t step;                    // input frames per output frame, the same
    double level, drift;              // level: smoothed, in input frames beyond the target
    bool waiting;
    int fade;
    uint32_t gaps;                    // short breaks in sound that should have gone on
    double ppm;
} feed_t;

static inline void feed_init(feed_t *f, int32_t *ring, float *table)
{
    memset(f, 0, sizeof(*f));
    f->ring = ring;
    f->table = table;
    f->waiting = true;
    f->waited = FEED_OUT_RATE;
}

static inline void feed_write(feed_t *f, const int32_t *pcm, uint32_t frames, uint32_t rate)
{
    if (rate != f->rate) {
        f->rate = rate;
        atomic_store_explicit(&f->start, f->written, memory_order_relaxed);
        atomic_store_explicit(&f->new_rate, rate, memory_order_release);
    }
    for (uint32_t i = 0; i < frames; i++) {
        memcpy(f->ring + 2 * ((f->written + i) % FEED_FRAMES), pcm + 2 * i, 8);
    }
    f->written += frames;
    atomic_store_explicit(&f->head, f->written, memory_order_release);
}

// Windowed sinc for FEED_PHASES positions between two samples, cutting off at the lower of the two rates' limits
static inline void feed_design(feed_t *f)
{
    const float cut = f->in_rate > FEED_OUT_RATE ? (float)FEED_OUT_RATE / f->in_rate : 1, pi = 3.14159265f;
    for (int p = 0; p <= FEED_PHASES; p++) {
        float *h = f->table + p * FEED_TAPS, sum = 0;
        for (int i = 0; i < FEED_TAPS; i++) {
            const float t = i - (FEED_TAPS / 2 - 1) - (float)p / FEED_PHASES, w = pi * t / (FEED_TAPS / 2), x = pi * t * cut;
            const float window = fabsf(t) >= FEED_TAPS / 2 ? 0 : 0.35875f + 0.48829f * cosf(w) + 0.14128f * cosf(2 * w) + 0.01168f * cosf(3 * w);
            h[i] = window * (fabsf(x) < 1e-5f ? 1 : sinf(x) / x);
            sum += h[i];
        }
        for (int i = 0; i < FEED_TAPS; i++) h[i] /= sum;
    }
}

static inline int16_t feed_round(float x)
{
    return x >= 32767 ? 32767 : x <= -32768 ? -32768 : (int16_t)(x < 0 ? x - 0.5f : x + 0.5f);
}

// Fills `out` with `frames` stereo frames, silence where there is no sound.
static inline void feed_read(feed_t *f, int16_t *out, uint32_t frames)
{
    const uint32_t rate = atomic_load_explicit(&f->new_rate, memory_order_acquire);
    if (rate != f->in_rate) {
        f->in_rate = rate;
        f->begun = atomic_load_explicit(&f->start, memory_order_relaxed);
        f->waiting = true;
        f->drift = 0;
        if (rate) feed_design(f);
    }
    const uint32_t head = atomic_load_explicit(&f->head, memory_order_acquire);
    const uint32_t target = (uint64_t)rate * FEED_TARGET_MS / 1000;
    if (f->waiting) {
        if (!rate || head - f->begun < target || (f->waited >= FEED_OUT_RATE && f->tail == head)) {
            memset(out, 0, frames * 4);
            if (f->waited < FEED_OUT_RATE) f->waited += frames;
            return;
        }
        if (f->waited < FEED_OUT_RATE) f->gaps++;
        f->tail = head - target;
        f->frac = 0;
        f->level = 0;
        f->fade = 0;
        f->waiting = false;
    }
    if (head - f->tail > FEED_FRAMES * 7 / 8) {   // nobody asked for a while: catch up
        f->tail = head - target;
        f->level = 0;
        f->fade = 0;
        f->gaps++;
    }
    // Clock: proportional to how far the smoothed level is off, plus what has turned out to be needed all the time.
    // Slow, or the timer's jitter would become a wobble of the pitch.
    const double dt = (double)frames / FEED_OUT_RATE, off = (double)(head - f->tail) - f->frac / 4294967296.0 - target;
    f->level += (off - f->level) * dt / 2;
    const double off_ms = f->level * 1000 / rate;
    f->drift = fmax(-FEED_MAX_PPM, fmin(FEED_MAX_PPM, f->drift + off_ms * dt * 0.225));
    f->ppm = fmax(-FEED_MAX_PPM, fmin(FEED_MAX_PPM, f->drift + off_ms * 30));
    f->step = (uint64_t)((double)rate / FEED_OUT_RATE * (1 + f->ppm * 1e-6) * 4294967296.0);

    // This takes most of the time that Bluetooth needs: no doubles, and the ring (slow memory, and round) is read once, not for each tap
    float in[2 * FEED_BLOCK_IN];
    for (uint32_t n = 0; n < frames;) {
        const uint32_t there = head - f->tail;
        if (there < FEED_TAPS) {                  // run dry
            memset(out + 2 * n, 0, (frames - n) * 4);
            f->waiting = true;
            f->waited = frames - n;
            f->begun = head;
            return;
        }
        uint32_t count = frames - n < FEED_BLOCK ? frames - n : FEED_BLOCK;
        const uint64_t enough = (((uint64_t)(there - FEED_TAPS + 1) << 32) - f->frac - 1) / f->step + 1;
        if (count > enough) count = enough;
        const uint32_t need = ((f->frac + (count - 1) * f->step) >> 32) + FEED_TAPS;
        for (uint32_t i = 0; i < need; i++) {
            const int32_t *s = f->ring + 2 * ((f->tail + i) % FEED_FRAMES);
            in[2 * i] = (float)s[0];
            in[2 * i + 1] = (float)s[1];
        }
        uint64_t at = f->frac;
        for (uint32_t k = 0; k < count; k++, at += f->step) {
            const uint32_t frac = (uint32_t)at, p = frac / (UINT32_MAX / FEED_PHASES + 1);
            const float mix = (float)(frac % (UINT32_MAX / FEED_PHASES + 1)) * (FEED_PHASES / 4294967296.0f);
            const float *a = f->table + p * FEED_TAPS, *b = a + FEED_TAPS, *x = in + 2 * (uint32_t)(at >> 32);
            float left = 0, right = 0;
            for (int i = 0; i < FEED_TAPS; i++) {
                const float h = a[i] + (b[i] - a[i]) * mix;
                left += h * x[2 * i];
                right += h * x[2 * i + 1];
            }
            float gain = 1 / 65536.0f;
            if (f->fade < 256) gain *= f->fade++ / 256.0f;
            out[2 * n] = feed_round(left * gain);
            out[2 * n + 1] = feed_round(right * gain);
            n++;
        }
        f->tail += at >> 32;
        f->frac = (uint32_t)at;
    }
}

static inline int feed_level_ms(const feed_t *f)
{
    return f->waiting || !f->in_rate ? 0 : FEED_TARGET_MS + (int)(f->level * 1000 / f->in_rate);
}
