/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Shared Fixed-Point DSP Math (AC791N / pi32v2 safe).
 *
 * Rules enforced (base/bsp/docs/CPU.md):
 *  - No 64-bit multiplies inlined beside 16-bit loads (all int64/uint64 products are noinline).
 *  - No double precision (single-precision FPU or integer fixed-point only). */
#ifndef DSP_MATH_H
#define DSP_MATH_H

#include <stdint.h>

#define DSP_FS    44100u
#define DSP_BLOCK 32u

static inline int32_t dsp_clamp(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static inline int32_t dsp_sat16(int32_t v)
{
    return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
}

static inline int32_t dsp_sat24(int32_t v)
{
    return v < -8388607 ? -8388607 : v > 8388607 ? 8388607 : v;
}

/* Out-of-line 64-bit multiplies (pi32v2 errata safe) */
static __attribute__((noinline, unused)) uint32_t dsp_mulq30(uint32_t a, uint32_t b)
{
    return (uint32_t)(((uint64_t)a * b) >> 30);
}

static __attribute__((noinline, unused)) int32_t dsp_mulq31(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 31);
}

static __attribute__((noinline, unused)) int32_t dsp_muls(int32_t a, int32_t b, int sh)
{
    return (int32_t)(((int64_t)a * b) >> sh);
}

/* Quarter-wave sine LUT (65 points, 0..pi/2 in Q15) -> full-wave interpolated sine in Q15.
 * Compact (130 bytes) and pure 32-bit arithmetic. */
static const int16_t DSP_QSIN65[65] = {
        0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
     6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767
};

static inline int32_t dsp_sin_q15(uint32_t ph)
{
    uint32_t quad = ph >> 30;
    uint32_t idx  = (ph >> 24) & 63u;
    uint32_t frac = (ph >> 16) & 255u;
    int32_t a, b, v;
    if (quad & 1u) {
        idx = 63u - idx;
        frac = 256u - frac;
        a = DSP_QSIN65[idx];
        b = DSP_QSIN65[idx + 1u];
        v = a + (((b - a) * (int32_t)frac) >> 8);
    } else {
        a = DSP_QSIN65[idx];
        b = DSP_QSIN65[idx + 1u];
        v = a + (((b - a) * (int32_t)frac) >> 8);
    }
    return (quad & 2u) ? -v : v;
}

/* Soft-clipping overdrive (exact Padé [1/1] tanh approximation in Q15, pure 32-bit, zero overflow).
 * Uses Q9 scaling (512 = 1.0, 27 * 512 = 13824) across |x| <= 98304 (3.0) with max product 1.81e9 < INT32_MAX. */
static inline int32_t dsp_tanh_q15(int32_t x)
{
    int32_t ax, x2_q9, y;
    if (x >= 98304) return 32767;
    if (x <= -98304) return -32767;
    ax = x < 0 ? -x : x;
    x2_q9 = ((ax >> 4) * (ax >> 4)) >> 13; /* 0..4608 in Q9 */
    y = (ax * (13824 + x2_q9)) / (13824 + 9 * x2_q9);
    if (y > 32767) y = 32767;
    return x < 0 ? -y : y;
}

/* Base 32-bit phase increments for octave 0 (MIDI notes 0..11: C-1..B-1) at 44100 Hz:
 * inc = round(440 * 2^((n - 69)/12) * 2^32 / 44100). Shift left by (note / 12) for any MIDI note! */
static const uint32_t DSP_OCT0_INC[12] = {
    796362u,   /* C-1  (8.1758 Hz) */
    843717u,   /* C#-1 */
    893885u,   /* D-1  */
    947037u,   /* D#-1 */
    1003350u,  /* E-1  */
    1063010u,  /* F-1  */
    1126218u,  /* F#-1 */
    1193184u,  /* G-1  */
    1264133u,  /* G#-1 */
    1339300u,  /* A-1  (13.7500 Hz) */
    1418936u,  /* A#-1 */
    1503308u,  /* B-1  */
};

static inline uint32_t dsp_midi_inc(int note)
{
    int oct, semi;
    if (note < 0) note = 0;
    if (note > 127) note = 127;
    oct = note / 12;
    semi = note - oct * 12;
    return DSP_OCT0_INC[semi] << oct;
}

/* Apply pitch bend ratio in Q16 (65536 = unity) to a phase increment (pi32v2 safe). */
static inline uint32_t dsp_bend_inc(uint32_t inc, uint32_t ratio_q16)
{
    if (ratio_q16 == 65536u)
        return inc;
    return (uint32_t)dsp_muls((int32_t)(inc >> 1), (int32_t)ratio_q16, 15);
}

#endif /* DSP_MATH_H */
