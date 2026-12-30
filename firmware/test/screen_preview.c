// Runs the display's screens (main/screen) on a PC and checks them:
//   gcc -O2 -Wall -I../main/screen screen_preview.c ../main/screen/*.c -lm -o /tmp/screen_preview && /tmp/screen_preview /tmp/screen.raw
// Writes every picture of a made-up evening (60 per second) to the file, for screen_preview.py.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "screen.h"

static int s_failed;
#define CHECK(cond, ...) do { bool ok_ = (cond); printf("%s  ", ok_ ? "ok  " : "FAIL"); \
    printf(__VA_ARGS__); printf("\n"); if (!ok_) s_failed++; } while (0)

static screen_state_t s_state;
static screen_out_t s_out;
static float s_bars[SPECTRUM_BARS];
static double s_now;
static FILE *s_file;

static int pixels(void)
{
    int n = 0;
    for (int x = 0; x < SCREEN_W; x++) n += __builtin_popcount(s_out.col[x]);
    return n;
}

// A stand-in for music: bass on the beat, chords and hiss.
static void music(int16_t *pcm, double t)
{
    for (int i = 0; i < SPECTRUM_FRAMES; i++) {
        double at = t + i / 44100.0, beat = fmod(at, 0.5), v = 0;
        v += 0.5 * exp(-beat * 9) * sin(2 * M_PI * 75 * at);
        double chord = 220 * pow(2, (int)(fmod(at, 4)) * 3 / 12.0);
        for (int k = 1; k < 14; k++) v += 0.13 / k * sin(2 * M_PI * chord * k * at) * (0.6 + 0.4 * sin(at * (2 + k)));
        v += exp(-fmod(at, 0.25) * 25) * 0.10 * (rand() / (double)RAND_MAX - 0.5) * 2;
        pcm[i] = (int16_t)(v * 20000);
    }
}

static void run(double seconds)
{
    int16_t pcm[SPECTRUM_FRAMES];
    for (double end = s_now + seconds; s_now < end; s_now += 1 / 60.0) {
        if (s_state.playing) music(pcm, s_now);
        spectrum_update(s_state.playing ? pcm : NULL, 44100, 1 / 60.0f, s_bars);
        if (s_state.playing && s_state.dur_ms) s_state.pos_ms += 1000 / 60;
        screen_render(&s_state, (uint32_t)(s_now * 1000), &s_out);
        if (s_file) fwrite(s_out.col, 4, SCREEN_W, s_file);
    }
}

int main(int argc, char **argv)
{
    s_file = argc > 1 ? fopen(argv[1], "wb") : NULL;
    s_state = (screen_state_t){.source = "", .title = "", .artist = "", .detail = "", .volume = 63, .brightness = 90, .name = "Aria", .ip = "", .setup_ap = "",
                               .rssi = -50, .bars = s_bars};
    run(2.2);
    CHECK(pixels() > 500, "the name is on the screen after the start (%d pixels)", pixels());
    run(1.8);
    s_state.ip = "192.168.1.20";
    run(3);
    s_state.playing = true;
    s_state.source = "AirPlay";
    s_state.title = "Bohemian Rhapsody (Remastered 2011)";
    s_state.artist = "Queen";
    run(9);
    s_state.volume = 78;
    run(0.4);
    s_state.volume = 85;
    run(3);
    s_state.muted = true;
    run(2.5);
    s_state.muted = false;
    run(2.5);
    s_state.source = "DLNA";
    s_state.title = "Écoute Été";
    s_state.artist = "Beyoncé & Łukasz Čapek feat. Кино";
    s_state.dur_ms = 200000;
    s_state.pos_ms = 71000;
    run(8);
    CHECK(s_out.moving, "keeps moving while playing");
    s_state.playing = false;
    s_state.paused = true;
    run(3);
    s_state = (screen_state_t){.playing = true, .source = "USB", .title = "", .artist = "", .detail = "24/48 kHz", .volume = 85, .brightness = 90, .name = "Aria",
                               .ip = "192.168.1.20", .setup_ap = "", .rssi = -50, .bars = s_bars};
    run(7);
    s_state.title = "तुम ही हो";
    run(1);
    CHECK(s_out.on, "a title without letters in the font still shows the source");
    FILE *file = s_file;
    s_file = NULL;
    run(40);
    CHECK(s_out.contrast == 90 * 90 * 255 / 10000, "as bright as before after a while on the same screen");
    s_state.brightness = 100;
    run(0.1);
    CHECK(s_out.contrast == 255, "shows a new brightness at once");
    s_state.brightness = 1;
    run(0.1);
    CHECK(s_out.contrast < 5 && s_out.on, "lowest brightness is dark, but on");
    s_state.brightness = 90;
    run(6);
    s_state.playing = false;
    s_state.source = s_state.title = "";
    run(59);
    CHECK(s_out.on, "on 59 s after the end");
    s_file = file;
    run(2.5);
    CHECK(!s_out.on && pixels() == 0, "off after a minute without sound");
    s_state.brightness = 40;
    run(2.5);
    CHECK(!s_out.on, "more light in the room does not wake it");
    s_state.brightness = 90;
    s_state.volume = 40;
    run(2.5);
    CHECK(s_out.on, "the volume wakes it");
    s_state.ip = "";
    s_state.setup_ap = "Aria-Setup-3A4F";
    run(4);
    // Answers to touches
    s_state.setup_ap = "";
    s_state.ip = "192.168.1.20";
    s_state.source = "AirPlay";
    s_state.title = "Clair de Lune";
    s_state.artist = "Claude Debussy";
    s_state.playing = true;
    run(2);
    for (int a = SCREEN_PLAY; a <= SCREEN_UNAVAILABLE; a++) {
        s_state.action = a;
        s_state.actions++;
        run(1.4);
    }
    uint32_t before[SCREEN_W];
    memcpy(before, s_out.col, sizeof(before));
    s_state.volume_shows++;
    run(0.6);
    CHECK(memcmp(before, s_out.col, sizeof(before)) != 0, "the volume shows without a change");
    run(1.5);
    // A display mounted upside down: every pixel lands on the opposite side of both middles
    uint32_t turned[SCREEN_W], back[SCREEN_W];
    screen_turn(turned, s_out.col);
    int wrong = 0;
    for (int x = 0; x < SCREEN_W; x++) {
        for (int y = 0; y < SCREEN_H; y++) wrong += (s_out.col[x] >> y & 1) != (turned[SCREEN_W - 1 - x] >> (SCREEN_H - 1 - y) & 1);
    }
    screen_turn(back, turned);
    CHECK(pixels() > 100 && !wrong && memcmp(turned, s_out.col, sizeof(turned)), "turned round for a display mounted upside down (%d of %d pixels wrong)", wrong, pixels());
    CHECK(!memcmp(back, s_out.col, sizeof(back)), "turned twice it is the same again");
    // New firmware, over whatever plays
    s_state.updating = true;
    for (int p = 0; p <= 100; p += 4) {
        s_state.update_percent = p;
        run(0.25);
        if (p == 48) CHECK(s_out.on && s_out.contrast > 0x80 && pixels() > 300, "the progress of an update is shown brightly (%d pixels)", pixels());
    }
    run(1.5);
    s_state.updating = false;
    run(0.5);
    puts(s_failed ? "FAILED" : "all passed");
    if (s_file) fclose(s_file);
    return s_failed != 0;
}
