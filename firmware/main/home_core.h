#pragma once
// Which speaker answers to aria.local, without anything of the ESP32 (test/home_test.c runs many of them on a PC).
// Every speaker tells each other one it knows every few seconds that it is there (hello_t). If none of those heard
// lately has the name, the best one takes it: one that does not send music to others and has a good reception.

#include <stdbool.h>
#include <stdint.h>

#define HOME_MAX 16                  // speakers known besides this one
#define HOME_PORT 7779               // UDP
#define HOME_HELLO_US 4000000LL      // between two hellos
#define HOME_QUIET_US 5000000LL      // not heard for this long: ask it, ...
#define HOME_ASK_US 700000LL         // ... this often ...
#define HOME_ALIVE_US 12000000LL     // ... until it counts as gone
// To and from speakers that play in a group, not to be in the way of the music
#define HOME_RARE_US 60000000LL
#define HOME_RARE_QUIET_US 63000000LL
#define HOME_RARE_ALIVE_US 75000000LL
#define HOME_FIRST_US 6000000LL      // after joining the network, listen first
#define HOME_TURN_US 5000000LL       // the next best waits this much longer, in case the best does not do it

enum { HELLO_HOLDS = 1, HELLO_BUSY = 2, HELLO_BYE = 4, HELLO_ASK = 8 /* answer now */, HELLO_PLAYS = 16 /* in a group */ };

typedef struct __attribute__((packed)) {
    char magic[2];                   // "AH"
    uint8_t version, flags;
    int8_t rssi;
    char id[13], name[49];           // with their 0
} hello_t;

typedef struct {
    char id[13], name[49];
    uint32_t ip;
    uint8_t flags;
    int8_t rssi;
    int64_t heard;                   // 0 = never, known from mDNS only
    int64_t seen;                    // by either
    int64_t asked;
    int64_t told;                    // our last hello to it
    int64_t eased;                   // until then rare hellos were enough
} home_peer_t;

typedef struct {
    home_peer_t me, peer[HOME_MAX];
    int n;
    int64_t since;                   // on the network
    int64_t nobody;                  // has the name since then; 0 = somebody has
    bool rival;                      // another one had it as well
} home_t;

typedef enum { HOME_STAY, HOME_TAKE, HOME_LEAVE, HOME_REPEAT } home_step_t;

void home_joined(home_t *h, int64_t now);     // the network, maybe again
void home_found(home_t *h, const char *id, const char *name, uint32_t ip, int64_t now);   // with mDNS
// Returns whether it wants an answer.
bool home_heard(home_t *h, const void *packet, int len, uint32_t ip, int64_t now);
// One that should be asked whether it is still there: 0 = nobody (now)
uint32_t home_ask(home_t *h, int64_t now);
// The same for one that is due a hello
uint32_t home_tell(home_t *h, int64_t now);
void home_news(home_t *h, int64_t now);       // everybody is due one
void home_plays(home_t *h, bool plays, int64_t now);   // this speaker, in a group
void home_hello(const home_t *h, hello_t *out);
void home_forget(home_t *h, int64_t now, int64_t after);
// About once a second. TAKE: answer to the name; LEAVE: no longer; REPEAT: tell everybody again who has it.
home_step_t home_step(home_t *h, int64_t now);
