/* SPDX-License-Identifier: MPL-2.0
 * Master Stage Firmware — Additive Tonewheel Organ Engine (Phase 3). */
#include <string.h>
#include "dsp_math.h"
#include "eng_organ.h"

/* Exact Nord Stage 4 / Hammond B3 drawbar semitone offsets relative to 8' (0 = C4):
 * 16' (-12 = C3), 5-1/3' (+7 = G4, 3/2 of 8'), 8' (0 = C4), 4' (+12 = C5),
 * 2-2/3' (+19 = G5), 2' (+24 = C6), 1-3/5' (+28 = E6), 1-1/3' (+31 = G6), 1' (+36 = C7) */
static const int8_t DRAWBAR_SEMI[ORG_NDRAWBARS] = {-12, 7, 0, 12, 19, 24, 28, 31, 36};

/* Balanced Hammond B3 / VB3 drawbar EQ (Q8: 256 = 0 dB) so upper drawbars stay full & present */
static const uint16_t DRAWBAR_EQ_Q8[ORG_NDRAWBARS] = {256, 252, 256, 256, 252, 248, 244, 240, 236};

/* Authentic Hammond B3 logarithmic drawbar taper (~3 dB per step, 0..8 -> Q8 gain 0..256) */
static const uint16_t DRAWBAR_TAPER[9] = {0, 29, 41, 58, 82, 116, 164, 232, 256};

/* Subtle Hammond B3 physical tonewheel gear-ratio micro-detuning (in ppm of phase inc, Q16 offset around 65536)
 * Gives authentic B3 warmth/chorusing on 5ths (5-1/3', 2-2/3', 1-1/3') and 3rd (1-3/5') */
static const int16_t DRAWBAR_GEAR_Q16[ORG_NDRAWBARS] = {0, 68, 0, 0, 68, 0, -110, 68, 0};

/* Authentic Hammond B3 91-tonewheel manual foldback range: C2 (MIDI 36) to F#8 (MIDI 114 = wheel #91, 5920 Hz) */
#define ORG_FOLDBACK_BOT 36
#define ORG_FOLDBACK_TOP 114

static uint32_t organ_wheel_inc(int note, int semi, int db_idx)
{
    int n = note + semi;
    uint32_t inc;
    while (n > ORG_FOLDBACK_TOP)
        n -= 12;
    while (n < ORG_FOLDBACK_BOT)
        n += 12;
    inc = dsp_midi_inc(n);
    if (DRAWBAR_GEAR_Q16[db_idx] != 0)
        inc = (uint32_t)((int32_t)inc + ((int32_t)(inc >> 10) * (int32_t)DRAWBAR_GEAR_Q16[db_idx] >> 6));
    return inc;
}

static const char *const ORG_NAMES[ORG_NPRESETS] = {
    "JAZZ 888", "JIMMY PERC", "FULL 888888", "ROCK DRIVE",
    "GOSPEL", "BOSSA SOFT", "REGGAE BUB", "THEATRE"
};

const char *organ_preset_name(int preset_idx)
{
    int idx = preset_idx < 0 ? 0 : preset_idx >= ORG_NPRESETS ? 0 : preset_idx;
    return ORG_NAMES[idx];
}

void organ_preset(organ_state_t *o, int preset_idx)
{
    static const uint8_t P[ORG_NPRESETS][ORG_NDRAWBARS] = {
        {8, 8, 8, 0, 0, 0, 0, 0, 0}, /* 0: Jazz 888000000 */
        {8, 8, 8, 0, 0, 0, 0, 0, 0}, /* 1: Jimmy Smith Perc (3rd fast) */
        {8, 8, 8, 8, 8, 8, 8, 8, 8}, /* 2: Full Organ 888888888 */
        {8, 8, 8, 6, 0, 4, 0, 0, 4}, /* 3: Rock Drive */
        {8, 8, 8, 8, 6, 6, 4, 6, 8}, /* 4: Gospel */
        {8, 3, 8, 2, 0, 0, 0, 0, 2}, /* 5: Bossa / Soft */
        {0, 0, 8, 6, 0, 4, 0, 0, 0}, /* 6: Reggae Bubble */
        {8, 6, 8, 6, 4, 8, 4, 4, 8}, /* 7: Theatre */
    };
    int idx = preset_idx < 0 ? 0 : preset_idx >= ORG_NPRESETS ? ORG_NPRESETS - 1 : preset_idx;
    int i;
    for (i = 0; i < ORG_NDRAWBARS; i++)
        o->p.drawbar[i] = P[idx][i];
    o->p.key_click   = (idx == 5 || idx == 7) ? 20 : (idx == 3 ? 65 : 42);
    o->p.perc_on     = (idx == 0 || idx == 1 || idx == 3 || idx == 6) ? 1 : 0;
    o->p.perc_3rd    = (idx == 1 || idx == 3) ? 1 : 0;
    o->p.perc_soft   = (idx == 0 || idx == 6) ? 1 : 0;
    o->p.perc_fast   = (idx == 7) ? 0 : 1;
    /* Clean headroom by default (drive = 0 OFF on all classic presets; gentle 28 on ROCK DRIVE) */
    o->p.drive       = (idx == 3) ? 28 : 0;
    o->p.rotary_on   = 1;
    o->p.rotary_fast = (idx == 2 || idx == 7) ? 1 : 0;
    o->rot_mod       = o->p.rotary_fast ? 127u : 0u;
}

void organ_init(organ_state_t *o)
{
    memset(o, 0, sizeof(*o));
    o->max_voices = ORG_MAX_VOICES;
    o->bend_q16   = 65536u;
    o->noise_rng  = 0x13579BDFu;
    o->rot_slow_dhz = 24u;     /* 2.4 Hz default SLOW (30% slower than 3.5 Hz) */
    o->rot_fast_dhz = 70u;     /* 7.0 Hz default FAST */
    o->pre_glue   = 35u;       /* warm B3/Leslie tube glue */
    o->cab_tone   = 42u;       /* ~3.2 kHz 2-pole Leslie 122 horn roll-off */
    o->cab_body   = 45u;       /* woody low-mid body */
    o->horn_depth = 55u;       /* clean stereo directional horn + smooth Doppler */
    o->horn_spd   = 7479672;   /* ~2.40 Hz SLOW horn (at 1378.125 blk/s) */
    o->bass_spd   = 6411144;   /* ~2.05 Hz SLOW bass rotor */
    o->rot_dl_q8  = 32 << 8;
    o->rot_dr_q8  = 32 << 8;
    organ_preset(o, 0);
}

void organ_set_drawbar(organ_state_t *o, int idx, int val0_8)
{
    if (idx < 0 || idx >= ORG_NDRAWBARS)
        return;
    o->p.drawbar[idx] = (uint8_t)dsp_clamp(val0_8, 0, 8);
}

void organ_set_rotary_mod(organ_state_t *o, int mod_0_127)
{
    o->rot_mod = (uint8_t)dsp_clamp(mod_0_127, 0, 127);
    o->p.rotary_fast = (o->rot_mod >= 64u) ? 1u : 0u;
}

void organ_bend(organ_state_t *o, uint32_t ratio_q16)
{
    o->bend_q16 = ratio_q16 ? ratio_q16 : 65536u;
}

void organ_note_on(organ_state_t *o, int key, int vel)
{
    int i, slot = -1, oldest = 0;
    int32_t min_env = 0x7FFFFFFF;
    organ_voice_t *v;
    int cap = o->max_voices > ORG_MAX_VOICES ? ORG_MAX_VOICES : o->max_voices;

    if (vel <= 0) {
        organ_note_off(o, key);
        return;
    }
    /* Reuse same key if already active (non-tail) */
    for (i = 0; i < cap; i++) {
        if (o->v[i].active && !o->v[i].tail && o->v[i].key == (uint8_t)key) {
            slot = i;
            break;
        }
        if (!o->v[i].active && slot < 0)
            slot = i;
        if (o->v[i].active == 3 && o->v[i].env < min_env) {
            min_env = o->v[i].env;
            oldest = i;
        }
    }
    if (slot < 0)
        slot = oldest;

    v = &o->v[slot];
    if (!v->active || v->key != (uint8_t)key) {
        for (i = 0; i < ORG_NDRAWBARS; i++) {
            v->inc[i] = organ_wheel_inc(key, DRAWBAR_SEMI[i], i);
            v->ph[i]  = (uint32_t)(key * 1234567u + (uint32_t)i * 8910111u);
        }
    }
    v->key       = (uint8_t)key;
    v->vel       = (uint8_t)vel;
    v->active    = 1;
    v->tail      = 0;
    v->click_env = (int32_t)o->p.key_click * 448;
    /* Single-trigger percussion: triggers only when no other key is currently held */
    if (o->p.perc_on && o->held_count == 0)
        v->perc_env = o->p.perc_soft ? 18000 : 32000;
    else
        v->perc_env = 0;
    o->held_count++;
}

void organ_note_off(organ_state_t *o, int key)
{
    int i;
    if (o->held_count > 0)
        o->held_count--;
    for (i = 0; i < ORG_MAX_VOICES; i++) {
        if (o->v[i].active == 1 && o->v[i].key == (uint8_t)key) {
            o->v[i].active = o->sustain ? 2u : 3u;
        }
    }
}

void organ_sustain(organ_state_t *o, int val_0_127)
{
    int on = val_0_127 >= 64;
    int i;
    o->sustain = (uint8_t)on;
    if (!on) {
        for (i = 0; i < ORG_MAX_VOICES; i++) {
            if (o->v[i].active == 2)
                o->v[i].active = 3;
        }
    }
}

void organ_enter_patch_remain(organ_state_t *o)
{
    int i;
    for (i = 0; i < ORG_MAX_VOICES; i++) {
        if (o->v[i].active) {
            o->v[i].tail = 1;
            if (o->v[i].active == 1)
                o->v[i].active = o->sustain ? 2u : 3u;
        }
    }
    o->held_count = 0;
}

void organ_shed(organ_state_t *o)
{
    int i, pick = -1;
    int32_t min_e = 0x7FFFFFFF;
    for (i = 0; i < ORG_MAX_VOICES; i++) {
        if ((o->v[i].active == 3 || o->v[i].tail) && o->v[i].env < min_e) {
            min_e = o->v[i].env;
            pick = i;
        }
    }
    if (pick >= 0) {
        o->v[pick].active = 0;
        o->v[pick].env = 0;
    }
}

void organ_panic(organ_state_t *o)
{
    memset(o->v, 0, sizeof(o->v));
    o->held_count = 0;
    o->sustain = 0;
}

int organ_active(const organ_state_t *o)
{
    int i, n = 0;
    for (i = 0; i < ORG_MAX_VOICES; i++)
        if (o->v[i].active)
            n++;
    return n;
}

void organ_render_block(organ_state_t *o, int32_t *outL, int32_t *outR, int32_t gain_q15)
{
    int32_t mono[DSP_BLOCK];
    int i, s, d;
    int active_db[ORG_NDRAWBARS], ndb = 0;
    int perc_db = o->p.perc_3rd ? 4 : 3; /* 2-2/3' or 4' */
    int32_t perc_decay = o->p.perc_fast ? 30200 : 32100; /* VB3-calibrated Q15 per block */
    /* Progressive tube overdrive: smooth 12AX7 warmth at 1..30, classic rock crunch at 40..100 */
    int32_t drv = (int32_t)o->p.drive;
    int32_t drive_pre_q8 = 256 + ((drv * drv) >> 3) + drv * 2; /* 1.0x .. ~6.7x smoothly */
    int32_t drive_wet_q8 = (drv >= 32) ? 256 : (drv << 3);    /* 0..100% dry/wet blend over 0..32 */

    if (gain_q15 <= 0)
        return;

    /* Collect non-zero drawbars once per block to skip silent harmonics */
    for (d = 0; d < ORG_NDRAWBARS; d++) {
        if (o->p.drawbar[d] > 0)
            active_db[ndb++] = d;
    }

    memset(mono, 0, sizeof(mono));

    for (i = 0; i < ORG_MAX_VOICES; i++) {
        organ_voice_t *v = &o->v[i];
        int32_t env_t, d_env;
        if (!v->active)
            continue;
        env_t = (v->active == 3) ? 0 : 32767;
        d_env = (env_t - v->env) >> 2; /* ~3 ms crisp B3 contact gate */
        if (v->active == 3 && v->env < 64) {
            v->active = 0;
            v->env = 0;
            continue;
        }
        for (s = 0; s < (int)DSP_BLOCK; s++) {
            int32_t sum = 0, click_s = 0, perc_s = 0;
            for (d = 0; d < ndb; d++) {
                int idx = active_db[d];
                int32_t dg = ((int32_t)DRAWBAR_TAPER[o->p.drawbar[idx] > 8 ? 8 : o->p.drawbar[idx]]
                              * (int32_t)DRAWBAR_EQ_Q8[idx]) >> 8;
                v->ph[idx] += v->inc[idx];
                sum += (dsp_sin_q15(v->ph[idx]) * dg) >> 8;
            }
            if (v->perc_env > 32) {
                if (o->p.drawbar[perc_db] == 0)
                    v->ph[perc_db] += v->inc[perc_db];
                perc_s = (dsp_sin_q15(v->ph[perc_db]) * v->perc_env) >> 15;
            }
            if (v->click_env > 64) {
                int32_t n0, n1;
                o->noise_rng = o->noise_rng * 1664525u + 1013904223u;
                n0 = (int32_t)(o->noise_rng >> 17) - 16384;
                o->noise_rng = o->noise_rng * 1664525u + 1013904223u;
                n1 = (int32_t)(o->noise_rng >> 17) - 16384;
                /* Band-limited brass-contact transient (~4-5 ms) directly at note onset */
                click_s = (((n0 + n1) >> 1) * v->click_env) >> 16;
                v->click_env = (v->click_env * 32150) >> 15;
            }
            /* Subtle B3 preamp warmth + clean polyphonic headroom */
            mono[s] += ((sum * (v->env >> 3)) >> 17) + (perc_s >> 4) + (click_s >> 3);
        }
        v->env += d_env;
        if (v->perc_env > 0)
            v->perc_env = (v->perc_env * perc_decay) >> 15;
    }

    /* Progressive Rotary/Leslie speed ramp: Mod Wheel 0..127 sweeps smoothly between Slow and Fast */
    {
        int32_t slow_dhz = o->rot_slow_dhz ? (int32_t)o->rot_slow_dhz : 24;
        int32_t fast_dhz = o->rot_fast_dhz ? (int32_t)o->rot_fast_dhz : 70;
        int32_t mod_eff  = (int32_t)o->rot_mod;
        int32_t dhz_q8, target_h, target_b;
        if (o->p.rotary_fast && mod_eff == 0)
            mod_eff = 127;
        dhz_q8 = (slow_dhz << 8) + (((fast_dhz - slow_dhz) * mod_eff * 256) / 127);
        target_h = (dhz_q8 >> 8) * 311653 + (((dhz_q8 & 255) * 311653) >> 8);
        target_b = (dhz_q8 >> 8) * 267131 + (((dhz_q8 & 255) * 267131) >> 8);
        o->horn_spd += (target_h - o->horn_spd) >> 7;
        o->bass_spd += (target_b - o->bass_spd) >> 8;
        o->horn_ph  += (uint32_t)o->horn_spd;
        o->bass_ph  += (uint32_t)o->bass_spd;
    }

    /* Preamp warmth ("Cola") + Drive + Per-Sample Smoothed Dual-Tap Rotary + 2-Pole Leslie 122 Cabinet */
    {
        int32_t h_sin = dsp_sin_q15(o->horn_ph);
        int32_t h_cos = dsp_sin_q15(o->horn_ph + 0x40000000u);
        int32_t b_sin = dsp_sin_q15(o->bass_ph);
        int32_t glue_q8 = ((int32_t)o->pre_glue * 256) / 100;           /* 0..256 */
        int32_t cab_c   = 6500 + (int32_t)o->cab_tone * 210;            /* 2-pole ~1.8..10 kHz */
        int32_t body_q8 = (int32_t)o->cab_body;                         /* 0..100 */
        int32_t hd_pct  = (int32_t)o->horn_depth;                       /* 0..100 */
        int32_t am_sw   = (hd_pct * 95);                                /* smooth AM depth */
        int32_t am_l    = 25600 + ((h_sin * am_sw) >> 15);
        int32_t am_r    = 25600 - ((h_sin * am_sw) >> 15);
        /* Gentle directional horn low-pass (no harsh wind-whoosh sweep) */
        int32_t hf_sw   = (hd_pct * 45);
        int32_t hf_l    = 13500 + ((h_sin * hf_sw) >> 15);
        int32_t hf_r    = 13500 - ((h_sin * hf_sw) >> 15);
        /* Per-sample ramped dual-tap Q8 Doppler (eliminates 32-sample block step hiss!) */
        int32_t dop_max = (hd_pct * 18) / 100;
        int32_t tgt_dl  = (32 << 8) + ((h_cos * (dop_max << 8)) >> 15);
        int32_t tgt_dr  = (32 << 8) - ((h_cos * (dop_max << 8)) >> 15);
        int32_t cur_dl  = o->rot_dl_q8 ? o->rot_dl_q8 : tgt_dl;
        int32_t cur_dr  = o->rot_dr_q8 ? o->rot_dr_q8 : tgt_dr;
        int32_t step_dl = (tgt_dl - cur_dl) >> 5; /* / 32 samples */
        int32_t step_dr = (tgt_dr - cur_dr) >> 5;

        for (s = 0; s < (int)DSP_BLOCK; s++) {
            int32_t x = mono[s];
            int32_t l, r;
            /* Stage 1: Editable Preamp Glue ("Cola" de pré-amplificador B3/Leslie) */
            if (glue_q8 > 0) {
                int32_t clean = dsp_sat16(x);
                int32_t push  = x + ((x * glue_q8) >> 8);
                int32_t warm  = dsp_tanh_q15(push);
                x = clean + (((warm - clean) * glue_q8) >> 8);
            } else {
                x = dsp_sat16(x);
            }
            /* Stage 2: Tube Overdrive */
            if (o->p.drive > 0) {
                int32_t clean = x;
                int32_t hot   = (x * drive_pre_q8) >> 8;
                int32_t sat   = dsp_tanh_q15(hot);
                x = clean + (((sat - clean) * drive_wet_q8) >> 8);
            }
            if (o->p.rotary_on) {
                /* 800 Hz crossover: warm bass rotor + per-sample smoothed stereo Doppler horn */
                int32_t lp = o->rot_lp + ((x - o->rot_lp) >> 3);
                int32_t hp = x - lp;
                uint8_t dl_i, dr_i, l0, l1, r0, r1;
                int32_t dl_f, dr_f;
                cur_dl += step_dl;
                cur_dr += step_dr;
                dl_i = (uint8_t)(cur_dl >> 8); dl_f = cur_dl & 255;
                dr_i = (uint8_t)(cur_dr >> 8); dr_f = cur_dr & 255;
                o->rot_lp = lp;
                o->rot_dly[o->rot_pos] = (int16_t)dsp_sat16(hp);
                l0 = (uint8_t)((o->rot_pos - dl_i) & 127u); l1 = (uint8_t)((l0 - 1u) & 127u);
                r0 = (uint8_t)((o->rot_pos - dr_i) & 127u); r1 = (uint8_t)((r0 - 1u) & 127u);
                o->rot_pos = (uint8_t)((o->rot_pos + 1u) & 127u);
                {
                    int32_t hd_l = (int32_t)o->rot_dly[l0] + ((((int32_t)o->rot_dly[l1] - (int32_t)o->rot_dly[l0]) * dl_f) >> 8);
                    int32_t hd_r = (int32_t)o->rot_dly[r0] + ((((int32_t)o->rot_dly[r1] - (int32_t)o->rot_dly[r0]) * dr_f) >> 8);
                    int32_t lp_b = lp + ((lp * body_q8) >> 8);
                    int32_t bl, br;
                    /* 20-bit (Q4) directional horn filter: zero truncation hiss */
                    o->horn_lp_l += (((hd_l << 4) - o->horn_lp_l) * hf_l) >> 15;
                    o->horn_lp_r += (((hd_r << 4) - o->horn_lp_r) * hf_r) >> 15;
                    bl = (lp_b * (30000 + (b_sin >> 2))) >> 15;
                    br = (lp_b * (30000 - (b_sin >> 2))) >> 15;
                    l = bl + (((o->horn_lp_l >> 4) * am_l) >> 15);
                    r = br + (((o->horn_lp_r >> 4) * am_r) >> 15);
                }
            } else {
                int32_t lp = o->rot_lp + ((x - o->rot_lp) >> 3);
                o->rot_lp = lp;
                l = r = x + ((lp * body_q8) >> 8);
            }
            /* 2-Pole (12 dB/oct) Leslie 122 Cabinet filter in 20-bit Q4 (silky warm, zero hiss!) */
            o->cab_lp_l  += (((l << 4) - o->cab_lp_l) * cab_c) >> 15;
            o->cab_lp_r  += (((r << 4) - o->cab_lp_r) * cab_c) >> 15;
            o->cab_lp2_l += ((o->cab_lp_l - o->cab_lp2_l) * cab_c) >> 15;
            o->cab_lp2_r += ((o->cab_lp_r - o->cab_lp2_r) * cab_c) >> 15;
            outL[s] += (dsp_sat16(o->cab_lp2_l >> 4) * gain_q15) >> 11;
            outR[s] += (dsp_sat16(o->cab_lp2_r >> 4) * gain_q15) >> 11;
        }
        o->rot_dl_q8 = tgt_dl;
        o->rot_dr_q8 = tgt_dr;
    }
}
