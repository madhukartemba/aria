#include "stretch.h"

#include <math.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define FAST IRAM_ATTR                          // as in link_codec.c
#else
#define FAST
#endif

#define N LINK_CODEC_FRAMES
#define L LINK_CODEC_OVERLAP
#define T STRETCH_TAPS

// Half-band low-pass: flat to 20.5 kHz at 96 kHz. All even taps but the middle one (1/2) are 0.
static float s_taps[(T + 1) / 2];       // 1, 3, 5... from the middle

static double bessel(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 40; k++) sum += term *= x * x / (4.0 * k * k);
    return sum;
}

static void taps(void)
{
    if (s_taps[0]) return;
    double sum = 0;
    double h[(T + 1) / 2];
    for (int i = 0; i < (T + 1) / 2; i++) {
        const int k = 2 * i + 1;
        const double at = (double)k / (T + 1);
        sum += h[i] = sin(M_PI * k / 2) / (M_PI * k) * bessel(8 * sqrt(1 - at * at)) / bessel(8);
    }
    for (int i = (T + 1) / 2 - 1; i >= 0; i--) s_taps[i] = (float)(h[i] * 0.25 / sum);   // 1 for low notes; the first one last: it says "done"
}

// The filter without its middle tap, for both channels. a and b go apart by `step` floats. Two taps at a time: a multiplication
// takes the FPU several cycles, in which it can begin others.
static void FAST sides(const float *a, const float *b, int step, float out[2])
{
    float l0 = 0, l1 = 0, r0 = 0, r1 = 0;
    for (int k = 0; k < (T + 1) / 2; k += 2) {
        const float t0 = s_taps[k], t1 = s_taps[k + 1];
        l0 += t0 * (a[0] + b[0]);
        r0 += t0 * (a[1] + b[1]);
        a -= step;
        b += step;
        l1 += t1 * (a[0] + b[0]);
        r1 += t1 * (a[1] + b[1]);
        a -= step;
        b += step;
    }
    out[0] = l0 + l1;
    out[1] = r0 + r1;
}

void stretch_prepare(void)
{
    taps();
    link_codec_prepare();
}

void stretch_enc_init(stretch_enc_t *e, link_enc_t *enc, int rate)
{
    taps();
    memset(e, 0, sizeof(*e));
    e->enc = enc;
    link_enc_init(enc, STRETCH_HALF(rate) ? rate / 2 : rate);
    e->rate = rate;
    e->next = INT64_MIN;
}

void stretch_dec_init(stretch_dec_t *d)
{
    taps();
    link_dec_init(&d->dec);
}

// n frames of what the codec gets, from its frame `from` on, to e->in
static void load(stretch_enc_t *e, int64_t from, int n, stretch_read_t read)
{
    if (!STRETCH_HALF(e->rate)) {
        read(from, e->in, n);
        return;
    }
    read(2 * from - T, e->in, 2 * n - 1 + 2 * T);
    for (int i = 0; i < n; i++) {       // in place: what is written has been used
        const float *mid = e->in + 2 * (2 * i + T);
        float side[2];
        sides(mid - 2, mid + 2, 4, side);
        e->in[2 * i] = 0.5f * mid[0] + side[0];
        e->in[2 * i + 1] = 0.5f * mid[1] + side[1];
    }
}

int stretch_encode(stretch_enc_t *e, int64_t index, stretch_read_t read, uint8_t *out)
{
    // What the decoder makes of a piece is half a piece behind what went into it. For the filter it has to begin before
    // the stretch and end after it, so there the pieces are not shifted.
    const bool half = STRETCH_HALF(e->rate);
    const int count = half ? 5 : 4, shift = half ? 0 : L;
    const int64_t first = 3 * index - (half ? 1 : 0);
    if (e->next < first || e->next > first + count) {
        load(e, first * N - shift - L, L, read);
        for (int i = 0; i < L; i++) {
            e->enc->past[0][i] = e->in[2 * i];
            e->enc->past[1][i] = e->in[2 * i + 1];
        }
        e->next = first;
    }
    for (; e->next < first + count; e->next++) {
        load(e, e->next * N - shift, N, read);
        uint8_t *piece = e->pieces[(e->next + STRETCH_PIECES) % STRETCH_PIECES];
        piece[0] = (uint8_t)link_encode(e->enc, e->in, piece + 1, STRETCH_PIECE);
    }
    uint8_t *to = out;
    for (int64_t k = first; k < first + count; k++) {
        const uint8_t *piece = e->pieces[(k + STRETCH_PIECES) % STRETCH_PIECES];
        memcpy(to, piece, 1 + piece[0]);
        to += 1 + piece[0];
    }
    return (int)(to - out);
}

bool stretch_decode(stretch_dec_t *d, int rate, const uint8_t *in, int len, float *pcm, float *room)
{
    const bool half = STRETCH_HALF(rate);
    const int count = half ? 5 : 4;
    const uint8_t *end = in + len;
    float *to = half ? room : pcm;
    for (int k = 0; k < count; k++) {
        if (in >= end || !*in || in + 1 + *in > end) return false;
        // The first one only for what it adds to the second
        if (!link_decode(&d->dec, in + 1, *in, d->out)) return false;
        in += 1 + *in;
        if (k) memcpy(to + 2 * N * (k - 1), d->out, sizeof(d->out));
    }
    if (!half) return true;
    const float *mid = room + 2 * L;    // the stretch's first frame
    for (int i = 0; i < 3 * N; i++, mid += 2, pcm += 4) {
        float side[2];
        sides(mid, mid + 2, 2, side);
        pcm[0] = mid[0];
        pcm[1] = mid[1];
        pcm[2] = 2 * side[0];
        pcm[3] = 2 * side[1];
    }
    return true;
}
