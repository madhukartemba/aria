// Draws the display's pictures for the website with the firmware's own code (main/screen), 30 per second:
//   gcc -O2 -I$SCREEN display_frames.c $SCREEN/*.c -lm -o /tmp/frames && /tmp/frames | gzip -9 > ../public/display.bin.gz
// SCREEN is firmware/main/screen (of a version that shows the answers to touches). One picture: 128 columns of 32 bits.
// The scenes and where they begin are printed to stderr; copy them to SCENES in index.html.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "screen.h"

static screen_state_t s;
static screen_out_t out;
static float bars[SPECTRUM_BARS];
static double now;
static int n;

static void music(int16_t *pcm, double t)
{
    for (int i = 0; i < SPECTRUM_FRAMES; i++) {
        double at = t + i / 44100.0, beat = fmod(at, 0.52), v = 0.55 * exp(-beat * 8) * sin(2 * M_PI * 72 * at);
        static const double notes[] = {220, 277.2, 329.6, 415.3, 329.6, 277.2, 246.9, 311.1};
        double f = notes[(int)(at / 0.26) % 8], env = exp(-fmod(at, 0.26) * 5);
        for (int k = 1; k < 18; k++) v += 0.2 / k * env * sin(2 * M_PI * f * k * at) + 0.07 / k * sin(2 * M_PI * f * 1.5 * k * at) * sin(at * (1 + k * .7));
        v += exp(-fmod(at + 0.26, 0.52) * 30) * 0.35 * (rand() / (double)RAND_MAX - 0.5) + exp(-fmod(at, 0.13) * 60) * 0.12 * (rand() / (double)RAND_MAX - 0.5);
        pcm[i] = (int16_t)(v * 14000);
    }
}

static void run(double seconds)
{
    int16_t pcm[SPECTRUM_FRAMES];
    for (int i = 0; i < seconds * 60; i++, now += 1 / 60.0, n++) {
        if (s.playing) music(pcm, now);
        spectrum_update(s.playing ? pcm : NULL, 44100, 1 / 60.0f, bars);
        if (s.playing && s.dur_ms) s.pos_ms += 1000 / 60;
        screen_render(&s, (uint32_t)(now * 1000), &out);
        if (n % 2 == 0) fwrite(out.col, 4, SCREEN_W, stdout);
    }
}

static void scene(const char *name) { fprintf(stderr, "%s %d\n", name, (n + 1) / 2); }

int main(void)
{
    s = (screen_state_t){.source = "", .title = "", .artist = "", .detail = "", .volume = 46, .brightness = 90, .name = "Living room", .ip = "192.168.1.20", .setup_ap = "", .rssi = -50, .bars = bars};
    scene("start");
    run(5.0);
    scene("playing");
    s.playing = true;
    s.source = "DLNA";
    s.title = "Clair de Lune";
    s.artist = "Claude Debussy";
    s.dur_ms = 302000;
    s.pos_ms = 96000;
    run(6.0);
    scene("volume");
    for (int v = 46; v < 64; v += 3) { s.volume = v; run(0.12); }
    s.volume = 64;
    run(2.4);
    scene("next");
    s.action = SCREEN_NEXT;
    s.actions++;
    run(0.5);
    s.source = "USB";
    s.title = s.artist = "";
    s.detail = "24/48 kHz";
    s.dur_ms = 0;
    run(6.5);
    scene("end");
    return 0;
}
