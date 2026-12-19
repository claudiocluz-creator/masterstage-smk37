/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — 6-Operator FM Synthesizer Engine (DX7 .syx compatible, Phase 3). */
#include <string.h>
#include "dsp_math.h"
#include "eng_fm.h"

/* Compact DX7 32-algorithm routing table:
 * For each algorithm (0..31):
 *   out_mask: bit i = 1 if OP(i+1) is a carrier summed to audio output
 *   mod_mask[i]: bitmask of operators (j > i) that modulate OP(i+1)
 *   fb_op: index (0..5) of the operator with self-feedback */
typedef struct {
    uint8_t out_mask;
    uint8_t fb_op;
    uint8_t mod_mask[FM_NOPS];
} fm_alg_t;

static const fm_alg_t FM_ALGS[32] = {
    /* 1 */  {0x05, 5, {0x02, 0x00, 0x08, 0x10, 0x20, 0x00}},
    /* 2 */  {0x05, 1, {0x02, 0x00, 0x08, 0x10, 0x20, 0x00}},
    /* 3 */  {0x09, 5, {0x02, 0x04, 0x00, 0x10, 0x20, 0x00}},
    /* 4 */  {0x09, 5, {0x02, 0x04, 0x00, 0x10, 0x20, 0x00}},
    /* 5 */  {0x15, 5, {0x02, 0x00, 0x08, 0x00, 0x20, 0x00}}, /* E.Piano 1 classic 3x2 stack */
    /* 6 */  {0x15, 5, {0x02, 0x00, 0x08, 0x00, 0x20, 0x00}},
    /* 7 */  {0x05, 5, {0x02, 0x00, 0x18, 0x00, 0x20, 0x00}},
    /* 8 */  {0x05, 3, {0x02, 0x00, 0x18, 0x00, 0x20, 0x00}},
    /* 9 */  {0x05, 1, {0x02, 0x00, 0x18, 0x00, 0x20, 0x00}},
    /* 10 */ {0x09, 2, {0x02, 0x04, 0x00, 0x30, 0x00, 0x00}},
    /* 11 */ {0x09, 5, {0x02, 0x04, 0x00, 0x30, 0x00, 0x00}},
    /* 12 */ {0x05, 1, {0x02, 0x00, 0x38, 0x00, 0x00, 0x00}},
    /* 13 */ {0x05, 5, {0x02, 0x00, 0x38, 0x00, 0x00, 0x00}},
    /* 14 */ {0x05, 5, {0x02, 0x00, 0x08, 0x30, 0x00, 0x00}},
    /* 15 */ {0x05, 1, {0x02, 0x00, 0x08, 0x30, 0x00, 0x00}},
    /* 16 */ {0x01, 5, {0x2A, 0x00, 0x04, 0x00, 0x20, 0x00}},
    /* 17 */ {0x01, 1, {0x2A, 0x00, 0x04, 0x00, 0x20, 0x00}},
    /* 18 */ {0x01, 2, {0x0E, 0x00, 0x00, 0x10, 0x20, 0x00}},
    /* 19 */ {0x19, 5, {0x02, 0x04, 0x00, 0x20, 0x20, 0x00}},
    /* 20 */ {0x0B, 2, {0x04, 0x04, 0x00, 0x30, 0x00, 0x00}},
    /* 21 */ {0x1B, 2, {0x04, 0x04, 0x00, 0x20, 0x20, 0x00}},
    /* 22 */ {0x1D, 5, {0x02, 0x00, 0x20, 0x20, 0x20, 0x00}},
    /* 23 */ {0x1D, 5, {0x00, 0x04, 0x00, 0x20, 0x20, 0x00}},
    /* 24 */ {0x1F, 5, {0x00, 0x00, 0x20, 0x20, 0x20, 0x00}},
    /* 25 */ {0x1F, 5, {0x00, 0x00, 0x00, 0x20, 0x20, 0x00}},
    /* 26 */ {0x0B, 5, {0x00, 0x04, 0x00, 0x30, 0x00, 0x00}},
    /* 27 */ {0x0B, 2, {0x00, 0x04, 0x00, 0x30, 0x00, 0x00}},
    /* 28 */ {0x25, 4, {0x02, 0x00, 0x08, 0x10, 0x00, 0x00}},
    /* 29 */ {0x17, 5, {0x00, 0x00, 0x08, 0x00, 0x20, 0x00}},
    /* 30 */ {0x27, 4, {0x00, 0x00, 0x08, 0x10, 0x00, 0x00}},
    /* 31 */ {0x1F, 5, {0x00, 0x00, 0x00, 0x00, 0x20, 0x00}},
    /* 32 */ {0x3F, 5, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00}}, /* all 6 carriers (additive) */
};

/* Smooth DX7 EG curve (0..99 -> 0..32767): gentle initial slope so pads swell cleanly */
static const uint16_t FM_EXP_LUT[100] = {
       0,    64,   132,   204,   280,   360,   444,   532,   624,   720,
     820,   924,  1032,  1144,  1260,  1380,  1504,  1632,  1764,  1900,
    2040,  2184,  2332,  2484,  2640,  2800,  2964,  3132,  3304,  3480,
    3660,  3844,  4032,  4224,  4420,  4620,  4824,  5032,  5244,  5460,
    5680,  5904,  6132,  6364,  6600,  6840,  7084,  7332,  7584,  7840,
    8100,  8364,  8632,  8904,  9180,  9460,  9744, 10032, 10324, 10620,
   10920, 11224, 11532, 11844, 12160, 12480, 12804, 13132, 13464, 13800,
   14140, 14484, 14832, 15184, 15540, 15900, 16264, 16632, 17004, 17380,
   17760, 18144, 18532, 18924, 19320, 19720, 20124, 20532, 20944, 21360,
   21780, 22204, 22632, 23064, 23500, 23940, 24384, 24832, 25284, 32767
};

/* Map DX7 level (0..99) to Q15 amplitude (~exponential curve) */
static int32_t fm_level_q15(int lvl)
{
    int x;
    if (lvl <= 0) return 0;
    if (lvl >= 99) return 32767;
    x = lvl;
    return (x * x * (x + 20)) / 36;
}

/* Map DX7 EG rate (0..99) to per-block Q22 step, scaled by rate_mul_q8 (256 = 1.0x) */
static int32_t fm_rate_step(int r, int rate_mul_q8)
{
    int32_t s;
    if (r >= 96) s = 600000;
    else if (r <= 5) s = 50;
    else s = 60 + (r * r * r) / 6;
    if (rate_mul_q8 != 256)
        s = (s >> 8) * rate_mul_q8 + (((s & 255) * rate_mul_q8) >> 8);
    if (s < 12) s = 12;
    if (s > 800000) s = 800000;
    return s;
}

/* 10^(k/10) in Q10 for DX7 fixed-frequency mode: 10^0.0 .. 10^0.9 */
static const uint16_t FM_POW10_Q10[11] = {
    1024, 1289, 1623, 2043, 2572, 3238, 4077, 5132, 6461, 8134, 10240
};

static uint32_t fm_op_inc(int key, const fm_op_param_t *p, uint32_t bend_q16)
{
    uint32_t base = dsp_midi_inc(key);
    uint32_t inc;
    if (p->fixed) {
        /* Real DX7 Fixed Frequency: 10^(coarse & 3) * 10^(fine/100) Hz at 48 kHz */
        int dec = (int)(p->coarse & 3u);
        int fn = p->fine > 99u ? 99 : (int)p->fine;
        int idx = fn / 10;
        int rem = fn % 10;
        uint32_t m_q10 = (uint32_t)FM_POW10_Q10[idx] +
                         (((uint32_t)(FM_POW10_Q10[idx + 1] - FM_POW10_Q10[idx]) * (uint32_t)rem) / 10u);
        uint32_t hz_q10 = m_q10;
        while (dec-- > 0) hz_q10 *= 10u;
        /* 2^32 / 48000 = 89478.485 -> (hz_q10 * 89478) >> 10, split to stay 32-bit safe */
        inc = (hz_q10 >> 10) * 89478u + (((hz_q10 & 1023u) * 89478u) >> 10);
    } else {
        if (p->coarse == 0)
            inc = base >> 1;
        else
            inc = base * (uint32_t)p->coarse;
        if (p->fine > 0)
            inc += (inc / 100u) * (uint32_t)p->fine;
    }
    if (p->detune != 0)
        inc = (uint32_t)((int32_t)inc + (int32_t)(inc >> 10) * (int32_t)p->detune);
    return dsp_bend_inc(inc, bend_q16);
}

/* Compute Keyboard Level Scaling gain in Q12 (4096 = 1.0x) for MIDI key */
static uint16_t fm_kb_scale_q12(int key, uint8_t bp, uint8_t ld, uint8_t rd, uint8_t lc, uint8_t rc)
{
    int bp_midi = (int)bp + 21; /* DX7 BP 0..99 -> MIDI 21 (A-1) .. 120, 39 -> MIDI 60 (C3) */
    int diff = key - bp_midi;
    int depth, curve, dist, atten;
    if (diff == 0) return 4096u;
    if (diff < 0) {
        depth = (int)ld; curve = (int)lc; dist = -diff;
    } else {
        depth = (int)rd; curve = (int)rc; dist = diff;
    }
    if (depth == 0) return 4096u;
    if (dist > 48) dist = 48;
    /* Curve 0=-LIN, 1=-EXP, 2=+EXP, 3=+LIN */
    if (curve == 1 || curve == 2)
        atten = (depth * dist * dist) / (48 * 24);
    else
        atten = (depth * dist) / 24;
    if (curve >= 2) {
        int g = 4096 + atten * 48;
        return (uint16_t)(g > 8192 ? 8192 : g);
    } else {
        int g = 4096 - atten * 40;
        return (uint16_t)(g < 128 ? 128 : g);
    }
}

static const char *const FM_PRESET_NAMES[FM_NPRESETS] = {
    "E.PIANO 1 ", "DYNO EP   ", "WURLI FM  ", "FM CLAV   ",
    "DX BRASS 1", "WARM BRASS", "LATELY BAS", "SLAP BASS ",
    "TUBULAR BL", "FM MARIMBA", "DX7 VIBES ", "HEAVY LEAD",
    "FM LEAD   ", "WARM PAD  ", "STRINGS PD", "FM ORGAN  "
};

const char *fm_preset_name(int preset_idx)
{
    int idx = preset_idx < 0 ? 0 : preset_idx >= FM_NPRESETS ? 0 : preset_idx;
    return FM_PRESET_NAMES[idx];
}

static void fm_op_set(fm_op_param_t *o, uint8_t lvl, uint8_t c, int8_t det,
                      uint8_t r1, uint8_t r2, uint8_t r3, uint8_t r4,
                      uint8_t l1, uint8_t l2, uint8_t l3, uint8_t vs)
{
    o->level = lvl; o->coarse = c; o->detune = det; o->vel_sens = vs;
    o->r[0] = r1; o->r[1] = r2; o->r[2] = r3; o->r[3] = r4;
    o->l[0] = l1; o->l[1] = l2; o->l[2] = l3; o->l[3] = 0;
}

void fm_preset(fm_state_t *fm, int preset_idx)
{
    fm_patch_t *pt = &fm->patch;
    int idx = preset_idx < 0 ? 0 : preset_idx >= FM_NPRESETS ? 0 : preset_idx;
    int i;
    memset(pt, 0, sizeof(*pt));
    memset(&fm->ext, 0, sizeof(fm->ext));
    memcpy(pt->name, FM_PRESET_NAMES[idx], 10);
    pt->name[10] = '\0';
    pt->key_sync   = 1u;
    pt->spread     = (idx == 13 || idx == 14) ? 65u : (idx <= 2 || idx == 8 || idx == 9) ? 35u : 20u;
    pt->mod_bright = 50u;
    pt->env_atk    = 50u;
    pt->env_rel    = 50u;
    pt->lfo_speed  = 32u;
    pt->lfo_wave   = 4u; /* Sine */
    /* Reset Stage Performance Filter, Drive & Character Macros */
    fm->cutoff       = 100u;
    fm->reso         = 0u;
    fm->filt_type    = 0u; /* LP12 */
    fm->filt_env     = 0;
    fm->filt_dec     = 45u;
    fm->key_track    = 35u;
    fm->drive        = (idx == 11) ? 28u : 0u; /* Heavy Lead gets warm bite */
    fm->env_dec      = 50u;
    fm->detune_amt   = (idx == 5) ? 18u : (idx == 14) ? 24u : 0u; /* Warm Brass & Strings Pd chorus */
    fm->mod_ratio    = 0;
    fm->dac_mode     = 0u;
    fm->analog_drift = (idx == 5) ? 12u : (idx == 14) ? 15u : 0u;
    fm->poly_mode    = 0u;
    fm->glide        = 0u;
    fm->flt_env_val  = 0.0f;
    fm->flt_lp1[0] = fm->flt_lp1[1] = 0.0f;
    fm->flt_bp1[0] = fm->flt_bp1[1] = 0.0f;
    fm->flt_lp2[0] = fm->flt_lp2[1] = 0.0f;
    fm->flt_bp2[0] = fm->flt_bp2[1] = 0.0f;
    if (idx == 13 || idx == 14) { pt->lfo_pmd = 0u; pt->lfo_amd = 0u; pt->key_sync = 0u; }
    for (i = 0; i < FM_NOPS; i++) {
        fm_op_set(&pt->op[i], 0, 1, 0, 95, 45, 25, 55, 99, 75, 0, 0);
        fm->ext.kb_bp[i] = 39u; /* C3 */
        fm->ext.kb_rd[i] = 18u; /* gentle upper-register anti-harshness scaling */
        fm->ext.op_rs[i] = 2u;
    }

    switch (idx) {
    case 0: /* DX7 E.Piano 1 */
        pt->algorithm = 4; pt->feedback = 4;
        fm_op_set(&pt->op[0], 99, 1,  0, 92, 24, 16, 56, 99, 86, 0, 2);
        fm_op_set(&pt->op[1], 66, 1,  0, 90, 36, 22, 52, 99, 68, 0, 4);
        fm_op_set(&pt->op[2], 85, 1,  2, 92, 30, 18, 58, 99, 76, 0, 2);
        fm_op_set(&pt->op[3], 56, 14, 0, 94, 54, 42, 60, 99, 18, 0, 6);
        fm_op_set(&pt->op[4], 88, 1, -2, 92, 24, 16, 56, 99, 84, 0, 2);
        fm_op_set(&pt->op[5], 60, 1,  0, 90, 34, 22, 52, 99, 64, 0, 3);
        break;
    case 1: /* Dyno E.Piano (brighter bell tine) */
        pt->algorithm = 4; pt->feedback = 5;
        fm_op_set(&pt->op[0], 99, 1,  0, 92, 24, 16, 56, 99, 88, 0, 2);
        fm_op_set(&pt->op[1], 70, 1,  0, 90, 38, 24, 54, 99, 68, 0, 5);
        fm_op_set(&pt->op[2], 90, 1,  3, 92, 32, 20, 58, 99, 78, 0, 2);
        fm_op_set(&pt->op[3], 64, 14, 0, 94, 56, 44, 62, 99, 22, 0, 7);
        fm_op_set(&pt->op[4], 90, 1, -3, 92, 26, 16, 56, 99, 86, 0, 2);
        fm_op_set(&pt->op[5], 64, 2,  0, 90, 36, 22, 54, 99, 60, 0, 5);
        break;
    case 2: /* Wurlitzer FM (reed bark) */
        pt->algorithm = 4; pt->feedback = 5;
        fm_op_set(&pt->op[0], 99, 1,  0, 92, 30, 20, 60, 99, 82, 0, 3);
        fm_op_set(&pt->op[1], 72, 4,  0, 90, 40, 26, 58, 99, 62, 0, 6);
        fm_op_set(&pt->op[2], 82, 1,  1, 92, 28, 18, 60, 99, 78, 0, 2);
        fm_op_set(&pt->op[3], 60, 3,  0, 90, 38, 24, 56, 99, 58, 0, 5);
        fm_op_set(&pt->op[4], 78, 1, -1, 92, 28, 18, 60, 99, 76, 0, 2);
        fm_op_set(&pt->op[5], 50, 7,  0, 92, 50, 36, 60, 99, 28, 0, 6);
        break;
    case 3: /* FM Clavinet */
        pt->algorithm = 15; pt->feedback = 6;
        fm_op_set(&pt->op[0], 99, 1,  0, 94, 44, 32, 72, 99, 66, 0, 3);
        fm_op_set(&pt->op[1], 76, 2,  0, 94, 48, 36, 70, 99, 52, 0, 5);
        fm_op_set(&pt->op[2], 74, 3,  0, 94, 46, 34, 70, 99, 48, 0, 5);
        fm_op_set(&pt->op[3], 68, 4,  0, 94, 52, 38, 70, 99, 40, 0, 6);
        fm_op_set(&pt->op[4], 70, 1,  0, 94, 46, 34, 70, 99, 56, 0, 4);
        fm_op_set(&pt->op[5], 70, 5,  0, 94, 54, 40, 70, 99, 36, 0, 6);
        break;
    case 4: /* DX Brass 1 */
        pt->algorithm = 21; pt->feedback = 6;
        fm_op_set(&pt->op[0], 99, 1,  0, 68, 45, 25, 60, 99, 92, 90, 2);
        fm_op_set(&pt->op[1], 78, 1,  0, 62, 42, 24, 58, 99, 82, 75, 4);
        fm_op_set(&pt->op[2], 92, 1,  3, 70, 45, 25, 60, 99, 90, 88, 2);
        fm_op_set(&pt->op[3], 90, 1, -3, 66, 45, 25, 60, 99, 88, 85, 2);
        fm_op_set(&pt->op[4], 85, 1,  0, 64, 45, 25, 60, 99, 85, 80, 2);
        fm_op_set(&pt->op[5], 82, 1,  0, 58, 40, 22, 58, 99, 72, 65, 5);
        break;
    case 5: /* Warm Brass (DX7 Brass 2 / 80s Pop & MPB fat analog brass) */
        pt->algorithm = 21; pt->feedback = 5;
        pt->spread = 45u;
        fm_op_set(&pt->op[0], 99, 1,  0, 56, 38, 22, 48, 99, 92, 88, 2);
        fm_op_set(&pt->op[1], 72, 1,  0, 48, 36, 20, 46, 99, 76, 66, 4);
        fm_op_set(&pt->op[2], 94, 1,  4, 58, 38, 22, 48, 99, 90, 86, 2);
        fm_op_set(&pt->op[3], 92, 1, -4, 54, 38, 22, 48, 99, 90, 86, 2);
        fm_op_set(&pt->op[4], 86, 1,  2, 52, 36, 20, 46, 99, 84, 78, 2);
        fm_op_set(&pt->op[5], 76, 1,  0, 46, 34, 20, 44, 99, 68, 58, 5);
        break;
    case 6: /* Lately / Solid Bass */
        pt->algorithm = 15; pt->feedback = 6;
        fm_op_set(&pt->op[0], 99, 1,  0, 88, 46, 30, 68, 99, 80, 58, 2);
        fm_op_set(&pt->op[1], 80, 1,  0, 86, 54, 42, 66, 99, 58, 28, 5);
        fm_op_set(&pt->op[2], 74, 2,  0, 86, 58, 44, 66, 99, 48, 20, 5);
        fm_op_set(&pt->op[3], 78, 1,  0, 86, 56, 42, 66, 99, 52, 24, 5);
        fm_op_set(&pt->op[4], 70, 3,  0, 86, 62, 48, 66, 99, 36,  0, 6);
        fm_op_set(&pt->op[5], 76, 1,  0, 86, 58, 44, 66, 99, 50, 24, 4);
        break;
    case 7: /* Slap FM Bass */
        pt->algorithm = 4; pt->feedback = 6;
        fm_op_set(&pt->op[0], 99, 1,  0, 88, 48, 34, 70, 99, 78, 48, 2);
        fm_op_set(&pt->op[1], 82, 2,  0, 88, 60, 48, 68, 99, 40,  0, 6);
        fm_op_set(&pt->op[2], 84, 1,  0, 88, 54, 42, 70, 99, 55,  0, 3);
        fm_op_set(&pt->op[3], 80, 7,  0, 88, 68, 56, 70, 99, 12,  0, 7);
        fm_op_set(&pt->op[4], 80, 0,  0, 88, 46, 32, 68, 99, 76, 45, 2);
        fm_op_set(&pt->op[5], 70, 1,  0, 88, 58, 44, 68, 99, 42, 15, 5);
        break;
    case 8: /* Tubular Bells */
        pt->algorithm = 4; pt->feedback = 4;
        fm_op_set(&pt->op[0], 99, 1,  0, 88, 26, 14, 34, 99, 78,  0, 2);
        fm_op_set(&pt->op[1], 80, 3,  4, 88, 34, 22, 38, 99, 58,  0, 4);
        fm_op_set(&pt->op[2], 88, 2, -3, 88, 30, 18, 36, 99, 68,  0, 2);
        fm_op_set(&pt->op[3], 76, 7,  2, 88, 40, 26, 42, 99, 45,  0, 5);
        fm_op_set(&pt->op[4], 82, 1,  2, 88, 24, 12, 32, 99, 80,  0, 2);
        fm_op_set(&pt->op[5], 68, 5, -2, 88, 38, 24, 38, 99, 50,  0, 4);
        break;
    case 9: /* FM Marimba / Vibes */
        pt->algorithm = 4; pt->feedback = 2;
        fm_op_set(&pt->op[0], 99, 1,  0, 88, 44, 32, 54, 99, 58,  0, 2);
        fm_op_set(&pt->op[1], 70, 4,  0, 88, 60, 48, 58, 99, 20,  0, 5);
        fm_op_set(&pt->op[2], 80, 1,  1, 88, 42, 30, 52, 99, 55,  0, 2);
        fm_op_set(&pt->op[3], 62, 10, 0, 88, 66, 54, 62, 99, 10,  0, 6);
        fm_op_set(&pt->op[4], 76, 1, -1, 88, 40, 28, 50, 99, 52,  0, 2);
        fm_op_set(&pt->op[5], 52, 2,  0, 88, 56, 44, 56, 99, 22,  0, 4);
        break;
    case 10: /* DX7 Vibes (Classic metallic mallet + gentle vibraphone tremolo, Oculos/Paralamas vibe!) */
        pt->algorithm = 4; pt->feedback = 2;
        pt->lfo_speed = 38u; pt->lfo_amd = 44u; pt->spread = 40u;
        fm_op_set(&pt->op[0], 99, 1,  0, 94, 24, 14, 42, 99, 84,  0, 2);
        fm_op_set(&pt->op[1], 74, 4,  0, 94, 52, 38, 52, 99, 26,  0, 5);
        fm_op_set(&pt->op[2], 88, 1,  2, 94, 26, 16, 44, 99, 80,  0, 2);
        fm_op_set(&pt->op[3], 68, 10, 1, 94, 64, 50, 58, 99, 10,  0, 6);
        fm_op_set(&pt->op[4], 84, 1, -2, 94, 22, 12, 40, 99, 82,  0, 2);
        fm_op_set(&pt->op[5], 58, 3,  0, 94, 46, 32, 50, 99, 32,  0, 5);
        break;
    case 11: /* Heavy FM Rock Lead (heavier, grittier stacked-modulator lead than FM Lead) */
        pt->algorithm = 0; pt->feedback = 7;
        pt->spread = 35u;
        fm_op_set(&pt->op[0], 99, 1,  0, 90, 44, 26, 68, 99, 98, 96, 2);
        fm_op_set(&pt->op[1], 88, 2,  1, 88, 44, 26, 66, 99, 88, 80, 4);
        fm_op_set(&pt->op[2], 96, 1,  4, 90, 44, 26, 68, 99, 96, 94, 2);
        fm_op_set(&pt->op[3], 82, 1, -3, 88, 42, 24, 66, 99, 84, 76, 4);
        fm_op_set(&pt->op[4], 78, 3,  2, 86, 40, 22, 64, 99, 76, 68, 4);
        fm_op_set(&pt->op[5], 84, 1,  0, 88, 42, 24, 66, 99, 86, 78, 4);
        break;
    case 12: /* FM Lead */
        pt->algorithm = 0; pt->feedback = 6;
        fm_op_set(&pt->op[0], 99, 1,  0, 84, 42, 25, 68, 99, 95, 95, 2);
        fm_op_set(&pt->op[1], 78, 2,  0, 82, 42, 25, 66, 99, 74, 62, 4);
        fm_op_set(&pt->op[2], 95, 1,  2, 84, 42, 25, 68, 99, 94, 92, 2);
        fm_op_set(&pt->op[3], 68, 1,  0, 82, 40, 24, 66, 99, 66, 52, 4);
        fm_op_set(&pt->op[4], 64, 3,  0, 80, 38, 22, 64, 99, 54, 42, 4);
        fm_op_set(&pt->op[5], 72, 1,  0, 82, 40, 24, 66, 99, 70, 60, 4);
        break;
    case 13: /* Warm FM Pad */
        pt->algorithm = 4; pt->feedback = 3;
        fm_op_set(&pt->op[0], 95, 1,  0, 32, 28, 20, 30, 95, 90, 88, 1);
        fm_op_set(&pt->op[1], 58, 2,  0, 30, 28, 20, 30, 92, 85, 82, 2);
        fm_op_set(&pt->op[2], 92, 1,  4, 34, 28, 20, 30, 95, 90, 88, 1);
        fm_op_set(&pt->op[3], 55, 1,  0, 30, 28, 20, 30, 90, 84, 80, 2);
        fm_op_set(&pt->op[4], 90, 1, -4, 34, 28, 20, 30, 95, 90, 88, 1);
        fm_op_set(&pt->op[5], 50, 2,  0, 28, 26, 20, 30, 88, 82, 78, 2);
        break;
    case 14: /* Strings Pad (Lush warm DX7 Synth Strings — ideal solo or layered with Piano) */
        pt->algorithm = 4; pt->feedback = 5;
        pt->spread = 75u;
        fm_op_set(&pt->op[0], 96, 1,  0, 26, 24, 18, 26, 96, 92, 90, 1);
        fm_op_set(&pt->op[1], 68, 1,  2, 24, 24, 18, 26, 94, 86, 82, 2);
        fm_op_set(&pt->op[2], 94, 1,  5, 28, 24, 18, 26, 96, 92, 90, 1);
        fm_op_set(&pt->op[3], 64, 2, -2, 26, 24, 18, 26, 92, 84, 78, 2);
        fm_op_set(&pt->op[4], 92, 1, -5, 28, 24, 18, 26, 96, 92, 90, 1);
        fm_op_set(&pt->op[5], 60, 1,  0, 24, 24, 18, 26, 90, 82, 76, 2);
        break;
    default: /* 15: Drawbar FM Organ (Alg 32: all 6 carriers) */
        pt->algorithm = 31; pt->feedback = 2;
        fm_op_set(&pt->op[0], 95, 0,  0, 84, 80, 80, 82, 99, 99, 99, 0); /* 16' */
        fm_op_set(&pt->op[1], 95, 1,  0, 84, 80, 80, 82, 99, 99, 99, 0); /* 8' */
        fm_op_set(&pt->op[2], 88, 2,  0, 84, 80, 80, 82, 99, 99, 99, 0); /* 4' */
        fm_op_set(&pt->op[3], 82, 3,  0, 84, 80, 80, 82, 99, 99, 99, 0); /* 2-2/3' */
        fm_op_set(&pt->op[4], 76, 4,  0, 84, 80, 80, 82, 99, 99, 99, 0); /* 2' */
        fm_op_set(&pt->op[5], 70, 8,  0, 84, 80, 80, 82, 99, 99, 99, 0); /* 1' */
        break;
    }
}

int fm_load_syx_voice(fm_state_t *fm, const uint8_t *vdata, uint32_t len)
{
    int op_i;
    fm_patch_t *pt;
    fm_syx_ext_t *ex;
    if (!fm || !vdata)
        return -1;
    pt = &fm->patch;
    ex = &fm->ext;
    memset(ex, 0, sizeof(*ex));
    pt->mod_bright = 50u;
    pt->env_atk    = 50u;
    pt->env_rel    = 50u;
    pt->spread     = 28u;
    if (len == 128u) {
        /* Packed DX7 voice (17 bytes/op, OP6..OP1) */
        for (op_i = 0; op_i < FM_NOPS; op_i++) {
            const uint8_t *b = vdata + (5 - op_i) * 17;
            fm_op_param_t *o = &pt->op[op_i];
            o->r[0] = b[0] & 0x7Fu;
            o->r[1] = b[1] & 0x7Fu;
            o->r[2] = b[2] & 0x7Fu;
            o->r[3] = b[3] & 0x7Fu;
            o->l[0] = b[4] & 0x7Fu;
            o->l[1] = b[5] & 0x7Fu;
            o->l[2] = b[6] & 0x7Fu;
            o->l[3] = b[7] & 0x7Fu;
            ex->kb_bp[op_i] = b[8] & 0x7Fu;
            ex->kb_ld[op_i] = b[9] & 0x7Fu;
            ex->kb_rd[op_i] = b[10] & 0x7Fu;
            ex->kb_lc[op_i] = b[11] & 0x03u;
            ex->kb_rc[op_i] = (b[11] >> 2) & 0x03u;
            ex->op_rs[op_i] = b[12] & 0x07u;
            o->detune   = (int8_t)(((b[12] >> 3) & 0x0Fu) - 7);
            ex->op_ams[op_i] = b[13] & 0x03u;
            o->vel_sens = (b[13] >> 2) & 0x07u;
            o->level    = b[14] & 0x7Fu;
            o->fixed    = b[15] & 0x01u;
            o->coarse   = (b[15] >> 1) & 0x1Fu;
            o->fine     = b[16] & 0x7Fu;
        }
        pt->algorithm = vdata[110] & 0x1Fu;
        pt->feedback  = vdata[111] & 0x07u;
        pt->key_sync  = (vdata[111] >> 3) & 0x01u;
        pt->lfo_speed = vdata[112] & 0x7Fu;
        pt->lfo_pmd   = vdata[114] & 0x7Fu;
        pt->lfo_amd   = vdata[115] & 0x7Fu;
        pt->lfo_wave  = (vdata[116] >> 1) & 0x07u;
        if (pt->lfo_wave > 5u) pt->lfo_wave = 4u;
        ex->pms       = (vdata[116] >> 4) & 0x07u;
        memcpy(pt->name, vdata + 118, 10);
        pt->name[10] = '\0';
        return 0;
    }
    if (len == 155u) {
        /* Unpacked DX7 single voice (VCED: 21 bytes/op, OP6..OP1) */
        for (op_i = 0; op_i < FM_NOPS; op_i++) {
            const uint8_t *b = vdata + (5 - op_i) * 21;
            fm_op_param_t *o = &pt->op[op_i];
            o->r[0] = b[0] & 0x7Fu;
            o->r[1] = b[1] & 0x7Fu;
            o->r[2] = b[2] & 0x7Fu;
            o->r[3] = b[3] & 0x7Fu;
            o->l[0] = b[4] & 0x7Fu;
            o->l[1] = b[5] & 0x7Fu;
            o->l[2] = b[6] & 0x7Fu;
            o->l[3] = b[7] & 0x7Fu;
            ex->kb_bp[op_i]  = b[8] & 0x7Fu;
            ex->kb_ld[op_i]  = b[9] & 0x7Fu;
            ex->kb_rd[op_i]  = b[10] & 0x7Fu;
            ex->kb_lc[op_i]  = b[11] & 0x03u;
            ex->kb_rc[op_i]  = b[12] & 0x03u;
            ex->op_rs[op_i]  = b[13] & 0x07u;
            ex->op_ams[op_i] = b[14] & 0x03u;
            o->vel_sens = b[15] & 0x07u;
            o->level    = b[16] & 0x7Fu;
            o->fixed    = b[17] & 0x01u;
            o->coarse   = b[18] & 0x1Fu;
            o->fine     = b[19] & 0x7Fu;
            o->detune   = (int8_t)((b[20] & 0x0Fu) - 7);
        }
        pt->algorithm = vdata[134] & 0x1Fu;
        pt->feedback  = vdata[135] & 0x07u;
        pt->key_sync  = vdata[136] & 0x01u;
        pt->lfo_speed = vdata[137] & 0x7Fu;
        pt->lfo_pmd   = vdata[139] & 0x7Fu;
        pt->lfo_amd   = vdata[140] & 0x7Fu;
        pt->lfo_wave  = vdata[142] & 0x07u;
        if (pt->lfo_wave > 5u) pt->lfo_wave = 4u;
        ex->pms       = vdata[143] & 0x07u;
        memcpy(pt->name, vdata + 145, 10);
        pt->name[10] = '\0';
        return 0;
    }
    return -2;
}

int fm_load_syx(fm_state_t *fm, const uint8_t *syx, uint32_t len, int patch_idx)
{
    if (!fm || !syx)
        return -1;
    if (len == FM_SYX_SIZE && syx[0] == 0xF0u && syx[1] == 0x43u && syx[3] == 0x09u && syx[4103] == 0xF7u) {
        if (patch_idx < 0 || patch_idx >= FM_SYX_VOICES) return -1;
        return fm_load_syx_voice(fm, syx + 6u + (uint32_t)patch_idx * 128u, 128u);
    }
    if (len == 4096u) {
        if (patch_idx < 0 || patch_idx >= FM_SYX_VOICES) return -1;
        return fm_load_syx_voice(fm, syx + (uint32_t)patch_idx * 128u, 128u);
    }
    if (len == 163u && syx[0] == 0xF0u && syx[1] == 0x43u && syx[3] == 0x00u && syx[162] == 0xF7u) {
        return fm_load_syx_voice(fm, syx + 6u, 155u);
    }
    if (len == 128u || len == 155u) {
        return fm_load_syx_voice(fm, syx, len);
    }
    return -2;
}

void fm_init(fm_state_t *fm)
{
    memset(fm, 0, sizeof(*fm));
    fm->max_voices = FM_MAX_VOICES;
    fm->bend_q16   = 65536u;
    fm->drift_rng  = 0x5A17C39Du;
    fm->last_key   = 60u;
    fm_preset(fm, 0);
}

void fm_bend(fm_state_t *fm, uint32_t ratio_q16)
{
    int i, op;
    fm->bend_q16 = ratio_q16 ? ratio_q16 : 65536u;
    for (i = 0; i < FM_MAX_VOICES; i++) {
        if (fm->v[i].active) {
            for (op = 0; op < FM_NOPS; op++) {
                uint32_t ni = fm_op_inc(fm->v[i].key, &fm->patch.op[op], fm->bend_q16);
                fm->v[i].tgt_inc[op] = ni;
                if (!fm->glide) fm->v[i].inc[op] = ni;
            }
        }
    }
}

void fm_note_on(fm_state_t *fm, int key, int vel)
{
    int i, op, slot = -1, steal = 0;
    int32_t min_e = 0x7FFFFFFF;
    fm_voice_t *v;
    int cap = fm->max_voices > FM_MAX_VOICES ? FM_MAX_VOICES : fm->max_voices;
    int legato_slur = 0;
    uint8_t prev_key = fm->last_key ? fm->last_key : (uint8_t)key;

    if (vel <= 0) {
        fm_note_off(fm, key);
        return;
    }
    if (fm->poly_mode >= 1u) {
        /* Mono (1) or Legato (2): always use voice 0, silence others */
        slot = 0;
        for (i = 1; i < FM_MAX_VOICES; i++)
            fm->v[i].active = 0;
        if (fm->poly_mode == 2u && fm->v[0].active == 1u)
            legato_slur = 1;
    } else {
        for (i = 0; i < cap; i++) {
            if (!fm->v[i].active && slot < 0)
                slot = i;
            if ((fm->v[i].active == 3 || fm->v[i].tail) && fm->v[i].env[0] < min_e) {
                min_e = fm->v[i].env[0];
                steal = i;
            }
        }
        if (slot < 0)
            slot = steal;
    }
    v = &fm->v[slot];
    fm->last_key = (uint8_t)key;
    if (legato_slur) {
        /* Legato slur: smoothly update pitch targets without retriggering EGs */
        v->key = (uint8_t)key;
        v->vel = (uint8_t)vel;
        for (op = 0; op < FM_NOPS; op++) {
            uint32_t ti = fm_op_inc(key, &fm->patch.op[op], fm->bend_q16);
            v->tgt_inc[op] = ti;
            if (!fm->glide) v->inc[op] = ti;
        }
        return;
    }
    memset(v, 0, sizeof(*v));
    v->key    = (uint8_t)key;
    v->vel    = (uint8_t)vel;
    v->active = 1;
    fm->flt_env_val = 1.0f;
    fm->drift_rng = fm->drift_rng * 1664525u + 1013904223u;
    v->drift_q12 = (int16_t)(((int32_t)(fm->drift_rng >> 16) & 63) - 32);
    {
        int spr = (int)fm->patch.spread;
        int offs = ((slot & 1) ? 1 : -1) * (((slot >> 1) + 1) * 18);
        int pan = 128 + (offs * spr) / 100;
        v->pan = (uint8_t)(pan < 16 ? 16 : pan > 240 ? 240 : pan);
    }
    fm->free_ph += 0x29A31F13u;
    for (op = 0; op < FM_NOPS; op++) {
        uint32_t ti = fm_op_inc(key, &fm->patch.op[op], fm->bend_q16);
        v->ph[op]      = fm->patch.key_sync ? 0u : (fm->free_ph + (uint32_t)op * 0x1F3D5B79u);
        v->tgt_inc[op] = ti;
        v->inc[op]     = fm->glide ? fm_op_inc((int)prev_key, &fm->patch.op[op], fm->bend_q16) : ti;
        v->env[op]     = 0;
        v->stage[op]   = 0;
        v->op_scale[op] = fm_kb_scale_q12(key,
            fm->ext.kb_bp[op], fm->ext.kb_ld[op], fm->ext.kb_rd[op],
            fm->ext.kb_lc[op], fm->ext.kb_rc[op]);
        {
            int rs = (int)fm->ext.op_rs[op];
            int kdiff = key > 36 ? (key - 36) : 0;
            int rmul = 16 + (rs * kdiff) / 24;
            v->op_rs_mul[op] = (uint8_t)(rmul > 48 ? 48 : rmul);
        }
    }
}

void fm_note_off(fm_state_t *fm, int key)
{
    int i, op;
    for (i = 0; i < FM_MAX_VOICES; i++) {
        if (fm->v[i].active == 1 && fm->v[i].key == (uint8_t)key) {
            if (fm->sustain) {
                fm->v[i].active = 2;
            } else {
                fm->v[i].active = 3;
                for (op = 0; op < FM_NOPS; op++)
                    fm->v[i].stage[op] = 3;
            }
        }
    }
}

void fm_sustain(fm_state_t *fm, int val_0_127)
{
    int on = val_0_127 >= 64;
    int i, op;
    fm->sustain = (uint8_t)on;
    if (!on) {
        for (i = 0; i < FM_MAX_VOICES; i++) {
            if (fm->v[i].active == 2) {
                fm->v[i].active = 3;
                for (op = 0; op < FM_NOPS; op++)
                    fm->v[i].stage[op] = 3;
            }
        }
    }
}

void fm_enter_patch_remain(fm_state_t *fm)
{
    int i, op;
    for (i = 0; i < FM_MAX_VOICES; i++) {
        if (fm->v[i].active) {
            fm->v[i].tail = 1;
            if (fm->v[i].active == 1) {
                fm->v[i].active = fm->sustain ? 2u : 3u;
                if (fm->v[i].active == 3) {
                    for (op = 0; op < FM_NOPS; op++)
                        fm->v[i].stage[op] = 3;
                }
            }
        }
    }
}

void fm_shed(fm_state_t *fm)
{
    int i, pick = -1;
    int32_t min_e = 0x7FFFFFFF;
    for (i = 0; i < FM_MAX_VOICES; i++) {
        if ((fm->v[i].active == 3 || fm->v[i].tail) && fm->v[i].env[0] < min_e) {
            min_e = fm->v[i].env[0];
            pick = i;
        }
    }
    if (pick >= 0)
        fm->v[pick].active = 0;
}

void fm_panic(fm_state_t *fm)
{
    memset(fm->v, 0, sizeof(fm->v));
    fm->sustain = 0;
}

int fm_active(const fm_state_t *fm)
{
    int i, n = 0;
    for (i = 0; i < FM_MAX_VOICES; i++)
        if (fm->v[i].active)
            n++;
    return n;
}

void fm_render_block(fm_state_t *fm, int32_t *outL, int32_t *outR, int32_t gain_q15)
{
    const fm_alg_t *alg = &FM_ALGS[fm->patch.algorithm & 31u];
    int32_t op_lvl[FM_NOPS];
    int32_t blkL[DSP_BLOCK], blkR[DSP_BLOCK];
    int32_t lfo_val_q15 = 0;
    int32_t lfo_pm_q12 = 0;
    int32_t lfo_am_q15 = 0;
    int mod_brt_q8, atk_q8, dec_q8, rel_q8;
    int glide_sh = 0;
    int i, op, s, any_rendered = 0;
    int fb_sh = fm->patch.feedback ? (9 - fm->patch.feedback) : 16;

    if (gain_q15 <= 0)
        return;

    memset(blkL, 0, sizeof(blkL));
    memset(blkR, 0, sizeof(blkR));
    if (fm->glide > 0u) {
        glide_sh = 1 + ((int)fm->glide * 6) / 100; /* 1 (fast) .. 7 (slow portamento) */
    }

    /* Advance block-rate DX7 LFO (0..99 speed -> ~0.06 Hz .. 35 Hz) */
    if (fm->patch.lfo_pmd || fm->patch.lfo_amd) {
        uint32_t spd = (uint32_t)fm->patch.lfo_speed;
        uint32_t linc = 90000u + spd * spd * 1200u;
        uint32_t prev_ph = fm->lfo_ph;
        uint32_t p32 = (fm->lfo_ph += linc);
        uint32_t p16 = p32 >> 16;
        switch (fm->patch.lfo_wave) {
        case 0: /* Triangle */
            lfo_val_q15 = (p16 < 32768u) ? ((int32_t)(p16 << 1) - 32768)
                                         : (32767 - (int32_t)((p16 - 32768u) << 1));
            break;
        case 1: /* Saw Down */
            lfo_val_q15 = 32767 - (int32_t)p16;
            break;
        case 2: /* Saw Up */
            lfo_val_q15 = (int32_t)p16 - 32768;
            break;
        case 3: /* Square */
            lfo_val_q15 = (p16 < 32768u) ? 32767 : -32767;
            break;
        case 5: /* Sample & Hold */
            if (p32 < prev_ph)
                fm->lfo_sh = (int32_t)(((p32 * 1664525u + 1013904223u) >> 16) & 0xFFFFu) - 32768;
            lfo_val_q15 = fm->lfo_sh;
            break;
        default: /* 4: Sine */
            lfo_val_q15 = dsp_sin_q15(p32);
            break;
        }
        /* PMD: up to +/- ~1 semitone (6% inc -> ~250 in Q12) */
        lfo_pm_q12 = (lfo_val_q15 * (int32_t)fm->patch.lfo_pmd) >> 12;
        /* AMD: unipolar attenuation 0..32767 */
        lfo_am_q15 = (((lfo_val_q15 + 32768) >> 1) * (int32_t)fm->patch.lfo_amd) / 99;
    }

    mod_brt_q8 = 64 + ((int)fm->patch.mod_bright * 384) / 100; /* 50 -> 256 (1.0x) */
    atk_q8     = (fm->patch.env_atk <= 50u)
                 ? (1 + ((int)fm->patch.env_atk * (int)fm->patch.env_atk) / 10)
                 : (256 + ((int)fm->patch.env_atk - 50) * 15);
    dec_q8     = (fm->env_dec <= 50u)
                 ? (4 + ((int)fm->env_dec * (int)fm->env_dec) / 10)
                 : (256 + ((int)fm->env_dec - 50) * 15);
    rel_q8     = (fm->patch.env_rel <= 50u)
                 ? (4 + ((int)fm->patch.env_rel * (int)fm->patch.env_rel) / 10)
                 : (256 + ((int)fm->patch.env_rel - 50) * 15);

    for (op = 0; op < FM_NOPS; op++) {
        int32_t lvl = fm_level_q15(fm->patch.op[op].level);
        if (!(alg->out_mask & (1u << op)) && mod_brt_q8 != 256) {
            lvl = (lvl * mod_brt_q8) >> 8;
            if (lvl > 32767) lvl = 32767;
        }
        op_lvl[op] = lvl;
    }

    for (i = 0; i < FM_MAX_VOICES; i++) {
        fm_voice_t *v = &fm->v[i];
        int32_t g_op[FM_NOPS];
        int32_t v_inc[FM_NOPS];
        int any_carrier = 0;
        int panR, panL;
        if (!v->active)
            continue;

        panR = (int)v->pan;
        panL = 256 - panR;

        /* Advance block-rate EG for each operator */
        for (op = 0; op < FM_NOPS; op++) {
            const fm_op_param_t *p = &fm->patch.op[op];
            int st = v->stage[op];
            if (st < 4) {
                int32_t tgt = (int32_t)p->l[st] << 15;
                int rmul_q8 = (int)v->op_rs_mul[op] << 4;
                int32_t step;
                if (st == 0 && atk_q8 != 256)      rmul_q8 = (rmul_q8 * atk_q8) >> 8;
                else if ((st == 1 || st == 2) && dec_q8 != 256) rmul_q8 = (rmul_q8 * dec_q8) >> 8;
                else if (st == 3 && rel_q8 != 256) rmul_q8 = (rmul_q8 * rel_q8) >> 8;
                if (rmul_q8 < 1) rmul_q8 = 1;
                step = fm_rate_step(p->r[st], rmul_q8);
                if (v->env[op] < tgt) {
                    v->env[op] += step;
                    if (v->env[op] >= tgt) {
                        v->env[op] = tgt;
                        if (st < 2) v->stage[op] = (uint8_t)(st + 1);
                    }
                } else if (v->env[op] > tgt) {
                    v->env[op] -= step;
                    if (v->env[op] <= tgt) {
                        v->env[op] = tgt;
                        if (st < 2) v->stage[op] = (uint8_t)(st + 1);
                        else if (st == 3 && tgt == 0) v->stage[op] = 4;
                    }
                } else if (st == 3 && tgt == 0) {
                    v->stage[op] = 4;
                }
            }
            /* Exponential EG lookup + KB Level Scaling + Velocity + LFO Amp Mod */
            {
                int e_idx = (int)(v->env[op] >> 15);
                int32_t e_q15 = e_idx <= 0 ? 0 : e_idx >= 99 ? 32767 : (int32_t)FM_EXP_LUT[e_idx];
                int32_t vs = 32768 - ((int32_t)p->vel_sens * (127 - v->vel) * 32);
                int32_t g = (op_lvl[op] * (e_q15 >> 3)) >> 12;
                g = (g * (vs >> 3)) >> 12;
                g = (g * (int32_t)v->op_scale[op]) >> 12;
                if (lfo_am_q15 > 0) {
                    int ams = (int)fm->ext.op_ams[op];
                    int32_t am_atten = ams ? (lfo_am_q15 >> (3 - ams)) : (lfo_am_q15 >> 2);
                    if (am_atten > 30000) am_atten = 30000;
                    g = (g * (32768 - am_atten)) >> 15;
                }
                g_op[op] = g;
                if ((alg->out_mask & (1u << op)) && g > 8)
                    any_carrier = 1;
            }
            {
                uint32_t inc = v->inc[op];
                if (glide_sh > 0 && inc != v->tgt_inc[op]) {
                    int32_t diff = (int32_t)(v->tgt_inc[op] - inc);
                    int32_t step = diff >> glide_sh;
                    if (step == 0) step = diff > 0 ? 1 : -1;
                    inc = (uint32_t)((int32_t)inc + step);
                    v->inc[op] = inc;
                }
                /* opsix-style real-time Modulator Ratio Shift (-2..+4) */
                if (fm->mod_ratio != 0 && !(alg->out_mask & (1u << op))) {
                    int mr = (int)fm->mod_ratio;
                    if (mr == -2)      inc >>= 2;
                    else if (mr == -1) inc >>= 1;
                    else if (mr == 1)  inc <<= 1;
                    else if (mr == 2)  inc += (inc >> 1);
                    else if (mr == 3)  inc <<= 2;
                    else if (mr >= 4)  inc = (inc << 1) + inc;
                }
                {
                    int32_t pm_tot = lfo_pm_q12;
                    if (fm->detune_amt > 0u) {
                        int sgn = ((op + i) & 1) ? 1 : -1;
                        pm_tot += (sgn * (int32_t)fm->detune_amt * ((op & 3) + 1)) >> 3;
                    }
                    if (fm->analog_drift > 0u) {
                        pm_tot += ((int32_t)v->drift_q12 * (int32_t)fm->analog_drift) >> 6;
                    }
                    if (pm_tot != 0)
                        inc = (uint32_t)((int32_t)inc + ((int32_t)(inc >> 12) * pm_tot));
                }
                v_inc[op] = (int32_t)inc;
            }
        }

        if (v->active == 3 && !any_carrier) {
            v->active = 0;
            continue;
        }
        any_rendered = 1;

        /* Render 32 samples, computing OP6 -> OP1 so modulators are ready before carriers */
        for (s = 0; s < (int)DSP_BLOCK; s++) {
            int32_t out[FM_NOPS];
            int32_t mix = 0;
            for (op = FM_NOPS - 1; op >= 0; op--) {
                int32_t mod = 0;
                uint8_t mm = alg->mod_mask[op];
                if (mm) {
                    int j;
                    for (j = op + 1; j < FM_NOPS; j++) {
                        if (mm & (1u << j))
                            mod += out[j];
                    }
                }
                if (op == alg->fb_op && fm->patch.feedback) {
                    mod += (v->fb1 + v->fb2) >> fb_sh;
                }
                v->ph[op] += (uint32_t)v_inc[op];
                {
                    /* Calibrated DX7 modulation index (~1.25*pi rad at full single-op scale) */
                    uint32_t ph = v->ph[op] + ((uint32_t)mod << 16) + ((uint32_t)mod << 14);
                    int32_t y = (dsp_sin_q15(ph) * g_op[op]) >> 15;
                    out[op] = y;
                    if (op == alg->fb_op) {
                        v->fb2 = v->fb1;
                        v->fb1 = y;
                    }
                    if (alg->out_mask & (1u << op))
                        mix += y;
                }
            }
            {
                int32_t samp = (dsp_sat16(mix >> 1) * gain_q15) >> 12;
                if (fm->dac_mode) samp &= ~15; /* Classic 1983 DX7 12-bit DAC quantization */
                blkL[s] += (samp * panL) >> 8;
                blkR[s] += (samp * panR) >> 8;
            }
        }
    }

    if (!any_rendered)
        return;

    /* Post-FM Warm Overdrive & Stereo Resonant Filter (MODX / SY77 / Digitone) */
    {
        int use_drv = fm->drive > 0u;
        int use_flt = !(fm->filt_type == 0u && fm->cutoff >= 99u && fm->reso == 0u && fm->filt_env == 0);
        if (!use_drv && !use_flt) {
            for (s = 0; s < (int)DSP_BLOCK; s++) {
                outL[s] += blkL[s];
                outR[s] += blkR[s];
            }
        } else {
            float f_cut = 1.0f, q_res = 1.0f, drv_g = 0.0f, drv_mk = 1.0f;
            if (use_drv) {
                drv_g = (float)fm->drive * 0.06f; /* 0..6.0 soft tube drive */
                drv_mk = 1.0f / (1.0f + drv_g * 0.35f);
            }
            if (use_flt) {
                /* Decay monophonic/paraphonic filter envelope per block */
                float fd = (float)fm->filt_dec * 0.01f;
                float dec_mul = 0.90f + fd * fd * 0.0985f; /* ~35ms .. ~4.5s */
                float kt = ((float)fm->key_track * 0.01f) * (((float)fm->last_key - 60.0f) * 0.009f);
                float norm = (float)fm->cutoff * 0.01f + ((float)fm->filt_env * 0.0065f) * fm->flt_env_val + kt;
                fm->flt_env_val *= dec_mul;
                if (fm->flt_env_val < 0.0005f) fm->flt_env_val = 0.0f;
                if (norm < 0.02f) norm = 0.02f;
                if (norm > 1.0f)  norm = 1.0f;
                f_cut = 0.012f + norm * norm * norm * 1.15f;
                if (f_cut > 1.25f) f_cut = 1.25f;
                q_res = 1.0f - ((float)fm->reso * 0.0088f);
                if (q_res < 0.12f) q_res = 0.12f;
            }
            for (s = 0; s < (int)DSP_BLOCK; s++) {
                float ch[2];
                int c;
                ch[0] = (float)blkL[s] * (1.0f / 32768.0f);
                ch[1] = (float)blkR[s] * (1.0f / 32768.0f);
                for (c = 0; c < 2; c++) {
                    float x = ch[c];
                    if (use_flt) {
                        float hp1 = x - fm->flt_lp1[c] - q_res * fm->flt_bp1[c];
                        fm->flt_bp1[c] += f_cut * hp1;
                        fm->flt_lp1[c] += f_cut * fm->flt_bp1[c];
                        if (fm->filt_type == 1u) { /* LP24: 2-stage cascaded SVF */
                            float hp2 = fm->flt_lp1[c] - fm->flt_lp2[c] - q_res * fm->flt_bp2[c];
                            fm->flt_bp2[c] += f_cut * hp2;
                            fm->flt_lp2[c] += f_cut * fm->flt_bp2[c];
                            x = fm->flt_lp2[c];
                        } else if (fm->filt_type == 2u) { /* BP */
                            x = fm->flt_bp1[c];
                        } else if (fm->filt_type == 3u) { /* HP */
                            x = hp1;
                        } else { /* LP12 */
                            x = fm->flt_lp1[c];
                        }
                    }
                    if (use_drv) {
                        float ax = x < 0.0f ? -x : x;
                        x = (x * (1.0f + drv_g) / (1.0f + drv_g * ax)) * drv_mk;
                    }
                    ch[c] = x * 32768.0f;
                }
                outL[s] += (int32_t)ch[0];
                outR[s] += (int32_t)ch[1];
            }
        }
    }
}
