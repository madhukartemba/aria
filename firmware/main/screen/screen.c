// The display's screens: start animation, home, now playing, volume, Wi-Fi setup.
//
// A picture is 128 columns of 32 bits, so moving it up or down is a shift. Every change of
// screen slides: the new one pushes the old one out (volume comes from above, the rest from below).

#include "screen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint16_t code, first;      // character, its first column in the font
    int8_t left;               // first column relative to the pen
    uint8_t width, advance;
} glyph_t;

typedef struct {
    const glyph_t *glyphs;     // sorted by code
    int count;
    const uint16_t *cols16;
    const uint32_t *cols32;
    int baseline;              // row of the baseline
} font_t;

#include "fonts.h"

#define W SCREEN_W
#define H SCREEN_H

#define BOOT_MS      2400
#define SLIDE_MS     320
#define VOLUME_MS    1600      // the volume stays this long after its last change
#define ACTION_MS    900       // answer to a touch
#define OFF_MS       60000     // without sound or changes
#define SETUP_OFF_MS 600000    // while waiting for Wi-Fi setup
#define DIM_MS       30000     // darker after this long on the same screen: OLEDs burn in
#define CLOSE_MS     280       // switching off and on
#define LIT_MS       5000      // not darker right after the brightness was changed

// ---- drawing ----------------------------------------------------------------

static uint32_t *s_c;          // columns being drawn to

static uint32_t rows(int y, int h)
{
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (y + h > H) h = H - y;
    return h <= 0 ? 0 : (h == 32 ? 0xffffffffu : ((1u << h) - 1)) << y;
}

static void rect(int x, int y, int w, int h)
{
    uint32_t bits = rows(y, h);
    for (int i = x < 0 ? 0 : x; i < x + w && i < W; i++) s_c[i] |= bits;
}

static void frame(int x, int y, int w, int h)   // with round corners
{
    rect(x + 1, y, w - 2, 1);
    rect(x + 1, y + h - 1, w - 2, 1);
    rect(x, y + 1, 1, h - 2);
    rect(x + w - 1, y + 1, 1, h - 2);
}

static uint32_t next_char(const char **p)   // UTF-8; 0 at the end
{
    const uint8_t *s = (const uint8_t *)*p;
    uint32_t c = *s;
    int more = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
    if (!c) return 0;
    if (more) c &= 0x3F >> more;
    s++;
    while (more-- && (*s & 0xC0) == 0x80) c = c << 6 | (*s++ & 0x3F);
    *p = (const char *)s;
    return c;
}

static const glyph_t *find_glyph(const font_t *f, uint32_t c)
{
    int lo = 0, hi = f->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->glyphs[mid].code == c) return &f->glyphs[mid];
        if (f->glyphs[mid].code < c) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

// Draws with the baseline at y, only within columns x1 to x2 - 1; returns the width.
static int text(const font_t *f, int x, int y, int x1, int x2, const char *s)
{
    int start = x, up = y - f->baseline;
    for (uint32_t c; (c = next_char(&s));) {
        const glyph_t *g = find_glyph(f, c);
        if (!g) {
            if (c >= 0x300 && c < 0x370) continue;   // an accent on its own (Macs send some names so)
            g = find_glyph(f, '?');
            if (!g) continue;
        }
        for (int i = 0; i < g->width && s_c; i++) {
            int at = x + g->left + i;
            if (at < x1 || at >= x2) continue;
            uint32_t bits = f->cols32 ? f->cols32[g->first + i] : f->cols16[g->first + i];
            s_c[at] |= up >= 0 ? bits << up : bits >> -up;
        }
        x += g->advance;
    }
    return x - start;
}

static int width(const font_t *f, const char *s)
{
    uint32_t *c = s_c;
    s_c = NULL;
    int w = text(f, 0, 0, 0, 0, s);
    s_c = c;
    return w;
}

// Text that does not fit waits, runs through once, waits again. Returns true while it moves.
static bool running_text(const font_t *f, int y, int x1, int x2, const char *s, uint32_t t)
{
    enum { WAIT = 2200, GAP = 30, SPEED = 32 };   // ms, pixels, pixels per second
    int w = width(f, s);
    if (w <= x2 - x1 + 1) {
        text(f, x1, y, x1, x2, s);
        return false;
    }
    uint32_t run = (w + GAP) * 1000 / SPEED;
    uint32_t p = t % (WAIT + run);
    int shift = p < WAIT ? 0 : (int)((p - WAIT) * SPEED / 1000);
    text(f, x1 - shift, y, x1, x2, s);
    text(f, x1 - shift + w + GAP, y, x1, x2, s);
    return true;
}

// Most of the text has no letters in our fonts (e.g. Hindi or Chinese): better not show it.
static bool readable(const char *s)
{
    int good = 0, bad = 0;
    for (uint32_t c; (c = next_char(&s));) {
        if (c == ' ') continue;
        if (find_glyph(&SMALL, c) || (c >= 0x300 && c < 0x370)) good++;
        else bad++;
    }
    return good > bad;
}

static float clamp01(float v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static float ease_out(float v)
{
    v = 1 - clamp01(v);
    return 1 - v * v * v;
}

static float ease(float v)
{
    v = clamp01(v);
    return v * v * (3 - 2 * v);
}

// ---- start: the name as on the board, drawn stroke by stroke ------------------

// Points of a letter in units of its height (as wordmark() in hardware/s3/generate.py), up to `part` of its length.
static void stroke(const float (*p)[2], int n, float cx, float cy, float h, float half, float part)
{
    float total = 0;
    for (int i = 0; i + 1 < n; i++) total += hypotf(p[i + 1][0] - p[i][0], p[i + 1][1] - p[i][1]);
    float left = total * clamp01(part);
    if (part <= 0) return;
    for (int i = 0; i + 1 < n && left > 0; i++) {
        float ax = cx + p[i][0] * h, ay = cy + p[i][1] * h;
        float dx = (p[i + 1][0] - p[i][0]) * h, dy = (p[i + 1][1] - p[i][1]) * h;
        float len = hypotf(dx, dy), use = left * h < len ? left * h / len : 1;
        left -= len / h;
        dx *= use;
        dy *= use;
        float d2 = dx * dx + dy * dy + 1e-6f;
        int x1 = (int)floorf(fminf(ax, ax + dx) - half), x2 = (int)ceilf(fmaxf(ax, ax + dx) + half);
        int y1 = (int)floorf(fminf(ay, ay + dy) - half), y2 = (int)ceilf(fmaxf(ay, ay + dy) + half);
        for (int x = x1 < 0 ? 0 : x1; x <= x2 && x < W; x++) {
            for (int y = y1 < 0 ? 0 : y1; y <= y2 && y < H; y++) {
                float u = clamp01(((x - ax) * dx + (y - ay) * dy) / d2);
                float ex = x - ax - u * dx, ey = y - ay - u * dy;
                if (ex * ex + ey * ey <= half * half) s_c[x] |= 1u << y;
            }
        }
    }
}

static void draw_boot(uint32_t t)
{
    static const float a[][2] = {{-0.46f, 0.5f}, {0, -0.5f}, {0.46f, 0.5f}};
    static const float i_[][2] = {{0, 0.5f}, {0, -0.5f}};
    static const float leg[][2] = {{0.36f, 0.08f}, {0.68f, 0.5f}};
    static float r[17][2];     // stem, top, bowl and back to the stem
    if (r[1][1] == 0) {
        r[0][1] = 0.5f;
        r[1][1] = -0.5f;
        for (int k = 0; k <= 12; k++) {
            r[2 + k][0] = 0.37f + 0.29f * sinf(k * (float)M_PI / 12);
            r[2 + k][1] = -0.21f - 0.29f * cosf(k * (float)M_PI / 12);
        }
        r[15][1] = 0.08f;
    }
    const float h = 25, cx = 63.5f, cy = 15.5f, half = 1.75f;
    const float ax = 0.33f + 0.62f * 1.5f + 0.46f, rx = 0.33f + 0.31f;
    float at[4];
    for (int i = 0; i < 4; i++) at[i] = ease(((float)t - 100 - 170 * i) / 620);
    stroke(a, 3, cx - ax * h, cy, h, half, at[0]);
    stroke(r, 16, cx - rx * h, cy, h, half, at[1] * 1.25f);
    stroke(leg, 2, cx - rx * h, cy, h, half, at[1] * 5 - 4);
    stroke(i_, 2, cx + rx * h, cy, h, half, at[2]);
    stroke(a, 3, cx + ax * h, cy, h, half, at[3]);

    // A gleam runs over the finished letters.
    if (t > 1250 && t < 1850) {
        int x0 = (int)((t - 1250) * 0.26f) - 14;
        for (int y = 0; y < H; y++) {
            for (int k = 0; k < 5; k++) {
                int x = x0 + k + (H - 1 - y) / 2;
                if (x >= 0 && x < W) s_c[x] &= ~(1u << y);
            }
        }
    }
}

// ---- parts of the screens ----------------------------------------------------

static void draw_bars(const float *v, int n, int join, int x, int bottom, int h)
{
    for (int i = 0; i < n; i++) {
        float m = 0;
        for (int k = 0; k < join; k++) m = fmaxf(m, v[i * join + k]);
        int up = 1 + (int)(m * (h - 1) + 0.5f);   // at rest a dotted line
        rect(x + 4 * i, bottom - up + 1, 3, up);
    }
}

static void draw_pause(int cx, int cy, int h)
{
    int w = h / 3;
    rect(cx - w - 1, cy - h / 2, w, h);
    rect(cx + 2, cy - h / 2, w, h);
}

static void draw_wifi(int x, int bottom, int rssi)
{
    int level = rssi > -55 ? 4 : rssi > -65 ? 3 : rssi > -75 ? 2 : 1;
    for (int i = 0; i < 4; i++) {
        int h = i < level ? 3 + 2 * i : 1;
        rect(x + 4 * i, bottom - h + 1, 3, h);
    }
}

static void draw_speaker(int x, int cy, int waves, bool muted)
{
    rect(x, cy - 3, 4, 7);
    for (int i = 0; i < 6; i++) rect(x + 4 + i, cy - 3 - i, 1, 7 + 2 * i);
    if (muted) {
        for (int i = 0; i < 8; i++) {
            rect(x + 13 + i, cy - 4 + i, 2, 1);
            rect(x + 13 + i, cy + 3 - i, 2, 1);
        }
        return;
    }
    for (int w = 0; w < waves; w++) {   // arcs around a point inside the cone
        float r = 7 + 4 * w;
        for (int i = 0; i <= r + 1; i++) {
            for (int y = -i; y <= i; y++) {
                if (abs(y) <= 0.8f * i && fabsf(sqrtf(i * i + y * y) - r) < 0.75f) rect(x + 6 + i, cy + y, 1, 1);
            }
        }
    }
}

// ---- screens -------------------------------------------------------------------

typedef enum { BOOT, HOME, SETUP, TRACK, SOURCE, VOLUME, ACTION, UPDATE } page_t;

static bool draw_home(const screen_state_t *s, uint32_t t)
{
    bool moves = running_text(&BOLD, 12, 0, 108, s->name, t);
    if (s->ip[0]) {
        draw_wifi(113, 11, s->rssi);
        text(&SMALL, 0, 28, 0, W, s->ip);
    } else {
        text(&SMALL, 0, 28, 0, W, "Connecting to Wi-Fi");
        int dot = t / 300 % 4;
        for (int i = 0; i < dot; i++) rect(112 + 5 * i, 25, 2, 2);
        moves = true;
    }
    return moves;
}

static bool draw_setup(const screen_state_t *s, uint32_t t)
{
    text(&BOLD, 0, 12, 0, W, "Wi-Fi setup");
    int w = text(&SMALL, 0, 28, 0, W, "Join ");
    return running_text(&SMALL, 28, w, W, s->setup_ap, t);
}

static bool draw_track(const screen_state_t *s, uint32_t t)
{
    bool moves = running_text(&BOLD, 12, 0, W, s->title, t);
    bool line = s->dur_ms > 0;
    int bottom = line ? 26 : 31;
    const char *below = readable(s->artist) ? s->artist : s->source;
    moves |= running_text(&SMALL, line ? 25 : 28, 0, 95, below, t);
    if (s->paused) draw_pause(114, line ? 21 : 24, line ? 11 : 13);
    else draw_bars(s->bars, 7, 2, 101, bottom, line ? 11 : 15);
    if (line) {
        uint32_t pos = s->pos_ms < s->dur_ms ? s->pos_ms : s->dur_ms;
        int done = (int)((uint64_t)pos * W / s->dur_ms);
        for (int x = done + 2; x < W; x += 4) rect(x, 30, 1, 1);
        rect(0, 29, done, 3);
    }
    return moves || s->playing;
}

static bool draw_source(const screen_state_t *s, uint32_t t)
{
    text(&BOLD, 0, 12, 0, 62, s->source);
    bool moves = running_text(&SMALL, 28, 0, 60, s->detail, t);
    if (s->paused) draw_pause(96, 16, 18);
    else draw_bars(s->bars, SPECTRUM_BARS, 1, 65, 31, 31);
    return moves || s->playing;
}

static bool draw_volume(const screen_state_t *s, float shown)
{
    draw_speaker(2, 10, s->volume > 60 ? 3 : s->volume > 25 ? 2 : s->volume > 0 ? 1 : 0, s->muted);
    if (s->muted) {
        text(&BOLD, 128 - width(&BOLD, "Muted"), 15, 0, W, "Muted");
    } else {
        char n[8];
        snprintf(n, sizeof(n), "%d", (int)(shown + 0.5f));
        text(&BIG, 127 - width(&BIG, n), 20, 0, W, n);
    }
    frame(0, 24, W, 8);
    int full = (int)(shown * (W - 4) / 100 + 0.5f);
    if (s->muted) for (int x = 2; x < 2 + full; x += 3) rect(x, 26, 1, 4);
    else rect(2, 26, full, 4);
    return fabsf(shown - s->volume) > 0.3f;
}

static bool draw_update(const screen_state_t *s, float shown)
{
    const bool loaded = s->update_percent >= 100;
    text(&BOLD, 0, 14, 0, W, loaded ? "Restarting" : "Updating");
    if (!loaded) {
        char n[8];
        snprintf(n, sizeof(n), "%d%%", (int)(shown + 0.5f));
        text(&BOLD, W - 1 - width(&BOLD, n), 14, 0, W, n);
    }
    frame(0, 24, W, 8);
    rect(2, 26, (int)(shown * (W - 4) / 100 + 0.5f), 4);
    return fabsf(shown - s->update_percent) > 0.3f;
}

static void triangle(int x, int cy, int h, int dir)   // dir 1: points to the right
{
    int w = h / 2 + 1;
    for (int i = 0; i < w; i++) {
        int k = dir > 0 ? i : w - 1 - i, half = (h / 2) * (w - 1 - k) / (w - 1);
        rect(x + i, cy - half, 1, 2 * half + 1);
    }
}

static void draw_action(screen_action_t a, uint32_t t)
{
    static const char *const words[] = {"", "Play", "Pause", "Next", "Previous", "Not available"};
    const int h = 20, w = h / 2 + 1, cy = 16;
    int text_w = width(&BOLD, words[a]), icon = a == SCREEN_NEXT || a == SCREEN_PREVIOUS ? 2 * w + 3 : a == SCREEN_UNAVAILABLE ? 0 : w + 2;
    int x = (W - icon - (icon ? 9 : 0) - text_w) / 2;
    int push = (int)((1 - ease_out(t / 350.0f)) * 9);      // next and previous arrive with some swing
    switch (a) {
    case SCREEN_PLAY: triangle(x + 1, cy, h, 1); break;
    case SCREEN_PAUSE: draw_pause(x + w / 2 + 1, cy, h - 4); break;
    case SCREEN_NEXT:
        triangle(x - push, cy, h, 1);
        triangle(x + w - push, cy, h, 1);
        rect(x + 2 * w + 1 - push, cy - h / 2, 2, h + 1);
        break;
    case SCREEN_PREVIOUS:
        rect(x + push, cy - h / 2, 2, h + 1);
        triangle(x + 3 + push, cy, h, -1);
        triangle(x + 3 + w + push, cy, h, -1);
        break;
    default: break;
    }
    text(&BOLD, x + icon + (icon ? 9 : 0), 21, 0, W, words[a]);
}

static uint32_t hash(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

void screen_render(const screen_state_t *s, uint32_t now, screen_out_t *out)
{
    static struct {
        bool started, awake, quiet;
        page_t page;
        uint32_t key;                       // what is on the page: a new title slides in like a new page
        uint32_t since, slide, active, volume_at, action_at, lit_at, toggled, last, actions, volume_shows, wakes;
        int volume, brightness, slide_dir;
        bool muted, playing;
        float shown;                        // volume, gliding to its value
        float update;                       // the same for the progress of an update
        uint32_t old[W], now[W];            // picture before the change, latest picture
    } g;

    if (!g.started) {
        g.started = true;
        g.awake = !s->quiet;
        g.page = s->quiet ? HOME : BOOT;
        g.quiet = s->quiet;
        g.since = g.active = now;
        g.slide = g.toggled = now - 10000;
        g.volume_at = g.action_at = g.lit_at = now - 100000;
        g.actions = s->actions;
        g.volume_shows = s->volume_shows;
        g.wakes = s->wakes;
        g.brightness = s->brightness;
        g.last = now;
        g.volume = s->volume;
        g.muted = s->muted;
        g.shown = s->volume;
    }
    float dt = (now - g.last) / 1000.0f;
    g.last = now;

    bool booting = g.page == BOOT && now - g.since < BOOT_MS;
    if (s->wakes != g.wakes) {
        g.wakes = s->wakes;
        g.lit_at = g.active = now;
    }
    if (s->actions != g.actions) {
        g.actions = s->actions;
        if (!booting) g.action_at = g.active = now;
        g.volume_at = now - 100000;
    }
    if (s->volume != g.volume || s->muted != g.muted || s->volume_shows != g.volume_shows) {
        g.volume_shows = s->volume_shows;
        g.action_at = now - 100000;
        g.volume = s->volume;
        g.muted = s->muted;
        if (!booting) g.volume_at = g.active = now;
    }
    if (s->brightness != g.brightness) {
        g.brightness = s->brightness;
        g.lit_at = g.active = now;
    }
    if (g.active == now && now != g.since) g.quiet = false;   // somebody is there
    if (s->playing || s->playing != g.playing) {
        g.active = now;
        g.quiet = false;
    }
    g.playing = s->playing;

    if (s->updating) {
        g.active = now;
        g.quiet = false;
        g.update += (s->update_percent - g.update) * clamp01(dt * 5);
    } else {
        g.update = 0;
    }

    // Which screen
    page_t page = HOME;
    uint32_t key = 0;
    if (booting) {
        page = BOOT;
    } else if (s->updating) {
        page = UPDATE;
    } else if (now - g.volume_at < VOLUME_MS) {
        page = VOLUME;
    } else if (now - g.action_at < ACTION_MS) {
        page = ACTION;
        key = s->actions;
    } else if (s->source[0] && (s->playing || s->paused)) {
        page = readable(s->title) ? TRACK : SOURCE;
        key = hash(page == TRACK ? s->title : s->source);
    } else if (s->setup_ap[0]) {
        page = SETUP;
    } else {
        key = hash(s->ip);
    }
    if (page != g.page || key != g.key) {
        g.slide_dir = page == VOLUME ? -1 : 1;
        if (page == ACTION && s->action == SCREEN_PREVIOUS) g.slide_dir = -1;
        if (g.page == VOLUME) g.slide_dir = 1;
        else g.active = now;
        memcpy(g.old, g.now, sizeof(g.old));
        g.page = page;
        g.key = key;
        g.slide = g.since = now;
        if (page == VOLUME && !g.awake) g.shown = s->volume;
    }
    g.shown += (s->volume - g.shown) * clamp01(dt * 14);

    // On or off
    bool awake = !g.quiet && now - g.active < (page == SETUP ? SETUP_OFF_MS : OFF_MS);
    if (awake != g.awake) {
        g.awake = awake;
        g.toggled = now;
        if (awake) g.slide = now - 10000;   // it opens, that is movement enough
    }
    uint32_t toggling = now - g.toggled;
    out->on = g.awake || toggling < CLOSE_MS;
    bool dim = now - g.since >= DIM_MS && now - g.lit_at >= LIT_MS && page != VOLUME && page != ACTION && page != UPDATE;
    int contrast = s->brightness * s->brightness * 255 / 10000;   // squared: even steps for the eye
    out->contrast = dim ? contrast / 5 : contrast;
    out->moving = false;
    memset(out->col, 0, sizeof(out->col));
    if (!out->on) return;

    s_c = out->col;
    uint32_t t = now - g.since;
    bool moving = true;
    switch (page) {
    case BOOT:   draw_boot(t); break;
    case HOME:   moving = draw_home(s, t); break;
    case SETUP:  moving = draw_setup(s, t); break;
    case TRACK:  moving = draw_track(s, t); break;
    case SOURCE: moving = draw_source(s, t); break;
    case VOLUME: moving = draw_volume(s, g.shown); break;
    case ACTION: draw_action(s->action, t); break;
    case UPDATE: moving = draw_update(s, g.update); break;
    }

    if (now - g.slide < SLIDE_MS) {
        int up = (int)(ease_out((float)(now - g.slide) / SLIDE_MS) * H + 0.5f);
        for (int x = 0; x < W && up < H; x++) {
            uint32_t in = out->col[x], old = g.old[x];
            if (up == 0) out->col[x] = old;
            else out->col[x] = g.slide_dir > 0 ? old >> up | in << (H - up) : old << up | in >> (H - up);
        }
        moving = true;
    }
    memcpy(g.now, out->col, sizeof(g.now));

    // Closes to a line, then to a point; opens the other way round.
    if (toggling < CLOSE_MS) {
        float v = (float)toggling / CLOSE_MS;
        if (g.awake) v = 1 - v;
        int half_h = (int)((1 - ease(v / 0.6f)) * H / 2), half_w = (int)((1 - ease((v - 0.6f) / 0.4f)) * W / 2);
        uint32_t window = rows(H / 2 - half_h, 2 * half_h);
        for (int x = 0; x < W; x++) {
            bool inside = x >= W / 2 - half_w && x < W / 2 + half_w;
            out->col[x] = !inside ? 0 : half_h > 0 ? (out->col[x] & window) | rows(H / 2 - half_h, 1) | rows(H / 2 + half_h - 1, 1) : rows(H / 2, 1);
        }
        moving = true;
    }
    out->moving = moving;
}
