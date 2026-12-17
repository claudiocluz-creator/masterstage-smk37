/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Stage Ergonomics Controller (Phase 3).
 *
 * Implements:
 *  - Pickup / Soft Takeover on the 4 physical faders across 3 Fader Banks (Mixer / FX / Drawbars)
 *  - Local Control (Global + Per-Preset override) for external MIDI controller rigs
 *  - Knob Latch (toggle 8 encoders K1..K8 between internal engine parameters and external MIDI CCs) */
#ifndef STAGE_CTRL_H
#define STAGE_CTRL_H

#include <stdint.h>

#define STAGE_NFADERS 4
#define STAGE_NKNOBS  8

typedef enum {
    FADER_BANK_MIXER    = 0,  /* F1: Slot A, F2: Slot B/Bass, F3: Drums/Accomp, F4: FX Master */
    FADER_BANK_FX       = 1,  /* F1: Reverb, F2: Drive/Chorus, F3: Filter Cutoff, F4: Resonance */
    FADER_BANK_DRAWBARS = 2,  /* F1..F4: Drawbars 16' / 5-1/3' / 8' / 4' (page A/B) */
    FADER_NBANKS        = 3
} stage_fader_bank_t;

typedef enum {
    KNOB_MODE_ENGINE  = 0,    /* K1..K8 edit internal synth/mixer parameters */
    KNOB_MODE_MIDI_CC = 1,    /* K1..K8 transmit external MIDI CCs (Knob Latch active) */
} stage_knob_mode_t;

typedef struct {
    int8_t  last_phys;        /* last physical reading 0..127 (-1 = unsettled) */
    uint8_t caught;           /* 1 = physical fader has picked up the target value */
    int8_t  dir;              /* -1 = move down to catch, +1 = move up to catch, 0 = caught */
} fader_pickup_t;

typedef struct {
    stage_fader_bank_t fader_bank;
    uint8_t            fader_val[FADER_NBANKS][STAGE_NFADERS]; /* stored parameter values 0..127 */
    fader_pickup_t     pickup[STAGE_NFADERS];
    /* Local Control: global switch + per-preset override (-1 = inherit global, 0 = off, 1 = on) */
    uint8_t            local_global;
    int8_t             local_preset;
    /* Knob Latch */
    stage_knob_mode_t  knob_mode;
    uint8_t            knob_cc_num[STAGE_NKNOBS];
    uint8_t            knob_cc_val[STAGE_NKNOBS];
} stage_ctrl_t;

void stage_ctrl_init(stage_ctrl_t *c);

/* Switch fader bank and reset soft-takeover pickup state for all 4 faders */
void stage_ctrl_set_fader_bank(stage_ctrl_t *c, stage_fader_bank_t bank);

/* Load new preset values into a bank without jumping physical faders (disarms pickup) */
void stage_ctrl_sync_bank_values(stage_ctrl_t *c, stage_fader_bank_t bank, const uint8_t vals[STAGE_NFADERS]);

/* Feed a new physical fader reading (0..127).
 * Returns 1 if the stored parameter value changed (fader is caught), 0 if waiting for pickup. */
int  stage_ctrl_fader_input(stage_ctrl_t *c, int fader_idx, int phys_0_127, uint8_t *out_val);

/* Local Control API */
void stage_ctrl_set_local_global(stage_ctrl_t *c, int on);
void stage_ctrl_set_local_preset(stage_ctrl_t *c, int mode_neg1_0_1);
int  stage_ctrl_local_effective(const stage_ctrl_t *c);

/* Knob Latch API: returns 1 + populates cc_num/cc_val if Knob Latch is in MIDI CC mode,
 * or returns 0 when the encoder should drive the internal engine UI/parameter. */
void stage_ctrl_set_knob_latch(stage_ctrl_t *c, stage_knob_mode_t mode);
int  stage_ctrl_knob_delta(stage_ctrl_t *c, int knob_idx, int delta, uint8_t *cc_num, uint8_t *cc_val);

#endif /* STAGE_CTRL_H */
