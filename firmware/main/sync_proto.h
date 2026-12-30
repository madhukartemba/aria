#pragma once
// Packets between the leader and the followers of a group; docs/sync.md describes them.
// Little-endian.

#include <stddef.h>
#include <stdint.h>

enum { P_HELLO = 1, P_AUDIO, P_END, P_TIME_REQ, P_TIME_RESP, P_RESEND, P_REPORT, P_PROBE, P_DIRECT, P_BEACON, P_GOT, P_VOLUME, P_LEAD, P_LED, P_CODED };
enum { FMT_S16 = 1, FMT_S24 = 2, FMT_CODED = 3 };
enum { FLAG_AGAIN = 1, FLAG_LISTEN = 2 };
enum { BUSY_NEW = 1, BUSY_RESUMED = 2 };

// FMT_CODED: the samples come in P_DIRECT packets, straight from the leader to everybody in reach, coded by
// link_codec.c. Nobody can ask for them again: each packet has the last few pieces as well. P_TIME_REQ and
// P_TIME_RESP go the same way then, since the router may take longer to one side than to the other.
#define DIRECT_COPIES 4
#define DIRECT_PIECE  230    // bytes at most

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
    uint8_t flags;      // FLAG_AGAIN; in a HELLO FLAG_LISTEN: the group's low delay is on, so tell me whether you hear my P_BEACONs
    int64_t play_at;    // leader's clock, us: when the first frame is to be heard
    uint8_t pcm[];      // stereo, s16le or s24le
} audio_pkt_t;

// Instead of the AUDIO packets with the same sound, for one that is hard to reach (stretch.h): STRETCH_FRAMES / frames of them
typedef struct __attribute__((packed)) {
    hdr_t h;
    uint32_t seq;       // of the first one, a multiple of their number
    int64_t play_at;    // its time
    uint8_t flags;      // FLAG_AGAIN
    uint8_t data[];
} coded_pkt_t;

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
typedef struct __attribute__((packed)) { hdr_t h; uint32_t next; } got_t;   // one past the newest AUDIO, 0 = none yet
typedef struct __attribute__((packed)) {   // sent again until a REPORT has the same seq
    hdr_t h;
    uint32_t seq;       // never 0; a newer one is higher
    uint8_t volume, muted;
} volume_t;
// "The group is yours": to a follower that plays something of its own, until it answers with a P_LED.
#define LEAD_MAX 8
typedef struct __attribute__((packed)) {
    hdr_t h;
    uint8_t n;
    struct __attribute__((packed)) { uint32_t ip; char id[12]; } m[LEAD_MAX];   // ip 0: the leader itself; id: may be all 0
    uint32_t sleep_s;       // left of the group's sleep timer, 0 = off
} lead_t;
typedef struct __attribute__((packed)) { hdr_t h; int64_t at; } probe_t;
typedef struct __attribute__((packed)) {
    hdr_t h;
    uint32_t seq;           // of the first piece; the next ones are older by one each
    int64_t play_at;        // when the first sample that comes out of the decoder is to be heard
    uint8_t pieces[];       // each: its length (one byte), its bytes
} direct_pkt_t;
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
    uint8_t direct;     // it hears the leader's direct packets
    uint8_t volume;     // 0..100, 255 = has none that can be set (a phone)
    uint8_t volume_max; // its volume limit
    uint8_t muted;
    uint8_t busy;       // plays something of its own: BUSY_NEW, or BUSY_RESUMED if that had only been cut off
    uint32_t volume_seq;   // the last P_VOLUME of this session, 0 = none
    uint8_t coded;      // it understands CODED
} report_t;
#define REPORT_MIN offsetof(report_t, id)
#define REPORT_WITH_ID offsetof(report_t, delay_ms)
#define REPORT_WITH_VOLUME offsetof(report_t, coded)
