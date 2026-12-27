#pragma once
// Packets between the leader and the followers of a group; docs/sync.md describes them.
// Little-endian.

#include <stddef.h>
#include <stdint.h>

enum { P_HELLO = 1, P_AUDIO, P_END, P_TIME_REQ, P_TIME_RESP, P_RESEND, P_REPORT, P_PROBE };
enum { FMT_S16 = 1, FMT_S24 = 2 };

#define SYNC_MAX_PCM 1440   // fits an Ethernet frame with all headers

typedef struct __attribute__((packed)) {
    char magic[2];      // "AS"
    uint8_t version;    // 1
    uint8_t type;
    uint32_t session;   // random, new for every stream
} hdr_t;

typedef struct __attribute__((packed)) {   // HELLO (no samples) and AUDIO
    hdr_t h;
    uint32_t seq;       // AUDIO: 0, 1, 2...
    uint32_t rate;
    uint16_t frames;    // per packet, the same for the whole session
    uint8_t format;
    uint8_t flags;      // bit 0: sent again
    int64_t play_at;    // leader's clock, us: when the first frame is to be heard
    uint8_t pcm[];      // stereo, s16le or s24le
} audio_pkt_t;

typedef struct __attribute__((packed)) { hdr_t h; uint32_t seq; } end_pkt_t;   // seq: one past the last
typedef struct __attribute__((packed)) { hdr_t h; int64_t t1; } time_req_t;
typedef struct __attribute__((packed)) {
    hdr_t h;
    int64_t t1, t2, t3;
    float speed_ppm;    // how much faster than its rate the leader plays right now. A leader
                        // with an exact rate may leave this out.
} time_resp_t;
#define TIME_RESP_MIN (sizeof(time_resp_t) - sizeof(float))
typedef struct __attribute__((packed)) { hdr_t h; uint32_t seq; uint64_t mask; } resend_t;   // bit n: seq + n
typedef struct __attribute__((packed)) { hdr_t h; int64_t at; } probe_t;
typedef struct __attribute__((packed)) {
    hdr_t h;
    uint8_t clock_ready, playing;
    int32_t error_us, peak_us;
    float ppm, skew_ppm;
    uint32_t clock_error_us, rtt_min_us;
    uint32_t received, recovered, lost, late, resend_requests, resyncs;
    uint32_t buffered_ms;
    char id[12];        // the speaker's fixed ID (name.h); older firmware leaves this and the rest out
    uint16_t delay_ms;  // it plays everything this much before its time (output_delay.h)
} report_t;
#define REPORT_MIN offsetof(report_t, id)
#define REPORT_WITH_ID offsetof(report_t, delay_ms)
