// S/PDIF (IEC 60958, consumer) as a stream of bits for an I2S output: 128 bits for every stereo frame, so I2S runs
// with 32-bit slots at twice the sample rate. Plain C; test/spdif_test.c tests it on a PC.
#pragma once

#include <stdint.h>

typedef struct {
    uint8_t status[24];      // channel status: 192 bits, one with each frame
    int frame;               // 0..191
    uint16_t cells[256];     // eight data bits as sixteen halves, after a low level
} spdif_t;

// Every bit begins with a change of the level, a 1 has another one in its middle.
static inline uint32_t spdif_bits(uint32_t bits, int n)
{
    uint32_t out = 0, level = 0;
    for (int i = 0; i < n; i++) {
        level ^= 1;
        out = out << 1 | level;
        level ^= bits >> i & 1;
        out = out << 1 | level;
    }
    return out;
}

static inline void spdif_init(spdif_t *s, int rate)
{
    *s = (spdif_t){0};
    s->status[0] = 0x04;     // consumer, sound, may be copied
    s->status[3] = rate == 48000 ? 0x02 : rate == 96000 ? 0x0a : rate == 88200 ? 0x08 : rate == 32000 ? 0x03 : 0x00;
    s->status[4] = 0x0b;     // 24 bits
    for (int i = 0; i < 256; i++) s->cells[i] = spdif_bits(i, 8);
}

// One channel's half of a frame: the upper 24 bits of `pcm`. Its even parity brings the level back to low,
// so that every half begins the same way.
static inline void spdif_half(const spdif_t *s, int32_t pcm, uint32_t preamble, uint32_t out[2])
{
    uint32_t data = (uint32_t)pcm >> 8 | (uint32_t)(s->status[s->frame / 8] >> (s->frame % 8) & 1) << 26;
    data |= (uint32_t)__builtin_parity(data) << 27;
    uint64_t line = preamble;
    uint32_t level = 0;
    for (int i = 0; i < 3; i++) {
        uint32_t c = s->cells[data >> 8 * i & 255];
        if (level) c ^= 0xffff;
        line = line << 16 | c;
        level = c & 1;
    }
    uint32_t c = spdif_bits(data >> 24, 4);
    line = line << 8 | (level ? c ^ 0xff : c);
    out[0] = line >> 32;
    out[1] = (uint32_t)line;
}

static inline void spdif_frame(spdif_t *s, int32_t left, int32_t right, uint32_t out[4])
{
    spdif_half(s, left, s->frame ? 0xe2 : 0xe8, out);
    spdif_half(s, right, 0xe4, out + 2);
    s->frame = s->frame == 191 ? 0 : s->frame + 1;
}
