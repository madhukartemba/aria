// Runs the board test's sums on a PC: made-up solder faults must be found, a good board must pass.
//   cc -O2 -Wall -Imain -o /tmp/board_check board_check.c -lm && /tmp/board_check
// With -I../board-modules/main before -Imain: for hardware/s3-modules.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pins.h"
#include "joints.h"
#include "sound.h"

static pin_mode_t s_mode[62];
static float s_charge[62];               // level a floating pin keeps
static int s_short[62][62], s_open[62], s_tied[62];   // s_tied: 1 = to ground, 2 = to 3.3 V
static int s_failed;

static const board_pin_t *pin(int gpio)
{
    for (int i = 0; i < PIN_COUNT; i++) if (PINS[i].gpio == gpio) return &PINS[i];
    return NULL;
}

// Volts at a pin: everything that is joined to it, as conductances to 0 and 3.3 V
static float node(int gpio)
{
    double g = 1e-12, i = 0;
    for (int p = 0; p < 62; p++) {
        if (!pin(p) || (p != gpio && !s_short[p][gpio])) continue;
        const pin_mode_t m = s_mode[p];
        if (m == MODE_LOW || m == MODE_HIGH) { g += 1 / 60.0; i += (m == MODE_HIGH) * 3.3 / 60; }
        if (m == MODE_PULL_UP || m == MODE_PULL_DOWN) { g += 1 / 45e3; i += (m == MODE_PULL_UP) * 3.3 / 45e3; }
        if (s_tied[p]) { g += 10; i += (s_tied[p] == 2) * 33.0; }
        if (s_open[p]) continue;
        const char *net = pin(p)->net;
        switch (pin(p)->kind) {
        case PIN_PULLED_UP: g += 1 / 10e3; i += 3.3 / 10e3; break;
        case PIN_PULLED_DOWN: g += 1 / 47e3; break;
        default: break;
        }
        if (!strcmp(net, "OUT_DETECT")) g += 1 / 5170.0;
        if (!strcmp(net, "ADC_OUT")) g += 1 / 100.0;            // the chip holds it low without a clock
        if (!strcmp(net, "LINE_DETECT")) g += 1 / 11e3;
        if (!strcmp(net, "5V_SENSE")) { g += 1 / 22e3 + 1 / 10e3; i += 5 / 22e3; }
        if (!strcmp(net, "CC1_SENSE")) { g += 1 / 13e3; i += 1.7 / 13e3; }
        if (!strcmp(net, "CC2_SENSE")) g += 1 / 15e3;
    }
#ifdef LIGHTS_TO_GROUND
    // hardware/s3-modules: lights from the pin to ground, and the touch board's outputs are low
    if (!strncmp(pin(gpio)->net, "TOUCH", 5)) g += 1 / 100.0;
    if ((!strcmp(pin(gpio)->net, "OPTICAL") || !strcmp(pin(gpio)->net, "LIGHT_ON")) && !s_open[gpio] && i / g > 1.8) { i += 1.8 / 100; g += 1 / 100.0; }
#else
    // A light conducts only when its pin is about 1.8 V below 3.3 V
    if (pin(gpio)->kind == PIN_LED && !s_open[gpio] && i / g < 1.5) { i += 1.5 / 470; g += 1 / 470.0; }
    if (!strcmp(pin(gpio)->net, "OPTICAL") && !s_open[gpio] && i / g < 1.5) { i += 1.5 / 100; g += 1 / 100.0; }
#endif
    if (g < 1e-11) return s_charge[gpio];
    return s_charge[gpio] = i / g;
}

static void mode(int gpio, pin_mode_t m) { node(gpio); s_mode[gpio] = m; }
static int level(int gpio) { return node(gpio) > 1.65f; }
static void pass(int us) { (void)us; }

static int run(fault_t *out)
{
    const pin_ops_t ops = {mode, level, pass};
    for (int i = 0; i < 62; i++) s_mode[i] = MODE_FLOAT;
    return joints_check(&ops, out, 12);
}

static void check(int ok, const char *what)
{
    if (!ok) { printf("FAILED: %s\n", what); s_failed++; }
}

static int place(int gpio) { return (int)(pin(gpio) - PINS); }

static void joints(void)
{
    fault_t f[12];
    check(run(f) == 0, "a good board has no faults");
    int tried = 0;
    for (int i = 0; i < PIN_COUNT; i++) {
        const int a = PINS[i].gpio;
        char what[80];
        for (int to = 1; to <= 2; to++) {
            if (PINS[i].kind == PIN_LISTEN) break;
            s_tied[a] = to;
            snprintf(what, sizeof(what), "%s at %s", PINS[i].net, to == 1 ? "ground" : "3.3 V");
            check(run(f) == 1 && f[0].kind == (to == 1 ? FAULT_GROUND : FAULT_SUPPLY) && f[0].a == i, what);
            s_tied[a] = 0;
            tried++;
        }
        if (PINS[i].kind == PIN_PULLED_UP || PINS[i].kind == PIN_PULLED_DOWN) {
            s_open[a] = 1;
            snprintf(what, sizeof(what), "%s open", PINS[i].net);
            check(run(f) == 1 && f[0].kind == FAULT_OPEN && f[0].a == i, what);
            s_open[a] = 0;
            tried++;
        }
        for (int k = i + 1; k < PIN_COUNT; k++) {
            const int b = PINS[k].gpio;
            if (PINS[i].kind == PIN_LISTEN && PINS[k].kind == PIN_LISTEN) continue;
            s_short[a][b] = s_short[b][a] = 1;
            snprintf(what, sizeof(what), "%s joined to %s", PINS[i].net, PINS[k].net);
            const int n = run(f);
            int hit = 0;
            for (int j = 0; j < n && j < 12; j++) {
                if (f[j].kind == FAULT_JOINED) hit |= (f[j].a == i && f[j].b == k) || (f[j].a == k && f[j].b == i);
            }
            // Joined to a pin whose resistor pulls the other way, an "open" may be reported as well
            check(hit && n <= 2, what);
            s_short[a][b] = s_short[b][a] = 0;
            tried++;
        }
    }
    printf("joints: %d faults tried\n", tried);
    (void)place;
}

static void sound(void)
{
    enum { N = 24000 };
    static int32_t pcm[2 * N];
    srand(1);
    for (int i = 0; i < N; i++) {
        const double noise = (rand() / (double)RAND_MAX - 0.5) * 1e-4;
        pcm[2 * i] = (int32_t)((0.1 * sin(2 * M_PI * 1000 * i / 48000.0) + noise + 0.01) * 2147483647);
        pcm[2 * i + 1] = (int32_t)(noise * 2147483647);
    }
    const float tone = sound_tone(pcm, 2, N, 1000, 48000), all = sound_level(pcm, 2, N), other = sound_tone(pcm + 1, 2, N, 1000, 48000),
                noise = sound_level(pcm + 1, 2, N), want = 20 * log10(1e-4 / sqrt(12) * sqrt(2));
    printf("sound: tone %.2f dB, level %.2f dB (both -20), noise %.1f dB (%.1f), tone in it %.1f dB\n", tone, all, noise, want, other);
    check(fabsf(tone + 20) < 0.05f && fabsf(all + 20) < 0.05f, "level of a sine");
    check(fabsf(noise - want) < 0.3f && other < -100, "noise");
    check(sound_alive(pcm, 2, N), "alive");
    memset(pcm, 0, sizeof(pcm));
    check(!sound_alive(pcm, 2, N) && sound_level(pcm, 2, N) < -150, "a dead chip");
}

int main(void)
{
    joints();
    sound();
    printf(s_failed ? "%d FAILED\n" : "all ok\n", s_failed);
    return s_failed != 0;
}
