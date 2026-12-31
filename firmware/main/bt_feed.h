// Takes what the DAC gets at its rate and hands it out as 16 bits at 44.1 kHz whenever the Bluetooth encoder asks, which it does
// in pieces of up to 23 ms and by another clock: a ring buffer, and a resampler that runs a little faster or slower to keep the ring's
// level. One writer, which never waits, and one reader. 16 bits all the way, as the encoder takes no more. test/bt_feed_test.c checks it.
#pragma once

#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif

#define FEED_OUT_RATE  44100
#define FEED_FRAMES    16384          // 170 ms at 96 kHz
#define FEED_TARGET_MS 60             // the encoder takes 23 ms at once and may be late
#define FEED_TAPS      48             // a multiple of 8
#define FEED_PHASES    128
#define FEED_TABLE     ((FEED_PHASES + 1) * FEED_TAPS)
#define FEED_MAX_PPM   2000.0
#define FEED_BLOCK     64             // calculated at once
#define FEED_BLOCK_IN  (FEED_BLOCK * 96000 / FEED_OUT_RATE + FEED_TAPS + 4)

typedef struct {
    int16_t *ring;                    // FEED_FRAMES stereo frames
    int16_t *table;                   // FEED_TABLE, 1 = 32767, on a multiple of 16 bytes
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

static inline void feed_init(feed_t *f, int16_t *ring, int16_t *table)
{
    memset(f, 0, sizeof(*f));
    f->ring = ring;
    f->table = table;
    f->waiting = true;
    f->waited = FEED_OUT_RATE;
}

static inline int16_t feed_top(int32_t x)
{
    return x >= 0x7fff8000 ? 32767 : (x + 0x8000) >> 16;
}

static inline void feed_write(feed_t *f, const int32_t *pcm, uint32_t frames, uint32_t rate)
{
    if (rate != f->rate) {
        f->rate = rate;
        atomic_store_explicit(&f->start, f->written, memory_order_relaxed);
        atomic_store_explicit(&f->new_rate, rate, memory_order_release);
    }
    for (uint32_t i = 0; i < frames; i++) {
        int16_t *to = f->ring + 2 * ((f->written + i) % FEED_FRAMES);
        to[0] = feed_top(pcm[2 * i]);
        to[1] = feed_top(pcm[2 * i + 1]);
    }
    f->written += frames;
    atomic_store_explicit(&f->head, f->written, memory_order_release);
}

// Windowed sinc for FEED_PHASES positions between two samples, cutting off at the lower of the two rates' limits
static inline void feed_design(feed_t *f)
{
    const float cut = f->in_rate > FEED_OUT_RATE ? (float)FEED_OUT_RATE / f->in_rate : 1, pi = 3.14159265f;
    for (int p = 0; p <= FEED_PHASES; p++) {
        float h[FEED_TAPS], sum = 0;
        for (int i = 0; i < FEED_TAPS; i++) {
            const float t = i - (FEED_TAPS / 2 - 1) - (float)p / FEED_PHASES, w = pi * t / (FEED_TAPS / 2), x = pi * t * cut;
            const float window = fabsf(t) >= FEED_TAPS / 2 ? 0 : 0.35875f + 0.48829f * cosf(w) + 0.14128f * cosf(2 * w) + 0.01168f * cosf(3 * w);
            h[i] = window * (fabsf(x) < 1e-5f ? 1 : sinf(x) / x);
            sum += h[i];
        }
        for (int i = 0; i < FEED_TAPS; i++) f->table[p * FEED_TAPS + i] = (int16_t)lrintf(h[i] * 32767 / sum);
    }
}

// Sum of the products of FEED_TAPS samples with a row of the table, / 16
static inline int32_t feed_sum(const int16_t *x, const int16_t *h)
{
#if CONFIG_IDF_TARGET_ESP32S3
    // Eight at once, in a fifth of the time that the compiler's code takes. x may be anywhere: two loads, moved together by SAR_BYTE.
    // Reads up to 16 bytes beyond the end.
    int32_t sum;
    __asm__ volatile(
        "ee.zero.accx\n"
        "ee.ld.128.usar.ip q0, %1, 16\n"
        "ee.vld.128.ip q3, %2, 16\n"
        ".rept %3\n"          // no loop instruction: the compiler may be using it around this
        "ee.vld.128.ip q1, %1, 16\n"
        "ee.src.q q2, q0, q1\n"
        "ee.vmulas.s16.accx.ld.ip q3, %2, 16, q2, q3\n"
        "ee.orq q0, q1, q1\n"
        ".endr\n"
        "movi %0, 4\n"
        "ee.srs.accx %0, %0, 0\n"
        : "=&a"(sum), "+a"(x), "+a"(h) : "i"(FEED_TAPS / 8) : "memory");
    return sum;
#else
    int64_t sum = 0;
    for (int i = 0; i < FEED_TAPS; i++) sum += (int32_t)x[i] * h[i];
    return (int32_t)(sum >> 4);
#endif
}

// One sample between two of the source: mix (of 65536) says how far it is from the first row of the table to the next
static inline int16_t feed_sample(const int16_t *x, const int16_t *h, int32_t mix, int32_t gain)
{
    const int32_t a = feed_sum(x, h), b = feed_sum(x, h + FEED_TAPS);
    int32_t y = a + (int32_t)(((int64_t)(b - a) * mix) >> 16);
    if (gain < 256) y = (int32_t)(((int64_t)y * gain) >> 8);
    y = (y + 1024) >> 11;
    return y > 32767 ? 32767 : y < -32768 ? -32768 : y;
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

    // The ring (slow memory, and round) is read once, not for each tap
    int16_t left[FEED_BLOCK_IN + 8], right[FEED_BLOCK_IN + 8];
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
            const int16_t *s = f->ring + 2 * ((f->tail + i) % FEED_FRAMES);
            left[i] = s[0];
            right[i] = s[1];
        }
        uint64_t at = f->frac;
        for (uint32_t k = 0; k < count; k++, at += f->step) {
            const uint32_t frac = (uint32_t)at, phase = UINT32_MAX / FEED_PHASES + 1, i = at >> 32;
            const int16_t *h = f->table + frac / phase * FEED_TAPS;
            const int32_t mix = (uint64_t)(frac % phase) * FEED_PHASES >> 16, gain = f->fade;
            if (f->fade < 256) f->fade++;
            out[2 * n] = feed_sample(left + i, h, mix, gain);
            out[2 * n + 1] = feed_sample(right + i, h, mix, gain);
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
