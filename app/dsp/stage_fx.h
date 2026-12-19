/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Master FX Chain, 4-Band Biquad EQ & Soft-Limiter (Phase 5 Final).
 *
 * 4 Simultaneous Per-Patch FX:
 *   1. Stereo Chorus  (Mix, Rate, Depth)
 *   2. Stereo Delay   (Mix, Time, Feedback — half-rate 22.05 kHz ping-pong stereo)
 *   3. Reverb         (Mix, Size, Damping — synced with erk FDN room + diffuser)
 *   4. Mod Insert     (OFF / TREMOLO / AUTOPAN / 4-stage Stereo PHASER; Depth, Rate, Feedback/Shape)
 * + 4-Band Fixed-Point Biquad EQ (Low Shelf 60-250Hz, Low-Mid 200-1.2k, High-Mid 1-5k, High Shelf 4-14k, -12..+12 dB)
 * + Stereo Output Compressor / Soft-Limiter (threshold/ratio + soft-clip, toggleable in System menu) */
#ifndef STAGE_FX_H
#define STAGE_FX_H

#include <stdint.h>

enum {
    FX_MOD_OFF     = 0,
    FX_MOD_TREMOLO = 1,
    FX_MOD_AUTOPAN = 2,
    FX_MOD_PHASER  = 3,
    FX_MOD_N       = 4
};

/* Packed 24-byte per-patch FX & EQ parameter block (stored inside user_patch_t & SysEx) */
typedef struct {
    uint8_t chorus_mix;     /* 0..100 */
    uint8_t chorus_rate;    /* 0..100 */
    uint8_t chorus_depth;   /* 0..100 */
    uint8_t delay_mix;      /* 0..100 */
    uint8_t delay_time;     /* 0..100 */
    uint8_t delay_fb;       /* 0..100 */
    uint8_t reverb_mix;     /* 0..100 */
    uint8_t reverb_size;    /* 0..100 */
    uint8_t reverb_damp;    /* 0..100 */
    uint8_t mod_type;       /* FX_MOD_* */
    uint8_t mod_depth;      /* 0..100 */
    uint8_t mod_rate;       /* 0..100 */
    uint8_t mod_fb;         /* 0..100 (phaser feedback / tremolo shape) */
    int8_t  eq_gain[4];     /* -12..+12 dB: Low, Low-Mid, High-Mid, High */
    uint8_t eq_freq[4];     /* 0..100: Low 60-250Hz, LM 200-1.2k, HM 1-5k, High 4-14k */
    uint8_t limiter_on;     /* 0/1 */
    uint8_t delay_pingpong; /* 0 = normal stereo/mono delay, 1 = ping-pong cross-feedback L<->R */
    uint8_t pad;            /* alignment -> 24 bytes exact */
} stage_fx_params_t;

#define FX_CHORUS_LEN 512u   /* 23 ms @ 22.05 kHz */
#define FX_DELAY_LEN  8192u  /* ~682 ms per channel / ~1.36 s ping-pong @ 12 kHz */
#define FX_RV_NC      4u     /* 4 stereo damped combs + 2 all-pass @ 24 kHz */
#define FX_RV_C_LEN   2940u  /* max comb sum per side (R: 631+701+769+839) */
#define FX_RV_A_LEN   310u   /* all-pass sum per side (131+179) */

typedef struct {
    int32_t lp_l, lp_r;     /* 1-pole state for shelf/band splitting (pure 32-bit, unconditional stability) */
    int32_t bp_l, bp_r;
} fx_eq_band_t;

typedef struct {
    stage_fx_params_t p;
    /* Stereo Chorus (half-rate 22.05 kHz) */
    int16_t  ch_l[FX_CHORUS_LEN];
    int16_t  ch_r[FX_CHORUS_LEN];
    uint16_t ch_pos;
    uint32_t ch_lfo;
    /* Stereo Ping-Pong Delay (quarter-rate ~12 kHz -> up to ~682 ms/1.36 s) */
    int16_t  dl_l[FX_DELAY_LEN];
    int16_t  dl_r[FX_DELAY_LEN];
    uint16_t dl_pos;
    uint8_t  dl_dec;        /* 0..3 quarter-rate decimator */
    int32_t  dl_aa_l, dl_aa_r;
    /* Stereo Schroeder Reverb (half-rate ~24 kHz: 4 combs + 2 allpass per channel) */
    int16_t  rv_cl[FX_RV_C_LEN];
    int16_t  rv_cr[FX_RV_C_LEN];
    int16_t  rv_al[FX_RV_A_LEN];
    int16_t  rv_ar[FX_RV_A_LEN];
    uint16_t rv_cp_l[FX_RV_NC], rv_cp_r[FX_RV_NC];
    uint16_t rv_ap_l[2], rv_ap_r[2];
    int32_t  rv_lp_l[FX_RV_NC], rv_lp_r[FX_RV_NC];
    int32_t  prev_rl, prev_rr, cur_rl, cur_rr;
    int32_t  rv_mix_cur;    /* smoothed Q15 reverb wet gain (eliminates zipper noise on knob turns) */
    /* Mod Insert (Tremolo / Auto-Pan / 4-stage Stereo Phaser) */
    uint32_t mod_lfo;
    int32_t  ap_l[4];
    int32_t  ap_r[4];
    int32_t  ph_fb_l, ph_fb_r;
    /* 4-Band EQ states + cached gains */
    fx_eq_band_t eq[4];
    /* Soft-Limiter envelope follower */
    int32_t  lim_env;       /* Q15 */
    int32_t  lim_gain;      /* Q15 */
    uint8_t  half_tog;      /* 22.05 kHz decimator toggle */
    int32_t  prev_cl, prev_cr, prev_dl, prev_dr;
    int32_t  cur_cl, cur_cr, cur_dl, cur_dr;
    int32_t  prev_in_l, prev_in_r;
} stage_fx_t;

void stage_fx_defaults(stage_fx_params_t *p);
void stage_fx_init(stage_fx_t *fx);
void stage_fx_set_params(stage_fx_t *fx, const stage_fx_params_t *p);
void stage_fx_clear(stage_fx_t *fx);
/* Process interleaved stereo 24-bit buffer (lr[2*frames]) in-place. Pure 32-bit hot loop (pi32v2 mul64-safe). */
void stage_fx_process_24(stage_fx_t *fx, int32_t *lr, uint32_t frames);

#endif /* STAGE_FX_H */
