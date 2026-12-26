// Checks how the volume follows the noise in the room (main/noise.h) on a PC, in made-up rooms:
//   cc -O2 -Wall -I../main noise_test.c -lm -o /tmp/noise_test && /tmp/noise_test
#include <stdio.h>
#include <stdlib.h>
#include "noise.h"

static int s_failed;
#define CHECK(cond, ...) do { int ok_ = (cond); printf("%s  ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); s_failed += !ok_; } while (0)

static double gauss(void)
{
    return sqrt(-2 * log((rand() + 1.0) / (RAND_MAX + 2.0))) * cos(2 * M_PI * rand() / RAND_MAX);
}
static double p10(double db) { return pow(10, db / 10); }

typedef struct {
    double music, way, fan, talk;      // dB: music as played, from there to the microphone, steady noise, people talking (0 = none)
} room_t;

static noise_t n;
static double s_beat, s_colour, s_echo, s_speech, s_most;

// The music's level wanders by some dB, its colour reaches the microphone differently, and the room echoes for half a second
static float run(room_t r, double seconds)
{
    s_most = 0;
    for (double t = 0; t < seconds; t += 0.1) {
        s_beat = 0.75 * s_beat + 0.66 * gauss();
        s_colour = 0.9 * s_colour + 0.436 * gauss();
        if (rand() % 25 == 0) s_speech = rand() % 2;
        const double played = r.music > -90 ? p10(r.music + 4 * s_beat + n.lift) : 0;
        s_echo += (played * p10(r.way + 1.5 * s_colour) - s_echo) * 0.5;
        const double heard = s_echo + p10(r.fan + 0.5 * gauss()) + (r.talk && s_speech ? p10(r.talk + 3 * gauss()) : 0);
        noise_step(&n, played, heard, 0.1f);
        s_most = fmax(s_most, n.lift);
    }
    return n.lift;
}

static void fresh(void)
{
    noise_init(&n);
    s_beat = s_colour = s_echo = s_speech = 0;
}

int main(void)
{
    const room_t quiet = {-30, -20, -70, 0};
    float worst = 0, least = 99, back = 0, talk = 0, louder = 0, knob = 0, full = 0, kept = 99, after = 0;
    for (int seed = 0; seed < 40; seed++) {
        srand(seed);
        room_t r = quiet;
        fresh();
        run(r, 600);
        worst = fmaxf(worst, s_most);
        r.fan = -39;                       // the extractor hood: 9 dB louder than the music, whose average is -48 with its peaks
        least = fminf(least, run(r, 90));
        noise_volume_set(&n);              // the owner likes it like this
        const float was = n.lift;
        kept = fminf(kept, run(r, 60) - was);
        fresh();
        run(quiet, 60);
        run(r, 90);
        r.fan = -70;
        back = fmaxf(back, run(r, 90));
        r.talk = -50;
        run(r, 60);
        talk = fmaxf(talk, s_most);
        fresh();
        r = quiet;
        run(r, 60);
        r.music += 12;                     // a louder song
        run(r, 120);
        louder = fmaxf(louder, s_most);
        r = quiet;
        fresh();
        run(r, 60);
        r.way += 10;                       // somebody turns up the amplifier
        after = fmaxf(after, run(r, 120));
        knob = fmaxf(knob, s_most);
        r.fan = -30;
        run(r, 600);
        full = fmaxf(full, s_most);
    }
    CHECK(worst < 1, "ten minutes in a quiet room: %.1f dB at most", worst);
    CHECK(least > 3, "a fan 9 dB louder than the music: at least %.1f dB after 90 s", least);
    CHECK(kept > -1.5, "the owner sets the volume with the fan on: it stays (%.1f dB)", kept);
    CHECK(back < 1, "the fan is off again: %.1f dB after 90 s", back);
    CHECK(talk < 5, "people talk: %.1f dB at most", talk);
    CHECK(louder < 1, "a song that is 12 dB louder: %.1f dB", louder);
    CHECK(knob < 3 && after < 0.5, "the amplifier turned up by 10 dB: %.1f dB for a moment, then %.1f", knob, after);
    CHECK(full <= NOISE_MAX_LIFT, "very loud for ten minutes: %.1f dB, never more than %.0f", full, NOISE_MAX_LIFT);
    fresh();
    for (int i = 0; i < 5000; i++) noise_step(&n, 0, 0, 0.1f);
    CHECK(n.lift == 0 && !isnan(n.room), "a dead microphone and no music change nothing");
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
