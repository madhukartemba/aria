// PC test of what counts as silence on the line-in (main/line_quiet.h):
//   gcc -O2 -Wall -Wextra -Ifirmware/main -o /tmp/line_quiet_test firmware/test/line_quiet_test.c -lm && /tmp/line_quiet_test
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "line_quiet.h"

#define RATE   44100
#define BLOCK  240

static float db(float d) { return powf(10, d / 10); }
static float rnd(void) { return rand() / (float)RAND_MAX; }

// When was the last sound, in seconds, of a level that changes over time?
static float last_sound(float (*level)(float t), float secs)
{
    line_quiet_t q = {0};
    float last = 0;
    for (int i = 0; i * (float)BLOCK / RATE < secs; i++) {
        const float t = i * (float)BLOCK / RATE;
        if (line_quiet_sound(&q, level(t), BLOCK, RATE)) last = t;
    }
    return last;
}

// As measured on a speaker with a silent player plugged in: -70 on average, single blocks far above.
static float hiss(float t) { (void)t; return db(-71.5f + 3 * rnd()) + (rnd() < 0.01f ? db(-58) : 0); }
static float loud_hiss(float t) { (void)t; return db(-62 + 3 * rnd()); }
static float music(float t) { return db(-30 + 8 * sinf(t * 3)) + hiss(t); }
static float ends(float t) { return t < 30 ? music(t) : hiss(t); }
static float ends_noisy(float t) { return t < 30 ? music(t) : loud_hiss(t); }
static float soft(float t) { return db(-62 + 5 * sinf(t * 1.3f)) + hiss(t); }          // a very quiet passage
static float steady_tone(float t) { (void)t; return db(-55); }
static float nothing(float t) { (void)t; return 0; }

static int s_bad;
static void check(const char *what, float got, float from, float to)
{
    const bool ok = got >= from && got <= to;
    printf("%-34s last sound at %6.1f s  %s\n", what, got, ok ? "ok" : "WRONG");
    s_bad += !ok;
}

int main(void)
{
    check("only noise", last_sound(hiss, 3600), 0, 0);
    check("only louder noise", last_sound(loud_hiss, 3600), 0, 0);
    check("nothing at all", last_sound(nothing, 60), 0, 0);
    check("music, then noise", last_sound(ends, 3600), 29, 31);
    check("music, then louder noise", last_sound(ends_noisy, 3600), 29, 31);
    check("music", last_sound(music, 600), 599, 600);
    check("a very quiet passage", last_sound(soft, 600), 590, 600);
    check("a steady tone at -55", last_sound(steady_tone, 600), 599, 600);
    puts(s_bad ? "FAILED" : "all ok");
    return s_bad != 0;
}
