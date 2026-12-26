// PC test of the knob: made-up turns with bouncing contacts, and presses.
//   cc -O2 -Wall -I../main knob_test.c -o /tmp/knob_test && /tmp/knob_test
#include <stdio.h>
#include <stdlib.h>
#include "knob_turn.h"

static knob_t K;
static int s_failed, s_volume, s_count;
static uint32_t s_ms;
static knob_press_t s_press;
static int s_presses;
static bool s_closed;
static int s_quarter;             // where the knob is, four per click

static void check(bool ok, const char *what, int got)
{
    printf("%s  %s: %d\n", ok ? "ok  " : "FAIL", what, got);
    s_failed += !ok;
}

static void ms(int n)
{
    for (; n > 0; n--, s_ms++) {
        if (s_ms % KNOB_MS) continue;
        s_volume += knob_turn(&K, s_count, (s_quarter & 3) == 0, s_ms);
        const knob_press_t p = knob_press(&K, s_closed, s_ms);
        if (p) s_press = p, s_presses++;
    }
}

// clicks with so many ms each; bounce: the contact goes to and fro at every edge; lost: some edges are missed
static void turn(int clicks, int each, bool bounce, bool lost)
{
    const int dir = clicks < 0 ? -1 : 1;
    for (int i = 0; i < abs(clicks) * 4; i++) {
        for (int b = bounce ? rand() % 4 : 0; b; b--) s_count += dir, s_count -= dir;
        s_quarter += dir;
        if (!(lost && rand() % 20 == 0)) s_count += dir;
        ms(i % 4 == 3 ? each - 3 * (each / 8) : each / 8);
    }
    ms(30);
}

static void press(int down, int up)
{
    for (int i = 0; i < 6; i++) s_closed = rand() & 1, ms(1);     // bounces
    s_closed = true, ms(down);
    for (int i = 0; i < 6; i++) s_closed = rand() & 1, ms(1);
    s_closed = false, ms(up);
}

#define FRESH() (s_volume = 0, s_press = KNOB_NONE, s_presses = 0)

int main(void)
{
    knob_init(&K, 0);
    s_closed = true;
    ms(5000);
    check(s_presses == 0, "a switch that is closed from the start does nothing", s_presses);
    s_closed = false;
    ms(1000);
    check(s_presses == 0, "nor when it opens", s_presses);

    FRESH(), turn(10, 200, true, false);
    check(s_volume == 10, "ten slow clicks to the right", s_volume);
    FRESH(), turn(-10, 200, true, false);
    check(s_volume == -10, "and to the left", s_volume);
    FRESH(), turn(20, 45, false, false);
    check(s_volume >= 35 && s_volume <= 40, "one turn in 0.9 s", s_volume);
    FRESH(), turn(20, 20, false, false);
    check(s_volume >= 65 && s_volume <= 80, "one turn in 0.4 s", s_volume);
    FRESH();
    for (int i = 0; i < 100; i++) turn(5, 150, true, true), turn(-5, 150, true, true);
    check(abs(s_volume) <= 10, "1000 clicks to and fro with 5 % of the edges lost", s_volume);
    FRESH(), s_quarter++, s_count++, ms(500), s_quarter--, s_count--, ms(500);
    check(s_volume == 0, "touched, but not turned", s_volume);

    FRESH(), press(100, 1000);
    check(s_presses == 1 && s_press == KNOB_ONCE, "pressed", s_press);
    FRESH(), press(80, 120), press(80, 1000);
    check(s_presses == 1 && s_press == KNOB_TWICE, "twice", s_press);
    FRESH(), press(80, 120), press(80, 120), press(80, 1000);
    check(s_presses == 1 && s_press == KNOB_THRICE, "three times", s_press);
    FRESH(), press(80, 120), press(80, 120), press(80, 120), press(80, 1000);
    check(s_presses == 1 && s_press == KNOB_THRICE, "four times counts as three", s_press);
    FRESH(), press(2500, 1000);
    check(s_presses == 1 && s_press == KNOB_HOLD, "held", s_press);
    FRESH(), press(100, 1000), press(100, 1000);
    check(s_presses == 2 && s_press == KNOB_ONCE, "two presses a second apart", s_presses);
    FRESH(), s_closed = true, ms(200), turn(5, 100, false, false), ms(2000), s_closed = false, ms(1000);
    check(s_presses == 0 && s_volume == 5, "turned while pressed is only turned", s_volume);
    FRESH(), s_ms = 0xffffffffu - 200, K.since = K.turned_at = s_ms, press(100, 1000);
    check(s_presses == 1, "over the end of the clock", s_presses);
    printf(s_failed ? "%d FAILED\n" : "all passed\n", s_failed);
    return s_failed != 0;
}
