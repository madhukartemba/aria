#pragma once
// New firmware, the part without a chip: versions, what a release says about itself, and when is a good moment.
// Test on a PC: test/update_test.c.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UPDATE_TEXT_MAX    2048
#define UPDATE_CHANGES_MAX 1200
#define UPDATE_HABIT_DAYS  3      // so many are needed to know when it is quiet
#define UPDATE_FAILS       2      // a version that has failed so often is not installed by itself any more

// "1.2.3", or "1.2.3-..." for a build after it. Anything else is older than every release.
void update_version(const char *s, int v[3]);
bool update_newer(const char *a, const char *b);

// A release as text (made and signed by tools/release_firmware.sh):
//   aria-firmware 1
//   version 1.2.3
//   image s3-pro 2280080 <SHA-256>     one line for each board
//   - What is new
//   sig <r and s of an ECDSA P-256 signature over all lines before this one, in hex>
typedef struct {
    char version[16];
    uint32_t size;
    uint8_t sha256[32];
    char changes[UPDATE_CHANGES_MAX];   // one per line, without "- "
    size_t signed_len;                  // so much of the text is signed
    uint8_t sig[64];
} update_release_t;
// False if it is none, or has nothing for this board. The caller checks the signature.
bool update_read(const char *text, const char *board, update_release_t *out);

// "Tue, 29 Dec 2026 19:05:11 GMT" as seconds since 1970; 0 = not a date
int64_t update_date(const char *s);

// At which hours of the day (UTC, so that nobody has to set a clock) something plays: 0 = never, 255 = every day.
typedef struct { uint8_t use[24]; uint8_t days; } update_habits_t;
void update_habit(update_habits_t *h, int hour, bool played);   // when an hour is over
bool update_quiet_hour(const update_habits_t *h, int hour);

typedef struct {
    bool on;             // may install by itself
    bool newer;          // there is something new
    int fails;           // of this version, here
    int64_t idle_s;      // without a sound
    int64_t known_s;     // since it was found
    int hour;            // UTC, -1 = not known
    bool trial;          // the version that runs now has not proved itself yet
} update_here_t;
// Is this a good moment, as far as this speaker is concerned?
bool update_good_moment(const update_here_t *u, const update_habits_t *h);

// What another speaker says about itself
typedef struct {
    char id[13], version[40], failed[16];
    bool on, busy, trial, running;
} update_other_t;
// All speakers of a home get it one after the other, in the order of their IDs, when none plays: older and newer
// versions may not understand each other in a group. If it fails on one, the others do not even try.
typedef enum { UPDATE_GO, UPDATE_WAIT_PLAYS, UPDATE_WAIT_TURN, UPDATE_WAIT_FAILED } update_turn_t;
update_turn_t update_turn(const char *id, const char *version, int64_t known_s, const update_other_t *o, int n);
