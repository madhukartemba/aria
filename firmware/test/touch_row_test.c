// Test of the gestures on four touch pads in a row (main/touch_row.h) on a PC, with made-up fingers and a made-up TTP224:
//   cc -O2 -Wall -I firmware/main firmware/test/touch_row_test.c firmware/main/touch_gesture.c -lm -o /tmp/row && /tmp/row
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "touch_row.h"

#define PITCH 8.5f            // mm between the pads of such a board
static int s_failed;
#define CHECK(cond, ...) do { const bool ok_ = (cond); s_failed += !ok_; printf("%s ", ok_ ? "ok     " : "FAIL   "); printf(__VA_ARGS__); printf("\n"); } while (0)

static float frand(float a, float b) { return a + (b - a) * rand() / (float)RAND_MAX; }

typedef struct { int tap, left, right, hold, up, down; } seen_t;

// The chip looks at its pads every 16 ms or so and wants a pad to be the same some times in a row
typedef struct { int on_need, off_need, every, count[4]; uint8_t out; } chip_t;
static void chip_look(chip_t *c, const bool *finger)
{
    for (int i = 0; i < 4; i++) {
        const bool now = c->out >> i & 1;
        c->count[i] = finger[i] != now ? c->count[i] + 1 : 0;
        if (c->count[i] >= (now ? c->off_need : c->on_need)) c->out ^= 1 << i, c->count[i] = 0;
    }
}

static touch_row_t s_row;
static uint32_t s_ms = 5;
static chip_t s_chip = {2, 2, 16};

// A finger of `width` mm goes from x0 to x1 (mm from the middle) in ms; then nothing for `rest`
static seen_t finger(float x0, float x1, float width, int ms, int rest)
{
    seen_t s = {0};
    for (int t = 0; t < ms + rest; t++, s_ms++) {
        if (s_ms % s_chip.every == 0) {
            bool on[4];
            const float x = x0 + (x1 - x0) * t / (ms ? ms : 1);
            for (int i = 0; i < 4; i++) on[i] = t < ms && fabsf((i - 1.5f) * PITCH - x) < width / 2 + 3;   // pads of 6 mm
            chip_look(&s_chip, on);
        }
        if (s_ms % 10) continue;
        float step;
        switch (touch_row_feed(&s_row, s_chip.out, s_ms, &step)) {
        case GESTURE_TAP: s.tap++; break;
        case GESTURE_LEFT: s.left++; break;
        case GESTURE_RIGHT: s.right++; break;
        case GESTURE_HOLD: s.hold++; break;
        case GESTURE_SLIDE: if (step > 0) s.up++; else s.down++; break;
        default: break;
        }
    }
    return s;
}
static bool only(seen_t s, int tap, int left, int right) { return s.tap == tap && s.left == left && s.right == right && !s.hold && !s.up && !s.down; }

int main(void)
{
    int good = 0, n = 0;
    srand(1);
    for (int i = 0; i < 2000; i++) {
        s_chip.every = 8 + rand() % 12;
        n++, good += only(finger(0, 0, 6, 0, 300), 0, 0, 0);
    }
    CHECK(good == n, "nobody there: nothing");
    n = good = 0;
    for (int i = 0; i < 5000; i++, n++) {
        s_chip.every = 8 + rand() % 12;
        const float x = frand(-13, 13);
        good += only(finger(x, x + frand(-2, 2), frand(4, 8), frand(90, 380), 300), 1, 0, 0);
    }
    CHECK(good > n * 0.995, "taps anywhere, also between two pads: %.2f %%", 100.0 * good / n);
    for (int dir = -1; dir <= 1; dir += 2) {
        n = good = 0;
        for (int i = 0; i < 5000; i++, n++) {
            s_chip.every = 8 + rand() % 12;
            good += only(finger(-dir * frand(11, 17), dir * frand(11, 17), frand(4, 8), frand(150, 600), 300), 0, dir < 0, dir > 0);
        }
        CHECK(good > n * 0.99, "swipes to the %s, from 0.15 to 0.6 s: %.2f %%", dir < 0 ? "left" : "right", 100.0 * good / n);
    }
    s_chip.every = 16;
    seen_t s = finger(13, 13, 7, 2500, 300);
    CHECK(s.hold == 1 && s.up > 32 && s.up < 40 && !s.down && !s.tap, "held on the right for 2.5 s: %d steps louder, no tap at the end", s.up);
    s = finger(-13, -13, 7, 2500, 300);
    CHECK(s.hold == 1 && s.down > 32 && s.down < 40 && !s.up && !s.tap, "on the left: %d quieter", s.down);
    s = finger(4, 4, 5, 2500, 300);
    CHECK(s.hold == 1 && s.up > 15 && s.up < 20 && !s.down, "right of the middle: slower, %d", s.up);
    s = finger(0, 0, 9, 2500, 300);
    CHECK(s.hold == 1 && (!s.up || !s.down), "exactly in the middle: one way or the other, not both (%d up, %d down)", s.up, s.down);
    s = finger(13, 13, 7, 40000, 300);
    CHECK(s.up < 280 && s.up > 200 && !s.tap, "something lies there: stops after %d steps", s.up);
    CHECK(only(finger(4, 4, 6, 150, 300), 1, 0, 0), "a tap after that works");
    s = finger(0, 0, 60, 300, 300);
    CHECK(only(s, 0, 0, 0), "a hand on all pads at once: nothing");
    s = finger(0, 0, 60, 3000, 300);
    CHECK(only(s, 0, 0, 0), "also when it stays");
    // Single readings that are wrong
    seen_t z = {0};
    for (int i = 0; i < 100000; i++, s_ms += 10) {
        float step;
        static uint8_t before;
        uint8_t p = rand() % 50 ? 0 : 1 << rand() % 4;
        if (before) p = 0;
        before = p;
        if (touch_row_feed(&s_row, p, s_ms, &step) != GESTURE_NONE) z.tap++;
    }
    CHECK(!z.tap, "a disturbance on the wires every half second for 17 minutes: nothing");
    printf(s_failed ? "FAILED\n" : "all passed\n");
    return s_failed != 0;
}
