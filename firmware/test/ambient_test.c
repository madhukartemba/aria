// Checks the automatic brightness and what it learns (main/ambient.h) on a PC:
//   cc -O2 -Wall -I../main ambient_test.c -lm -o /tmp/ambient_test && /tmp/ambient_test
#include <stdio.h>
#include <stdlib.h>
#include "ambient.h"

static int s_failed;
#define CHECK(cond, ...) do { int ok_ = (cond); printf("%s  ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); s_failed += !ok_; } while (0)

static float run(ambient_t *a, float target, float seconds)
{
    for (float t = 0; t < seconds; t += 0.1f) ambient_step(a, target, 0.1f);
    return a->now;
}

static float rnd(float to) { return to * (rand() / (float)RAND_MAX); }

int main(void)
{
    ambient_curve_t c;
    ambient_default(&c);
    CHECK(ambient_valid(&c) && ambient_brightness(&c, 0) < 12 && ambient_brightness(&c, 300) == 90, "before learning: %.0f %% in the dark, %.0f %% by day",
          ambient_brightness(&c, 0), ambient_brightness(&c, 300));
    CHECK(ambient_brightness(&c, NAN) == ambient_brightness(&c, 0) && ambient_brightness(&c, 1e9f) == 90, "odd readings give a brightness as well");

    const float evening = ambient_brightness(&c, 5), day = ambient_brightness(&c, 500);
    ambient_learn(&c, 5, 60);
    CHECK(fabsf(ambient_brightness(&c, 5) - 60) < 0.5f, "an evening set to 60 %% (was %.0f) stays at %.1f", evening, ambient_brightness(&c, 5));
    CHECK(ambient_brightness(&c, 7) > 55, "and similar light follows: %.0f %%", ambient_brightness(&c, 7));
    CHECK(fabsf(ambient_brightness(&c, 500) - day) < 3, "the day stays as it was: %.0f %%", ambient_brightness(&c, 500));
    ambient_learn(&c, 500, 100);
    CHECK(fabsf(ambient_brightness(&c, 5) - 60) < 3 && ambient_brightness(&c, 500) > 99, "a brighter day does not change the evening: %.0f and %.0f %%",
          ambient_brightness(&c, 5), ambient_brightness(&c, 500));
    ambient_learn(&c, 0, 1);
    CHECK(ambient_brightness(&c, 0) < 1.5f, "as dark as it gets at night");

    int bad = 0, off = 0;
    for (int n = 0; n < 20000; n++) {
        if (n % 50 == 0) ambient_default(&c);
        const float lux = powf(10, rnd(4) - 1), want = 1 + rnd(99);
        ambient_learn(&c, lux, want);
        bad += !ambient_valid(&c);
        off += fabsf(ambient_brightness(&c, lux) - want) > 1.5f;
    }
    CHECK(!bad, "20000 random corrections: always from 1 to 100 %% and never darker with more light (%d bad)", bad);
    CHECK(!off, "each is what one gets in the same light afterwards (%d not)", off);

    ambient_t a = {0};
    CHECK(run(&a, 90, 0.1f) == 90, "the first reading counts at once");
    CHECK(run(&a, 11, 30) < 12, "light off: dark after half a minute");
    CHECK(run(&a, 90, 3.5f) > 85, "light on: bright after three seconds");
    run(&a, 50, 60);
    const float was = a.now;
    float most = 0;
    for (int i = 0; i < 6000; i++) most = fmaxf(most, fabsf(ambient_step(&a, 50 + rnd(8) - 4, 0.1f) - was));
    CHECK(most == 0, "flicker in the light: brightness moves by %.1f %%", most);

    // The case of hardware/s3-modules: 29 % of the light, so one count of the BH1750 is 0.39 lux on the curve's scale
    ambient_default(&c);
    const float count = 69.0f / 254 / 1.2f / 2 / 0.29f;
    for (int counts = 0; counts < 4; counts++) {
        float lux = (counts + 0.5f) * count, low = 100, high = 0;
        a = (ambient_t){0};
        for (int i = 0; i < 12000; i++) {
            lux = ambient_smooth(lux, (counts + (rnd(1) < 0.5f)) * count, count, 0.1f);
            const float shown = ambient_step(&a, ambient_brightness(&c, lux), 0.1f);
            if (i > 600) low = fminf(low, shown), high = fmaxf(high, shown);
        }
        CHECK(high - low < 1, "a dark room between %d and %d counts: brightness from %.1f to %.1f %%", counts, counts + 1, low, high);
    }
    CHECK(ambient_smooth(0.2f, 40, count, 0.1f) == 40, "a lamp switched on counts at once");
    float slow = 0;
    for (int i = 0; i < 400; i++) slow = ambient_smooth(slow, count, count, 0.1f);
    CHECK(fabsf(slow - count) < 0.02f, "and one count more after a while: %.2f of %.2f lux", slow, count);
    printf("      in that case: %.0f %% at 20 lux in the room, %.0f %% at 100, %.0f %% at 500; without the correction %.0f, %.0f and %.0f %%\n",
           ambient_brightness(&c, 0.4f / 0.29f), ambient_brightness(&c, 2 / 0.29f), ambient_brightness(&c, 10 / 0.29f),
           ambient_brightness(&c, 0.4f), ambient_brightness(&c, 2), ambient_brightness(&c, 10));
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
