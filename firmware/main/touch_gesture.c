#include "touch_gesture.h"

#include <math.h>
#include <string.h>

#define ON          1.0f       // strength that starts a touch
#define OFF         0.6f       // and ends it, for OFF_SAMPLES samples in a row
#define OFF_SAMPLES 2
#define ON_SAMPLES  3          // interference is shorter
#define HOLD_MS     450        // longer than this is no tap or swipe any more, but a slide
#define TAP_MM      5.0f       // a tap may roll this far
#define SWIPE_X_MM  8.0f
#define SWIPE_Y_MM  5.0f       // the cross is less high than wide
#define PALM_PADS   5          // so many at once: a hand, not a finger
#define PALM_LEVEL  0.7f       // of the strongest pad

static const float PAD_X[TOUCH_PADS] = {-16.5f, -5.5f, 5.5f, 16.5f, 0, 0};
static const float PAD_Y[TOUCH_PADS] = {0, 0, 0, 0, 9.8f, -9.8f};

static void restart(gesture_state_t *g)
{
    memset(g, 0, sizeof(*g));
}

gesture_t gesture_feed(gesture_state_t *g, const float s[TOUCH_PADS], uint32_t now, float *mm)
{
    float best = 0, sum = 0, x = 0, y = 0;
    for (int i = 0; i < TOUCH_PADS; i++) {
        if (s[i] > best) best = s[i];
    }
    int many = 0;
    for (int i = 0; i < TOUCH_PADS; i++) {
        float w = s[i] - 0.15f * best;   // faint neighbours only add noise
        if (s[i] > 1 && s[i] > PALM_LEVEL * best) many++;
        if (w <= 0) continue;
        sum += w;
        x += w * PAD_X[i];
        y += w * PAD_Y[i];
    }
    if (mm) *mm = 0;

    if (!g->down) {
        if (best < ON || sum <= 0) {
            g->on = 0;
            return GESTURE_NONE;
        }
        if (++g->on == 1) {          // where it began, in case it turns out to be a finger
            g->x0 = x / sum;
            g->y0 = y / sum;
            g->since = now;
        }
        if (g->on < ON_SAMPLES) return GESTURE_NONE;
        g->down = true;
        g->off = 0;
        g->x = x / sum;
        g->y = y / sum;
        g->far = hypotf(g->x - g->x0, g->y - g->y0);
        g->best = best;
        return GESTURE_NONE;
    }

    if (many >= PALM_PADS) g->ignore = true;

    if (best < OFF || sum <= 0) {
        if (++g->off < OFF_SAMPLES) return GESTURE_NONE;
        gesture_state_t end = *g;
        restart(g);
        if (end.ignore || end.holding) return GESTURE_NONE;
        float dx = end.x - end.x0, dy = end.y - end.y0;
        // Sideways and up/down are compared by how much of the cross they covered.
        bool sideways = fabsf(dx) / SWIPE_X_MM >= fabsf(dy) / SWIPE_Y_MM;
        if (sideways && fabsf(dx) >= SWIPE_X_MM) return dx > 0 ? GESTURE_RIGHT : GESTURE_LEFT;
        if (!sideways && fabsf(dy) >= SWIPE_Y_MM) return dy > 0 ? GESTURE_UP : GESTURE_DOWN;
        return end.far < TAP_MM ? GESTURE_TAP : GESTURE_NONE;
    }
    g->off = 0;
    if (best > g->best) g->best = best;

    // While the finger lands or lifts, its position is unreliable: only a firm touch counts.
    if (best > 0.4f * g->best) {
        float nx = x / sum, ny = y / sum;
        g->x += (nx - g->x) * 0.6f;
        g->y += (ny - g->y) * 0.6f;
        float far = hypotf(g->x - g->x0, g->y - g->y0);
        if (far > g->far) g->far = far;
    }
    if (g->ignore) return GESTURE_NONE;

    if (!g->holding) {
        if (now - g->since < HOLD_MS) return GESTURE_NONE;
        g->holding = true;
        g->x0 = g->x;
        g->y0 = g->y;
        return GESTURE_HOLD;
    }
    // Slide: every full millimetre along the stronger direction.
    float dx = g->x - g->x0, dy = g->y - g->y0, d = fabsf(dx) >= fabsf(dy) ? dx : dy;
    if (fabsf(d) < 1) return GESTURE_NONE;
    g->x0 = g->x;
    g->y0 = g->y;
    if (mm) *mm = d;
    return GESTURE_SLIDE;
}

const char *gesture_name(gesture_t g)
{
    static const char *const names[] = {"", "tap", "left", "right", "up", "down", "hold", "slide"};
    return names[g];
}

// ---- one pad --------------------------------------------------------------------

#define SETTLE 50              // samples until the resting level is known
#define LOW_MS 300
#define STUCK_MS 20000         // touched for this long: something lies there, take it as normal

float pad_threshold(const pad_t *p, float min_change)
{
    float t = p->base * min_change;
    return fmaxf(t, 8 * p->noise);
}

void pad_add(pad_t *p, float raw)
{
    p->history[p->next++ % PAD_HISTORY] = raw;
}

void pad_relearn(pad_t *p)
{
    p->settled = p->next = 0;
}

// Middle of the latest readings: the mean of the central third.
static float middle(const pad_t *p)
{
    float v[PAD_HISTORY];
    for (int i = 0; i < PAD_HISTORY; i++) {
        float x = p->history[i];
        int k = i;
        for (; k > 0 && v[k - 1] > x; k--) v[k] = v[k - 1];
        v[k] = x;
    }
    float sum = 0;
    const int from = PAD_HISTORY / 3, n = PAD_HISTORY - 2 * from;
    for (int i = 0; i < n; i++) sum += v[from + i];
    return sum / n;
}

float pad_feed(pad_t *p, float min_change, bool touched, uint32_t now)
{
    if (p->next < PAD_HISTORY) return 0;
    if (p->next > 1000 * PAD_HISTORY) p->next -= 900 * PAD_HISTORY;
    float raw = middle(p);
    if (p->settled < SETTLE) {
        p->base = p->settled ? p->base + (raw - p->base) / (p->settled + 1) : raw;
        p->value = raw;
        if (p->settled > 10) p->noise += (fabsf(raw - p->base) * 1.25f - p->noise) / 20;
        p->settled++;
        p->high_since = p->low_since = now;
        return 0;
    }
    p->value = raw;
    float d = p->value - p->base, t = pad_threshold(p, min_change), s = d / t;
    if (s < 0.6f) p->high_since = now;
    if (s > -0.3f) p->low_since = now;
    if (now - p->high_since > STUCK_MS) {
        p->settled = 0;
        return 0;
    }
    // A touch only raises the reading. Below the resting level for a while: that has moved, e.g. because the audio clocks started.
    if (now - p->low_since > LOW_MS) p->base += d * 0.05f;
    else if (!touched && fabsf(s) < 0.6f) p->base += d * 0.01f;
    if (touched) p->touched_at = now;
    // Not right after a touch: more will follow, and the finger coming near is no noise.
    if (now - p->touched_at > 1000 && s < 1) p->noise += (fminf(fabsf(d), 0.6f * t) * 1.25f - p->noise) * 0.01f;
    return s < 0 ? 0 : s;
}
