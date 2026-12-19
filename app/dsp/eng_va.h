/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Virtual Analog / Supersaw Engine (Phase 3).
 *
 * Features:
 *  - Waveforms: Saw, Square/PWM, Triangle, 5-oscillator detuned Stereo Supersaw, and a
 *    continuous Saw<->Pulse Morph (OSC1 only; the `pw` knob doubles as the 0..100 shape)
 *  - Resonant State Variable Filter (SVF: LP / BP / HP) with key tracking & envelope modulation
 *  - Dual ADSR envelopes (Amp + Filter) and Glide / Portamento
 *  - Pure 32-bit per-sample loop (AC791N / pi32v2 mul64-safe) */
#ifndef ENG_VA_H
#define ENG_VA_H

#include <stdint.h>

#define VA_MAX_VOICES 12
#define VA_SSAW_N     5

enum { VA_WAVE_SAW = 0, VA_WAVE_PULSE = 1, VA_WAVE_TRI = 2, VA_WAVE_SUPERSAW = 3, VA_WAVE_DWGS = 4, VA_WAVE_SINE = 5, VA_WAVE_MORPH = 6, VA_WAVE_NOISE = 3 };
enum { VA_FILT_LP  = 0, VA_FILT_BP    = 1, VA_FILT_HP  = 2, VA_FILT_LADDER = 3, VA_FILT_PKG = 4 };
enum { VA_POLY     = 0, VA_MONO       = 1, VA_LEGATO   = 2 };
enum { VA_XMOD_OFF = 0, VA_XMOD_SYNC  = 1, VA_XMOD_RING = 2 };
enum { VA_LFO_SINE = 0, VA_LFO_TRI    = 1, VA_LFO_SH   = 2 };

#define VA_NDWGS  16
#define VA_NVPATCH 4

typedef struct {
    uint8_t src;             /* 0=Off, 1=LFO, 2=FiltEnv, 3=Velocity, 4=ModWheel */
    uint8_t dst;             /* 0=Cutoff, 1=Pitch, 2=OSC2Semi, 3=Reso, 4=PW, 5=Pan */
    int8_t  amt;             /* -64..+63 depth */
} va_vpatch_t;

typedef struct {
    uint8_t wave;            /* VA_WAVE_* */
    uint8_t detune;          /* 0..100 (supersaw spread / dual osc detune) */
    uint8_t pw;              /* 10..90 pulse width % */
    uint8_t sub_level;       /* 0..100 sub-osc (-1 oct) */
    uint8_t filt_type;       /* VA_FILT_* */
    uint8_t cutoff;          /* 0..100 */
    uint8_t reso;            /* 0..100 */
    uint8_t filt_env_amt;    /* 0..100 */
    uint8_t amp_a, amp_d, amp_s, amp_r;    /* 0..100 */
    uint8_t flt_a, flt_d, flt_s, flt_r;    /* 0..100 */
    uint8_t glide;           /* 0..100 portamento time */
    uint8_t poly_mode;       /* VA_POLY / VA_MONO / VA_LEGATO */
} va_params_t;

typedef struct {
    uint8_t wave;            /* 0=Saw, 1=Pulse, 2=Tri, 3=Noise */
    int8_t  semi;            /* -24..+24 semitones */
    uint8_t detune;          /* 0..100 fine detune */
    uint8_t level;           /* 0..100 mix level */
} va_osc_t;

typedef struct {
    uint32_t ph[VA_SSAW_N];
    uint32_t ph_sub;
    uint32_t ph2, ph3;       /* OSC 2 & OSC 3 phase accumulators */
    uint32_t cur_inc;        /* smoothed for glide */
    uint32_t tgt_inc;
    int32_t  amp_env;        /* Q15 */
    int32_t  flt_env;        /* Q15 */
    int32_t  pitch_env;      /* Q15 decaying pitch envelope (GAIA style) */
    int32_t  lfo_fade;       /* Q15 rising LFO1 fade-in envelope (GAIA style) */
    int32_t  svf_lp, svf_bp; /* SVF filter states (12 dB/oct) */
    int32_t  lad[4];         /* Moog 4-pole 24 dB/oct Ladder states */
    uint8_t  amp_st, flt_st; /* 0=A, 1=D, 2=S, 3=R, 4=off */
    uint8_t  key;
    uint8_t  vel;
    uint8_t  active;         /* 0=free, 1=held, 2=sustained, 3=releasing */
    uint8_t  tail;           /* 1 = Patch Remain tail voice */
} va_voice_t;

typedef struct {
    va_params_t p;
    va_voice_t  v[VA_MAX_VOICES];
    uint32_t    last_inc;    /* for glide start pitch */
    uint8_t     sustain;
    uint8_t     max_voices;
    uint32_t    bend_q16;
    uint8_t     mono_stack[8]; /* last-note priority key stack for VA_MONO / VA_LEGATO */
    uint8_t     mono_n;
    /* OberVave / Guru-600 style LFO + Poly-Mod + Stereo Voice Spread + Mod Morph */
    uint32_t    lfo_ph;
    uint8_t     lfo_rate;      /* 0..100 (~0.2..10 Hz) */
    uint8_t     lfo_depth;     /* 0..100 (vibrato + filter + PWM mod) */
    uint8_t     poly_mod;      /* 0..100 (Filter Env -> Pitch/PW cross-mod) */
    uint8_t     stereo_spread; /* 0..100 (Oberheim per-voice L/R pan spread) */
    uint8_t     morph_val;     /* 0..127 (Mod Wheel macro morph) */
    /* Independent OSC 2 & OSC 3 + microKORG-style Sync / RingMod / DWGS / S&H LFO / Virtual Patch */
    va_osc_t    osc2;
    va_osc_t    osc3;
    uint32_t    noise_rng;
    uint8_t     osc_xmod;      /* VA_XMOD_OFF / SYNC / RING */
    uint8_t     dwgs_idx;      /* 0..7 single-cycle DWGS wave when p.wave == VA_WAVE_DWGS */
    uint8_t     lfo_wave;      /* VA_LFO_SINE / TRI / SH */
    uint8_t     osc1_level;    /* 0..100 OSC 1 mixer level (default 100) */
    int16_t     lfo_sh_val;    /* held S&H random value */
    va_vpatch_t vpatch[VA_NVPATCH];
    /* Roland GAIA + Korg microKORG expressive timbre extensions (0 B extra union RAM!) */
    uint8_t     filt_drive;    /* 0..100 MS-20/microKORG pre-filter saturation */
    uint8_t     key_track;     /* 0..100 Filter Key Follow (50 = classic) */
    int8_t      filt_env_bip;  /* -100..+100 bipolar Filter Env depth */
    uint8_t     lfo_fade_time; /* 0..100 GAIA LFO1 fade-in delay */
    uint32_t    lfo2_ph;       /* Independent 2nd LFO phase (microKORG LFO2) */
    uint8_t     lfo2_rate;     /* 0..100 LFO2 rate (~0.5..14 Hz) */
    int8_t      pitch_env_amt; /* -24..+24 semitones bipolar Pitch Env depth */
    uint8_t     analog_drift;  /* 0..100 organic per-voice analog pitch drift */
} va_state_t;

#define VA_NPRESETS   20

void va_init(va_state_t *va);
/* 0: Juno Warm Pad, 1: Jupiter Brass, 2: 80s Polysynth, 3: Supersaw Anthem,
 * 4: Mini Lead, 5: Sync Lead, 6: Sub/Moog Bass, 7: Synth Bass 80s,
 * 8: Analog Strings, 9: PWM Pluck, 10: Sweep Pad, 11: Octave Lead */
void va_preset(va_state_t *va, int preset_idx);
const char *va_preset_name(int preset_idx);
void va_note_on(va_state_t *va, int key, int vel);
void va_note_off(va_state_t *va, int key);
void va_sustain(va_state_t *va, int val_0_127);
void va_bend(va_state_t *va, uint32_t ratio_q16);
void va_enter_patch_remain(va_state_t *va);
void va_shed(va_state_t *va);
void va_panic(va_state_t *va);
int  va_active(const va_state_t *va);
void va_render_block(va_state_t *va, int32_t *outL, int32_t *outR, int32_t gain_q15);

#endif /* ENG_VA_H */
