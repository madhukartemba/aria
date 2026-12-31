// The equalizer's inner loop for the ESP32-S3: biquad() in eq_dsp.c, which explains the sums, two samples at a time with everything
// in registers: 42 cycles for a sample. The compiler, short of registers, needs 80. Must give the same results, bit by bit.
//
//   void eq_biquad_s3(eq_loop_t *b, int32_t *x, int pairs)      x: every second one (one channel), pairs > 0
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32S3

#define X    a3
#define B0   a2
#define B1   a4
#define B2   a5
#define A1   a6
#define A2   a7
#define E    a12         // the last error - 2^29
#define LOW  a13         // begins as 2 e1 - e2 + 2^29
#define REST a14
#define HI   a15
#define T    a0

// One sample. x2 becomes the new x1, y2 the new y1 (and helps before that), so the next one has them the other way round.
        .macro  one x1, x2, y1, y2, at, clip, on
        mull    T, B2, \x2
        mulsh   HI, B2, \x2
        srli    T, T, 3
        l32i    \x2, X, \at
        add     LOW, LOW, T
        mulsh   T, A2, \y2
        mull    \y2, A2, \y2
        add     HI, HI, T
        srli    \y2, \y2, 3
        add     LOW, LOW, \y2
        mull    T, B1, \x1
        mulsh   \y2, B1, \x1
        srli    T, T, 3
        add     HI, HI, \y2
        add     LOW, LOW, T
        mull    T, A1, \y1
        mulsh   \y2, A1, \y1
        srli    T, T, 3
        add     HI, HI, \y2
        add     LOW, LOW, T
        mull    T, B0, \x2
        mulsh   \y2, B0, \x2
        srli    T, T, 3
        add     HI, HI, \y2
        add     LOW, LOW, T
        extui   T, LOW, 29, 3
        add     HI, HI, T
        slli    \y2, LOW, 3
        addi    HI, HI, -1
        src     \y2, HI, \y2          // SAR: the coefficients' shift
        sra     T, HI
        srai    HI, \y2, 31
        bne     T, HI, \clip          // does not fit into 32 bits
\on:
        and     T, LOW, REST
        l32i    HI, a1, 8
        s32i    \y2, X, \at
        sub     LOW, T, E
        add     LOW, LOW, T
        sub     E, T, HI
        .endm

        .macro  clipped y2, on        // T has the sign
        movi    HI, -1
        srli    HI, HI, 1
        srai    T, T, 31
        xor     \y2, T, HI
        j       \on
        .endm

        .section .iram1.eq_biquad_s3, "ax"
        .align  4
        .global eq_biquad_s3
        .type   eq_biquad_s3, @function
eq_biquad_s3:
        entry   a1, 48
        s32i    a0, a1, 0
        s32i    a2, a1, 4
        mov     HI, a4
        l32i    T, a2, 44             // shift
        addi    T, T, -3
        ssl     T
        movi    REST, 1
        sll     REST, REST
        addi    REST, REST, -1
        l32i    T, a2, 44
        ssr     T
        l32i    LOW, a2, 36           // e1
        l32i    a8, a2, 40            // e2
        movi    T, 1
        slli    T, T, 29
        s32i    T, a1, 8
        sub     E, LOW, T
        add     LOW, LOW, LOW
        sub     LOW, LOW, a8
        add     LOW, LOW, T
        l32i    B1, a2, 4
        l32i    B2, a2, 8
        l32i    A1, a2, 12
        l32i    A2, a2, 16
        l32i    a8, a2, 20
        l32i    a9, a2, 24
        l32i    a10, a2, 28
        l32i    a11, a2, 32
        l32i    B0, a2, 0
        loop    HI, 3f
        one     a8, a9, a10, a11, 0, 4f, 1
        one     a9, a8, a11, a10, 8, 5f, 2
        addi    X, X, 16
3:
        l32i    a2, a1, 4
        l32i    T, a1, 8
        s32i    a8, a2, 20
        s32i    a9, a2, 24
        s32i    a10, a2, 28
        s32i    a11, a2, 32
        add     E, E, T               // e1
        s32i    E, a2, 36
        add     E, E, E
        add     E, E, T
        sub     E, E, LOW             // e2
        s32i    E, a2, 40
        l32i    a0, a1, 0
        retw
4:      clipped a11, 1b
5:      clipped a10, 2b
        .size   eq_biquad_s3, . - eq_biquad_s3
#endif
