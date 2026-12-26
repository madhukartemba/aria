#pragma once

#include <stdint.h>

// Little-endian, as both sides are. The app's side is in PhoneSoundService.kt.
#define LIVE_MAGIC   0x4c41   // "AL"
#define LIVE_VERSION 1

enum { LIVE_AUDIO = 0, LIVE_END = 1 };                         // from the sender
enum { LIVE_PLAYING = 0, LIVE_TAKEN_OVER = 1, LIVE_GROUP = 2 };   // to it: the last two end the session

typedef struct __attribute__((packed)) {
    uint16_t magic;
    uint8_t version, type;
    uint32_t session;     // random, a new one for each start
    uint32_t frame;       // number of the first frame
    uint16_t frames;      // that follow, s16 stereo at 48 kHz; 0 is fine
    uint16_t age;         // 0.1 ms: from recording the first frame to sending it, 0 = not known
    uint16_t rtt;         // 0.1 ms: round trip the sender has measured
    uint16_t reserved;
    uint32_t time;        // comes back in the answer
} live_packet_t;

typedef struct __attribute__((packed)) {
    uint16_t magic;
    uint8_t version, state;
    uint32_t session;
    uint32_t time;        // of the packet that is answered
    uint16_t delay;       // 0.1 ms: altogether, as in /status
    uint16_t gaps;
} live_answer_t;
