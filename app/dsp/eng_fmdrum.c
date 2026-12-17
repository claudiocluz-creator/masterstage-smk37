/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — 16-Piece Editable FM Drum Kit Engine (Phase 5 Final).
 * Pure 32-bit fixed-point per-sample loop (AC791N / pi32v2 mul64-safe). */
#include <string.h>
#include "dsp_math.h"
#include "eng_fmdrum.h"

/* 16 Factory FM Drum Pieces (~384 bytes in Flash, zero PCM samples):
 * {pitch, sweep, decay, mod_idx, noise_fb, vol, pan, choke, rnum, rden, mode, flags, name} */
static const fmdrum_piece_t FMDRUM_FACTORY[FMDRUM_NPIECES] = {
    {34, 88, 32, 48, 12, 122,   0, 0,  2, 1, FMDRUM_MODE_TONE,     0, "KICK PUNCH "}, /* 0: C1  (36) */
    {29, 72, 68, 22,  5, 125,   0, 0,  1, 1, FMDRUM_MODE_TONE,     0, "KICK 808   "}, /* 1: C#1 (37) */
    {52, 42, 34, 58, 78, 118,  -4, 0,  5, 2, FMDRUM_MODE_SNARE,    0, "SNARE 80S  "}, /* 2: D1  (38) */
    {69, 30, 14, 72, 28, 108,  10, 0,  7, 2, FMDRUM_MODE_SNARE,    0, "RIMSHOT    "}, /* 3: D#1 (39) */
    {58, 18, 36, 45, 92, 112,   8, 0,  9, 4, FMDRUM_MODE_SNARE,    0, "CLAP       "}, /* 4: E1  (40) */
    {86,  5, 12, 85, 80,  96, -18, 1, 17, 5, FMDRUM_MODE_METALLIC, 0, "CLOSED HH  "}, /* 5: F1  (41) choke=1 */
    {86,  5, 58, 88, 82, 100, -18, 1, 17, 5, FMDRUM_MODE_METALLIC, 0, "OPEN HH    "}, /* 6: F#1 (42) choke=1 */
    {41, 55, 48, 32,  8, 112, -22, 0,  3, 2, FMDRUM_MODE_TONE,     0, "LOW TOM    "}, /* 7: G1  (43) */
    {47, 52, 44, 34,  8, 110,   0, 0,  3, 2, FMDRUM_MODE_TONE,     0, "MID TOM    "}, /* 8: G#1 (44) */
    {53, 48, 40, 36,  8, 108,  22, 0,  3, 2, FMDRUM_MODE_TONE,     0, "HIGH TOM   "}, /* 9: A1  (45) */
    {82,  8, 86, 92, 88, 104,  28, 0, 23, 7, FMDRUM_MODE_METALLIC, 0, "CRASH CYM  "}, /* 10: A#1(46) */
    {88,  4, 74, 80, 55,  98, -26, 0, 19, 5, FMDRUM_MODE_METALLIC, 0, "RIDE CYM   "}, /* 11: B1 (47) */
    {74,  6, 30, 82, 35, 102,  14, 0, 15,10, FMDRUM_MODE_METALLIC, 0, "COWBELL 808"}, /* 12: C2 (48) */
    {50, 38, 36, 40, 10, 110, -14, 2,  2, 1, FMDRUM_MODE_TONE,     0, "LOW CONGA  "}, /* 13: C#2(49) */
    {57, 36, 32, 44, 10, 108,  14, 2,  2, 1, FMDRUM_MODE_TONE,     0, "HIGH CONGA "}, /* 14: D2 (50) */
    {92,  4, 24, 76, 90,  94,  20, 0, 21, 6, FMDRUM_MODE_METALLIC, 0, "TAMB/SHAKER"}, /* 15: D#2(51) */
};

void fmdrum_factory_kit(fmdrum_kit_store_t *kit)
{
    memset(kit, 0, sizeof(*kit));
    kit->magic   = FMDRUM_MAGIC;
    kit->version = 1u;
    memcpy(kit->p, FMDRUM_FACTORY, sizeof(FMDRUM_FACTORY));
}

int fmdrum_kit_valid(const fmdrum_kit_store_t *kit)
{
    return kit && kit->magic == FMDRUM_MAGIC && kit->version == 1u;
}

void fmdrum_init(fmdrum_state_t *d)
{
    memset(d, 0, sizeof(*d));
    d->rng = 0x5A3C9617u;
    fmdrum_factory_kit(&d->kit);
}

void fmdrum_trigger_piece(fmdrum_state_t *d, int piece_0_15, int vel_1_127)
{
    const fmdrum_piece_t *pc;
    fmdrum_voice_t *v;
    int i, slot = -1, steal = 0;
    int32_t min_e = 0x7FFFFFFF;
    uint32_t base_inc;
    int32_t vel_g, pan_l, pan_r;

    if (!d || piece_0_15 < 0 || piece_0_15 >= (int)FMDRUM_NPIECES || vel_1_127 <= 0)
        return;

    pc = &d->kit.p[piece_0_15];
    d->last_piece = (uint8_t)piece_0_15;

    /* Enforce choke group (e.g. Closed HH chokes Open HH immediately) */
    if (pc->choke_group > 0) {
        for (i = 0; i < (int)FMDRUM_NVOICES; i++) {
            if (d->v[i].active && d->v[i].choke_group == pc->choke_group) {
                d->v[i].active = 0;
                d->v[i].amp_env = 0;
            }
        }
    }

    for (i = 0; i < (int)FMDRUM_NVOICES; i++) {
        if (!d->v[i].active && slot < 0)
            slot = i;
        if (d->v[i].active && d->v[i].amp_env < min_e) {
            min_e = d->v[i].amp_env;
            steal = i;
        }
    }
    if (slot < 0)
        slot = steal;

    v = &d->v[slot];
    memset(v, 0, sizeof(*v));
    base_inc     = dsp_midi_inc(pc->pitch);
    v->inc_c     = base_inc;
    v->inc_m     = (base_inc / (uint32_t)(pc->ratio_den ? pc->ratio_den : 1u)) *
                   (uint32_t)(pc->ratio_num ? pc->ratio_num : 1u);
    v->sweep_inc = (base_inc * (uint32_t)pc->sweep) >> 4; /* up to ~6x pitch drop on attack */
    v->amp_env   = 32767;
    v->mod_env   = 32767;
    v->sweep_env = 32767;
    v->piece     = (uint8_t)piece_0_15;
    v->choke_group = pc->choke_group;
    v->active    = 1u;

    vel_g = ((int32_t)vel_1_127 * (int32_t)pc->volume) << 1; /* ~0..32512 */
    pan_l = (64 - (int32_t)pc->pan) * 256; /* 0..32768 */
    pan_r = (64 + (int32_t)pc->pan) * 256;
    v->gain_l = (vel_g * dsp_clamp(pan_l, 0, 32767)) >> 15;
    v->gain_r = (vel_g * dsp_clamp(pan_r, 0, 32767)) >> 15;
}

int fmdrum_note_on(fmdrum_state_t *d, int midi_note, int vel)
{
    int idx;
    if (midi_note < FMDRUM_GM_BASE || midi_note >= FMDRUM_GM_BASE + (int)FMDRUM_NPIECES)
        return 0;
    idx = midi_note - FMDRUM_GM_BASE;
    fmdrum_trigger_piece(d, idx, vel);
    return 1;
}

void fmdrum_panic(fmdrum_state_t *d)
{
    memset(d->v, 0, sizeof(d->v));
}

int fmdrum_active(const fmdrum_state_t *d)
{
    int i, n = 0;
    for (i = 0; i < (int)FMDRUM_NVOICES; i++)
        if (d->v[i].active)
            n++;
    return n;
}

void fmdrum_render_block(fmdrum_state_t *d, int32_t *outL, int32_t *outR, int32_t gain_q15)
{
    int i, s;
    if (!d || gain_q15 <= 0)
        return;

    for (i = 0; i < (int)FMDRUM_NVOICES; i++) {
        fmdrum_voice_t *v = &d->v[i];
        const fmdrum_piece_t *pc;
        int32_t dec_m, mod_m, swp_m, gl, gr;
        uint32_t cur_inc_c;

        if (!v->active)
            continue;
        pc = &d->kit.p[v->piece];

        /* Per-block exponential decay multipliers in Q15 (fast for short hits, slow for 808/Crash) */
        dec_m = 28500 + ((int32_t)pc->decay * 42);    /* 28500..32700 */
        mod_m = 25000 + ((int32_t)pc->decay * 60);    /* modulation decays slightly faster */
        swp_m = 24000;                                /* ~20 ms pitch punch */

        cur_inc_c = v->inc_c + (((v->sweep_inc >> 8) * (uint32_t)(v->sweep_env >> 7)));
        gl = (v->gain_l * (v->amp_env >> 3)) >> 12;
        gr = (v->gain_r * (v->amp_env >> 3)) >> 12;
        gl = (gl * (gain_q15 >> 3)) >> 12;
        gr = (gr * (gain_q15 >> 3)) >> 12;

        for (s = 0; s < (int)DSP_BLOCK; s++) {
            int32_t mod_s, car_s, y;
            uint32_t ph_mod_off;

            v->ph_m += v->inc_m;
            v->ph_c += cur_inc_c;

            /* Modulator with optional metallic self-feedback */
            ph_mod_off = (pc->tone_mode == FMDRUM_MODE_METALLIC) ? ((uint32_t)v->fb_prev << 14) : 0u;
            mod_s = dsp_sin_q15(v->ph_m + ph_mod_off);
            v->fb_prev = (mod_s * (int32_t)pc->noise_fb) >> 7;

            /* Carrier phase-modulated by mod_s * mod_index * mod_env */
            {
                int32_t m_amt = ((mod_s * (int32_t)pc->mod_index) >> 6) * (v->mod_env >> 7) >> 8;
                car_s = dsp_sin_q15(v->ph_c + ((uint32_t)m_amt << 15));
            }

            if (pc->tone_mode == FMDRUM_MODE_TONE) {
                y = car_s;
            } else {
                int32_t nval;
                d->rng = d->rng * 1664525u + 1013904223u;
                nval = (int32_t)(d->rng >> 17) - 16384;
                y = ((car_s * (100 - (int32_t)pc->noise_fb)) + (nval * (int32_t)pc->noise_fb)) >> 7;
            }

            outL[s] += (dsp_sat16(y) * gl) >> 12;
            outR[s] += (dsp_sat16(y) * gr) >> 12;
        }

        v->amp_env   = (v->amp_env * dec_m) >> 15;
        v->mod_env   = (v->mod_env * mod_m) >> 15;
        v->sweep_env = (v->sweep_env * swp_m) >> 15;
        if (v->amp_env < 24) {
            v->active = 0;
            v->amp_env = 0;
        }
    }
}

static int fmd_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void fmdrum_edit_knob(fmdrum_state_t *d, int knob_0_7, int delta)
{
    fmdrum_piece_t *pc;
    if (!d || delta == 0) return;
    pc = &d->kit.p[d->last_piece & 15u];
    switch (knob_0_7 & 7) {
    case 0: pc->pitch     = (uint8_t)fmd_clamp((int)pc->pitch     + delta, 0, 127); break;
    case 1: pc->sweep     = (uint8_t)fmd_clamp((int)pc->sweep     + delta, 0, 100); break;
    case 2: pc->decay     = (uint8_t)fmd_clamp((int)pc->decay     + delta, 0, 100); break;
    case 3: pc->mod_index = (uint8_t)fmd_clamp((int)pc->mod_index + delta, 0, 100); break;
    case 4: pc->noise_fb  = (uint8_t)fmd_clamp((int)pc->noise_fb  + delta, 0, 100); break;
    case 5: pc->volume    = (uint8_t)fmd_clamp((int)pc->volume    + delta, 0, 127); break;
    case 6: pc->pan       = (int8_t) fmd_clamp((int)pc->pan       + delta, -64, 63); break;
    case 7: pc->tone_mode = (uint8_t)fmd_clamp((int)pc->tone_mode + (delta > 0 ? 1 : -1), 0, 2); break;
    }
}
