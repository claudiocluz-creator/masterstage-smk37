/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Physical Tine/Reed Electric Piano Engine (Rhodes / Wurlitzer / Clavinet).
 * Zero PCM samples, pure 32-bit fixed-point per-sample loop (AC791N / pi32v2 safe). */
#ifndef ENG_EP_H
#define ENG_EP_H

#include <stdint.h>

#define EP_MAX_VOICES 10
#define EP_NPRESETS   8

typedef struct {
    uint8_t tine;        /* 0..100 bell / tine overtone level */
    uint8_t bark;        /* 0..100 velocity-sensitive asymmetric reed/tine bark */
    uint8_t decay;       /* 0..100 sustain decay time */
    uint8_t trem_depth;  /* 0..100 built-in stereo Suitcase / mono Wurli tremolo */
    uint8_t trem_rate;   /* 0..100 (~1..8 Hz) */
    uint8_t stereo_pan;  /* 0 = mono tremolo (Wurli), 1 = stereo autopan (Suitcase Rhodes) */
    uint8_t tine_ratio;  /* overtone multiplier (3, 5, 7, 11, 14) */
    uint8_t thump;       /* 0..100 mechanical hammer thump */
} ep_params_t;

typedef struct {
    uint32_t ph_body;
    uint32_t ph_tine;
    uint32_t inc_body;
    uint32_t inc_tine;
    int32_t  env_body;   /* Q15 */
    int32_t  env_tine;   /* Q15 */
    int32_t  env_thump;  /* Q15 */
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
    uint8_t     sustain;
    uint8_t     max_voices;
    uint8_t     morph_val; /* 0..127 Mod Wheel morph (boosts tremolo + bark) */
} ep_state_t;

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
