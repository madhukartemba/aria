// PC test of who answers to aria.local: some speakers on a bad network, which come and go.
//   gcc -O2 -Wall -Wextra -fsanitize=address,undefined -I../main -o /tmp/home_test home_test.c ../main/home_core.c && /tmp/home_test
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "home_core.h"

#define S 1000000LL
#define N 6
static home_t h[N];
static bool on[N];
static int64_t now;
static double loss;
static int steps[4], changes, bad, sent;

static void start(int i)
{
    uint8_t flags = h[i].me.flags & (HELLO_BUSY | HELLO_PLAYS);
    int8_t rssi = h[i].me.rssi;
    h[i] = (home_t){0};
    snprintf(h[i].me.id, sizeof(h[i].me.id), "00000000000%d", i);
    snprintf(h[i].me.name, sizeof(h[i].me.name), "Speaker %d", i);
    h[i].me.flags = flags;
    h[i].me.rssi = rssi;
    home_joined(&h[i], now);
    for (int k = 0; k < N; k++) if (k != i && on[k]) home_found(&h[i], h[k].me.id, "?", k + 1, now);
    on[i] = true;
}

static void send(int i, int to, uint8_t flags)
{
    hello_t m;
    sent++;
    if (!on[to] || rand() / (RAND_MAX + 1.0) < loss) return;
    home_hello(&h[i], &m);
    m.flags |= flags;
    if (home_heard(&h[to], &m, sizeof(m), i + 1, now)) send(to, i, 0);
}

static void hello(int i)
{
    for (int p = 0; p < h[i].n; p++) send(i, h[i].peer[p].ip - 1, 0);
}

static void stop(int i, bool bye)
{
    if (bye) {
        h[i].me.flags = (h[i].me.flags & ~HELLO_HOLDS) | HELLO_BYE;
        hello(i);
        h[i].me.flags &= ~HELLO_BYE;
    }
    on[i] = false;
}

static int holders(int *who)
{
    int n = 0;
    for (int i = 0; i < N; i++) if (on[i] && (h[i].me.flags & HELLO_HOLDS)) n++, *who = i;
    return n;
}

// Returns the seconds until exactly one had the name, for good
static double run(double seconds)
{
    int64_t begin = now, end = now + (int64_t)(seconds * S), wrong = now;
    int who = -1;
    while (now < end) {
        now += S / 4 + rand() % 50000;
        for (int i = 0; i < N; i++) {
            if (!on[i]) continue;
            for (uint32_t ip; (ip = home_ask(&h[i], now));) send(i, ip - 1, HELLO_ASK);
            home_step_t s = home_step(&h[i], now);
            steps[s]++;
            changes += s == HOME_TAKE;
            if (s == HOME_TAKE || s == HOME_LEAVE) home_news(&h[i], now);
            for (uint32_t ip; (ip = home_tell(&h[i], now));) send(i, ip - 1, 0);
        }
        if (holders(&who) != 1) wrong = now;
    }
    return (wrong - begin) / (double)S;
}

static void check(const char *what, bool ok, double t)
{
    printf("%-58s %5.1f s  %s\n", what, t, ok ? "ok" : "WRONG");
    bad += !ok;
}

int main(void)
{
    int who = -1;
    double t, worst = 0, worst_bye = 0;
    now = 100 * S;
    for (int i = 0; i < N; i++) h[i].me.rssi = -50;
    h[0].me.flags = HELLO_BUSY;
    h[1].me.rssi = -80;
    h[2].me.rssi = -70;
    for (int i = 0; i < N; i++) start(i);
    t = run(60);
    check("all start: the best one", holders(&who) == 1 && who == 3 && t < 10, t);
    stop(3, false);
    t = run(60);
    check("it is switched off: the next best", holders(&who) == 1 && who == 4 && t < 14, t);
    start(3);
    t = run(60);
    check("it is back: no change", holders(&who) == 1 && who == 4 && t < 1, t);
    stop(4, true);
    t = run(60);
    check("one that restarts says so", holders(&who) == 1 && who == 3 && t < 2, t);
    start(4);
    h[3].me.flags |= HELLO_BUSY;
    changes = 0;
    t = run(3600);
    check("it plays for an hour: no change", changes == 0 && who == 3, t);
    h[3].me.flags &= ~HELLO_BUSY;

    // Two halves that do not hear each other, then do
    h[4].n = 0;
    h[4].me.flags |= HELLO_HOLDS;
    for (int i = 0; i < N; i++) if (i != 4) home_found(&h[4], h[i].me.id, "?", i + 1, now);
    t = run(60);
    check("two have it: the lower ID stays", holders(&who) == 1 && who == 3 && t < 6, t);

    srand(1);
    loss = 0.1;
    changes = 0;
    run(24 * 3600);
    check("a day with a tenth of the packets lost: hardly a change", changes < 3 && holders(&who) >= 1, changes);
    loss = 0.02;
    changes = 0;
    run(24 * 3600);
    check("a day with a fiftieth lost: none", changes == 0, changes);

    for (int k = 0; k < 2000; k++) {
        holders(&who);
        int off = who;
        bool bye = k % 2;
        stop(off, bye);
        t = run(50);
        if (bye && t > worst_bye) worst_bye = t;
        if (!bye && t > worst) worst = t;
        start(off);
        run(20);
    }
    check("2000 times gone: longest without a holder", worst < 30, worst);
    check("  and if it said so", worst_bye < 20, worst_bye);

    // Three of them play together, now and then
    sent = changes = 0;
    run(3600);
    int idle = sent;
    for (int i = 0; i < 3; i++) home_plays(&h[i], true, now);
    run(60);
    sent = 0;
    run(3600);
    check("music in a group of three: fewer packets, no change", changes == 0 && sent < idle / 2, sent * 100.0 / idle);
    for (int i = 0; i < N; i++) home_plays(&h[i], true, now);
    run(60);
    sent = 0;
    run(3600);
    check("all play together: hardly any", changes == 0 && sent < idle / 10, sent * 100.0 / idle);
    loss = 0.1;
    for (int k = 0; k < 3000; k++) {
        for (int i = 0; i < N; i++) home_plays(&h[i], rand() % 2, now);
        run(1 + rand() % 200);
    }
    check("music starts and stops 3000 times, a tenth lost", changes < 3, changes);
    loss = 0.02;
    for (int i = 0; i < N; i++) home_plays(&h[i], true, now);
    run(100);
    worst = worst_bye = 0;
    for (int k = 0; k < 400; k++) {
        holders(&who);
        int off = who;
        stop(off, k % 2);
        t = run(150);
        if (k % 2 && t > worst_bye) worst_bye = t;
        if (!(k % 2) && t > worst) worst = t;
        start(off);
        run(100);
    }
    check("gone while all play: longest without a holder", worst < 95, worst);
    check("  and if it said so", worst_bye < 40, worst_bye);
    h[0].me.flags &= ~HELLO_PLAYS;

    for (int i = 1; i < N; i++) stop(i, false);
    on[0] = false;
    start(0);
    t = run(30);
    check("one alone, although it is busy", holders(&who) == 1 && who == 0 && t < 8, t);

    // Anything may arrive
    uint8_t junk[100];
    for (int k = 0; k < 200000; k++) {
        int n = rand() % sizeof(junk);
        for (int i = 0; i < n; i++) junk[i] = rand();
        if (k % 2 && n > 3) memcpy(junk, "AH\1", 3);
        home_heard(&h[0], junk, n, 99, now);
    }
    check("junk is ignored", h[0].n <= N, h[0].n);
    printf(bad ? "%d WRONG\n" : "all good\n", bad);
    return bad != 0;
}
