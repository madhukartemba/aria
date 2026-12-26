// Checks the touch gestures (main/touch_gesture.c) on a PC with simulated fingers, noise and drift:
//   gcc -O2 -Wall -I../main touch_test.c ../main/touch_gesture.c -lm -o /tmp/touch_test && /tmp/touch_test
// and again with -DCONFIG_IDF_TARGET_ESP32S31=1 for that board's pads

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "touch_gesture.h"

static int s_failed;
#define CHECK(cond, ...) do { bool ok_ = (cond); printf("%s  ", ok_ ? "ok  " : "FAIL"); \
    printf(__VA_ARGS__); printf("\n"); if (!ok_) s_failed++; } while (0)

#define X PAD_X
#define Y PAD_Y
static pad_t s_pad[TOUCH_PADS];
static gesture_state_t s_g;
static uint32_t s_now;
static double s_noise = 0.0006, s_signal = 0.02, s_drift;   // fractions of the resting level
static bool s_music;   // interference measured on the real board while sound plays and the display is busy
static int s_seen[8], s_total;
static float s_mm;

static double rnd(void) { return rand() / (double)RAND_MAX; }
static double gauss(void) { return sqrt(-2 * log(rnd() + 1e-12)) * cos(2 * M_PI * rnd()); }

// One sample (10 ms); press 0..1 with the finger at x, y. A finger covers about 11 mm.
static void sample(double press, double x, double y)
{
    float s[TOUCH_PADS];
    for (int i = 0; i < TOUCH_PADS; i++) {
        double d2 = (x - X[i]) * (x - X[i]) + (y - Y[i]) * (y - Y[i]);
        double rest = (30000 + 2000 * i) * (1 + s_drift * s_now / 60000);
        for (int k = 0; k < PAD_READINGS; k++) {
            double raw = rest * (1 + s_signal * press * exp(-d2 / (2 * 5.2 * 5.2)) + s_noise * gauss());
            if (s_music) {
                if (i == 0 && rnd() < 0.29) raw -= rest * 0.025 * rnd();             // GPIO 8: display
                if (i == 1 && rnd() < 0.60) raw += rest * 0.0095 * (2 * rnd() - 1);  // GPIO 7: beside the audio data
                if ((i == 2 || i == 3) && rnd() < 0.05) raw -= rest * 0.016 * rnd();
                if (i == 5) raw -= rest * 0.0045;                                    // GPIO 3: a constant shift
            }
            pad_add(&s_pad[i], raw);
        }
        s[i] = pad_feed(&s_pad[i], 0.004f, s_g.down, s_now);
    }
    float mm;
    gesture_t e = gesture_feed(&s_g, s, s_now, &mm);
    if (e) {
        s_seen[e]++;
        s_total++;
        if (e == GESTURE_SLIDE) s_mm += mm;
    }
    s_now += 10;
}

static void music(bool on)            // touch.c does the same when the audio clocks start or stop
{
    s_music = on;
    for (int i = 0; i < TOUCH_PADS; i++) pad_relearn(&s_pad[i]);
}

static void rest(int ms) { for (int i = 0; i < ms / 10; i++) sample(0, 0, 0); }
static void clear(void) { memset(s_seen, 0, sizeof(s_seen)); s_total = 0; s_mm = 0; }

static void move(double x1, double y1, double x2, double y2, int ms)
{
    int n = ms / 10;
    for (int i = 0; i < n; i++) {
        double u = n > 1 ? i / (double)(n - 1) : 0, press = fmin(1, fmin((i + 1) / 3.0, (n - i) / 3.0));
        sample(press, x1 + (x2 - x1) * u, y1 + (y2 - y1) * u);
    }
    rest(200);
}

static double off(double mm) { return (rnd() - 0.5) * 2 * mm; }   // people do not aim exactly

int main(void)
{
    const char *names[] = {"strong signal", "weak signal", "strong signal with music", "weak signal with music"};
    const double signals[] = {0.03, 0.010, 0.03, 0.015};
    s_noise = 0.0002;
    for (int k = 0; k < 4; k++) {
        s_signal = signals[k];
        s_music = false;
        memset(s_pad, 0, sizeof(s_pad));
        memset(&s_g, 0, sizeof(s_g));
        rest(1000);
        clear();
        music(k >= 2);
        printf("-- %s (%.1f %% change, %.2f %% noise)\n", names[k], s_signal * 100, s_noise * 100);
        rest(600000);
        CHECK(s_total == 0, "ten minutes without a finger: %d gestures", s_total);

        enum { N = 300 };
        clear();
        for (int i = 0; i < N; i++) { int p = rand() % 6; double x = X[p] + off(4), y = Y[p] + off(4); move(x, y, x + off(1.5), y + off(1.5), 60 + rand() % 200); }
        CHECK(s_seen[GESTURE_TAP] >= N * 0.98 && s_total - s_seen[GESTURE_TAP] <= N * 0.01, "taps: %d of %d, %d wrong", s_seen[GESTURE_TAP], N, s_total - s_seen[GESTURE_TAP]);

        const struct { gesture_t want; double dx, dy; } swipes[] = {{GESTURE_RIGHT, 13, 0}, {GESTURE_LEFT, -13, 0}, {GESTURE_UP, 0, 9}, {GESTURE_DOWN, 0, -9}};
        for (int d = 0; d < 4; d++) {
            clear();
            for (int i = 0; i < N; i++) {
                double len = 0.8 + 0.4 * rnd(), slant = off(0.3);
                double dx = swipes[d].dx * len + swipes[d].dy * slant, dy = swipes[d].dy * len + swipes[d].dx * slant * 0.5, cx = off(3), cy = off(2);
                move(cx - dx, cy - dy, cx + dx, cy + dy, 100 + rand() % 250);
            }
            int good = s_seen[swipes[d].want];
            CHECK(good >= N * 0.97 && s_total - good <= N * 0.02, "swipe %s: %d of %d, %d wrong", gesture_name(swipes[d].want), good, N, s_total - good);
        }

        clear();
        int n = 60;
        for (int i = 0; i < 60; i++) sample(1, -14, 0);
        for (int i = 0; i < n; i++) sample(1, -14 + 28.0 * i / n, 0);
        rest(300);
        CHECK(s_seen[GESTURE_HOLD] == 1 && s_mm > 20 && s_mm < 34 && s_seen[GESTURE_TAP] == 0 && s_seen[GESTURE_RIGHT] == 0,
              "hold, then slide 28 mm to the right: %.0f mm in %d steps, nothing else", s_mm, s_seen[GESTURE_SLIDE]);
        clear();
        for (int i = 0; i < 300; i++) sample(1, 5, 1);
        rest(300);
        CHECK(s_seen[GESTURE_HOLD] == 1 && fabsf(s_mm) < 2, "finger rests for 3 s: slides by %.1f mm", s_mm);
    }

    puts("-- other");
    music(false);
    rest(5000);
    clear();
    for (int i = 0; i < 60; i++) {      // a hand on everything
        float s[6] = {5, 6, 6, 5, 5.5f, 5.5f}, mm;
        gesture_t e = gesture_feed(&s_g, s, s_now, &mm);
        if (e) s_total++;
        s_now += 10;
    }
    rest(300);
    CHECK(s_total == 0, "a whole hand does nothing");
    clear();
    s_drift = 0.01;                     // warms up: 1 % per minute
    rest(300000);
    CHECK(s_total == 0, "drift of 1 %% per minute: %d gestures", s_total);
    s_drift = 0;
    s_noise = 0.004;                    // twenty times the noise
    memset(s_pad, 0, sizeof(s_pad));
    rest(1000);
    clear();
    rest(600000);
    CHECK(s_total == 0, "ten noisy minutes: %d gestures", s_total);
    s_noise = 0.0002;
    memset(s_pad, 0, sizeof(s_pad));
    rest(1000);
    clear();
    for (int i = 0; i < 100; i++) {      // music starts and stops
        music(i % 2);
        rest(3000 + rand() % 5000);
    }
    CHECK(s_total == 0, "music starts and stops 50 times: %d gestures", s_total);
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
