// Decodes what ../main/spdif.h makes, by the rules of the standard:  cc -O2 firmware/test/spdif_test.c -o /tmp/spdif_test && /tmp/spdif_test
#include <stdio.h>
#include <stdlib.h>
#include "../main/spdif.h"

int main(void)
{
    static spdif_t s;
    enum { FRAMES = 192 * 50 };
    static uint8_t cell[FRAMES * 128 + 1];
    static int32_t pcm[FRAMES][2];
    spdif_init(&s, 48000);
    for (int f = 0; f < FRAMES; f++) {
        uint32_t w[4];
        for (int c = 0; c < 2; c++) pcm[f][c] = f < 4 ? (f & 1 ? INT32_MIN : INT32_MAX) : (int32_t)((uint32_t)rand() << 17 ^ (uint32_t)rand());
        spdif_frame(&s, pcm[f][0], pcm[f][1], w);
        for (int i = 0; i < 128; i++) cell[f * 128 + i + 1] = w[i / 32] >> (31 - i % 32) & 1;
    }
    int bad = 0, longest = 0, run = 1;
    uint8_t status[24] = {0};
    for (int i = 1; i <= FRAMES * 128; i++) {
        run = cell[i] == cell[i - 1] ? run + 1 : 1;
        if (run > longest) longest = run;
    }
    for (int h = 0; h < FRAMES * 2; h++) {
        const uint8_t *c = cell + 1 + h * 64;
        int pre = 0, parity = 0;
        uint32_t v = 0;
        for (int i = 0; i < 8; i++) pre = pre << 1 | c[i];
        if (c[-1]) pre ^= 0xff;
        bad += pre != (h & 1 ? 0xe4 : h / 2 % 192 ? 0xe2 : 0xe8);
        for (int b = 0; b < 28; b++) {
            const uint8_t *p = c + 8 + 2 * b;
            bad += p[0] == p[-1];                       // no change at the beginning of a bit
            v |= (uint32_t)(p[0] != p[1]) << b;
            parity ^= p[0] != p[1];
        }
        bad += parity;
        bad += (v & 0xffffff) != (uint32_t)pcm[h / 2][h & 1] >> 8;
        bad += v >> 24 & 3;                             // valid, no user data
        if (h < 384 && v >> 26 & 1) status[h / 2 / 8] |= 1 << h / 2 % 8;
    }
    bad += status[0] != 4 || status[3] != 2 || status[4] != 0x0b || longest != 3;
    printf("%d halves, longest level %d cells: %s\n", FRAMES * 2, longest, bad ? "BAD" : "all right");
    return bad != 0;
}
