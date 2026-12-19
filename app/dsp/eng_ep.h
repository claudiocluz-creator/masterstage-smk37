/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Hybrid Physical + Sample Electric Piano Engine (Rhodes / Wurlitzer / Clavinet).
 *
 * 3-Layer LA-Style Hybrid Architecture:
 *  - Layer 1 (PHYS): 3-mode inharmonic cantilever tine/reed physical synthesis + strike pitch settle
 *  - Layer 2 (ATK SMP): Customizable real attack transient (4 factory + USER 16 KiB EPH1 RAM slot from .SF2/.WAV)
 *  - Layer 3 (BODY SMP): Customizable real looped harmonic body (4 factory + USER 16 KiB EPH1 RAM slot)
 *  - Shared Stage: Asymmetric magnetic pickup bark + Vintage Amp/Cabinet (Suitcase/Twin/Wurli/DI) + Stereo Autopan */
#ifndef ENG_EP_H
#define ENG_EP_H

#include <stdint.h>

#define EP_MAX_VOICES    10
#define EP_NPRESETS      16
#define EP_HYB_RAM_BYTES (16u * 1024u) /* 16,384 B dedicated .pool slot (works even in Layer with Multi-Sampler!) */
#define EP_HYB_HDR_BYTES 32u

enum { EP_AMP_SUITCASE = 0, EP_AMP_TWIN = 1, EP_AMP_WURLI = 2, EP_AMP_DIRECT = 3 };
enum { EP_ATK_OFF = 0, EP_ATK_MK1 = 1, EP_ATK_WURLI = 2, EP_ATK_CLAV = 3, EP_ATK_CP80 = 4, EP_ATK_USER = 5 };
enum { EP_BDY_OFF = 0, EP_BDY_SUIT = 1, EP_BDY_MK1 = 2, EP_BDY_WURLI = 3, EP_BDY_DYNO = 4, EP_BDY_USER = 5 };

/* 32-byte EPH1 Custom Hybrid EP Sample Header (at offset 0 of the 16 KiB RAM slot) */
typedef struct {
    char     magic[4];         /* "EPH1" */
    uint16_t sr_hz;            /* sample rate in Hz (e.g. 24000) */
    uint8_t  atk_root;         /* MIDI root note of attack sample (0..127) */
    uint8_t  body_root;        /* MIDI root note of body loop sample (0..127) */
    uint16_t atk_len;          /* attack sample length in samples (int8_t PCM at data[0]) */
    uint16_t body_off;         /* byte offset of body data from data[0] */
    uint16_t body_len;         /* body sample length in samples (int8_t PCM at data[body_off]) */
    uint16_t body_loop_start;  /* loop start sample index inside body (0..body_len-1) */
    char     name[16];         /* NUL-terminated ASCII name */
} ep_hyb_hdr_t;

typedef struct {
    uint8_t tine;        /* 0..100 bell / tine overtone level */
    uint8_t bark;        /* 0..100 velocity-sensitive asymmetric magnetic pickup bark */
    uint8_t decay;       /* 0..100 sustain decay time */
    uint8_t trem_depth;  /* 0..100 built-in stereo Suitcase / mono Wurli tremolo */
    uint8_t trem_rate;   /* 0..100 (~1..8 Hz) */
    uint8_t stereo_pan;  /* 0 = mono tremolo (Wurli), 1 = stereo autopan (Suitcase Rhodes) */
    uint8_t tine_ratio;  /* overtone preset index / legacy ratio */
    uint8_t thump;       /* 0..100 mechanical hammer thump */
} ep_params_t;

typedef struct {
    uint32_t ph_body;
    uint32_t ph_tine;
    uint32_t ph_tine2;   /* 3rd inharmonic metallic mode (~17.5x) */
    uint32_t inc_body;
    uint32_t inc_tine;
    uint32_t inc_tine2;
    /* Hybrid Sample Layer playheads (Q12 fixed-point for zero-mul64 interpolation) */
    uint32_t atk_pos_q12;
    uint32_t atk_inc_q12;
    uint32_t bdy_pos_q12;
    uint32_t bdy_inc_q12;
    int32_t  env_atk_smp;/* Q15 attack sample envelope */
    int32_t  bdy_lp;     /* 1-pole LP state for body sample tone */
    float    env_body;   /* 0..1 float sustain envelope (ZERO Q15 truncation -> authentic 6-10s Rhodes sustain!) */
    float    env_tine;   /* 0..1 float bell/tine decay envelope */
    int32_t  env_tine2;  /* Q15 fast metallic clink */
    int32_t  env_thump;  /* Q15 filtered woody hammer thump */
    int32_t  env_koff;   /* Q15 felt damper key-off noise */
    int32_t  pitch_env;  /* Q15 strike transient pitch settle */
    int32_t  thump_lp;   /* 1-pole LP state for woody hammer/damper */
    uint8_t  key;
    uint8_t  vel;
    uint8_t  active;     /* 0=free, 1=held, 2=sustained, 3=releasing */
    uint8_t  tail;       /* 1 = Patch Remain tail voice */
} ep_voice_t;

typedef struct {
    ep_params_t p;
    ep_voice_t  v[EP_MAX_VOICES];
    uint32_t    trem_ph;
    uint32_t    bend_q16;
    uint32_t    noise_rng;
    /* Physical modeling parameters */
    uint8_t     amp_type;    /* 0=Suitcase, 1=Twin, 2=Wurli, 3=Direct */
    uint8_t     tone;        /* 0..100 output warmth / brightness */
    uint8_t     symmetry;    /* 0..100 magnetic pickup asymmetry (2nd harm warmth/bark) */
    uint8_t     key_off;     /* 0..100 damper felt release noise */
    uint8_t     tine_tone;   /* 0..100 tine decay/sparkle */
    uint8_t     amp_drive;   /* 0..100 vintage amp tube overdrive */
    uint16_t    ratio1_q8;   /* inharmonic mode 2 ratio in Q8 (e.g. 6.27*256 = 1605) */
    uint16_t    ratio2_q8;   /* inharmonic mode 3 ratio in Q8 (e.g. 17.55*256 = 4493) */
    /* 3-Layer Hybrid Sample Mixer (Page 3/3 EP HYBRID) */
    uint8_t     atk_smp;     /* 0=OFF, 1=Mk1, 2=Wurli, 3=Clav, 4=CP80, 5=USER (16 KiB RAM) */
    uint8_t     atk_lvl;     /* 0..100 attack sample mix level */
    uint8_t     body_smp;    /* 0=OFF, 1=Suitc, 2=Mk1, 3=Wurli, 4=Dyno, 5=USER (16 KiB RAM) */
    uint8_t     body_lvl;    /* 0..100 body loop sample mix level */
    uint8_t     phys_lvl;    /* 0..100 physical tine/reed layer mix level */
    uint8_t     atk_dec;     /* 0..100 attack transient length/decay */
    uint8_t     body_tone;   /* 0..100 body sample low-pass brightness */
    float       cab_lp;      /* cabinet/tone lowpass state */
    float       cab_hp;      /* cabinet bass-shelf / DC blocker state */
    float       cab_mid_lp;  /* cabinet midrange presence state */
    uint8_t     sustain;
    uint8_t     max_voices;
    uint8_t     morph_val;   /* 0..127 Mod Wheel morph (boosts tremolo + bark) */
} ep_state_t;

/* Dedicated 16 KiB RAM slot for custom EPH1 attack + body samples */
uint8_t    *ep_hybrid_ram_ptr(void);
int         ep_hybrid_validate(void);
const char *ep_hybrid_user_name(void);
void        ep_hybrid_on_loaded(ep_state_t *ep);

void ep_init(ep_state_t *ep);
void ep_preset(ep_state_t *ep, int preset_idx);
const char *ep_preset_name(int preset_idx);
void ep_note_on(ep_state_t *ep, int key, int vel);
void ep_note_off(ep_state_t *ep, int key);
void ep_sustain(ep_state_t *ep, int val_0_127);
void ep_bend(ep_state_t *ep, uint32_t ratio_q16);
void ep_enter_patch_remain(ep_state_t *ep);
void ep_shed(ep_state_t *ep);
void ep_panic(ep_state_t *ep);
int  ep_active(const ep_state_t *ep);
void ep_render_block(ep_state_t *ep, int32_t *outL, int32_t *outR, int32_t gain_q15);

#endif /* ENG_EP_H */
