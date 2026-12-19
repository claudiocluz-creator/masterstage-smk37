/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Authentic 91-Tonewheel Hammond B3 & 3D Leslie 122 Engine.
 *
 * Features:
 *  - True 91-tonewheel shared phase-locked generator (MIDI 24 C1 .. MIDI 114 F#8)
 *    rendered in single-precision float (AC791N FPU) with pure sine precision
 *  - Authentic Hammond B3 per-key resistance tapering (C2..C7 x 9 drawbars) + linear 0..8 law
 *  - Authentic B3 contact-bounce Key Click on attack & release directly on active tonewheels
 *  - Realistic key-count busbar compression curve (clean headroom, zero clipping)
 *  - Authentic single-trigger first-difference Percussion (DRY outside Scanner C/V, 1' mute)
 *  - Classic 6.89 Hz B3 Scanner Vibrato/Chorus (OFF, V1..V3, C1..C3) with 2-pole LC line-box LP
 *  - Progressive tube Overdrive + 3D Multi-Tap Float Leslie 122 (Jensen V21 formant biquad,
 *    wooden cabinet reflections, wide stereo mic spacing, asymmetric 1.5s/3.0s inertia) */
#ifndef ENG_ORGAN_H
#define ENG_ORGAN_H

#include <stdint.h>

#define ORG_NWHEELS    91
#define ORG_WHEEL0     24            /* MIDI 24 (C1 = 32.70 Hz) .. MIDI 114 (F#8 = 5920 Hz) */
#define ORG_NKEYS      96            /* MIDI 24..119 full keyboard tracking (unlimited polyphony) */
#define ORG_NDRAWBARS  9
#define ORG_MAX_VOICES 16            /* API cap compatibility */

typedef struct {
    uint8_t drawbar[ORG_NDRAWBARS];  /* 0..8 each (linear B3 transformer tap law) */
    uint8_t key_click;               /* 0..100 (busbar contact bounce depth on attack & release) */
    uint8_t perc_on;                 /* 0/1 */
    uint8_t perc_3rd;                /* 0 = 2nd harmonic (4'), 1 = 3rd harmonic (2-2/3') */
    uint8_t perc_soft;               /* 0 = normal (-3.5 dB busbar dip), 1 = soft */
    uint8_t perc_fast;               /* 0 = slow decay (~4 s), 1 = fast decay (~1 s) */
    uint8_t drive;                   /* 0..100 */
    uint8_t rotary_on;               /* 0/1 */
    uint8_t rotary_fast;             /* 0 = slow (chorale), 1 = fast (tremolo) */
} organ_params_t;

typedef struct {
    organ_params_t p;
    /* 91 continuously spinning phase-locked tonewheels (single-precision FPU) */
    uint32_t       w_ph[ORG_NWHEELS];
    float          w_gain[ORG_NWHEELS];     /* current wheel busbar level */
    float          w_start[ORG_NWHEELS];    /* bounce envelope starting gain */
    uint8_t        w_bpos[ORG_NWHEELS];     /* 0=steady, 1..4=attack bounce blocks, 5..8=release bounce blocks */
    uint8_t        key_state[ORG_NKEYS];    /* 0=off, 1=held, 2=sustained, 3=patch-remain tail */
    uint8_t        sustain;
    uint8_t        held_count;              /* for single-trigger percussion */
    uint8_t        max_voices;
    float          perc_env;                /* percussion envelope (0..1+) */
    float          click_env;               /* palladium busbar contact transient envelope (2-3 ms) */
    float          click_lp;                /* 4.0 kHz LP for woody key click */
    float          click_hp_lp;             /* 1.2 kHz HP state for woody key click */
    uint32_t       click_rng;               /* fast LFSR for authentic multi-contact click */
    float          key_comp;                /* smoothed key-count busbar compression gain */
    uint32_t       bend_q16;
    /* 3D Multi-Tap Float Leslie 122 + Jensen V21 Horn + Wooden Cabinet Reflections */
    uint32_t       horn_ph;
    uint32_t       bass_ph;
    int32_t        horn_spd;                /* phase inc per block (44100/32 = 1378.125 Hz) */
    int32_t        bass_spd;
    float          xover_lp;                /* 420 Hz Leslie 122 2-pole crossover LP stage 1 */
    float          xover_lp2;               /* 420 Hz Leslie 122 2-pole crossover LP stage 2 */
    float          xover_hp;                /* 850 Hz Leslie 122 horn crossover HP state */
    float          jensen_z1;               /* Jensen V21 +3.5 dB @ 1.56 kHz formant biquad state 1 */
    float          jensen_z2;               /* Jensen V21 formant biquad state 2 */
    float          horn_air_lp;             /* 4.5 kHz 1-pole state for silky +2.5 dB horn air shelf */
    float          horn_lp_l;               /* directional horn low-pass L */
    float          horn_lp_r;               /* directional horn low-pass R */
    float          refl_lp_l;               /* warm wooden cabinet reflection LP L */
    float          refl_lp_r;               /* warm wooden cabinet reflection LP R */
    float          bass_lp_l;               /* directional bass rotor LP L */
    float          bass_lp_r;               /* directional bass rotor LP R */
    float          cab_lp_l;                /* Leslie 122 formant 1 (240 Hz wood box) z1 L */
    float          cab_lp_r;                /* Leslie 122 formant 1 (240 Hz wood box) z1 R */
    float          cab_lp2_l;               /* Leslie 122 formant 1 (240 Hz wood box) z2 L */
    float          cab_lp2_r;               /* Leslie 122 formant 1 (240 Hz wood box) z2 R */
    float          cab_m1_l, cab_m2_l;      /* Leslie 122 formant 2 (980 Hz louvers) z1/z2 L */
    float          cab_m1_r, cab_m2_r;      /* Leslie 122 formant 2 (980 Hz louvers) z1/z2 R */
    float          cab_h1_l, cab_h2_l;      /* Leslie 122 formant 3 (2150 Hz horn edge) z1/z2 L */
    float          cab_h1_r, cab_h2_r;      /* Leslie 122 formant 3 (2150 Hz horn edge) z1/z2 R */
    float          er_lp;                   /* 3.8 kHz warm wood damping LP for Early Reflections */
    uint16_t       er_pos;                  /* Early Reflections circular buffer write index (0..1023) */
    float          cv_lp;                   /* Scanner C/V LC line-box stage 1 */
    /* 2x-oversampled dual-triode tube preamp/overdrive + 3-band tone stack state */
    float          od_prev_x;               /* previous input sample for 2x linear upsampling */
    float          od_dc_x;                 /* inter-stage AC coupling DC blocker x[n-1] */
    float          od_dc_y;                 /* inter-stage AC coupling DC blocker y[n-1] */
    float          od_lp1;                  /* 88.2 kHz anti-aliasing & cabinet LPF stage 1 */
    float          od_lp2;                  /* 88.2 kHz anti-aliasing & cabinet LPF stage 2 */
    float          od_ts_lo;                /* Tone stack low-shelf state (~220 Hz) */
    float          od_ts_hi;                /* Tone stack high-shelf state (~2.8 kHz) */
    float          od_hp_x;                 /* JCM900 tight input HPF x[n-1] (~120 Hz) */
    float          od_hp_y;                 /* JCM900 tight input HPF y[n-1] */
    /* WOOD Post-Cabinet Warmth (250-850 Hz + H2 up to ~2.3 kHz), stereo -- runs after Stage 4 (CAB),
     * so it needs its own L/R state (was mono, pre-Leslie-split, when this ran before Stage 1). */
    float          ao_hp_lp_l, ao_hp_lp_r;  /* 250 Hz HPF state (subtracted from input) */
    float          ao_lp_l, ao_lp_r;        /* 850 Hz LP for clean 250-850 Hz body + H2 */
    float          ao_dc_x_l, ao_dc_x_r;    /* WOOD H2 DC blocker x[n-1] */
    float          ao_dc_y_l, ao_dc_y_r;    /* WOOD H2 DC blocker y[n-1] */
    /* GRIT guitar-speaker cone-breakup crunch (1.5-4 kHz, odd/3rd-harmonic), stereo, runs right
     * after WOOD -- cubic shaping needs no DC blocker (an odd function of a zero-mean input has none) */
    float          grit_hp_lp_l, grit_hp_lp_r; /* 1.5 kHz HPF state */
    float          grit_lp_l, grit_lp_r;       /* 4 kHz LPF state for the 1.5-4 kHz band */
    float          tape_lp_l;               /* Post-Leslie magnetic tape silky roll-off L */
    float          tape_lp_r;               /* Post-Leslie magnetic tape silky roll-off R */
    float          air_lp_l, air_lp_r;      /* AIR shelf state (5 kHz corner), stereo, runs right after TAPE */
    float          out_lim;                 /* Transparent stereo envelope peak limiter gain (0..1) */
    float          horn_dl;                 /* per-sample smoothed horn Doppler delay L */
    float          horn_dr;                 /* per-sample smoothed horn Doppler delay R */
    float          bass_dl;                 /* per-sample smoothed bass Doppler delay L */
    float          bass_dr;                 /* per-sample smoothed bass Doppler delay R */
    float          horn_dly[512];           /* 11.6 ms float horn + real cabinet geometry delay line */
    float          bass_dly[128];           /* 2.9 ms float bass rotor delay line */
    uint16_t       rot_pos;
    /* Classic Hammond B3 Scanner Vibrato / Chorus (6.89 Hz, OFF/V1..V3/C1..C3) */
    uint32_t       cv_ph;
    float          cv_dl;
    float          cv_dly[64];
    uint8_t        cv_pos;
    uint8_t        cv_mode;                 /* 0=OFF, 1=V1, 2=V2, 3=V3, 4=C1, 5=C2, 6=C3 */
    uint8_t        rot_slow_dhz;            /* Slow horn speed in 0.1 Hz (3..60, default 7 = 0.7 Hz) */
    uint8_t        rot_fast_dhz;            /* Fast horn speed in 0.1 Hz (40..100, default 65 = 6.5 Hz) */
    uint8_t        rot_mod;                 /* Progressive Mod Wheel speed blend 0..127 (0=slow, 127=fast) */
    uint8_t        pre_glue;                /* 0..100 WOOD post-cabinet warmth, 250-850 Hz + H2 ("wood" knob, default 15) */
    uint8_t        grit_amt;                /* 0..100 GRIT guitar-cab cone-breakup crunch, 1.5-4 kHz odd harmonic (default 0) */
    uint8_t        cab_tone;                /* 0=OFF, 1..100 Additive Cab 400-2500 Hz resonance (default 62) */
    uint8_t        cab_body;                /* 0..100 15-inch woody cabinet body (default 45) */
    uint8_t        tape_warm;               /* 0..100 Post-Leslie Tape silky roll-off (default 25) */
    uint8_t        rot_width;               /* 0..100 Leslie stereo width: 0=Mono, 100=180 deg 3D (default 100) */
    uint8_t        horn_bal;                /* 0..12 Horn balance: 6=0 dB, 0=-6 dB, 12=+6 dB (default 6) */
    uint8_t        xt_leak;                 /* 0..100 B3 magnetic crosstalk leakage (default 50) */
    uint8_t        od_type;                 /* 0=Leslie 122 Tube (6550), 1=Marshall Major 200W (Jon Lord KT88) */
    uint8_t        od_bass;                 /* 0..10 Overdrive Tone Stack Bass (5 = flat) */
    uint8_t        od_mid;                  /* 0..10 Overdrive Tone Stack Mid  (5 = flat) */
    uint8_t        od_treb;                 /* 0..10 Overdrive Tone Stack Treble (5 = flat) */
    uint8_t        perc_vol;                /* 0..100 Percussion trigger volume (default 100, scales the base pop level) */
    uint8_t        glue_amt;                /* 0..100 always-on 6550 Tube + Iron Transformer glue depth (default 100) */
    uint8_t        lim_amt;                 /* 0..100 Stage 6 transparent peak limiter depth (default 100) */
    uint8_t        leslie_depth;            /* 0..100 Stage 3 Leslie crossover+formant+delay wet amount (default 100) */
    uint8_t        air_amt;                 /* 0..10 AIR upper-mid/air shelf @ ~5 kHz, 5 = flat (default 5) */
} organ_state_t;

#define ORG_NPRESETS   8

void organ_init(organ_state_t *o);
/* 0: JAZZ 888, 1: BLUES 8888, 2: CHURCH PAD, 3: WORSHIP,
 * 4: CHURCH CMP, 5: GOSPL LEAD, 6: FULL SHOUT, 7: ROCK DRIVE */
void organ_preset(organ_state_t *o, int preset_idx);
const char *organ_preset_name(int preset_idx);
void organ_set_drawbar(organ_state_t *o, int idx, int val0_8);
void organ_set_rotary_mod(organ_state_t *o, int mod_0_127);
void organ_note_on(organ_state_t *o, int key, int vel);
void organ_note_off(organ_state_t *o, int key);
void organ_sustain(organ_state_t *o, int val_0_127);
void organ_bend(organ_state_t *o, uint32_t ratio_q16);
void organ_enter_patch_remain(organ_state_t *o);
void organ_shed(organ_state_t *o);
void organ_panic(organ_state_t *o);
int  organ_active(const organ_state_t *o);
/* Render DSP_BLOCK (32) stereo samples, ADDING into outL/outR (2^18 mix scale, matching erk.c). */
void organ_render_block(organ_state_t *o, int32_t *outL, int32_t *outR, int32_t gain_q15);

#endif /* ENG_ORGAN_H */
