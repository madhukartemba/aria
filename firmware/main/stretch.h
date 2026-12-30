// A group's sound for a speaker or phone that is hard to reach over Wi-Fi: about a third of the
// bytes of 44.1 kHz/16-bit, a tenth of 96 kHz/24-bit. Coded by link_codec.c in stretches of 15 ms,
// each of which can be decoded without any other, so they can be asked for again like the
// original packets, take their place, and change places with them at any time (docs/sync.md).
//
// Neighbouring pieces of the codec overlap: each stretch also has the last one of the stretch
// before. Above 48 kHz every second sample is sent, and the ones between are worked out again;
// that needs one more piece. Plain C without ESP-IDF; test/stretch_test.c.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "link_codec.h"

#define STRETCH_HALF(rate)   ((rate) > 48000)
#define STRETCH_FRAMES(rate) (STRETCH_HALF(rate) ? 1440 : 720)
#define STRETCH_AHEAD(rate)  (STRETCH_HALF(rate) ? 480 + STRETCH_TAPS : 120)   // frames after it that the encoder needs
#define STRETCH_PIECE        230
#define STRETCH_PIECES       5
#define STRETCH_BYTES        (STRETCH_PIECES * (1 + STRETCH_PIECE))            // at most
#define STRETCH_TAPS         39                                                // of the filter, to either side

typedef struct {
    link_enc_t *enc;
    int rate;                                       // the sound's
    int64_t next;                                   // the piece after the last one coded
    uint8_t pieces[STRETCH_PIECES][1 + STRETCH_PIECE];   // by number: length, bytes
    float in[2 * (2 * LINK_CODEC_FRAMES + 2 * STRETCH_TAPS)];
} stretch_enc_t;

typedef struct {
    link_dec_t dec;
    float out[2 * LINK_CODEC_FRAMES];
} stretch_dec_t;

// Fills in stereo frames from..from + n - 1 of the sound; silence where there is none.
typedef void (*stretch_read_t)(int64_t from, float *pcm, int n);

// Makes the tables, which takes a while
void stretch_prepare(void);

// stretch_dec_t and `enc` belong in internal RAM; for the rest of the encoder slower memory is good enough.
void stretch_enc_init(stretch_enc_t *e, link_enc_t *enc, int rate);
void stretch_dec_init(stretch_dec_t *d);

// Stretch number `index` (its first frame is index * STRETCH_FRAMES) to at most STRETCH_BYTES. Returns the size.
int stretch_encode(stretch_enc_t *e, int64_t index, stretch_read_t read, uint8_t *out);

// To STRETCH_FRAMES stereo frames, +-1.0 or a bit more. `room`: 2 * 960 more floats, only for this call, may be in
// slower memory. Returns false if it makes no sense.
bool stretch_decode(stretch_dec_t *d, int rate, const uint8_t *in, int len, float *pcm, float *room);
