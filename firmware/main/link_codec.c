#include "link_codec.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define FAST IRAM_ATTR                          // the instruction cache is small and shared with Wi-Fi
#else
#define FAST
#endif

#define N     LINK_CODEC_FRAMES
#define L     LINK_CODEC_OVERLAP
#define BANDS 24
#define TOP   218                               // 20 kHz at 44.1 kHz

static const uint8_t EDGE[BANDS + 1] = {
    0, 2, 4, 6, 8, 10, 13, 16, 20, 24, 28, 33, 38, 44, 51, 59, 68, 78, 90, 104, 120, 138, 158, 182, 218
};

// ---------------------------------------------------------------- transform

typedef struct { float re, im; } cpx;

static bool s_ready;
static float s_window[L];
static cpx s_twiddle[N / 2];                    // exp(-2 pi i k / 120)
static cpx s_rotate[N / 2];
static float s_hide[BANDS];                     // how far noise has to be below the music
static float s_step[16];                        // 2^(k/16)

static void tables(void)
{
    if (s_ready) {
        return;
    }
    for (int i = 0; i < L; i++) {
        double s = sin(M_PI / 2 * (i + 0.5) / L);
        s_window[i] = sin(M_PI / 2 * s * s);
    }
    for (int k = 0; k < N / 2; k++) {
        double a = -2 * M_PI * k / (N / 2);
        s_twiddle[k] = (cpx){ cos(a), sin(a) };
        a = -M_PI * (k + 0.125) / N;
        s_rotate[k] = (cpx){ cos(a), sin(a) };
    }
    for (int k = 0; k < 16; k++) {
        s_step[k] = pow(2, k / 16.0);
    }
    for (int b = 0; b < BANDS; b++) {
        // The ear is coarse above 15 kHz: the last two bands get little
        s_hide[b] = pow(10, -(b < 22 ? 22 - 14.0 * b / 21 : b == 22 ? -2 : -7) / 10);
    }
    s_ready = true;
}

// One pass of the FFT (Stockham: nothing has to be reordered). `m` is how many
// groups are left, `stride` how many transforms run side by side
static FAST void pass2(const cpx *in, cpx *out, int m, int stride)
{
    for (int p = 0; p < m; p++) {
        const float wr = s_twiddle[p * stride].re, wi = s_twiddle[p * stride].im;
        for (int q = 0; q < stride; q++, in++, out++) {
            const cpx *b = in + stride * m;
            float re = in->re - b->re, im = in->im - b->im;
            out[0].re = in->re + b->re;
            out[0].im = in->im + b->im;
            out[stride].re = re * wr - im * wi;
            out[stride].im = re * wi + im * wr;
        }
        out += stride;
    }
}

static FAST void pass3(const cpx *in, cpx *out, int m, int stride)
{
    const int s = stride * m;
    for (int p = 0; p < m; p++) {
        const cpx w1 = s_twiddle[p * stride], w2 = s_twiddle[2 * p * stride];
        for (int q = 0; q < stride; q++, in++, out++) {
            float ar = in[s].re + in[2 * s].re, ai = in[s].im + in[2 * s].im;
            float br = (in[s].re - in[2 * s].re) * 0.86602540f, bi = (in[s].im - in[2 * s].im) * 0.86602540f;
            float cr = in[0].re - 0.5f * ar, ci = in[0].im - 0.5f * ai;
            out[0].re = in[0].re + ar;
            out[0].im = in[0].im + ai;
            float re = cr + bi, im = ci - br;
            out[stride].re = re * w1.re - im * w1.im;
            out[stride].im = re * w1.im + im * w1.re;
            re = cr - bi, im = ci + br;
            out[2 * stride].re = re * w2.re - im * w2.im;
            out[2 * stride].im = re * w2.im + im * w2.re;
        }
        out += 2 * stride;
    }
}

static FAST void pass4(const cpx *in, cpx *out, int m, int stride)
{
    const int s = stride * m;
    for (int p = 0; p < m; p++) {
        const cpx w1 = s_twiddle[p * stride], w2 = s_twiddle[2 * p * stride], w3 = s_twiddle[3 * p * stride];
        for (int q = 0; q < stride; q++, in++, out++) {
            float ar = in[0].re + in[2 * s].re, ai = in[0].im + in[2 * s].im;
            float br = in[0].re - in[2 * s].re, bi = in[0].im - in[2 * s].im;
            float cr = in[s].re + in[3 * s].re, ci = in[s].im + in[3 * s].im;
            float dr = in[s].im - in[3 * s].im, di = in[3 * s].re - in[s].re;
            out[0].re = ar + cr;
            out[0].im = ai + ci;
            float re = br + dr, im = bi + di;
            out[stride].re = re * w1.re - im * w1.im;
            out[stride].im = re * w1.im + im * w1.re;
            re = ar - cr, im = ai - ci;
            out[2 * stride].re = re * w2.re - im * w2.im;
            out[2 * stride].im = re * w2.im + im * w2.re;
            re = br - dr, im = bi - di;
            out[3 * stride].re = re * w3.re - im * w3.im;
            out[3 * stride].im = re * w3.im + im * w3.re;
        }
        out += 3 * stride;
    }
}

// The last pass: no factors left to apply
static FAST void pass5(const cpx *in, cpx *out, int s)
{
    const float c1 = 0.30901699f, c2 = -0.80901699f, s1 = 0.95105652f, s2 = 0.58778525f;
    for (int q = 0; q < s; q++, in++, out++) {
        float ar = in[s].re + in[4 * s].re, ai = in[s].im + in[4 * s].im;
        float br = in[s].re - in[4 * s].re, bi = in[s].im - in[4 * s].im;
        float cr = in[2 * s].re + in[3 * s].re, ci = in[2 * s].im + in[3 * s].im;
        float dr = in[2 * s].re - in[3 * s].re, di = in[2 * s].im - in[3 * s].im;
        float er = in[0].re + c1 * ar + c2 * cr, ei = in[0].im + c1 * ai + c2 * ci;
        float fr = in[0].re + c2 * ar + c1 * cr, fi = in[0].im + c2 * ai + c1 * ci;
        float gr = s1 * br + s2 * dr, gi = s1 * bi + s2 * di;
        float hr = s2 * br - s1 * dr, hi = s2 * bi - s1 * di;
        out[0].re = in[0].re + ar + cr;
        out[0].im = in[0].im + ai + ci;
        out[s].re = er + gi;
        out[s].im = ei - gr;
        out[4 * s].re = er - gi;
        out[4 * s].im = ei + gr;
        out[2 * s].re = fr + hi;
        out[2 * s].im = fi - hr;
        out[3 * s].re = fr - hi;
        out[3 * s].im = fi + hr;
    }
}

// Its own inverse
static FAST void dct4(float *v)
{
    cpx a[N / 2], b[N / 2];
    const float scale = 0.0912870929f;          // sqrt(2 / N)
    for (int k = 0; k < N / 2; k++) {
        float re = v[2 * k], im = v[N - 1 - 2 * k];
        float wr = s_rotate[k].re * scale, wi = s_rotate[k].im * scale;
        a[k].re = re * wr - im * wi;
        a[k].im = re * wi + im * wr;
    }
    pass4(a, b, 30, 1);                         // 120 = 4 x 2 x 3 x 5
    pass2(b, a, 15, 4);
    pass3(a, b, 5, 8);
    pass5(b, a, 24);
    for (int k = 0; k < N / 2; k++) {
        float wr = s_rotate[k].re, wi = s_rotate[k].im;
        v[2 * k] = a[k].re * wr - a[k].im * wi;
        v[N - 1 - 2 * k] = -a[k].re * wi - a[k].im * wr;
    }
}

#define H (L / 2)

// N + L samples to N values
static FAST void forward(const float *x, float *out)
{
    const float *w = s_window;
    for (int i = 0; i < H; i++) {
        out[i] = -x[N + H - 1 - i] * w[H + i] - x[N + H + i] * w[H - 1 - i];
    }
    for (int i = H; i < N / 2; i++) {
        out[i] = -x[N + H - 1 - i];
    }
    for (int i = 0; i < N / 2 - H; i++) {
        out[N / 2 + i] = -x[N / 2 + H - 1 - i];
    }
    for (int i = 0; i < H; i++) {
        out[N - H + i] = x[i] * w[i] - x[L - 1 - i] * w[L - 1 - i];
    }
    dct4(out);
}

// N values to N finished samples; the rest waits in `tail`
static FAST void inverse(float *v, float *tail, float *out)
{
    const float *w = s_window;
    dct4(v);
    for (int i = 0; i < H; i++) {
        out[i] = tail[i] + v[N - H + i] * w[i];
        out[H + i] = tail[H + i] - v[N - 1 - i] * w[H + i];
    }
    for (int i = L; i < N; i++) {
        out[i] = -v[N + H - 1 - i];
    }
    for (int i = 0; i < H; i++) {
        tail[i] = -v[H - 1 - i] * w[L - 1 - i];
        tail[H + i] = -v[i] * w[H - 1 - i];
    }
}

// ---------------------------------------------------------------- arithmetic coder

// The usual range coder with carry (as in LZMA). Counts are out of 4096.
#define UNIT 4096

typedef struct {
    uint64_t low;
    uint32_t range, code;
    uint8_t cache;
    int pending, pos, max;
    uint8_t *out;
    const uint8_t *in;
    bool first;
} coder_t;

static void shift_out(coder_t *c)
{
    if ((uint32_t)c->low < 0xff000000u || c->low >> 32) {
        uint8_t carry = c->low >> 32;
        if (!c->first && c->pos < c->max) {
            c->out[c->pos++] = c->cache + carry;
        }
        c->first = false;
        for (; c->pending; c->pending--) {
            if (c->pos < c->max) {
                c->out[c->pos++] = 0xff + carry;
            }
        }
        c->cache = c->low >> 24;
    } else {
        c->pending++;
    }
    c->low = (uint32_t)c->low << 8;
}

static void put(coder_t *c, uint32_t start, uint32_t size, uint32_t total_bits)
{
    uint32_t r = c->range >> total_bits;
    c->low += (uint64_t)r * start;
    c->range = r * size;
    while (c->range < 1u << 24) {
        c->range <<= 8;
        shift_out(c);
    }
}

static int finish(coder_t *c)
{
    // As few bytes as still say a number inside the range: the decoder reads
    // zeros behind the end
    for (int bits = 24; bits >= 0; bits -= 8) {
        uint64_t mask = (1ull << bits) - 1;
        uint64_t v = (c->low + mask) & ~mask;
        if (v < c->low + c->range) {
            c->low = v;
            break;
        }
    }
    for (int i = 0; i < 5; i++) {
        shift_out(c);
    }
    while (c->pos > 0 && c->out[c->pos - 1] == 0) {
        c->pos--;
    }
    return c->pos;
}

static uint8_t next_byte(coder_t *c)
{
    int at = c->pos++;
    return at < c->max ? c->in[at] : 0;
}

static uint32_t peek(coder_t *c, uint32_t total_bits)
{
    c->range >>= total_bits;
    uint32_t v = c->code / c->range;
    uint32_t last = (1u << total_bits) - 1;
    return v > last ? last : v;
}

static void drop(coder_t *c, uint32_t start, uint32_t size)
{
    c->code -= start * c->range;
    c->range *= size;
    while (c->range < 1u << 24) {
        c->range <<= 8;
        c->code = c->code << 8 | next_byte(c);
    }
}

// ---------------------------------------------------------------- models

// How large a value is, given how large its neighbours are: SYMBOLS - 1 means
// "that or more", the rest follows as an Exp-Golomb code
#define CLASSES 40
#define SYMBOLS 18

static uint16_t s_cdf[CLASSES][SYMBOLS + 1];
static uint16_t s_cost[CLASSES][SYMBOLS];       // 1/256 bit
static uint8_t s_shift[CLASSES];                // lowest bits, sent as they are
static uint16_t s_delta[33];                    // differences of steps, -16..15
static uint16_t s_delta_cost[32];
static bool s_models;
static uint8_t s_class_of[1024];

static void make_cdf(const double *p, int n, uint16_t *cdf)
{
    double sum = 0, at = 0;
    for (int i = 0; i < n; i++) {
        sum += p[i];
    }
    for (int i = 0; i < n; i++) {
        cdf[i] = i + (int)(at / sum * (UNIT - n) + 0.5);
        at += p[i];
    }
    cdf[n] = UNIT;
}

// Expected size for a class: thirds of an octave from 0.08 on
static double class_mean(int c)
{
    return 0.08 * pow(2, c / 3.0);
}

static void class_table(void)
{
    // Index: weighted sum of neighbours in 1/16
    for (int i = 0; i < 1024; i++) {
        double mean = i / 16.0 * 0.92 + 0.10;
        int c = (int)floor(3 * log2(mean / 0.08) + 0.5);
        s_class_of[i] = c < 0 ? 0 : c >= CLASSES ? CLASSES - 1 : c;
    }
}

static void models(void)
{
    if (s_models) {
        return;
    }
    for (int c = 0; c < CLASSES; c++) {
        double mean = class_mean(c);
        if (mean > 2) {                         // large neighbours promise more than comes
            mean = 2 * pow(mean / 2, 0.9);
        }
        int shift = 0;
        while (mean / (1 << shift) > 4.5) {
            shift++;
        }
        s_shift[c] = shift;
        // Between a Laplace and something with longer tails, since the
        // neighbours only tell roughly how large a value will be
        double p[SYMBOLS];
        double unit = 1 << shift;
        double before = 1;
        for (int i = 0; i < SYMBOLS; i++) {
            double edge = ((i + 1) * unit - 0.5);
            double tail = 0, weight = 0;
            for (int j = -4; j <= 4; j++) {     // a spread of sizes around the expected one
                double w = exp(-0.5 * (j / 2.0) * (j / 2.0));
                tail += w * exp(-edge / (mean * pow(2, j / 3.2) + 0.12));
                weight += w;
            }
            tail /= weight;
            p[i] = i == SYMBOLS - 1 ? before : before - tail;
            before = tail;
        }
        make_cdf(p, SYMBOLS, s_cdf[c]);
        for (int i = 0; i < SYMBOLS; i++) {
            double bits = -log2((s_cdf[c][i + 1] - s_cdf[c][i]) / (double)UNIT) + shift;
            s_cost[c][i] = bits * 256 + 0.5;
        }
    }
    double p[32];
    for (int i = 0; i < 32; i++) {
        p[i] = pow(0.55, abs(i - 16));
    }
    make_cdf(p, 32, s_delta);
    for (int i = 0; i < 32; i++) {
        s_delta_cost[i] = -256 * log2((s_delta[i + 1] - s_delta[i]) / (double)UNIT) + 0.5;
    }
    class_table();
    s_models = true;
}


static inline int classify(const int *q, const int *other, int k)
{
    // The two below in the same channel, one further; and the other channel's
    // at the same place
    int a = q[-1], b = q[-2], c = q[-3];
    int sum = 6 * a + 5 * b + 4 * c;
    if (other) {
        sum += other[k - 1] + other[k] + other[k + 1];
    } else {
        sum += 3 * ((a + b) >> 1);
    }
    if (sum < 1024) {
        return s_class_of[sum];
    }
    int c2 = s_class_of[sum >> 5 > 1023 ? 1023 : sum >> 5] + 15;
    return c2 >= CLASSES ? CLASSES - 1 : c2;
}

static inline int escape_bits(int v)
{
    return 2 * (31 - __builtin_clz(v + 1)) + 1;
}

// Room for the neighbours before and behind
#define SIDE 3
typedef int line_t[SIDE + N + SIDE];

// What stands in for the neighbours of the first values
static void clear_line(line_t *q)
{
    memset(q, 0, 2 * sizeof(line_t));
    for (int i = 0; i < SIDE; i++) {
        q[0][i] = q[1][i] = 3;
    }
}

// Quantizes one channel and tells what it costs, in 1/256 bit
static inline __attribute__((always_inline)) int measure(const float *size, float gain, int *v, const int *other)
{
    int sum = 0;
    for (int k = 0; k < TOP; k++) {
        int c = classify(v + k, other, k);
        int value = (int)(size[k] * gain + 0.46f);
        int top = value >> s_shift[c];
        v[k] = value;
        if (value) {
            sum += 256;
        }
        if (top >= SYMBOLS - 1) {
            sum += 256 * escape_bits(top - (SYMBOLS - 1));
            top = SYMBOLS - 1;
        }
        sum += s_cost[c][top];
    }
    return sum;
}

void link_codec_prepare(void)
{
    tables();
    models();
}

// ---------------------------------------------------------------- encoder

void link_enc_init(link_enc_t *e, int rate)
{
    tables();
    models();
    memset(e, 0, sizeof(*e));
    e->rate = rate;
    for (int b = 0; b < BANDS; b++) {
        // Threshold in quiet, with full scale taken as 105 dB; careful at the
        // top, since its steep rise there differs from ear to ear
        double f = (EDGE[b] + EDGE[b + 1]) * 0.25 * rate / N / 1000;
        double db = 3.64 * pow(f < 0.1 ? 0.1 : f, -0.8) - 6.5 * exp(-0.6 * (f - 3.3) * (f - 3.3)) + 1e-3 * pow(f, 4);
        if (db > 20) {
            db = 20;
        }
        e->floor[b] = pow(10, (db - 105 - 12) / 10);
    }
}

#define GAIN_MIN -200
#define GAIN_MAX 310

// Step sizes are 2^(index / 16), 0.38 dB; per band the index moves in units of 4
static inline float step_size(int index)
{
    index += 1024;                              // 2^-64 at the least
    union { uint32_t bits; float value; } power = { .bits = (uint32_t)((index >> 4) - 64 + 127) << 23 };
    return s_step[index & 15] * power.value;
}

// Good to 0.01
static inline float log2_about(float v)
{
    union { float value; uint32_t bits; } u = { .value = v };
    int e = (int)(u.bits >> 23) - 127;
    u.bits = (u.bits & 0x7fffff) | 0x3f800000;
    float m = u.value;
    return e + (-0.33582878f * m + 2.0f) * m - 1.65871022f;
}

int link_encode(link_enc_t *e, const float *pcm, uint8_t *out, int max)
{
    float (*x)[N] = e->work.x;
    float power[2][BANDS];

    for (int ch = 0; ch < 2; ch++) {
        float *in = e->work.in;
        memcpy(in, e->past[ch], sizeof(e->past[ch]));
        for (int i = 0; i < N; i++) {
            in[L + i] = pcm[2 * i + ch];
        }
        memcpy(e->past[ch], in + N, sizeof(e->past[ch]));
        forward(in, x[ch]);

        // Power per value; the neighbours' difference stands in for the part
        // of the spectrum that an MDCT does not see
        for (int b = 0; b < BANDS; b++) {
            float sum = 0;
            for (int k = EDGE[b]; k < EDGE[b + 1]; k++) {
                float d = x[ch][k + 1] - (k ? x[ch][k - 1] : 0);
                sum += x[ch][k] * x[ch][k] + d * d;
            }
            power[ch][b] = 0.5f * sum / (EDGE[b + 1] - EDGE[b]);
        }
    }

    // How loud noise may be in every band: the music there and its neighbours,
    // falling faster towards the low end. In 1/4 of 6 dB of amplitude.
    int want[2][BANDS];
    for (int ch = 0; ch < 2; ch++) {
        float hide[BANDS];
        float run = 0;
        for (int b = 0; b < BANDS; b++) {
            run = run * 0.10f;
            run = run > power[ch][b] ? run : power[ch][b];
            hide[b] = run;
        }
        run = 0;
        for (int b = BANDS - 1; b >= 0; b--) {
            run = run * 0.02f;
            run = run > hide[b] ? run : hide[b];
            float level = run * s_hide[b] + e->floor[b];
            // Bits are plenty: spend part of them on noise that is lower where
            // the music is louder, instead of the same distance everywhere
            want[ch][b] = (int)(2 * 0.85f * log2_about(level) + 1000.5f) - 1000;
        }
    }

    // Left and right, or middle and side, whatever is shorter
    bool ms[BANDS];
    for (int b = 0; b < BANDS; b++) {
        int low = want[0][b] < want[1][b] ? want[0][b] : want[1][b];
        float s0 = 1 / step_size(4 * want[0][b]), s1 = 1 / step_size(4 * want[1][b]), s2 = 1 / step_size(4 * low);
        float lr = 1, mids = 1;
        float cost_lr = 0, cost_ms = 0;
        int run = 0;
        for (int k = EDGE[b]; k < EDGE[b + 1]; k++) {
            float l = x[0][k], r = x[1][k];
            lr *= (0.3f + fabsf(l) * s0) * (0.3f + fabsf(r) * s1);
            mids *= (0.3f + fabsf(l + r) * 0.70710678f * s2) * (0.3f + fabsf(l - r) * 0.70710678f * s2);
            if (++run == 3) {
                cost_lr += log2_about(lr);
                cost_ms += log2_about(mids);
                lr = mids = 1;
                run = 0;
            }
        }
        cost_lr += log2_about(lr);
        cost_ms += log2_about(mids);
        ms[b] = cost_ms < cost_lr;
        if (ms[b]) {
            for (int k = EDGE[b]; k < EDGE[b + 1]; k++) {
                float l = x[0][k], r = x[1][k];
                x[0][k] = (l + r) * 0.70710678f;
                x[1][k] = (l - r) * 0.70710678f;
            }
            want[0][b] = want[1][b] = low;
        }
    }

    // What the steps cost, and no difference beyond what the coder can say
    int side = 0, before[2] = { want[0][0], 0 };
    for (int b = 0; b < BANDS; b++) {
        for (int ch = 0; ch < 2; ch++) {
            int v = ch ? want[1][b] - want[0][b] : want[0][b];
            int d = v - before[ch];
            d = d < -16 ? -16 : d > 15 ? 15 : d;
            v = before[ch] + d;
            before[ch] = v;
            want[ch][b] = ch ? want[0][b] + v : v;
            side += s_delta_cost[d + 16];
        }
        side += b && ms[b] != ms[b - 1] ? 3 * 256 : 256 / 5;
    }

    // The finest steps that fit. `gain` is in 1/16 of an octave
    line_t *q = e->work.q;
    float (*size)[N] = e->work.size;
    clear_line(q);
    for (int ch = 0; ch < 2; ch++) {
        for (int b = 0; b < BANDS; b++) {
            float inv = 1 / step_size(4 * want[ch][b]);
            for (int k = EDGE[b]; k < EDGE[b + 1]; k++) {
                size[ch][k] = fabsf(x[ch][k]) * inv;
            }
        }
    }
    // The last packet's gain is a good guess, and one step of it changes a
    // value by 1/16 bit, so two or three tries are enough
    const int budget = (max * 8 - 24 - 6) * 256 - side;
    int low = GAIN_MIN - 1, high = GAIN_MAX;    // too fine; high always fits
    int gain = e->gain, at = high + 1;
    while (high - low > 1) {
        gain = gain <= low ? low + 1 : gain >= high ? high - 1 : gain;
        float inv = step_size(-gain);
        int over = measure(size[0], inv, q[0] + SIDE, NULL) + measure(size[1], inv, q[1] + SIDE, q[0] + SIDE) - budget;
        at = gain;
        if (over <= 0) {
            high = gain;
            if (over > -256 * 24) {
                break;                          // less than 3 bytes to spare
            }
            gain -= 1 + (-over - 256 * 24) / (16 * TOP * 2);
        } else {
            low = gain;
            gain += 1 + over / (14 * TOP * 2);
        }
    }
    gain = high;
    if (at != gain) {
        float inv = step_size(-gain);
        measure(size[0], inv, q[0] + SIDE, NULL);
        measure(size[1], inv, q[1] + SIDE, q[0] + SIDE);
    }
    e->gain = gain;
    bool any = false;
    for (int k = 0; k < TOP; k++) {
        any |= q[0][SIDE + k] || q[1][SIDE + k];
    }
    if (!any) {
        out[0] = 0;                             // silence
        return 1;
    }

    // Byte 0..2: gain (9 bits, never 0) and the first step (8 bits)
    coder_t c = { .range = 0xffffffffu, .out = out, .max = max, .first = true };
    put(&c, gain - GAIN_MIN + 1, 1, 9);
    put(&c, want[0][0] + 160, 1, 8);
    before[0] = want[0][0];
    before[1] = 0;
    bool last = false;
    for (int b = 0; b < BANDS; b++) {
        if (ms[b] == last) {
            put(&c, 0, 7, 3);
        } else {
            put(&c, 7, 1, 3);
        }
        last = ms[b];
        for (int ch = 0; ch < 2; ch++) {
            int v = ch ? want[1][b] - want[0][b] : want[0][b];
            int d = v - before[ch] + 16;
            before[ch] = v;
            put(&c, s_delta[d], s_delta[d + 1] - s_delta[d], 12);
        }
    }
    for (int ch = 0; ch < 2; ch++) {
        const int *v = q[ch] + SIDE;
        for (int k = 0; k < TOP; k++) {
            int cl = classify(v + k, ch ? q[0] + SIDE : NULL, k);
            int shift = s_shift[cl];
            int top = v[k] >> shift;
            int sym = top < SYMBOLS - 1 ? top : SYMBOLS - 1;
            put(&c, s_cdf[cl][sym], s_cdf[cl][sym + 1] - s_cdf[cl][sym], 12);
            if (sym == SYMBOLS - 1) {
                int rest = top - sym + 1;
                int bits = 31 - __builtin_clz(rest);
                for (int i = 0; i < bits; i++) {
                    put(&c, 1, 1, 1);
                }
                put(&c, 0, 1, 1);
                for (int i = bits - 1; i >= 0; i--) {
                    put(&c, rest >> i & 1, 1, 1);
                }
            }
            if (shift) {
                put(&c, v[k] & ((1 << shift) - 1), 1, shift);
            }
            if (v[k]) {
                put(&c, x[ch][k] < 0, 1, 1);
            }
        }
    }
    return finish(&c);
}

// ---------------------------------------------------------------- decoder

void link_dec_init(link_dec_t *d)
{
    tables();
    models();
    memset(d, 0, sizeof(*d));
}

static bool unpack(const uint8_t *in, int len, float x[2][N], line_t *q)
{
    memset(x, 0, sizeof(float) * 2 * N);
    if (len <= 0) {
        return false;
    }
    if (len == 1 && in[0] == 0) {
        return true;
    }
    coder_t c = { .range = 0xffffffffu, .in = in, .max = len };
    for (int i = 0; i < 4; i++) {
        c.code = c.code << 8 | next_byte(&c);
    }
    int gain = peek(&c, 9);
    drop(&c, gain, 1);
    gain += GAIN_MIN - 1;
    int first = peek(&c, 8);
    drop(&c, first, 1);
    int before[2] = { first - 160, 0 };
    float step[2][BANDS];
    bool ms[BANDS], last = false;
    for (int b = 0; b < BANDS; b++) {
        if (peek(&c, 3) < 7) {
            drop(&c, 0, 7);
        } else {
            drop(&c, 7, 1);
            last = !last;
        }
        ms[b] = last;
        for (int ch = 0; ch < 2; ch++) {
            uint32_t v = peek(&c, 12);
            int s = 0;
            while (s_delta[s + 1] <= v) {
                s++;
            }
            drop(&c, s_delta[s], s_delta[s + 1] - s_delta[s]);
            before[ch] += s - 16;
            int index = 4 * (ch ? before[0] + before[1] : before[0]) + gain;
            index = index < -900 ? -900 : index > 512 ? 512 : index;
            step[ch][b] = step_size(index);
        }
    }
    clear_line(q);
    for (int ch = 0; ch < 2; ch++) {
        int *v = q[ch] + SIDE;
        for (int b = 0; b < BANDS; b++) {
            for (int k = EDGE[b]; k < EDGE[b + 1]; k++) {
                int cl = classify(v + k, ch ? q[0] + SIDE : NULL, k);
                const uint16_t *cdf = s_cdf[cl];
                uint32_t at = peek(&c, 12);
                int sym = 0;
                while (cdf[sym + 1] <= at) {
                    sym++;
                }
                drop(&c, cdf[sym], cdf[sym + 1] - cdf[sym]);
                if (sym == SYMBOLS - 1) {
                    int bits = 0, rest = 1;
                    for (;;) {
                        uint32_t one = peek(&c, 1);
                        drop(&c, one, 1);
                        if (!one) {
                            break;
                        }
                        if (++bits > 20) {
                            return false;
                        }
                    }
                    for (int i = 0; i < bits; i++) {
                        uint32_t one = peek(&c, 1);
                        drop(&c, one, 1);
                        rest = rest << 1 | one;
                    }
                    sym += rest - 1;
                }
                int shift = s_shift[cl];
                if (shift) {
                    uint32_t bits = peek(&c, shift);
                    drop(&c, bits, 1);
                    sym = sym << shift | bits;
                }
                if (sym > 1 << 24) {
                    return false;
                }
                v[k] = sym;
                if (sym) {
                    uint32_t minus = peek(&c, 1);
                    drop(&c, minus, 1);
                    float value = sym * step[ch][b];
                    x[ch][k] = minus ? -value : value;
                }
            }
        }
    }
    for (int b = 0; b < BANDS; b++) {
        for (int k = EDGE[b]; ms[b] && k < EDGE[b + 1]; k++) {
            float m = x[0][k], s = x[1][k];
            x[0][k] = (m + s) * 0.70710678f;
            x[1][k] = (m - s) * 0.70710678f;
        }
    }
    return true;
}

// Goes on with the sound before the gap: looks for the place in it that is most
// like its end, and plays what came after that
static void invent(link_dec_t *d, float x[2][N])
{
    enum { MATCH = 240, SHORTEST = 96 };
    const int longest = LINK_CODEC_HISTORY - MATCH;
    float *mono = d->work.mono;
    for (int i = 0, at = d->at; i < LINK_CODEC_HISTORY; i++) {
        mono[i] = d->history[0][at] + d->history[1][at];
        at = at + 1 < LINK_CODEC_HISTORY ? at + 1 : 0;
    }
    const float *end = mono + LINK_CODEC_HISTORY - MATCH;
    int best = SHORTEST;
    float most = -1;
    for (int pass = 0; pass < 2; pass++) {      // roughly first, then around the best
        int from = pass ? best - 3 : SHORTEST, to = pass ? best + 3 : longest;
        int by = pass ? 1 : 3, skip = pass ? 1 : 4;
        from = from < SHORTEST ? SHORTEST : from;
        to = to > longest ? longest : to;
        most = -1;
        for (int lag = from; lag <= to; lag += by) {
            float cross = 0, own = 1e-9f;
            for (int i = 0; i < MATCH; i += skip) {
                cross += end[i] * end[i - lag];
                own += end[i - lag] * end[i - lag];
            }
            float score = cross > 0 ? cross * cross / own : 0;
            if (score > most) {
                most = score;
                best = lag;
            }
        }
    }
    float fade = d->lost < 2 ? 1 : d->lost < 8 ? 0.6f : 0;
    for (int ch = 0; ch < 2; ch++) {
        float *in = d->work.in;
        for (int i = 0; i < N + L; i++) {
            in[i] = i < best ? d->history[ch][(d->at + LINK_CODEC_HISTORY - best + i) % LINK_CODEC_HISTORY] : in[i - best];
        }
        for (int i = 0; i < N + L; i++) {
            in[i] *= fade;
        }
        forward(in, x[ch]);
    }
}

bool link_decode(link_dec_t *d, const uint8_t *in, int len, float *pcm)
{
    float (*x)[N] = d->work.x;
    bool good = in && unpack(in, len, x, d->work.q);
    if (good) {
        d->lost = 0;
    } else {
        d->lost++;
        invent(d, x);
    }
    for (int ch = 0; ch < 2; ch++) {
        float *out = d->history[ch] + d->at;
        inverse(x[ch], d->tail[ch], out);
        for (int i = 0; i < N; i++) {
            pcm[2 * i + ch] = out[i];
        }
    }
    d->at = (d->at + N) % LINK_CODEC_HISTORY;
    return good || !in;
}
