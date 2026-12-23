// Level bars for the display: FFT of the latest samples, 16 bands from 60 Hz to 16 kHz. Plain C.

#include "spectrum.h"

#include <math.h>
#include <stdbool.h>

#define N SPECTRUM_FRAMES
#define LOW_HZ 60.0f
#define HIGH_HZ 16000.0f
#define RANGE_DB 34.0f      // height of the picture
#define TILT_DB 1.6f        // per band: music has less energy the higher the frequency

static float s_re[N], s_im[N], s_window[N], s_cos[N / 2], s_sin[N / 2];

static void prepare(void)
{
    for (int i = 0; i < N; i++) {
        s_window[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / N);
    }
    for (int i = 0; i < N / 2; i++) {
        s_cos[i] = cosf(2 * (float)M_PI * i / N);
        s_sin[i] = -sinf(2 * (float)M_PI * i / N);
    }
}

static void fft(void)
{
    for (int i = 1, j = 0; i < N; i++) {
        int bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = s_re[i];
            s_re[i] = s_re[j];
            s_re[j] = t;   // the imaginary part is still all zero
        }
    }
    for (int len = 2; len <= N; len <<= 1) {
        int half = len / 2, step = N / len;
        for (int i = 0; i < N; i += len) {
            for (int k = 0; k < half; k++) {
                float c = s_cos[k * step], s = s_sin[k * step];
                float *ar = &s_re[i + k], *ai = &s_im[i + k], *br = &s_re[i + k + half], *bi = &s_im[i + k + half];
                float r = *br * c - *bi * s, m = *br * s + *bi * c;
                *br = *ar - r;
                *bi = *ai - m;
                *ar += r;
                *ai += m;
            }
        }
    }
}

void spectrum_update(const int16_t *pcm, uint32_t rate, float dt, float bars[SPECTRUM_BARS])
{
    static bool ready;
    static float loudest = -30;   // dB; follows the music, so that quiet recordings fill the picture too
    float level[SPECTRUM_BARS] = {0};
    if (!ready) {
        prepare();
        ready = true;
    }
    if (pcm && rate) {
        for (int i = 0; i < N; i++) {
            s_re[i] = pcm[i] * s_window[i] / 32768.0f;
            s_im[i] = 0;
        }
        fft();
        float db[SPECTRUM_BARS], top = -90;
        const float ratio = powf(HIGH_HZ / LOW_HZ, 1.0f / SPECTRUM_BARS);
        float from = LOW_HZ * N / rate;
        for (int b = 0; b < SPECTRUM_BARS; b++) {
            float to = from * ratio, best = 0;
            int last = (int)ceilf(to);
            for (int k = (int)from < 1 ? 1 : (int)from; k <= last && k < N / 2; k++) {
                // Low bands are narrower than the FFT's lines: weigh lines by how far off they are.
                float off = k < from ? from - k : k > to ? k - to : 0;
                float p = (s_re[k] * s_re[k] + s_im[k] * s_im[k]) * (1 - 0.8f * off);
                if (p > best) best = p;
            }
            db[b] = 10 * log10f(best * (16.0f / N / N) + 1e-9f) + TILT_DB * b;
            if (db[b] > top) top = db[b];
            from = to;
        }
        if (top < -55) top = -55;   // do not blow up noise
        loudest += (top - loudest) * (top > loudest ? 0.35f : dt * 0.25f);
        for (int b = 0; b < SPECTRUM_BARS; b++) {
            float h = 1 + (db[b] - loudest) / RANGE_DB;
            level[b] = h < 0 ? 0 : h > 1 ? 1 : h;
        }
    }
    for (int b = 0; b < SPECTRUM_BARS; b++) {
        float fall = bars[b] - 2.2f * dt;
        bars[b] = level[b] > bars[b] ? bars[b] + (level[b] - bars[b]) * 0.6f : fall > level[b] ? fall : level[b];
    }
}
