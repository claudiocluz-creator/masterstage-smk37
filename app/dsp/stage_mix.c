/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Multi-Engine Stage Mixer (Layer / Split / Patch Remain, Phase 3). */
#include <string.h>
#include "dsp_math.h"
#include "stage_mix.h"

static void slot_init_eng(stage_slot_t *s, stage_eng_t eng, int preset_idx)
{
    s->eng = eng;
    s->preset = (int8_t)preset_idx;
    s->is_remain_tail = 0;
    if (eng == ENG_ORGAN) {
        organ_init(&s->u.organ);
        organ_preset(&s->u.organ, preset_idx);
    } else if (eng == ENG_FM) {
        fm_init(&s->u.fm);
        fm_preset(&s->u.fm, preset_idx);
    } else if (eng == ENG_VA) {
        va_init(&s->u.va);
        va_preset(&s->u.va, preset_idx);
    } else if (eng == ENG_EP) {
        ep_init(&s->u.ep);
        ep_preset(&s->u.ep, preset_idx);
    }
}

static int slot_active_voices(const stage_slot_t *s)
{
    if (s->eng == ENG_ORGAN) return organ_active(&s->u.organ);
    if (s->eng == ENG_FM)    return fm_active(&s->u.fm);
    if (s->eng == ENG_VA)    return va_active(&s->u.va);
    if (s->eng == ENG_EP)    return ep_active(&s->u.ep);
    return 0;
}

static void slot_set_cap(stage_slot_t *s, uint8_t cap)
{
    if (s->eng == ENG_ORGAN) s->u.organ.max_voices = cap > ORG_MAX_VOICES ? ORG_MAX_VOICES : cap;
    else if (s->eng == ENG_FM) s->u.fm.max_voices  = cap > FM_MAX_VOICES ? FM_MAX_VOICES : cap;
    else if (s->eng == ENG_VA) s->u.va.max_voices  = cap > VA_MAX_VOICES ? VA_MAX_VOICES : cap;
    else if (s->eng == ENG_EP) s->u.ep.max_voices  = cap > EP_MAX_VOICES ? EP_MAX_VOICES : cap;
}

static void stage_apply_caps(stage_mix_t *m)
{
    if (m->mode == PERF_SINGLE) {
        slot_set_cap(&m->slot[0], 12);
        slot_set_cap(&m->slot[1], 6); /* Patch Remain tail cap */
    } else if (m->mode == PERF_LAYER || m->mode == PERF_SPLIT) {
        slot_set_cap(&m->slot[0], 8);
        slot_set_cap(&m->slot[1], 6);
    } else { /* PERF_ACCOMP */
        slot_set_cap(&m->slot[0], 8);
        slot_set_cap(&m->slot[2], 6);
    }
}

void stage_mix_init(stage_mix_t *m)
{
    int i;
    memset(m, 0, sizeof(*m));
    m->mode = PERF_SINGLE;
    m->split_note = 60; /* C4 */
    m->bend_q16 = 65536u;
    for (i = 0; i < STAGE_NSLOTS; i++)
        m->slot[i].volume = 100;
    slot_init_eng(&m->slot[0], ENG_SAMPLER, 0);
    stage_apply_caps(m);
}

void stage_mix_set_mode(stage_mix_t *m, stage_perf_mode_t mode, uint8_t split_note)
{
    m->mode = mode;
    if (split_note >= 24 && split_note <= 96)
        m->split_note = split_note;
    if (mode == PERF_ACCOMP && m->slot[1].eng != ENG_NONE && !m->slot[1].is_remain_tail) {
        /* Max 3 active sounds with accompaniment: pause keyboard Layer Slot B */
        m->slot[1].muted = 1;
    } else if (mode == PERF_LAYER || mode == PERF_SPLIT) {
        m->slot[1].muted = 0;
        m->slot[1].is_remain_tail = 0;
    }
    stage_apply_caps(m);
}

void stage_mix_set_slot(stage_mix_t *m, int slot_idx, stage_eng_t eng, int preset_idx, int patch_remain)
{
    stage_slot_t *s;
    if (slot_idx < 0 || slot_idx >= STAGE_NSLOTS)
        return;
    s = &m->slot[slot_idx];

    /* Same engine: preserve sustaining/releasing voices in place and load new preset */
    if (patch_remain && s->eng == eng && eng != ENG_NONE && eng != ENG_SAMPLER) {
        if (eng == ENG_ORGAN) {
            organ_enter_patch_remain(&s->u.organ);
            organ_preset(&s->u.organ, preset_idx);
        } else if (eng == ENG_FM) {
            fm_enter_patch_remain(&s->u.fm);
            fm_preset(&s->u.fm, preset_idx);
        } else if (eng == ENG_VA) {
            va_enter_patch_remain(&s->u.va);
            va_preset(&s->u.va, preset_idx);
        } else if (eng == ENG_EP) {
            ep_enter_patch_remain(&s->u.ep);
            ep_preset(&s->u.ep, preset_idx);
        }
        s->preset = (int8_t)preset_idx;
        stage_apply_caps(m);
        return;
    }

    /* Cross-engine Patch Remain in Single mode: hand off active voices to unused Slot 1 as tail */
    if (patch_remain && slot_idx == 0 && m->mode == PERF_SINGLE &&
        s->eng != eng && slot_active_voices(s) > 0) {
        stage_slot_t *tail = &m->slot[1];
        *tail = *s;
        tail->is_remain_tail = 1;
        tail->muted = 0;
        if (tail->eng == ENG_ORGAN) organ_enter_patch_remain(&tail->u.organ);
        else if (tail->eng == ENG_FM) fm_enter_patch_remain(&tail->u.fm);
        else if (tail->eng == ENG_VA) va_enter_patch_remain(&tail->u.va);
        else if (tail->eng == ENG_EP) ep_enter_patch_remain(&tail->u.ep);
    }

    slot_init_eng(s, eng, preset_idx);
    if (eng == ENG_ORGAN) {
        organ_sustain(&s->u.organ, m->sustain_val);
        organ_bend(&s->u.organ, m->bend_q16);
    } else if (eng == ENG_FM) {
        fm_sustain(&s->u.fm, m->sustain_val);
        fm_bend(&s->u.fm, m->bend_q16);
    } else if (eng == ENG_VA) {
        va_sustain(&s->u.va, m->sustain_val);
        va_bend(&s->u.va, m->bend_q16);
        s->u.va.morph_val = m->morph_val;
    } else if (eng == ENG_EP) {
        ep_sustain(&s->u.ep, m->sustain_val);
        ep_bend(&s->u.ep, m->bend_q16);
        s->u.ep.morph_val = m->morph_val;
    }
    stage_apply_caps(m);
}

void stage_mix_set_volume(stage_mix_t *m, int slot_idx, uint8_t vol_0_127)
{
    if (slot_idx < 0 || slot_idx >= STAGE_NSLOTS)
        return;
    m->slot[slot_idx].volume = vol_0_127 > 127 ? 127 : vol_0_127;
}

void stage_mix_slot_note_on(stage_mix_t *m, int slot_idx, int key, int vel)
{
    stage_slot_t *s;
    int k;
    if (slot_idx < 0 || slot_idx >= STAGE_NSLOTS)
        return;
    s = &m->slot[slot_idx];
    if (s->muted || s->is_remain_tail)
        return;
    k = dsp_clamp(key + s->transpose, 0, 127);
    if (s->eng == ENG_ORGAN) organ_note_on(&s->u.organ, k, vel);
    else if (s->eng == ENG_FM) fm_note_on(&s->u.fm, k, vel);
    else if (s->eng == ENG_VA) va_note_on(&s->u.va, k, vel);
    else if (s->eng == ENG_EP) ep_note_on(&s->u.ep, k, vel);
}

void stage_mix_slot_note_off(stage_mix_t *m, int slot_idx, int key)
{
    stage_slot_t *s;
    int k;
    if (slot_idx < 0 || slot_idx >= STAGE_NSLOTS)
        return;
    s = &m->slot[slot_idx];
    k = dsp_clamp(key + s->transpose, 0, 127);
    if (s->eng == ENG_ORGAN) organ_note_off(&s->u.organ, k);
    else if (s->eng == ENG_FM) fm_note_off(&s->u.fm, k);
    else if (s->eng == ENG_VA) va_note_off(&s->u.va, k);
    else if (s->eng == ENG_EP) ep_note_off(&s->u.ep, k);
}

void stage_mix_note_on(stage_mix_t *m, int key, int vel)
{
    if (m->mode == PERF_SPLIT) {
        if (key < (int)m->split_note)
            stage_mix_slot_note_on(m, 1, key, vel);
        else
            stage_mix_slot_note_on(m, 0, key, vel);
    } else if (m->mode == PERF_LAYER) {
        stage_mix_slot_note_on(m, 0, key, vel);
        stage_mix_slot_note_on(m, 1, key, vel);
    } else {
        stage_mix_slot_note_on(m, 0, key, vel);
    }
}

void stage_mix_note_off(stage_mix_t *m, int key)
{
    /* Send note-off to both keyboard slots (and remain tail) so split/patch changes never leave stuck notes */
    stage_mix_slot_note_off(m, 0, key);
    stage_mix_slot_note_off(m, 1, key);
}

void stage_mix_sustain(stage_mix_t *m, int val_0_127)
{
    int i;
    m->sustain_val = (uint8_t)dsp_clamp(val_0_127, 0, 127);
    for (i = 0; i < STAGE_NSLOTS; i++) {
        stage_slot_t *s = &m->slot[i];
        if (s->eng == ENG_ORGAN) organ_sustain(&s->u.organ, m->sustain_val);
        else if (s->eng == ENG_FM) fm_sustain(&s->u.fm, m->sustain_val);
        else if (s->eng == ENG_VA) va_sustain(&s->u.va, m->sustain_val);
        else if (s->eng == ENG_EP) ep_sustain(&s->u.ep, m->sustain_val);
    }
}

void stage_mix_mod_wheel(stage_mix_t *m, int val_0_127)
{
    int i;
    int mv = dsp_clamp(val_0_127, 0, 127);
    m->morph_val = (uint8_t)mv;
    for (i = 0; i < STAGE_NSLOTS; i++) {
        if (m->slot[i].eng == ENG_ORGAN)
            organ_set_rotary_mod(&m->slot[i].u.organ, mv);
        else if (m->slot[i].eng == ENG_VA)
            m->slot[i].u.va.morph_val = (uint8_t)mv;
        else if (m->slot[i].eng == ENG_EP)
            m->slot[i].u.ep.morph_val = (uint8_t)mv;
    }
}

void stage_mix_bend(stage_mix_t *m, uint32_t ratio_q16)
{
    int i;
    m->bend_q16 = ratio_q16 ? ratio_q16 : 65536u;
    for (i = 0; i < STAGE_NSLOTS; i++) {
        stage_slot_t *s = &m->slot[i];
        if (s->eng == ENG_ORGAN) organ_bend(&s->u.organ, m->bend_q16);
        else if (s->eng == ENG_FM) fm_bend(&s->u.fm, m->bend_q16);
        else if (s->eng == ENG_VA) va_bend(&s->u.va, m->bend_q16);
        else if (s->eng == ENG_EP) ep_bend(&s->u.ep, m->bend_q16);
    }
}

void stage_mix_shed(stage_mix_t *m)
{
    /* Shed order: remain tail / Slot B first, then Slot C, then Slot A */
    static const int ORDER[STAGE_NSLOTS] = {1, 2, 0};
    int k;
    for (k = 0; k < STAGE_NSLOTS; k++) {
        stage_slot_t *s = &m->slot[ORDER[k]];
        if (slot_active_voices(s) > 0) {
            if (s->eng == ENG_ORGAN) organ_shed(&s->u.organ);
            else if (s->eng == ENG_FM) fm_shed(&s->u.fm);
            else if (s->eng == ENG_VA) va_shed(&s->u.va);
            else if (s->eng == ENG_EP) ep_shed(&s->u.ep);
            return;
        }
    }
}

void stage_mix_panic(stage_mix_t *m)
{
    int i;
    for (i = 0; i < STAGE_NSLOTS; i++) {
        stage_slot_t *s = &m->slot[i];
        if (s->eng == ENG_ORGAN) organ_panic(&s->u.organ);
        else if (s->eng == ENG_FM) fm_panic(&s->u.fm);
        else if (s->eng == ENG_VA) va_panic(&s->u.va);
        else if (s->eng == ENG_EP) ep_panic(&s->u.ep);
        s->is_remain_tail = 0;
    }
}

int stage_mix_active_voices(const stage_mix_t *m)
{
    int i, total = 0;
    for (i = 0; i < STAGE_NSLOTS; i++)
        total += slot_active_voices(&m->slot[i]);
    return total;
}

void stage_mix_render_block(stage_mix_t *m, int32_t *outL, int32_t *outR)
{
    int i;
    for (i = 0; i < STAGE_NSLOTS; i++) {
        stage_slot_t *s = &m->slot[i];
        int32_t g;
        if (s->muted || s->eng == ENG_NONE || s->eng == ENG_SAMPLER)
            continue;
        /* In PERF_LAYER, Mod Wheel smoothly swells Slot B volume up to +40% (Patch Morph!) */
        {
            int vol = (int)s->volume;
            if (i == 1 && m->mode == PERF_LAYER && !s->is_remain_tail && m->morph_val > 0)
                vol = dsp_clamp(vol + ((int)m->morph_val >> 2), 0, 127);
            g = (vol * 32767) / 127;
        }
        if (s->eng == ENG_ORGAN)
            organ_render_block(&s->u.organ, outL, outR, g);
        else if (s->eng == ENG_FM)
            fm_render_block(&s->u.fm, outL, outR, g);
        else if (s->eng == ENG_VA)
            va_render_block(&s->u.va, outL, outR, g);
        else if (s->eng == ENG_EP)
            ep_render_block(&s->u.ep, outL, outR, g);

        /* Auto-release Patch Remain tail slot once all its voices finish decaying */
        if (s->is_remain_tail && slot_active_voices(s) == 0) {
            s->eng = ENG_NONE;
            s->is_remain_tail = 0;
        }
    }
}
