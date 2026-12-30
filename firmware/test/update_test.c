// PC test of what is new firmware, and of when it is installed.
//   gcc -O2 -Wall -Wextra -fsanitize=address,undefined -I../main -o /tmp/update_test update_test.c ../main/update_core.c && /tmp/update_test
#include <stdio.h>
#include <string.h>
#include "update_core.h"

static int bad;
static void ok(bool is, const char *what)
{
    if (!is) bad++;
    printf("%s  %s\n", is ? "ok  " : "FAIL", what);
}

#define SUM "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"
#define HEAD "aria-firmware 1\nversion 1.10.0\nimage s31 5 " SUM "\nimage s3-pro 2280080 " SUM "\n- One \"thing\"\n- Two\n"
#define SIG "sig " SUM SUM "\n"

// A home of three from the release on: each plays at the hours in `plays` (local day), and is asked every ten minutes.
typedef struct { update_habits_t h; char version[16], failed[16]; int fails; int64_t last; int done; } sp_t;
static void home(const char *what, int from, int to, int seen_hour, bool crashes, int least, int most, int hour_from, int hour_to)
{
    sp_t s[3] = {0};
    const char *ID[3] = {"A", "B", "C"};
    int64_t now = 0;
    for (int i = 0; i < 3; i++) strcpy(s[i].version, "1.0.0"), s[i].done = -1;
#define PLAYS(t) (from <= to ? (t) / 3600 % 24 >= from && (t) / 3600 % 24 < to : (t) / 3600 % 24 >= from || (t) / 3600 % 24 < to)
    for (; now < 10 * 86400; now += 3600) for (int i = 0; i < 3; i++) update_habit(&s[i].h, now / 3600 % 24, i < 2 && PLAYS(now));
    const int64_t found = now + seen_hour * 3600;
    bool cut = false;
    for (int i = 0; i < 3; i++) s[i].last = now - 20 * 3600;
    for (int k = 0; k < 9 * 144; k++, now += 600) {
        for (int i = 0; i < 2; i++) if (PLAYS(now)) s[i].last = now;
        for (int i = 0; i < 3; i++) {
            if (now < found || s[i].done >= 0) continue;
            update_here_t u = {.on = true, .newer = true, .fails = s[i].fails, .idle_s = now - s[i].last, .known_s = now - found, .hour = now / 3600 % 24};
            update_other_t o[2] = {0};
            for (int j = 0, n = 0; j < 3; j++) {
                if (j == i) continue;
                strcpy(o[n].id, ID[j]), strcpy(o[n].version, s[j].version), strcpy(o[n].failed, s[j].failed);
                o[n].on = true, o[n].busy = now - s[j].last < 60;
                o[n++].trial = s[j].done >= 0 && now - s[j].done * 600 < 60;
            }
            if (!update_good_moment(&u, &s[i].h) || update_turn(ID[i], "1.1.0", u.known_s, o, 2) != UPDATE_GO) continue;
            for (int j = 0; j < 2; j++) cut |= now - s[j].last < 60;
            if (crashes) { strcpy(s[i].failed, "1.1.0"); s[i].fails++; continue; }
            strcpy(s[i].version, "1.1.0");
            s[i].done = now / 600;
            break;
        }
    }
    int after[3], hour = s[0].done * 600LL / 3600 % 24;
    for (int i = 0; i < 3; i++) after[i] = s[i].done < 0 ? -1 : (int)(s[i].done * 600LL - found) / 60;
    printf("      %s: after %d, %d, %d minutes, at %d:00, failed %d %d %d\n", what, after[0], after[1], after[2], s[0].done < 0 ? -1 : hour, s[0].fails, s[1].fails, s[2].fails);
    if (crashes) ok(s[0].fails == UPDATE_FAILS && !s[1].fails && !s[2].fails, "one that fails tries again once, the others not at all");
    else ok(!cut && after[0] >= least && after[2] <= most && after[0] <= after[1] && after[1] <= after[2] && after[2] - after[0] <= 60 &&
            hour >= hour_from && hour <= hour_to, what);
}

int main(void)
{
    ok(update_newer("1.10.0", "1.9.9") && !update_newer("1.9.9", "1.10.0") && !update_newer("1.0.0", "1.0.0"), "versions are numbers");
    ok(update_newer("1.0.1", "1.0.0-7-gabc-dirty") && !update_newer("1.0.0", "1.0.0-7-gabc"), "a build after 1.0.0 is not older than it");
    ok(update_newer("0.0.1", "app-v0.1.13-2-gadeb9ba") && !update_newer("nonsense", "0.0.1") && !update_newer("1.2", "0.0.1"), "anything else is older than all");

    static update_release_t r;
    ok(update_read(HEAD SIG, "s3-pro", &r) && !strcmp(r.version, "1.10.0") && r.size == 2280080 && r.sha256[1] == 0x11 && r.sig[63] == 0xff &&
       r.signed_len == strlen(HEAD) && !strcmp(r.changes, "One \"thing\"\nTwo"), "a release is read");
    ok(!update_read(HEAD SIG, "modules", &r), "nothing for another board");
    ok(!update_read(HEAD, "s3-pro", &r) && !update_read("", "s3-pro", &r) && !update_read("<html>\n", "s3-pro", &r), "without a signature, empty, a web page");
    ok(!update_read(HEAD "sig 1234\n", "s3-pro", &r) && !update_read("aria-firmware 2\n" SIG, "s3-pro", &r), "a short signature, another format");
    ok(!update_read("aria-firmware 1\nversion 1.0.0-9\nimage s3-pro 5 " SUM "\n" SIG, "s3-pro", &r) &&
       !update_read("aria-firmware 1\nversion 1.0.0\nimage s3-pro 99999999 " SUM "\n" SIG, "s3-pro", &r), "not a release's version, too big");
    char cut[sizeof(HEAD SIG)];
    bool any = false;
    for (size_t n = 0; n < sizeof(cut) - 1; n++) {
        memcpy(cut, HEAD SIG, n);
        cut[n] = 0;
        any |= update_read(cut, "s3-pro", &r);
    }
    ok(!any, "cut off anywhere it is none");

    ok(update_date("Tue, 29 Dec 2026 19:05:11 GMT") == 1798571111 && update_date("Thu, 29 Feb 2028 00:00:00 GMT") == 1835395200 && !update_date("today"), "dates");

    home("plays in the evening, found at noon", 18, 23, 12, false, 0, 24 * 60, 0, 23);
    home("plays all day but not at night, found in the morning", 7, 24, 9, false, 14 * 60, 24 * 60, 0, 6);
    home("plays all night, found in the evening", 20, 8, 21, false, 10 * 60, 24 * 60, 8, 19);
    home("never plays", 0, 0, 5, false, 0, 60, 0, 23);
    home("a bad version", 18, 23, 12, true, 0, 0, 0, 0);

    update_habits_t none = {0};
    update_here_t u = {.on = true, .newer = true, .idle_s = 3600, .hour = 12};
    ok(!update_good_moment(&u, &none), "new speaker: not after an hour");
    u.idle_s = 7200;
    ok(update_good_moment(&u, &none), "but after two");
    u.on = false;
    ok(!update_good_moment(&u, &none), "not when it is turned off");
    u.on = true, u.trial = true;
    ok(!update_good_moment(&u, &none), "not before the last one has proved itself");
    printf(bad ? "%d FAILED\n" : "all ok\n", bad);
    return bad != 0;
}
