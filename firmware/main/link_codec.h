// Aria's own codec for the direct link between speakers: small packets, a short
// delay and little work, at about 370 kbit/s.
//
// Every packet can be decoded without the ones before it, so a lost one costs
// 5 ms and nothing after it. Plain C without ESP-IDF, so that it runs on a PC
// as well (test/codec_test.c).
//
// How it works: an MDCT of 240 samples, a step size per band that follows what
// the ear can hear beside the music, and an arithmetic coder. The encoder looks
// for the finest steps that fit into the packet.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LINK_CODEC_FRAMES  240                  // stereo frames per packet
#define LINK_CODEC_OVERLAP 120                  // and how much it needs of the next ones
#define LINK_CODEC_SPAN    (LINK_CODEC_FRAMES + LINK_CODEC_OVERLAP)
#define LINK_CODEC_HISTORY 1200                 // kept to fill the gap of a lost packet

typedef struct {
    int rate;
    float past[2][LINK_CODEC_OVERLAP];
    int gain;                                   // the last packet's
    float floor[32];                            // what cannot be heard in silence, per band
    struct {                                    // kept off the stack
        float in[LINK_CODEC_SPAN], x[2][LINK_CODEC_FRAMES], size[2][LINK_CODEC_FRAMES];
        int q[2][LINK_CODEC_FRAMES + 6];
    } work;
} link_enc_t;

typedef struct {
    float tail[2][LINK_CODEC_OVERLAP];
    float history[2][LINK_CODEC_HISTORY];       // a ring
    int at;                                     // its oldest frame
    int lost;                                   // packets in a row
    struct {
        float in[LINK_CODEC_SPAN], x[2][LINK_CODEC_FRAMES], mono[LINK_CODEC_HISTORY];
        int q[2][LINK_CODEC_FRAMES + 6];
    } work;
} link_dec_t;

// Makes the tables, which takes a while; without it the first init does
void link_codec_prepare(void);

// Both structs belong in internal RAM: they are used all the time.
void link_enc_init(link_enc_t *e, int rate);
void link_dec_init(link_dec_t *d);

// 240 frames of interleaved stereo, +-1.0, to at most `max` bytes. Returns the
// size. The sound of a packet comes out of the decoder 120 frames late.
int link_encode(link_enc_t *e, const float *pcm, uint8_t *out, int max);

// The opposite. `in` = NULL: the packet is lost, fill the gap. Returns false
// if the packet makes no sense (then it is treated as lost).
bool link_decode(link_dec_t *d, const uint8_t *in, int len, float *pcm);
