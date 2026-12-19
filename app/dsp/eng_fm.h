/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — 6-Operator FM Synthesizer Engine (DX7 .syx compatible, Phase 3).
 *
 * Features:
 *  - 6 phase-modulated sine operators, 32 DX7 algorithms, operator feedback
 *  - 4-rate / 4-level envelope generator (EG) per operator + velocity sensitivity
 *  - Native parser for standard 4,104-byte DX7 32-voice .syx dumps (Rhodes/EPs, Leads, Pads, Brass)
 *  - Pure 32-bit inner loop (zero inline 64-bit multiplies) for AC791N / pi32v2 safety */
#ifndef ENG_FM_H
#define ENG_FM_H

#include <stdint.h>

#define FM_MAX_VOICES 12
#define FM_NOPS       6
#define FM_SYX_SIZE   4104u
#define FM_SYX_VOICES 32

typedef struct {
    uint8_t r[4];       /* EG rates 0..99 */
    uint8_t l[4];       /* EG levels 0..99 */
    uint8_t level;      /* output level 0..99 */
    uint8_t coarse;     /* frequency coarse 0..31 (0 -> 0.5x, 1..31 -> 1x..31x) */
    uint8_t fine;       /* frequency fine 0..99 */
    int8_t  detune;     /* -7..+7 */
    uint8_t fixed;      /* 0 = ratio, 1 = fixed Hz */
    uint8_t vel_sens;   /* 0..7 */
} fm_op_param_t;

typedef struct {
    fm_op_param_t op[FM_NOPS]; /* index 0 = OP1 .. index 5 = OP6 */
    uint8_t       algorithm;   /* 0..31 (DX7 alg 1..32) */
    uint8_t       feedback;    /* 0..7 */
    char          name[11];    /* 10-char ASCII + NUL */
    uint8_t       lfo_speed;   /* 0..99 */
    uint8_t       lfo_pmd;     /* 0..99 pitch mod depth */
    uint8_t       lfo_amd;     /* 0..99 amp mod depth */
    uint8_t       lfo_wave;    /* 0=Tri, 1=SawDn, 2=SawUp, 3=Sqr, 4=Sin, 5=S&H */
    uint8_t       key_sync;    /* 0=free phase, 1=reset phase on note_on */
    uint8_t       spread;      /* 0..100 stereo voice spread */
    uint8_t       mod_bright;  /* 0..100 (50=100% nominal modulator brightness) */
    uint8_t       env_atk;     /* 0..100 (50=100% nominal attack R1) */
    uint8_t       env_rel;     /* 0..100 (50=100% nominal release R4) */
} fm_patch_t;

/* Per-operator DX7 .syx scaling metadata (stored in fm_state_t in PLAT_POOL) */
typedef struct {
    uint8_t kb_bp[FM_NOPS];    /* Break Point 0..99 (39 = C3 / MIDI 60) */
    uint8_t kb_ld[FM_NOPS];    /* Left Depth 0..99 */
    uint8_t kb_rd[FM_NOPS];    /* Right Depth 0..99 */
    uint8_t kb_lc[FM_NOPS];    /* Left Curve 0=-LIN, 1=-EXP, 2=+EXP, 3=+LIN */
    uint8_t kb_rc[FM_NOPS];    /* Right Curve 0=-LIN, 1=-EXP, 2=+EXP, 3=+LIN */
    uint8_t op_rs[FM_NOPS];    /* Keyboard Rate Scaling 0..7 */
    uint8_t op_ams[FM_NOPS];   /* Amp Mod Sensitivity 0..3 */
    uint8_t pms;               /* Pitch Mod Sensitivity 0..7 */
} fm_syx_ext_t;

typedef struct {
    uint32_t ph[FM_NOPS];
    uint32_t inc[FM_NOPS];
    uint32_t tgt_inc[FM_NOPS]; /* target phase inc for smooth Glide/Portamento */
    int32_t  env[FM_NOPS];     /* Q22 (0..99<<15) */
    uint16_t op_scale[FM_NOPS];/* Q12 precomputed KB level scaling (4096 = 1.0x) */
    uint8_t  op_rs_mul[FM_NOPS];/* Q4 precomputed KB rate scaling (16 = 1.0x) */
    uint8_t  stage[FM_NOPS];   /* 0..3 (R1..R4), 4=done */
    int32_t  fb1, fb2;         /* 2-sample feedback history */
    int16_t  drift_q12;        /* per-voice analog pitch drift offset */
    uint8_t  key;
    uint8_t  vel;
    uint8_t  active;           /* 0=free, 1=held, 2=sustained, 3=releasing */
    uint8_t  tail;             /* 1 = Patch Remain tail voice */
    uint8_t  pan;              /* 0..255 stereo spread position */
} fm_voice_t;

typedef struct {
    fm_patch_t   patch;
    fm_syx_ext_t ext;
    fm_voice_t   v[FM_MAX_VOICES];
    uint32_t     lfo_ph;
    int32_t      lfo_sh;
    uint32_t     free_ph;      /* free-running phase seed when key_sync == 0 */
    uint32_t     drift_rng;    /* LCG seed for analog drift */
    /* Post-FM Resonant Filter, Drive & Stage Performance Macros (MODX / opsix / DX7 V) */
    uint8_t      cutoff;       /* 0..100 (100 = wide open) */
    uint8_t      reso;         /* 0..100 */
    uint8_t      filt_type;    /* 0=LP12, 1=LP24, 2=BP, 3=HP */
    int8_t       filt_env;     /* -100..+100 bipolar filter envelope amount */
    uint8_t      filt_dec;     /* 0..100 filter envelope decay time */
    uint8_t      key_track;    /* 0..100 filter keyboard tracking */
    uint8_t      drive;        /* 0..100 warm post-FM overdrive */
    uint8_t      env_dec;      /* 0..100 global decay R2/R3 scale (50 = 1.0x) */
    uint8_t      detune_amt;   /* 0..100 operator/chorus detune spread */
    int8_t       mod_ratio;    /* -2..+4 real-time modulator harmonic shift (opsix) */
    uint8_t      dac_mode;     /* 0=Clean 16b, 1=DX7 12-bit DAC */
    uint8_t      analog_drift; /* 0..100 subtle per-voice analog pitch drift */
    uint8_t      poly_mode;    /* 0=Poly, 1=Mono, 2=Legato */
    uint8_t      glide;        /* 0..100 portamento rate */
    uint8_t      last_key;     /* last played MIDI note (for key track & glide) */
    float        flt_env_val;  /* 0..1 decaying filter envelope */
    float        flt_lp1[2];   /* stereo SVF stage 1 lowpass */
    float        flt_bp1[2];   /* stereo SVF stage 1 bandpass */
    float        flt_lp2[2];   /* stereo SVF stage 2 lowpass (LP24) */
    float        flt_bp2[2];   /* stereo SVF stage 2 bandpass (LP24) */
    uint8_t      sustain;
    uint8_t      max_voices;
    uint32_t     bend_q16;
} fm_state_t;

#define FM_NPRESETS   16

void fm_init(fm_state_t *fm);
/* 16 built-in classic FM presets (0..15):
 * 0: DX7 E.Piano 1, 1: Dyno E.Piano, 2: Wurlitzer FM, 3: FM Clavinet,
 * 4: DX Brass 1, 5: Synth Brass Stab, 6: Lately/Solid Bass, 7: Slap FM Bass,
 * 8: Tubular Bells, 9: FM Marimba/Vibes, 10: Harpsichord FM, 11: FM Acoustic Guitar,
 * 12: FM Lead, 13: Warm FM Pad, 14: Glass/Choir Pad, 15: Drawbar FM Organ */
void fm_preset(fm_state_t *fm, int preset_idx);
const char *fm_preset_name(int preset_idx);
/* Parse a standard 4,104-byte DX7 32-voice .syx dump (or 4,096 B raw) and load patch_idx (0..31). */
int  fm_load_syx(fm_state_t *fm, const uint8_t *syx, uint32_t len, int patch_idx);
/* Parse a single DX7 voice payload: 128-byte packed OR 155-byte unpacked (VCED). Returns 0 on success. */
int  fm_load_syx_voice(fm_state_t *fm, const uint8_t *vdata, uint32_t len);
void fm_note_on(fm_state_t *fm, int key, int vel);
void fm_note_off(fm_state_t *fm, int key);
void fm_sustain(fm_state_t *fm, int val_0_127);
void fm_bend(fm_state_t *fm, uint32_t ratio_q16);
void fm_enter_patch_remain(fm_state_t *fm);
void fm_shed(fm_state_t *fm);
void fm_panic(fm_state_t *fm);
int  fm_active(const fm_state_t *fm);
void fm_render_block(fm_state_t *fm, int32_t *outL, int32_t *outR, int32_t gain_q15);

#endif /* ENG_FM_H */
