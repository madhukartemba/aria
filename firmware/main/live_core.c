#include "live_core.h"

#include <string.h>

#define WINDOW_BLOCKS 100              // 0.5 s
#define CLEAN_WINDOWS 8                // this many without a gap take 1 ms off the margin
#define JUMP          LIVE_MS(10)      // more than this too much: leave some out instead of running faster
#define GIVE_UP       LIVE_MS(200)     // nothing for this long: start over
#define BLEND         64

void live_core_reset(live_core_t *l, int16_t *ring, uint8_t *have)
{
    memset(l, 0, sizeof(*l));
    l->ring = ring;
    l->have = have;
    l->margin = LIVE_MS(6);
    memset(have, 0, LIVE_RING);
}

static void start_over(live_core_t *l)
{
    l->running = l->started = false;
    l->held = l->hidden = l->blend = l->skip = 0;
    l->ppm = 0;
    memset(l->past, 0, sizeof(l->past));
    memset(l->have, 0, LIVE_RING);
}

static void new_window(live_core_t *l)
{
    l->low = INT32_MAX;
    l->blocks = 0;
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
        new_window(l);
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

// The gap goes on with the last sound played backwards and fading: that has no step at the start.
static void cover(const live_core_t *l, int32_t out[2])
{
    int at = l->hidden < LIVE_PAST ? l->hidden : LIVE_PAST - 1;
    for (int c = 0; c < 2; c++) out[c] = l->hidden < LIVE_PAST ? l->cover[at][c] * (LIVE_PAST - l->hidden) / LIVE_PAST : 0;
}

static void begin_cover(live_core_t *l)
{
    if (l->hidden) return;        // on the way back from the last gap: that one goes on
    for (int i = 0; i < LIVE_PAST; i++) {
        memcpy(l->cover[i], l->past[(l->past_at + 2 * LIVE_PAST - 1 - i) % LIVE_PAST], 4);
    }
}

static void window_end(live_core_t *l)
{
    int extra = l->low - l->margin;
    if (++l->clean >= CLEAN_WINDOWS) {
        l->clean = 0;
        if (l->margin > LIVE_MARGIN_MIN) l->margin -= LIVE_MS(1);
        if (l->margin < LIVE_MARGIN_MIN) l->margin = LIVE_MARGIN_MIN;
    }
    if (extra > JUMP) {
        l->skip = extra;
        extra = 0;
    }
    float want = extra * 5.0f;    // 1 ms too much: 240 ppm
    if (want > LIVE_PPM_MAX) want = LIVE_PPM_MAX;
    if (want < -LIVE_PPM_MAX) want = -LIVE_PPM_MAX;
    l->ppm += (want - l->ppm) / 2;
    new_window(l);
}

bool live_core_get(live_core_t *l, int32_t *out)
{
    if (!l->started) return false;
    int there = (int32_t)(l->end - l->read);
    if (!l->running) {
        if (there < l->margin + LIVE_BLOCK) return false;
        for (int n = there - l->margin - LIVE_BLOCK; n > 0; n--) l->have[l->read++ % LIVE_RING] = 0;
        there = l->margin + LIVE_BLOCK;
        l->running = true;
        l->hidden = LIVE_PAST;    // comes up from silence
        l->blend = BLEND;
        l->level = there;
        new_window(l);
    }
    l->level += (there - l->level) / 64;
    if (there - LIVE_BLOCK < l->low) l->low = there - LIVE_BLOCK;

    const int skip = l->skip && there >= l->skip + LIVE_BLOCK && !l->hidden ? l->skip : 0;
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
            if (l->held) {        // it goes on: from now on, keep more
                int more = l->held + LIVE_MS(1);
                l->margin += more < LIVE_MS(5) ? more : LIVE_MS(5);
                if (l->margin > LIVE_MARGIN_MAX) l->margin = LIVE_MARGIN_MAX;
                l->gaps++;
                l->clean = 0;
                l->held = 0;
                new_window(l);
            }
            if (l->hidden) {
                if (!l->blend) l->blend = BLEND;
                int32_t old[2];
                cover(l, old);
                for (int c = 0; c < 2; c++) v[c] += (old[c] - v[c]) * l->blend / BLEND;
                l->hidden = --l->blend ? l->hidden + 1 : 0;
            }
        } else {
            begin_cover(l);
            l->blend = 0;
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
            l->past[l->past_at][c] = v[c];
            out[2 * i + c] = (int32_t)((uint32_t)v[c] << 16);
        }
        l->past_at = (l->past_at + 1) % LIVE_PAST;
    }
    if (skip) {
        for (int n = skip; n > 0; n--) l->have[l->read++ % LIVE_RING] = 0;
        l->skips++;
        l->skip = 0;
        new_window(l);
    }
    if (l->held > GIVE_UP) {
        l->gaps++;
        start_over(l);
    } else if (++l->blocks >= WINDOW_BLOCKS && !l->held) {
        window_end(l);
    }
    return true;
}
