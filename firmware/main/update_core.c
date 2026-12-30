#include "update_core.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IDLE_S      (30 * 60)         // at an hour at which it is usually quiet
#define IDLE_NEW_S  (2 * 3600)        // as long as the habits are not known
#define PATIENCE_S  (7 * 86400LL)     // then any half hour without sound will do
#define OTHERS_S    (3 * 86400LL)     // so long it waits for the others

void update_version(const char *s, int v[3])
{
    int n = 0;
    v[0] = v[1] = v[2] = 0;
    int a, b, c;
    if (sscanf(s, "%6d.%6d.%6d%n", &a, &b, &c, &n) == 3 && (!s[n] || s[n] == '-') && a >= 0 && b >= 0 && c >= 0) {
        v[0] = a, v[1] = b, v[2] = c;
    }
}

bool update_newer(const char *a, const char *b)
{
    int x[3], y[3];
    update_version(a, x);
    update_version(b, y);
    for (int i = 0; i < 3; i++) {
        if (x[i] != y[i]) return x[i] > y[i];
    }
    return false;
}

static bool hex(const char *s, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (!isxdigit((unsigned char)s[2 * i]) || !isxdigit((unsigned char)s[2 * i + 1]) || sscanf(s + 2 * i, "%2x", &v) != 1) return false;
        out[i] = (uint8_t)v;
    }
    return !isxdigit((unsigned char)s[2 * n]);
}

bool update_read(const char *text, const char *board, update_release_t *out)
{
    memset(out, 0, sizeof(*out));
    size_t changes = 0;
    bool first = true;
    for (const char *line = text; *line;) {
        const char *end = strchr(line, '\n');
        if (!end) return false;   // cut off
        const size_t len = end - line;
        char s[256];
        if (len >= sizeof(s)) return false;
        memcpy(s, line, len);
        s[len] = '\0';
        if (first) {
            if (strcmp(s, "aria-firmware 1")) return false;
            first = false;
        } else if (!strncmp(s, "version ", 8)) {
            int v[3];
            update_version(s + 8, v);
            if (strlen(s + 8) >= sizeof(out->version) || strchr(s + 8, '-') || !(v[0] || v[1] || v[2])) return false;
            strcpy(out->version, s + 8);
        } else if (!strncmp(s, "image ", 6)) {
            char name[24], sum[80];
            unsigned long size;
            if (sscanf(s, "image %23s %lu %79s", name, &size, sum) != 3) return false;
            if (!strcmp(name, board)) {
                if (!size || size > 0x600000 || !hex(sum, out->sha256, 32)) return false;
                out->size = (uint32_t)size;
            }
        } else if (!strncmp(s, "- ", 2)) {
            if (changes + len < sizeof(out->changes)) {
                changes += snprintf(out->changes + changes, sizeof(out->changes) - changes, "%s%s", changes ? "\n" : "", s + 2);
            }
        } else if (!strncmp(s, "sig ", 4)) {
            out->signed_len = line - text;
            return hex(s + 4, out->sig, 64) && out->version[0] && out->size;   // nothing after it counts
        }
        line = end + 1;
    }
    return false;
}

int64_t update_date(const char *s)
{
    static const char MONTHS[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4];
    int d, y, h, m, sec;
    const char *comma = strchr(s, ',');
    if (!comma || sscanf(comma + 1, " %2d %3s %4d %2d:%2d:%2d", &d, mon, &y, &h, &m, &sec) != 6) return 0;
    const char *at = strstr(MONTHS, mon);
    if (strlen(mon) != 3 || !at || (at - MONTHS) % 3 || y < 2026 || d < 1 || d > 31 || h < 0 || h > 23) return 0;
    int mo = (int)(at - MONTHS) / 3 + 1;
    // Days since 1970 with years that start in March
    int yy = mo > 2 ? y : y - 1, mm = mo > 2 ? mo - 3 : mo + 9;
    int64_t days = 365LL * yy + yy / 4 - yy / 100 + yy / 400 + (153 * mm + 2) / 5 + d - 1 - 719468;
    return days * 86400 + h * 3600 + m * 60 + sec;
}

void update_habit(update_habits_t *h, int hour, bool played)
{
    int u = h->use[hour], to = played ? 255 : 0, step = (to - u) / 6;
    if (!step && to != u) step = to > u ? 1 : -1;
    h->use[hour] = (uint8_t)(u + step);
    if (hour == 0 && h->days < 255) h->days++;
}

// It takes a minute, but the hour after it counts as well: somebody may start early.
static int cost(const update_habits_t *h, int hour)
{
    return h->use[hour] + h->use[(hour + 1) % 24];
}

bool update_quiet_hour(const update_habits_t *h, int hour)
{
    int least = 511;
    for (int i = 0; i < 24; i++) {
        if (cost(h, i) < least) least = cost(h, i);
    }
    return cost(h, hour) <= least + 20;
}

bool update_good_moment(const update_here_t *u, const update_habits_t *h)
{
    if (!u->on || !u->newer || u->trial || u->fails >= UPDATE_FAILS || u->idle_s < IDLE_S) return false;
    if (u->known_s > PATIENCE_S) return true;
    if (u->hour < 0 || h->days < UPDATE_HABIT_DAYS) return u->idle_s >= IDLE_NEW_S;
    return update_quiet_hour(h, u->hour);
}

update_turn_t update_turn(const char *id, const char *version, int64_t known_s, const update_other_t *o, int n)
{
    update_turn_t t = UPDATE_GO;
    for (int i = 0; i < n; i++) {
        if (!strcmp(o[i].failed, version)) return UPDATE_WAIT_FAILED;
        if (known_s > OTHERS_S) continue;
        const bool before = o[i].on && update_newer(version, o[i].version) && strcmp(o[i].id, id) < 0;
        if (o[i].busy) t = UPDATE_WAIT_PLAYS;
        else if (t == UPDATE_GO && (o[i].running || o[i].trial || before)) t = UPDATE_WAIT_TURN;
    }
    return t;
}
