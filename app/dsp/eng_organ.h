/* SPDX-License-Identifier: MPL-2.0
 * Master Stage Firmware — Additive Tonewheel Organ Engine (Phase 3).
 *
 * Features:
 *  - 9 classic drawbars (16', 5-1/3', 8', 4', 2-2/3', 2', 1-3/5', 1-1/3', 1') with top-octave foldback
 *  - Key click transient (high-pass impulse burst on note-on)
 *  - Percussion (2nd or 3rd harmonic, soft/normal, fast/slow decay, single-trigger)
 *  - Tube overdrive (tanh soft-clipper)
 *  - Stereo Rotary/Leslie speaker simulation (horn + bass rotors with Mod Wheel Slow<->Fast speed ramp) */
#ifndef ENG_ORGAN_H
#define ENG_ORGAN_H

#include <stdint.h>

#define ORG_MAX_VOICES 16
#define ORG_NDRAWBARS  9

typedef struct {
    uint8_t drawbar[ORG_NDRAWBARS];  /* 0..8 each */
    uint8_t key_click;               /* 0..100 */
    uint8_t perc_on;                 /* 0/1 */
    uint8_t perc_3rd;                /* 0 = 2nd harmonic (4'), 1 = 3rd harmonic (2-2/3') */
    uint8_t perc_soft;               /* 0 = normal, 1 = soft */
    uint8_t perc_fast;               /* 0 = slow decay, 1 = fast decay */
    uint8_t drive;                   /* 0..100 */
    uint8_t rotary_on;               /* 0/1 */
    uint8_t rotary_fast;             /* 0 = slow (chorale), 1 = fast (tremolo) */
} organ_params_t;

typedef struct {
    uint32_t ph[ORG_NDRAWBARS];
    uint32_t inc[ORG_NDRAWBARS];
    int32_t  env;                    /* Q15 smooth gate (fast attack/release avoids pops) */
    int32_t  click_env;              /* Q15 key-click burst */
    int32_t  perc_env;               /* Q15 percussion envelope */
    uint8_t  key;
    uint8_t  vel;
    uint8_t  active;                 /* 0=free, 1=held, 2=sustained, 3=releasing */
    uint8_t  tail;                   /* 1 = Patch Remain tail voice */
} organ_voice_t;

typedef struct {
    organ_params_t p;
    organ_voice_t  v[ORG_MAX_VOICES];
    uint8_t        sustain;
    uint8_t        held_count;       /* for single-trigger percussion */
    uint8_t        max_voices;
    uint32_t       bend_q16;
    uint32_t       noise_rng;
    /* Stereo Rotary/Leslie state */
    uint32_t       horn_ph;
    uint32_t       bass_ph;
    int32_t        horn_spd;         /* Q16 phase inc per block */
    int32_t        bass_spd;
    int32_t        rot_lp;           /* crossover low-pass state */
    int32_t        horn_lp_l;        /* directional horn low-pass L (Q4) */
    int32_t        horn_lp_r;        /* directional horn low-pass R (Q4) */
    int32_t        cab_lp_l;         /* Leslie 122 2-pole cabinet stage 1 L (Q4) */
    int32_t        cab_lp_r;         /* Leslie 122 2-pole cabinet stage 1 R (Q4) */
    int32_t        cab_lp2_l;        /* Leslie 122 2-pole cabinet stage 2 L (Q4) */
    int32_t        cab_lp2_r;        /* Leslie 122 2-pole cabinet stage 2 R (Q4) */
    int32_t        rot_dl_q8;        /* per-sample smoothed Doppler tap L (Q8) */
    int32_t        rot_dr_q8;        /* per-sample smoothed Doppler tap R (Q8) */
    int16_t        rot_dly[128];     /* short Doppler delay line (~2.9 ms) */
    uint8_t        rot_pos;
    uint8_t        rot_slow_dhz;     /* Slow horn speed in 0.1 Hz (5..60, default 35 = 3.5 Hz) */
    uint8_t        rot_fast_dhz;     /* Fast horn speed in 0.1 Hz (40..100, default 70 = 7.0 Hz) */
    uint8_t        rot_mod;          /* Progressive Mod Wheel speed blend 0..127 (0=slow, 127=fast) */
    uint8_t        pre_glue;         /* 0..100 B3/Leslie tube preamp glue/warmth (default 25) */
    uint8_t        cab_tone;         /* 0..100 Leslie 122 speaker cutoff ~2..12 kHz (default 55) */
    uint8_t        cab_body;         /* 0..100 woody low-mid cabinet body (default 35) */
    uint8_t        horn_depth;       /* 0..100 stereo directional horn + Doppler depth (default 65) */
} organ_state_t;

#define ORG_NPRESETS   8

void organ_init(organ_state_t *o);
/* 0: Jazz 888, 1: Jimmy Smith Perc, 2: Full Organ 888888888, 3: Rock Drive,
 * 4: Gospel, 5: Bossa/Soft, 6: Reggae Bubble, 7: Theatre */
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
