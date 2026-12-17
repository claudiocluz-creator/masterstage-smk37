/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Stage Ergonomics Controller (Phase 3). */
#if defined(PLAT_HOST) || defined(STAGE_HOST_TEST)
#include <string.h>
#endif
#include "stage_ctrl.h"

#define PICKUP_TOL 2

static void disarm_pickups(stage_ctrl_t *c)
{
    int i;
    for (i = 0; i < STAGE_NFADERS; i++) {
        c->pickup[i].caught = 0;
        if (c->pickup[i].last_phys >= 0) {
            int tgt = (int)c->fader_val[c->fader_bank][i];
            int ph  = (int)c->pickup[i].last_phys;
            c->pickup[i].dir = (ph < tgt - PICKUP_TOL) ? 1 : (ph > tgt + PICKUP_TOL) ? -1 : 0;
        } else {
            c->pickup[i].dir = 0;
        }
    }
}

void stage_ctrl_init(stage_ctrl_t *c)
{
    int i;
    memset(c, 0, sizeof(*c));
    c->fader_bank = FADER_BANK_MIXER;
    c->fader_val[FADER_BANK_MIXER][0] = 100;
    c->fader_val[FADER_BANK_MIXER][1] = 85;
    c->fader_val[FADER_BANK_MIXER][2] = 90;
    c->fader_val[FADER_BANK_MIXER][3] = 45;
    c->fader_val[FADER_BANK_FX][0] = 40;
    c->fader_val[FADER_BANK_FX][1] = 20;
    c->fader_val[FADER_BANK_FX][2] = 75;
    c->fader_val[FADER_BANK_FX][3] = 25;
    c->fader_val[FADER_BANK_DRAWBARS][0] = 127;
    c->fader_val[FADER_BANK_DRAWBARS][1] = 127;
    c->fader_val[FADER_BANK_DRAWBARS][2] = 127;
    c->fader_val[FADER_BANK_DRAWBARS][3] = 0;
    for (i = 0; i < STAGE_NFADERS; i++)
        c->pickup[i].last_phys = -1;
    c->local_global = 1;
    c->local_preset = -1; /* inherit global */
    c->knob_mode = KNOB_MODE_ENGINE;
    for (i = 0; i < STAGE_NKNOBS; i++) {
        c->knob_cc_num[i] = (uint8_t)(16 + i); /* CC 16..23 default */
        c->knob_cc_val[i] = 64;
    }
    disarm_pickups(c);
}

void stage_ctrl_set_fader_bank(stage_ctrl_t *c, stage_fader_bank_t bank)
{
    if (bank >= FADER_NBANKS)
        return;
    c->fader_bank = bank;
    disarm_pickups(c);
}

void stage_ctrl_sync_bank_values(stage_ctrl_t *c, stage_fader_bank_t bank, const uint8_t vals[STAGE_NFADERS])
{
    int i;
    if (bank >= FADER_NBANKS || !vals)
        return;
    for (i = 0; i < STAGE_NFADERS; i++)
        c->fader_val[bank][i] = vals[i] > 127 ? 127 : vals[i];
    if (bank == c->fader_bank)
        disarm_pickups(c);
}

int stage_ctrl_fader_input(stage_ctrl_t *c, int fader_idx, int phys_0_127, uint8_t *out_val)
{
    fader_pickup_t *pk;
    int prev, tgt;
    if (fader_idx < 0 || fader_idx >= STAGE_NFADERS || phys_0_127 < 0)
        return 0;
    if (phys_0_127 > 127)
        phys_0_127 = 127;
    pk = &c->pickup[fader_idx];
    prev = pk->last_phys;
    tgt  = (int)c->fader_val[c->fader_bank][fader_idx];
    pk->last_phys = (int8_t)phys_0_127;

    if (!pk->caught) {
        int close = (phys_0_127 >= tgt - PICKUP_TOL && phys_0_127 <= tgt + PICKUP_TOL);
        int crossed = (prev >= 0) &&
                      ((prev < tgt && phys_0_127 >= tgt) || (prev > tgt && phys_0_127 <= tgt));
        if (close || crossed) {
            pk->caught = 1;
            pk->dir = 0;
        } else {
            pk->dir = (phys_0_127 < tgt) ? 1 : -1;
            if (out_val) *out_val = (uint8_t)tgt;
            return 0;
        }
    }

    c->fader_val[c->fader_bank][fader_idx] = (uint8_t)phys_0_127;
    if (out_val) *out_val = (uint8_t)phys_0_127;
    return 1;
}

void stage_ctrl_set_local_global(stage_ctrl_t *c, int on)
{
    c->local_global = on ? 1u : 0u;
}

void stage_ctrl_set_local_preset(stage_ctrl_t *c, int mode_neg1_0_1)
{
    if (mode_neg1_0_1 < 0) c->local_preset = -1;
    else if (mode_neg1_0_1 == 0) c->local_preset = 0;
    else c->local_preset = 1;
}

int stage_ctrl_local_effective(const stage_ctrl_t *c)
{
    if (c->local_preset >= 0)
        return c->local_preset ? 1 : 0;
    return c->local_global ? 1 : 0;
}

void stage_ctrl_set_knob_latch(stage_ctrl_t *c, stage_knob_mode_t mode)
{
    c->knob_mode = mode;
}

int stage_ctrl_knob_delta(stage_ctrl_t *c, int knob_idx, int delta, uint8_t *cc_num, uint8_t *cc_val)
{
    int v;
    if (knob_idx < 0 || knob_idx >= STAGE_NKNOBS)
        return 0;
    if (c->knob_mode != KNOB_MODE_MIDI_CC)
        return 0;
    v = (int)c->knob_cc_val[knob_idx] + delta * 2;
    if (v < 0) v = 0;
    if (v > 127) v = 127;
    c->knob_cc_val[knob_idx] = (uint8_t)v;
    if (cc_num) *cc_num = c->knob_cc_num[knob_idx];
    if (cc_val) *cc_val = c->knob_cc_val[knob_idx];
    return 1;
}
