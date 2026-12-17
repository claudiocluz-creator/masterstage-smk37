/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Multi-Engine Stage Mixer (Layer / Split / Patch Remain, Phase 3).
 *
 * Enforces hardware real-time budgets:
 *  - Max 2 simultaneous keyboard timbres (Layer or Split: Slot A + Slot B)
 *  - Max 3 active sounds when accompaniment (Slot C) is enabled
 *  - Shared union RAM per slot between Organ / FM / VA engines
 *  - Patch Remain: sustained/releasing voices finish naturally when switching presets/engines */
#ifndef STAGE_MIX_H
#define STAGE_MIX_H

#include <stdint.h>
#include "eng_organ.h"
#include "eng_fm.h"
#include "eng_va.h"
#include "eng_ep.h"

#define STAGE_NSLOTS 3

typedef enum {
    ENG_NONE    = 0,
    ENG_SAMPLER = 1,   /* routed to Block-ADPCM sampler (erk.c / ms_bank) */
    ENG_ORGAN   = 2,
    ENG_FM      = 3,
    ENG_VA      = 4,
    ENG_EP      = 5,   /* Physical Rhodes / Wurlitzer / Clavinet */
} stage_eng_t;

typedef enum {
    PERF_SINGLE = 0,   /* Slot A only */
    PERF_LAYER  = 1,   /* Slot A + Slot B across full keyboard */
    PERF_SPLIT  = 2,   /* Slot B (< split_note) + Slot A (>= split_note) */
    PERF_ACCOMP = 3,   /* Slot A (main) + Slot C (accompaniment; Slot B paused) */
} stage_perf_mode_t;

/* Shared per-slot synth RAM: a slot runs only one synth engine at a time */
typedef union {
    organ_state_t organ;
    fm_state_t    fm;
    va_state_t    va;
    ep_state_t    ep;
} stage_synth_u;

typedef struct {
    stage_eng_t   eng;
    int8_t        preset;
    int8_t        transpose;     /* semitones (-24..+24) */
    uint8_t       volume;        /* 0..127 */
    uint8_t       muted;
    uint8_t       is_remain_tail;/* 1 = holding Patch Remain tail from previous engine */
    stage_synth_u u;
} stage_slot_t;

typedef struct {
    stage_perf_mode_t mode;
    uint8_t           split_note; /* default 60 (C4) */
    stage_slot_t      slot[STAGE_NSLOTS];
    uint8_t           sustain_val;
    uint8_t           morph_val;  /* 0..127 Mod Wheel Patch Morph */
    uint32_t          bend_q16;
} stage_mix_t;

void stage_mix_init(stage_mix_t *m);
void stage_mix_set_mode(stage_mix_t *m, stage_perf_mode_t mode, uint8_t split_note);
/* Configure a slot's engine/preset; if patch_remain!=0 and switching engine in Single mode,
 * active/sustained voices from the previous engine are preserved in the remain tail slot. */
void stage_mix_set_slot(stage_mix_t *m, int slot_idx, stage_eng_t eng, int preset_idx, int patch_remain);
void stage_mix_set_volume(stage_mix_t *m, int slot_idx, uint8_t vol_0_127);

/* Performance input routing (respects Single / Layer / Split / Accomp) */
void stage_mix_note_on(stage_mix_t *m, int key, int vel);
void stage_mix_note_off(stage_mix_t *m, int key);
void stage_mix_slot_note_on(stage_mix_t *m, int slot_idx, int key, int vel);
void stage_mix_slot_note_off(stage_mix_t *m, int slot_idx, int key);
void stage_mix_sustain(stage_mix_t *m, int val_0_127);
void stage_mix_mod_wheel(stage_mix_t *m, int val_0_127);
void stage_mix_bend(stage_mix_t *m, uint32_t ratio_q16);
void stage_mix_shed(stage_mix_t *m);
void stage_mix_panic(stage_mix_t *m);
int  stage_mix_active_voices(const stage_mix_t *m);

/* Render DSP_BLOCK (32) stereo samples of all active synth slots, adding into outL/outR (2^18 scale). */
void stage_mix_render_block(stage_mix_t *m, int32_t *outL, int32_t *outR);

#endif /* STAGE_MIX_H */
