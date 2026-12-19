/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Master FX Chain, 4-Band EQ & Soft-Limiter (Phase 5 Final).
 * Pure 32-bit fixed-point per-sample loops (zero inline 64-bit multiplies, AC791N / pi32v2 safe). */
#include <string.h>
#include "dsp_math.h"
#include "stage_fx.h"

/* -12..+12 dB -> linear gain offset (gain - 1.0) in Q12 (-3068 .. +12214) */
static const int16_t EQ_DB_Q12[25] = {
    -3068, -2941, -2799, -2640, -2462, -2261, -2038, -1787, -1506, -1191, -838, -444,
        0,   499,  1060,  1690,  2396,  3188,  4077,  5074,  6193,  7448, 8855, 10435, 12214
};

void stage_fx_defaults(stage_fx_params_t *p)
{
    memset(p, 0, sizeof(*p));
    p->chorus_mix   = 0;
    p->chorus_rate  = 28;
    p->chorus_depth = 45;
    p->delay_mix    = 0;
    p->delay_time   = 45;
    p->delay_fb     = 35;
    p->reverb_mix   = 8;
    p->reverb_size  = 50;
    p->reverb_damp  = 40;
    p->mod_type     = FX_MOD_OFF;
    p->mod_depth    = 50;
    p->mod_rate     = 35;
    p->mod_fb       = 40;
    p->eq_freq[0]   = 40; /* ~135 Hz Low Shelf */
    p->eq_freq[1]   = 40; /* ~600 Hz Low-Mid */
    p->eq_freq[2]   = 45; /* ~2.8 kHz High-Mid */
    p->eq_freq[3]   = 50; /* ~9 kHz High Shelf */
    p->limiter_on     = 1;
    p->delay_pingpong = 1; /* default ping-pong; toggleable to normal stereo (0) */
}

void stage_fx_clear(stage_fx_t *fx)
{
    memset(fx->ch_l, 0, sizeof(fx->ch_l));
    memset(fx->ch_r, 0, sizeof(fx->ch_r));
    memset(fx->dl_l, 0, sizeof(fx->dl_l));
    memset(fx->dl_r, 0, sizeof(fx->dl_r));
    memset(fx->rv_cl, 0, sizeof(fx->rv_cl));
    memset(fx->rv_cr, 0, sizeof(fx->rv_cr));
    memset(fx->rv_al, 0, sizeof(fx->rv_al));
    memset(fx->rv_ar, 0, sizeof(fx->rv_ar));
    memset(fx->rv_lp_l, 0, sizeof(fx->rv_lp_l));
    memset(fx->rv_lp_r, 0, sizeof(fx->rv_lp_r));
    memset(fx->ap_l, 0, sizeof(fx->ap_l));
    memset(fx->ap_r, 0, sizeof(fx->ap_r));
    memset(fx->eq, 0, sizeof(fx->eq));
    fx->ph_fb_l = fx->ph_fb_r = 0;
    fx->lim_env = 0;
    fx->lim_gain = 32767;
    fx->prev_cl = fx->prev_cr = fx->prev_dl = fx->prev_dr = 0;
    fx->cur_cl  = fx->cur_cr  = fx->cur_dl  = fx->cur_dr  = 0;
    fx->prev_rl = fx->prev_rr = fx->cur_rl  = fx->cur_rr  = 0;
    fx->dl_aa_l = fx->dl_aa_r = 0;
    fx->prev_in_l = fx->prev_in_r = 0;
}

void stage_fx_init(stage_fx_t *fx)
{
    memset(fx, 0, sizeof(*fx));
    stage_fx_defaults(&fx->p);
    fx->lim_gain = 32767;
}

void stage_fx_set_params(stage_fx_t *fx, const stage_fx_params_t *p)
{
    if (!fx || !p)
        return;
    fx->p = *p;
}

/* 1-pole SVF-style coefficient f in Q14 from normalized freq 0..100 for each of the 4 bands:
 * Band 0 Low: 60..250 Hz, Band 1 LM: 200..1200 Hz, Band 2 HM: 1000..5000 Hz, Band 3 High: 4000..14000 Hz */
static int32_t eq_f_q14(int band, uint8_t norm)
{
    int32_t n = norm > 100 ? 100 : (int32_t)norm;
    if (band == 0) return 140 + (n * 440) / 100;       /* ~60..250 Hz */
    if (band == 1) return 465 + (n * 2300) / 100;      /* ~200..1200 Hz */
    if (band == 2) return 2300 + (n * 7200) / 100;     /* ~1..5 kHz */
    return 6500 + (n * 7500) / 100;                    /* ~4..14 kHz */
}

void stage_fx_process_24(stage_fx_t *fx, int32_t *lr, uint32_t frames)
{
    const stage_fx_params_t *p = &fx->p;
    static const uint16_t RV_CL[FX_RV_NC] = {613u, 683u, 751u, 823u};
    static const uint16_t RV_CR[FX_RV_NC] = {631u, 701u, 769u, 839u};
    static const uint16_t RV_AL[2]        = {131u, 179u};
    int eq_active = (p->eq_gain[0] | p->eq_gain[1] | p->eq_gain[2] | p->eq_gain[3]) != 0;
    int do_mod    = (p->mod_type != FX_MOD_OFF && p->mod_depth > 0);
    int do_ch     = (p->chorus_mix > 0 && p->chorus_depth > 0);
    int do_dl     = (p->delay_mix > 0);
    int do_rv     = (p->reverb_mix > 0 || fx->rv_mix_cur > 16);
    int do_lim    = (p->limiter_on != 0);

    int32_t eq_g[4], eq_f[4];
    int32_t ch_mix_q15 = ((int32_t)p->chorus_mix * 327);
    int32_t dl_mix_q15 = ((int32_t)p->delay_mix * 327);
    int32_t dl_fb_q15  = ((int32_t)p->delay_fb * 326); /* up to 0.995 (near-infinite dub feedback) */
    uint32_t dl_tap    = 240u + ((uint32_t)p->delay_time * (FX_DELAY_LEN - 260u)) / 100u;
    int32_t rv_mix_q15 = ((int32_t)p->reverb_mix * 310);
    int32_t rv_fb_q15  = 24800 + ((int32_t)p->reverb_size * 64); /* 0.76 .. 0.95 */
    int32_t rv_dmp_q15 = 7000  + ((int32_t)p->reverb_damp * 180); /* damping low-pass */
    uint32_t ch_inc    = 20000u + (uint32_t)p->chorus_rate * 22000u;
    uint32_t mod_inc   = 18000u + (uint32_t)p->mod_rate * 36000u;
    int32_t  mod_d_q15 = ((int32_t)p->mod_depth * 327);
    int32_t  ph_fb_q15 = ((int32_t)p->mod_fb * 230);   /* cap ~0.70 */
    uint32_t i;

    if (!eq_active && !do_mod && !do_ch && !do_dl && !do_rv && !do_lim)
        return;

    if (eq_active) {
        int b;
        for (b = 0; b < 4; b++) {
            int g = dsp_clamp((int)p->eq_gain[b], -12, 12);
            eq_g[b] = EQ_DB_Q12[g + 12];
            eq_f[b] = eq_f_q14(b, p->eq_freq[b]);
        }
    }

    for (i = 0; i < frames; i++) {
        /* Work in 20-bit (Q4 over 16-bit) for EQ to eliminate >>14 truncation hiss on quiet tails */
        int32_t l4 = lr[2u * i] >> 4;
        int32_t r4 = lr[2u * i + 1u] >> 4;
        int32_t l, r;

        /* 1. 4-Band Biquad/SVF EQ (20-bit internal states: -24 dB lower quantization noise floor!) */
        if (eq_active) {
            int32_t dl_sum = 0, dr_sum = 0;
            /* Band 0: Low Shelf */
            if (eq_g[0]) {
                fx->eq[0].lp_l += ((l4 - fx->eq[0].lp_l) * eq_f[0]) >> 14;
                fx->eq[0].lp_r += ((r4 - fx->eq[0].lp_r) * eq_f[0]) >> 14;
                dl_sum += (fx->eq[0].lp_l * eq_g[0]) >> 12;
                dr_sum += (fx->eq[0].lp_r * eq_g[0]) >> 12;
            }
            /* Band 1: Low-Mid Peak (SVF bandpass, safe clamp prevents transient overflow) */
            if (eq_g[1]) {
                int32_t hp_l = l4 - fx->eq[1].lp_l - fx->eq[1].bp_l;
                int32_t hp_r = r4 - fx->eq[1].lp_r - fx->eq[1].bp_r;
                fx->eq[1].bp_l = dsp_clamp(fx->eq[1].bp_l + ((hp_l * eq_f[1]) >> 14), -524288, 524287);
                fx->eq[1].lp_l = dsp_clamp(fx->eq[1].lp_l + ((fx->eq[1].bp_l * eq_f[1]) >> 14), -524288, 524287);
                fx->eq[1].bp_r = dsp_clamp(fx->eq[1].bp_r + ((hp_r * eq_f[1]) >> 14), -524288, 524287);
                fx->eq[1].lp_r = dsp_clamp(fx->eq[1].lp_r + ((fx->eq[1].bp_r * eq_f[1]) >> 14), -524288, 524287);
                dl_sum += (fx->eq[1].bp_l * eq_g[1]) >> 12;
                dr_sum += (fx->eq[1].bp_r * eq_g[1]) >> 12;
            }
            /* Band 2: High-Mid Peak (SVF bandpass, f capped <= 7000 for unconditional stability) */
            if (eq_g[2]) {
                int32_t f2 = eq_f[2] > 7000 ? 7000 : eq_f[2];
                int32_t hp_l = l4 - fx->eq[2].lp_l - fx->eq[2].bp_l;
                int32_t hp_r = r4 - fx->eq[2].lp_r - fx->eq[2].bp_r;
                fx->eq[2].bp_l = dsp_clamp(fx->eq[2].bp_l + ((hp_l * f2) >> 14), -524288, 524287);
                fx->eq[2].lp_l = dsp_clamp(fx->eq[2].lp_l + ((fx->eq[2].bp_l * f2) >> 14), -524288, 524287);
                fx->eq[2].bp_r = dsp_clamp(fx->eq[2].bp_r + ((hp_r * f2) >> 14), -524288, 524287);
                fx->eq[2].lp_r = dsp_clamp(fx->eq[2].lp_r + ((fx->eq[2].bp_r * f2) >> 14), -524288, 524287);
                dl_sum += (fx->eq[2].bp_l * eq_g[2]) >> 12;
                dr_sum += (fx->eq[2].bp_r * eq_g[2]) >> 12;
            }
            /* Band 3: High Shelf */
            if (eq_g[3]) {
                fx->eq[3].lp_l += ((l4 - fx->eq[3].lp_l) * eq_f[3]) >> 14;
                fx->eq[3].lp_r += ((r4 - fx->eq[3].lp_r) * eq_f[3]) >> 14;
                dl_sum += ((l4 - fx->eq[3].lp_l) * eq_g[3]) >> 12;
                dr_sum += ((r4 - fx->eq[3].lp_r) * eq_g[3]) >> 12;
            }
            l4 += dl_sum;
            r4 += dr_sum;
        }
        l = l4 >> 4;
        r = r4 >> 4;

        /* 2. Mod Insert: TREMOLO / AUTOPAN / 4-Stage Stereo PHASER */
        if (do_mod) {
            int32_t lfo;
            fx->mod_lfo += mod_inc;
            lfo = dsp_sin_q15(fx->mod_lfo);
            if (p->mod_type == FX_MOD_TREMOLO) {
                int32_t g = 32767 - (((32767 - lfo) >> 1) * (mod_d_q15 >> 3) >> 12);
                l = (l * g) >> 15;
                r = (r * g) >> 15;
            } else if (p->mod_type == FX_MOD_AUTOPAN) {
                int32_t gl = 32767 - (((32767 - lfo) >> 1) * (mod_d_q15 >> 3) >> 12);
                int32_t gr = 32767 - (((32767 + lfo) >> 1) * (mod_d_q15 >> 3) >> 12);
                l = (l * gl) >> 15;
                r = (r * gr) >> 15;
            } else if (p->mod_type == FX_MOD_PHASER) {
                /* 4-stage 1st-order all-pass chain (stereo quadrature LFO) */
                int32_t lfo_r = dsp_sin_q15(fx->mod_lfo + 0x40000000u);
                int32_t al = 10000 + ((lfo * 8000) >> 15);
                int32_t ar = 10000 + ((lfo_r * 8000) >> 15);
                int32_t xl = l + ((fx->ph_fb_l * ph_fb_q15) >> 15);
                int32_t xr = r + ((fx->ph_fb_r * ph_fb_q15) >> 15);
                int st;
                for (st = 0; st < 4; st++) {
                    int32_t yl = ((xl - fx->ap_l[st]) * al >> 15) + fx->ap_l[st];
                    fx->ap_l[st] = xl - ((yl * al) >> 15);
                    xl = yl;
                    int32_t yr = ((xr - fx->ap_r[st]) * ar >> 15) + fx->ap_r[st];
                    fx->ap_r[st] = xr - ((yr * ar) >> 15);
                    xr = yr;
                }
                fx->ph_fb_l = dsp_sat16(xl);
                fx->ph_fb_r = dsp_sat16(xr);
                l += ((xl - l) * mod_d_q15) >> 16;
                r += ((xr - r) * mod_d_q15) >> 16;
            }
        }

        /* 3 & 4. Stereo Chorus (fractional linear interp!) + Stereo Delay (anti-aliased 22.05 kHz) */
        fx->half_tog ^= 1u;
        if (fx->half_tog) {
            /* 2-tap anti-aliasing box filter before 22.05 kHz write */
            int32_t aa_l = (l + fx->prev_in_l) >> 1;
            int32_t aa_r = (r + fx->prev_in_r) >> 1;
            if (do_ch) {
                int32_t lfo_l, lfo_r;
                uint32_t d_lq8, d_rq8, il, ir, fl, fr;
                int32_t a0, a1;
                fx->ch_lfo += ch_inc * 2u;
                lfo_l = dsp_sin_q15(fx->ch_lfo);
                lfo_r = dsp_sin_q15(fx->ch_lfo + 0x40000000u);
                /* Fractional delay in Q8 (eliminates integer-step zipper hiss!) */
                d_lq8 = (90u << 8) + (uint32_t)((((lfo_l + 32768) >> 1) * (int32_t)p->chorus_depth) >> 6);
                d_rq8 = (90u << 8) + (uint32_t)((((lfo_r + 32768) >> 1) * (int32_t)p->chorus_depth) >> 6);
                fx->ch_l[fx->ch_pos] = (int16_t)dsp_sat16(aa_l);
                fx->ch_r[fx->ch_pos] = (int16_t)dsp_sat16(aa_r);
                il = d_lq8 >> 8; fl = d_lq8 & 255u;
                a0 = fx->ch_l[(fx->ch_pos - il) & (FX_CHORUS_LEN - 1u)];
                a1 = fx->ch_l[(fx->ch_pos - il - 1u) & (FX_CHORUS_LEN - 1u)];
                fx->prev_cl = fx->cur_cl;
                fx->cur_cl  = a0 + (((a1 - a0) * (int32_t)fl) >> 8);
                ir = d_rq8 >> 8; fr = d_rq8 & 255u;
                a0 = fx->ch_r[(fx->ch_pos - ir) & (FX_CHORUS_LEN - 1u)];
                a1 = fx->ch_r[(fx->ch_pos - ir - 1u) & (FX_CHORUS_LEN - 1u)];
                fx->prev_cr = fx->cur_cr;
                fx->cur_cr  = a0 + (((a1 - a0) * (int32_t)fr) >> 8);
                fx->ch_pos = (uint16_t)((fx->ch_pos + 1u) & (FX_CHORUS_LEN - 1u));
            }
            if (do_rv) {
                int32_t sum_l = 0, sum_r = 0;
                uint32_t off_l = 0, off_r = 0, c;
                int32_t in_rv = dsp_sat16(aa_l + aa_r); /* full 16-bit headroom into reverb */
                for (c = 0; c < FX_RV_NC; c++) {
                    uint16_t pl = fx->rv_cp_l[c], pr = fx->rv_cp_r[c];
                    int32_t yl4 = (int32_t)fx->rv_cl[off_l + pl] << 4;
                    int32_t yr4 = (int32_t)fx->rv_cr[off_r + pr] << 4;
                    fx->rv_lp_l[c] += ((yl4 - fx->rv_lp_l[c]) * (32768 - rv_dmp_q15)) >> 15;
                    fx->rv_lp_r[c] += ((yr4 - fx->rv_lp_r[c]) * (32768 - rv_dmp_q15)) >> 15;
                    fx->rv_cl[off_l + pl] = (int16_t)dsp_sat16(((in_rv * 3) >> 2) + (((fx->rv_lp_l[c] >> 4) * rv_fb_q15) >> 15));
                    fx->rv_cr[off_r + pr] = (int16_t)dsp_sat16(((in_rv * 3) >> 2) + (((fx->rv_lp_r[c] >> 4) * rv_fb_q15) >> 15));
                    fx->rv_cp_l[c] = (uint16_t)(pl + 1u >= RV_CL[c] ? 0u : pl + 1u);
                    fx->rv_cp_r[c] = (uint16_t)(pr + 1u >= RV_CR[c] ? 0u : pr + 1u);
                    sum_l += (fx->rv_lp_l[c] >> 4);
                    sum_r += (fx->rv_lp_r[c] >> 4);
                    off_l += RV_CL[c]; off_r += RV_CR[c];
                }
                sum_l >>= 1; sum_r >>= 1;
                off_l = 0;
                for (c = 0; c < 2u; c++) {
                    uint16_t apl = fx->rv_ap_l[c], apr = fx->rv_ap_r[c];
                    int32_t bl = fx->rv_al[off_l + apl], br = fx->rv_ar[off_l + apr];
                    int32_t vl = dsp_sat16(sum_l + (bl >> 1));
                    int32_t vr = dsp_sat16(sum_r + (br >> 1));
                    fx->rv_al[off_l + apl] = (int16_t)vl;
                    fx->rv_ar[off_l + apr] = (int16_t)vr;
                    sum_l = bl - (vl >> 1);
                    sum_r = br - (vr >> 1);
                    fx->rv_ap_l[c] = (uint16_t)(apl + 1u >= RV_AL[c] ? 0u : apl + 1u);
                    fx->rv_ap_r[c] = (uint16_t)(apr + 1u >= RV_AL[c] ? 0u : apr + 1u);
                    off_l += RV_AL[c];
                }
                fx->prev_rl = fx->cur_rl; fx->cur_rl = sum_l;
                fx->prev_rr = fx->cur_rr; fx->cur_rr = sum_r;
            }
        }
        if (do_dl) {
            fx->dl_aa_l += (l - fx->dl_aa_l) >> 2;
            fx->dl_aa_r += (r - fx->dl_aa_r) >> 2;
            if ((fx->dl_dec = (uint8_t)((fx->dl_dec + 1u) & 3u)) == 0u) {
                uint32_t rp = (fx->dl_pos - dl_tap) & (FX_DELAY_LEN - 1u);
                int32_t out_l = fx->dl_l[rp];
                int32_t out_r = fx->dl_r[rp];
                int32_t fb_l = dsp_tanh_q15((int32_t)(((p->delay_pingpong ? out_r : out_l) * dl_fb_q15) >> 15));
                int32_t fb_r = dsp_tanh_q15((int32_t)(((p->delay_pingpong ? out_l : out_r) * dl_fb_q15) >> 15));
                fx->dl_l[fx->dl_pos] = (int16_t)dsp_sat16(fx->dl_aa_l + fb_l);
                fx->dl_r[fx->dl_pos] = (int16_t)dsp_sat16(fx->dl_aa_r + fb_r);
                fx->dl_pos = (uint16_t)((fx->dl_pos + 1u) & (FX_DELAY_LEN - 1u));
                fx->prev_dl = fx->cur_dl; fx->cur_dl = out_l;
                fx->prev_dr = fx->cur_dr; fx->cur_dr = out_r;
            }
        }
        fx->prev_in_l = l;
        fx->prev_in_r = r;
        if (do_ch) {
            /* Linear 2x upsampling reconstruction (eliminates 22.05 kHz imaging hiss) */
            int32_t cl = fx->half_tog ? fx->cur_cl : ((fx->prev_cl + fx->cur_cl) >> 1);
            int32_t cr = fx->half_tog ? fx->cur_cr : ((fx->prev_cr + fx->cur_cr) >> 1);
            l += (cl * ch_mix_q15) >> 15;
            r += (cr * ch_mix_q15) >> 15;
        }
        if (do_dl) {
            int32_t dl = fx->prev_dl + (((fx->cur_dl - fx->prev_dl) * (int32_t)fx->dl_dec) >> 2);
            int32_t dr = fx->prev_dr + (((fx->cur_dr - fx->prev_dr) * (int32_t)fx->dl_dec) >> 2);
            l += (dl * dl_mix_q15) >> 15;
            r += (dr * dl_mix_q15) >> 15;
        }
        if (do_rv) {
            int32_t rl = fx->half_tog ? fx->cur_rl : ((fx->prev_rl + fx->cur_rl) >> 1);
            int32_t rr = fx->half_tog ? fx->cur_rr : ((fx->prev_rr + fx->cur_rr) >> 1);
            fx->rv_mix_cur += (rv_mix_q15 - fx->rv_mix_cur) >> 7;
            if (p->reverb_mix == 0 && fx->rv_mix_cur < 16) fx->rv_mix_cur = 0;
            l += (rl * fx->rv_mix_cur) >> 15;
            r += (rr * fx->rv_mix_cur) >> 15;
        }

        /* 5. Stereo Output Compressor / Continuous Soft-Knee Limiter (ZERO step cliff + 24-bit transparent bypass!) */
        if (do_lim) {
            int32_t al = l < 0 ? -l : l;
            int32_t ar = r < 0 ? -r : r;
            int32_t pk = al > ar ? al : ar;
            int32_t tgt_g = 32767;
            if (pk > fx->lim_env)
                fx->lim_env += (pk - fx->lim_env) >> 3;  /* fast attack */
            else
                fx->lim_env += (pk - fx->lim_env) >> 9;  /* smooth release */
            if (fx->lim_env > 24576) {                   /* -2.5 dBFS soft knee threshold */
                int32_t over = fx->lim_env - 24576;
                tgt_g = (24576 * 32767) / (24576 + over);
            }
            fx->lim_gain += (tgt_g - fx->lim_gain) >> 4;
            /* Pure 24-bit transparent pass-through when dry and below limiter threshold */
            if (!eq_active && !do_mod && !do_ch && !do_dl && !do_rv &&
                fx->lim_gain >= 32760 && pk <= 28672)
                continue;
            l = (l * fx->lim_gain) >> 15;
            r = (r * fx->lim_gain) >> 15;
            /* C1-continuous soft knee above +/-28672: smoothly approaches +/-32767 with zero jump */
            if (l > 28672)       { int32_t ov = l - 28672; l = 28672 + (ov * 4095) / (ov + 4096); }
            else if (l < -28672) { int32_t ov = -l - 28672; l = -(28672 + (ov * 4095) / (ov + 4096)); }
            if (r > 28672)       { int32_t ov = r - 28672; r = 28672 + (ov * 4095) / (ov + 4096); }
            else if (r < -28672) { int32_t ov = -r - 28672; r = -(28672 + (ov * 4095) / (ov + 4096)); }
        }

        lr[2u * i]      = dsp_sat24(l << 8);
        lr[2u * i + 1u] = dsp_sat24(r << 8);
    }
}
