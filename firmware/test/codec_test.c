// The codec of the direct link (main/link_codec.c) on a PC.
//
//   gcc -O2 -Wall -Wextra -o /tmp/codec_test test/codec_test.c main/link_codec.c -lm
//   /tmp/codec_test                                      checks
//   /tmp/codec_test code IN OUT BYTES [LOST]             through the codec; LOST = every n-th packet is missing
//   /tmp/codec_test compare IN OUT                       how far the difference is below what can be heard
//
// Files are raw s16le stereo at 48 kHz (ffmpeg -i x.flac -ar 48000 -ac 2 -f s16le x.raw).
#include "../main/link_codec.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define F LINK_CODEC_FRAMES

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static float *load(const char *name, long *frames)
{
    FILE *f = fopen(name, "rb");
    if (!f) {
        perror(name);
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    *frames = ftell(f) / 4;
    rewind(f);
    int16_t *raw = malloc(*frames * 4);
    float *x = malloc(*frames * 8);
    if (fread(raw, 4, *frames, f) != (size_t)*frames) {
        exit(1);
    }
    for (long i = 0; i < 2 * *frames; i++) {
        x[i] = raw[i] / 32768.0f;
    }
    fclose(f);
    free(raw);
    return x;
}

// Codes the whole piece; the result has no delay. Returns the average size
static double run(const float *in, float *out, long frames, int bytes, int lost, double *enc_s, double *dec_s, int *largest)
{
    link_enc_t e;
    link_dec_t d;
    link_enc_init(&e, 48000);
    link_dec_init(&d);
    long sum = 0, packets = 0;
    *enc_s = *dec_s = 0;
    *largest = 0;
    for (long at = 0; at < frames + LINK_CODEC_OVERLAP; at += F) {
        float pcm[2 * F] = { 0 };
        uint8_t packet[2000];
        for (int i = 0; i < F && at + i < frames; i++) {
            pcm[2 * i] = in[2 * (at + i)];
            pcm[2 * i + 1] = in[2 * (at + i) + 1];
        }
        double t0 = now();
        int n = link_encode(&e, pcm, packet, bytes);
        double t1 = now();
        sum += n;
        *largest = n > *largest ? n : *largest;
        packets++;
        bool gone = lost && packets % lost == lost - 1;
        if (!link_decode(&d, gone ? NULL : packet, n, pcm)) {
            printf("packet %ld does not decode\n", packets);
            exit(1);
        }
        *enc_s += t1 - t0;
        *dec_s += now() - t1;
        for (int i = 0; i < F; i++) {
            long to = at + i - LINK_CODEC_OVERLAP;
            if (to >= 0 && to < frames) {
                out[2 * to] = pcm[2 * i];
                out[2 * to + 1] = pcm[2 * i + 1];
            }
        }
    }
    return (double)sum / packets;
}

static int code(const char *from, const char *to, int bytes, int lost)
{
    long frames;
    float *in = load(from, &frames);
    float *out = calloc(frames, 8);
    double enc, dec;
    int largest;
    double size = run(in, out, frames, bytes, lost, &enc, &dec, &largest);
    int16_t *raw = malloc(frames * 4);
    int clipped = 0;
    for (long i = 0; i < 2 * frames; i++) {
        float v = lrintf(out[i] * 32768);
        clipped += v > 32767 || v < -32768;
        raw[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
    }
    FILE *f = fopen(to, "wb");
    fwrite(raw, 4, frames, f);
    fclose(f);
    fprintf(stderr, "%.0f bytes a packet, largest %d, %.0f kbit/s; clipped %d; %.0f / %.0f times real time\n", size, largest,
            size * 8 * 48000 / F / 1000, clipped, frames / 48000.0 / enc, frames / 48000.0 / dec);
    return 0;
}

// ---------------------------------------------------------------- comparing

// Not a listening test: the distance between the error and a cautious idea of
// what the music hides (all of it as hard to hide behind as a pure tone).
// Written apart from the encoder's own rules, with longer blocks and Barks.
#define BLOCK 2048
#define ZONES 50                                // half Barks

static void dft(double *re, double *im)
{
    for (int i = 1, j = 0; i < BLOCK; i++) {
        int bit = BLOCK >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            double t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= BLOCK; len <<= 1) {
        double a = -2 * M_PI / len;
        for (int k = 0; k < len / 2; k++) {
            double c = cos(a * k), s = sin(a * k);
            for (int i = k; i < BLOCK; i += len) {
                int j = i + len / 2;
                double xr = re[j] * c - im[j] * s, xi = re[j] * s + im[j] * c;
                re[j] = re[i] - xr; im[j] = im[i] - xi;
                re[i] += xr; im[i] += xi;
            }
        }
    }
}

static double bark(double f)
{
    return 13 * atan(0.00076 * f) + 3.5 * atan(pow(f / 7500, 2));
}

static void zones(const float *x, const float *y, int ch, double *e, double *power)
{
    static double window[BLOCK], re[BLOCK], im[BLOCK];
    static int zone[BLOCK / 2];
    if (!window[1]) {
        for (int i = 0; i < BLOCK; i++) {
            window[i] = 0.5 - 0.5 * cos(2 * M_PI * i / BLOCK);
        }
        for (int k = 0; k < BLOCK / 2; k++) {
            zone[k] = 2 * bark(k * 48000.0 / BLOCK);
        }
    }
    *power = 0;
    for (int i = 0; i < BLOCK; i++) {
        double v = x[2 * i + ch] - (y ? y[2 * i + ch] : 0);
        re[i] = v * window[i];
        im[i] = 0;
        *power += v * v / BLOCK;
    }
    dft(re, im);
    memset(e, 0, ZONES * sizeof(double));
    for (int k = 1; k < BLOCK / 2 && k * 48000.0 / BLOCK < 20000; k++) {
        // 1.0 = the power of a sine at full scale
        e[zone[k]] += (re[k] * re[k] + im[k] * im[k]) * 16 / (BLOCK * 1.5 * BLOCK) ;
    }
}

static int by_size(const void *a, const void *b)
{
    double d = *(const double *)a - *(const double *)b;
    return d < 0 ? -1 : d > 0;
}

static int compare(const char *a, const char *b)
{
    long n, m;
    float *x = load(a, &n), *y = load(b, &m);
    n = n < m ? n : m;
    double *worst = malloc(sizeof(double) * (n / BLOCK * 4 + 4));
    double mean[ZONES] = { 0 }, snr[ZONES] = { 0 }, noise = 0, music = 0, above = 0;
    long blocks = 0;
    for (long at = 0; at + BLOCK <= n; at += BLOCK / 2) {
        for (int ch = 0; ch < 2; ch++) {
            double s[ZONES], e[ZONES], ps, pe;
            zones(x + 2 * at, NULL, ch, s, &ps);
            zones(x + 2 * at, y + 2 * at, ch, e, &pe);
            music += ps;
            noise += pe;
            if (ps < 1e-7) {
                continue;
            }
            double w = -200;
            for (int z = 0; z < 48; z++) {
                double hide = 0;
                for (int from = 0; from < 48; from++) {
                    double d = (z - from) * 0.5;
                    hide += s[from] * pow(10, (d > 0 ? -12 * d : 25 * d) / 10);
                }
                double thr = hide * pow(10, -(14.5 + z * 0.5) / 10) + pow(10, -10.0);
                double r = 10 * log10(e[z] / thr + 1e-12);
                mean[z] += r;
                snr[z] += 10 * log10((s[z] + 1e-14) / (e[z] + 1e-14));
                w = r > w ? r : w;
            }
            above += 10 * log10((s[48] + s[49] + 1e-14) / (e[48] + e[49] + 1e-14));
            worst[blocks++] = w;
        }
    }
    qsort(worst, blocks, sizeof(double), by_size);
    long over = 0;
    for (long i = 0; i < blocks; i++) {
        over += worst[i] > 0;
    }
    printf("noise %.1f dB below the music; loudest zone against the limit: median %.1f, 99 %% %.1f, worst %.1f dB, %.2f %% above;",
           10 * log10(music / (noise + 1e-20)), worst[blocks / 2], worst[blocks * 99 / 100], worst[blocks - 1], 100.0 * over / blocks);
    printf(" mean by 4 Bark:");
    for (int z = 0; z < 48; z += 8) {
        double sum = 0;
        for (int i = 0; i < 8; i++) {
            sum += mean[z + i] / 8 / blocks;
        }
        printf(" %.0f", sum);
    }
    printf("; signal to noise:");
    for (int z = 0; z < 48; z += 8) {
        double sum = 0;
        for (int i = 0; i < 8; i++) {
            sum += snr[z + i] / 8 / blocks;
        }
        printf(" %.0f", sum);
    }
    printf(", above 15.5 kHz %.0f\n", above / blocks);
    return 0;
}

// ---------------------------------------------------------------- checks

static int s_failed;

static void check(bool ok, const char *what, double value)
{
    printf("%s  %s (%.4g)\n", ok ? "ok    " : "FAILED", what, value);
    s_failed += !ok;
}

static double error_db(const float *a, const float *b, long from, long to)
{
    double e = 0, s = 0;
    for (long i = 2 * from; i < 2 * to; i++) {
        e += (a[i] - b[i]) * (a[i] - b[i]);
        s += a[i] * a[i];
    }
    return 10 * log10((e + 1e-30) / (s + 1e-30));
}

static int checks(void)
{
    enum { FRAMES = F * 400 };
    static float in[2 * FRAMES], out[2 * FRAMES], other[2 * FRAMES];
    double enc, dec;
    int largest;

    for (int i = 0; i < FRAMES; i++) {
        in[2 * i] = 0.3 * sin(i * 0.05) + 0.2 * sin(i * 0.31);
        in[2 * i + 1] = 0.25 * sin(i * 0.05 + 1) + 0.1 * sin(i * 0.77);
    }
    run(in, out, FRAMES, 1900, 0, &enc, &dec, &largest);
    check(error_db(in, out, F, FRAMES - F) < -100, "with a large packet nearly the same comes back, dB", error_db(in, out, F, FRAMES - F));
    run(in, out, FRAMES, 230, 0, &enc, &dec, &largest);
    check(largest <= 230, "never larger than allowed", largest);

    // A packet that is missing changes itself and its seams, nothing after them
    run(in, other, FRAMES, 230, 100, &enc, &dec, &largest);
    long gap = 98L * F - LINK_CODEC_OVERLAP;    // the 99th packet is the first one lost
    long first = -1, last = -1;
    for (long i = 0; i < 150L * F; i++) {
        if (out[2 * i] != other[2 * i]) {
            first = first < 0 ? i : first;
            last = i;
        }
    }
    check(first >= gap && last < gap + LINK_CODEC_SPAN, "a lost packet is over after 7.5 ms, frames", last - first + 1);
    check(error_db(out, other, gap, gap + LINK_CODEC_SPAN) < -12, "steady tones go on through the gap, dB",
          error_db(out, other, gap, gap + LINK_CODEC_SPAN));

    // Noise at full scale, silence, a single click
    srand(1);
    for (int i = 0; i < 2 * FRAMES; i++) {
        in[i] = (rand() / (double)RAND_MAX * 2 - 1);
    }
    run(in, out, FRAMES, 230, 0, &enc, &dec, &largest);
    check(largest <= 230, "loud noise fits as well", largest);
    memset(in, 0, sizeof(in));
    double size = run(in, out, FRAMES, 230, 0, &enc, &dec, &largest);
    check(size <= 1, "silence takes one byte", size);
    in[2 * 5000] = 0.9;
    run(in, out, FRAMES, 230, 0, &enc, &dec, &largest);
    check(fabs(out[2 * 5000] - 0.9) < 0.25, "a click stays a click", out[2 * 5000]);

    // Damaged packets: anything may come out, but no crash and nothing endless
    link_enc_t e;
    link_dec_t d;
    link_enc_init(&e, 44100);
    link_dec_init(&d);
    int refused = 0;
    float loudest = 0;
    for (int p = 0; p < 200000; p++) {
        float pcm[2 * F];
        uint8_t packet[230];
        int n;
        if (p & 1) {
            n = rand() % 230 + 1;
            for (int i = 0; i < n; i++) {
                packet[i] = rand();
            }
        } else {
            for (int i = 0; i < 2 * F; i++) {
                pcm[i] = (rand() % 2001 - 1000) / 1000.0f * ((p >> 8 & 7) / 7.0f);
            }
            n = link_encode(&e, pcm, packet, 230);
            packet[rand() % n] ^= 1 << rand() % 8;
        }
        refused += !link_decode(&d, packet, n, pcm);
        for (int i = 0; i < 2 * F; i++) {
            if (!isfinite(pcm[i])) {
                check(false, "damaged packets give numbers", p);
                return 1;
            }
            loudest = fmaxf(loudest, fabsf(pcm[i]));
        }
    }
    check(true, "damaged packets do no harm, refused", refused);
    return s_failed != 0;
}

int main(int argc, char **argv)
{
    if (argc >= 5 && !strcmp(argv[1], "code")) {
        return code(argv[2], argv[3], atoi(argv[4]), argc > 5 ? atoi(argv[5]) : 0);
    }
    if (argc == 4 && !strcmp(argv[1], "compare")) {
        return compare(argv[2], argv[3]);
    }
    return checks();
}
