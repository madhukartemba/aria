#include "live_core.h"

#include <string.h>

#define SECOND    (LIVE_RATE / LIVE_BLOCK)   // blocks
#define SPARE     LIVE_MS(1)
#define JUMP      LIVE_MS(12)      // more than this too much: leave some out instead of running faster
#define GIVE_UP   LIVE_MS(200)     // nothing for this long: start over
#define BLEND     96
#define FADE      LIVE_MS(60)      // repeating the same wave for longer sounds like a machine
#define STEP      64
#define ALIGN     480              // frames that may be skipped more or less, for a place where the waves fit

static void find_margin(live_core_t *l)
{
    int worst = 0, second = 0;
    for (int i = 0; i < LIVE_SECONDS; i++) {
        int s = l->spread[i];
        if (s > worst) {
            second = worst;
            worst = s;
        } else if (s > second) {
            second = s;
        }
    }
    l->margin = second > LIVE_SPREAD_MAX ? LIVE_SPREAD_MAX : second;
}

static void new_second(live_core_t *l)
{
    l->time = 0;
    l->sum = l->levels = 0;
    l->low = INT32_MAX;
    l->blocks = 0;
}

void live_core_init(live_core_t *l, int16_t *ring, uint8_t *have)
{
    memset(l, 0, sizeof(*l));
    l->ring = ring;
    l->have = have;
    for (int i = 0; i < 2; i++) l->spread[i] = LIVE_MS(15);   // to begin with
    live_core_reset(l);
}

static void start_over(live_core_t *l)
{
    l->running = l->started = false;
    l->held = l->hidden = l->blend = l->skip = l->period = l->step_left = 0;
    l->ppm = 0;
    memset(l->past, 0, sizeof(l->past));
    memset(l->have, 0, LIVE_RING);
    find_margin(l);
    new_second(l);
}

void live_core_reset(live_core_t *l)
{
    l->gaps = l->lost = l->late = l->skips = 0;
    l->level = 0;
    start_over(l);
}

void live_core_put(live_core_t *l, uint32_t frame, const int16_t *pcm, int frames)
{
    if (frames <= 0 || frames > LIVE_RING / 4) return;
    int32_t ahead = (int32_t)(frame - l->end);
    // The sender has started over, or was away for longer than there is room.
    if (l->started && (ahead > LIVE_RING / 4 || ahead < -LIVE_RING / 2 || (int32_t)(frame + frames - l->read) > LIVE_RING)) start_over(l);
    if (!l->started) {
        l->started = true;
        l->read = l->end = frame;
    }
    for (int i = 0; i < frames; i++, frame++) {
        if ((int32_t)(frame - l->read) < 0) {
            l->late++;
            continue;
        }
        memcpy(l->ring + 2 * (frame % LIVE_RING), pcm + 2 * i, 4);
        l->have[frame % LIVE_RING] = 1;
    }
    if ((int32_t)(frame - l->end) > 0) l->end = frame;
}

static int16_t mono(const int16_t *f)
{
    return (f[0] + f[1]) >> 5;     // 12 bits, so that the sums below fit
}

// How well two stretches of a block fit: their product, compared to the energy of the second.
static float fit(const int16_t *a, const int16_t *b)
{
    int32_t product = 0, energy = 0;
    for (int i = 0; i < LIVE_BLOCK; i += 5) {
        product += a[i] * b[i];
        energy += b[i] * b[i];
    }
    return product <= 0 ? 0 : (float)product * (float)product / ((float)energy + 1);
}

// The offset in b, up to `most`, at which it fits a best; the first one of equals.
static int best_offset(const int16_t *a, const int16_t *b, int most)
{
    int best = 0;
    float best_fit = fit(a, b) * 1.02f;
    for (int at = 4; at <= most; at += 4) {
        float f = fit(a, b + at);
        if (f > best_fit) {
            best_fit = f * 1.02f;
            best = at;
        }
    }
    const int middle = best;
    best_fit = fit(a, b + best);
    for (int at = middle > 3 ? middle - 3 : 0; at <= middle + 3 && at <= most; at++) {
        float f = fit(a, b + at);
        if (f > best_fit) {
            best_fit = f;
            best = at;
        }
    }
    return best;
}

static int16_t s_a[LIVE_BLOCK], s_b[LIVE_BLOCK + LIVE_PERIOD_MAX];   // too much for the audio task's stack

// The period of what was played last, for repeating it. Backwards in time, so that short ones come first.
static int find_period(const live_core_t *l)
{
    int at = l->past_at;
    for (int i = 0; i < LIVE_BLOCK + LIVE_PERIOD_MAX; i++) {
        at = at ? at - 1 : LIVE_PAST - 1;
        s_b[i] = mono(l->past[at]);
    }
    return LIVE_PERIOD_MIN + best_offset(s_b, s_b + LIVE_PERIOD_MIN, LIVE_PERIOD_MAX - LIVE_PERIOD_MIN);
}

static void begin_cover(live_core_t *l)
{
    if (l->hidden) return;        // on the way back from the last gap: that one goes on
    l->period = find_period(l);
    for (int i = 0; i < l->period; i++) {
        memcpy(l->cover[i], l->past[(l->past_at + 2 * LIVE_PAST - l->period + i) % LIVE_PAST], 4);
    }
    // Its end leads over to its start.
    for (int i = 0; i < 32; i++) {
        const int16_t *before = l->past[(l->past_at + 2 * LIVE_PAST - l->period - 32 + i) % LIVE_PAST];
        int16_t *end = l->cover[l->period - 32 + i];
        for (int c = 0; c < 2; c++) end[c] += (before[c] - end[c]) * (i + 1) / 32;
    }
}

// The gap goes on with the last wave, again and again, and fades.
static void cover(live_core_t *l, int32_t out[2])
{
    for (int c = 0; c < 2; c++) {
        out[c] = l->hidden < FADE && l->period ? l->cover[l->hidden % l->period][c] * (FADE - l->hidden) / FADE : 0;
        out[c] += l->step[c] * l->step_left / STEP;
    }
    if (l->step_left) l->step_left--;
}

static int32_t limit(int32_t v)
{
    return v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : v;
}

// How much to leave out, close to `want`, so that the waves fit.
static int find_skip(const live_core_t *l, int want)
{
    const int from = want > ALIGN ? want - ALIGN : 0;
    for (int i = 0; i < LIVE_BLOCK; i++) s_a[i] = mono(l->ring + 2 * ((l->read + i) % LIVE_RING));
    for (int i = 0; i < LIVE_BLOCK + want - from; i++) s_b[i] = mono(l->ring + 2 * ((l->read + from + i) % LIVE_RING));
    return from + best_offset(s_a, s_b, want - from);
}

static void second_end(live_core_t *l)
{
    l->spread[l->spread_at] = (int)(l->sum / l->blocks) - l->low;
    l->spread_at = (l->spread_at + 1) % LIVE_SECONDS;
    find_margin(l);
    // On average there should be a block, and enough for the worst moment.
    int extra = (int)(l->levels / l->blocks) - LIVE_BLOCK - l->margin - SPARE;
    if (extra > JUMP) {
        l->skip = extra;
        extra = 0;
    }
    float want = extra * 5.0f;    // 1 ms too much: 240 ppm
    if (want > LIVE_PPM_MAX) want = LIVE_PPM_MAX;
    if (want < -LIVE_PPM_MAX) want = -LIVE_PPM_MAX;
    l->ppm += (want - l->ppm) * 0.7f;
    new_second(l);
}

bool live_core_get(live_core_t *l, int32_t *out)
{
    if (!l->started) return false;
    int there = (int32_t)(l->end - l->read);
    if (!l->running) {
        const int enough = l->margin + LIVE_BLOCK + SPARE;
        if (there < enough) return false;
        for (int n = there - enough; n > 0; n--) l->have[l->read++ % LIVE_RING] = 0;
        there = enough;
        l->running = true;
        l->hidden = FADE;         // comes up from silence
        l->blend = BLEND;
        l->level = there;
        new_second(l);
    }
    l->level += (there - l->level) / 64;
    // How far the sender is, on the output's clock: neither gaps nor skips count in it.
    static const uint32_t HALF = 1u << 30;
    if (!l->blocks) l->time = l->end - HALF;
    int arrived = (int32_t)(l->end - HALF - l->time);
    l->time += LIVE_BLOCK;
    l->sum += arrived;
    l->levels += there;
    if (arrived < l->low) l->low = arrived;
    l->blocks++;

    int skip = 0;
    if (l->skip && there >= l->skip + LIVE_BLOCK && !l->hidden) skip = find_skip(l, l->skip);
    for (int i = 0; i < LIVE_BLOCK; i++) {
        int32_t v[2] = {0, 0};
        const uint32_t at = l->read % LIVE_RING;
        const bool none = l->read == l->end, ok = !none && l->have[at];
        if (ok) {
            for (int c = 0; c < 2; c++) v[c] = l->ring[2 * at + c];
            if (skip && l->have[(l->read + skip) % LIVE_RING]) {   // over to the later sound
                for (int c = 0; c < 2; c++) {
                    v[c] += (l->ring[2 * ((l->read + skip) % LIVE_RING) + c] - v[c]) * i / LIVE_BLOCK;
                }
            }
            if (l->held) {
                l->gaps++;
                l->held = 0;
            }
            if (l->hidden) {
                if (!l->blend) l->blend = BLEND;
                int32_t old[2];
                cover(l, old);
                for (int c = 0; c < 2; c++) v[c] += (old[c] - v[c]) * l->blend / BLEND;
                l->hidden = --l->blend ? l->hidden + 1 : 0;
            }
        } else {
            if (!l->hidden || l->blend) {   // the sound has just stopped
                begin_cover(l);
                l->step_left = l->blend = 0;
                cover(l, v);
                for (int c = 0; c < 2; c++) l->step[c] = l->past[(l->past_at + LIVE_PAST - 1) % LIVE_PAST][c] - v[c];
                l->step_left = STEP;
            }
            cover(l, v);
            l->hidden++;
            if (none) l->held++;  // wait for it, which makes the delay longer
            else l->lost++;
        }
        if (!none) {
            l->have[at] = 0;
            l->read++;
        }
        for (int c = 0; c < 2; c++) {
            v[c] = limit(v[c]);
            l->past[l->past_at][c] = v[c];
            out[2 * i + c] = (int32_t)((uint32_t)v[c] << 16);
        }
        l->past_at = (l->past_at + 1) % LIVE_PAST;
    }
    if (skip) {
        for (int n = skip; n > 0; n--) l->have[l->read++ % LIVE_RING] = 0;
        l->skips++;
        l->skip = 0;
    }
    if (l->held > GIVE_UP) {
        l->gaps++;
        start_over(l);
    } else if (l->blocks >= SECOND && !l->held) {
        second_end(l);
    }
    return true;
}
