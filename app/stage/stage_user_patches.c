/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — 16 Editable User Patches in FL_DATA + MIDI SysEx Protocol (Phase 5). */
#if defined(PLAT_HOST) || defined(STAGE_HOST_TEST)
#include <string.h>
#endif
#include "stage_user_patches.h"

void user_patches_defaults(stage_user_patches_t *up)
{
    memset(up, 0, sizeof(*up));
    up->magic = UPATCH_MAGIC;
    up->version = 1u;
}

int user_patches_valid(const stage_user_patches_t *up)
{
    return up && up->magic == UPATCH_MAGIC && up->version == 1u;
}

void user_patch_capture_slot(const stage_mix_t *mix, const stage_fx_t *fx, int slot_idx, const char *name, user_patch_t *dst)
{
    const stage_slot_t *s;
    if (!mix || !dst || slot_idx < 0 || slot_idx >= STAGE_NSLOTS)
        return;
    s = &mix->slot[slot_idx];
    memset(dst, 0, sizeof(*dst));
    dst->used = 1u;
    dst->eng  = (uint8_t)s->eng;
    if (s->eng == ENG_FM) {
        const fm_state_t *fm = &s->u.fm;
        dst->cat = CAT_FM_EP;
        dst->body.fm.patch = fm->patch;
        dst->body.fm.x.cutoff = fm->cutoff;         dst->body.fm.x.reso = fm->reso;
        dst->body.fm.x.filt_type = fm->filt_type;   dst->body.fm.x.filt_env = fm->filt_env;
        dst->body.fm.x.filt_dec = fm->filt_dec;     dst->body.fm.x.key_track = fm->key_track;
        dst->body.fm.x.drive = fm->drive;           dst->body.fm.x.env_dec = fm->env_dec;
        dst->body.fm.x.detune_amt = fm->detune_amt; dst->body.fm.x.mod_ratio = fm->mod_ratio;
        dst->body.fm.x.dac_mode = fm->dac_mode;     dst->body.fm.x.analog_drift = fm->analog_drift;
        dst->body.fm.x.poly_mode = fm->poly_mode;   dst->body.fm.x.glide = fm->glide;
        dst->body.fm.x.valid = PATCH_EXTRA_VALID;
    } else if (s->eng == ENG_VA) {
        const va_state_t *va = &s->u.va;
        dst->cat = CAT_VA_SYNTH;
        dst->body.va.p = va->p;
        dst->body.va.x.osc2 = va->osc2;             dst->body.va.x.osc3 = va->osc3;
        dst->body.va.x.lfo_rate = va->lfo_rate;     dst->body.va.x.lfo_depth = va->lfo_depth;
        dst->body.va.x.poly_mod = va->poly_mod;     dst->body.va.x.stereo_spread = va->stereo_spread;
        dst->body.va.x.osc_xmod = va->osc_xmod;     dst->body.va.x.dwgs_idx = va->dwgs_idx;
        dst->body.va.x.lfo_wave = va->lfo_wave;     dst->body.va.x.osc1_level = va->osc1_level;
        memcpy(dst->body.va.x.vpatch, va->vpatch, sizeof(dst->body.va.x.vpatch));
        dst->body.va.x.filt_drive = va->filt_drive; dst->body.va.x.key_track = va->key_track;
        dst->body.va.x.filt_env_bip = va->filt_env_bip;
        dst->body.va.x.lfo_fade_time = va->lfo_fade_time; dst->body.va.x.lfo2_rate = va->lfo2_rate;
        dst->body.va.x.pitch_env_amt = va->pitch_env_amt; dst->body.va.x.analog_drift = va->analog_drift;
        dst->body.va.x.valid = PATCH_EXTRA_VALID;
    } else if (s->eng == ENG_ORGAN) {
        const organ_state_t *og = &s->u.organ;
        dst->cat = CAT_ORGAN;
        dst->body.organ.p = og->p;
        dst->body.organ.x.cv_mode = og->cv_mode;         dst->body.organ.x.rot_slow_dhz = og->rot_slow_dhz;
        dst->body.organ.x.rot_fast_dhz = og->rot_fast_dhz; dst->body.organ.x.pre_glue = og->pre_glue;
        dst->body.organ.x.grit_amt = og->grit_amt;       dst->body.organ.x.cab_tone = og->cab_tone;
        dst->body.organ.x.cab_body = og->cab_body;       dst->body.organ.x.tape_warm = og->tape_warm;
        dst->body.organ.x.rot_width = og->rot_width;     dst->body.organ.x.horn_bal = og->horn_bal;
        dst->body.organ.x.xt_leak = og->xt_leak;         dst->body.organ.x.od_type = og->od_type;
        dst->body.organ.x.od_bass = og->od_bass;         dst->body.organ.x.od_mid = og->od_mid;
        dst->body.organ.x.od_treb = og->od_treb;         dst->body.organ.x.perc_vol = og->perc_vol;
        dst->body.organ.x.glue_amt = og->glue_amt;       dst->body.organ.x.lim_amt = og->lim_amt;
        dst->body.organ.x.leslie_depth = og->leslie_depth; dst->body.organ.x.air_amt = og->air_amt;
        dst->body.organ.x.valid = PATCH_EXTRA_VALID;
    } else if (s->eng == ENG_EP) {
        const ep_state_t *ep = &s->u.ep;
        dst->cat = CAT_FM_EP;
        dst->body.ep.p = ep->p;
        dst->body.ep.x.amp_type = ep->amp_type;   dst->body.ep.x.tone = ep->tone;
        dst->body.ep.x.symmetry = ep->symmetry;   dst->body.ep.x.key_off = ep->key_off;
        dst->body.ep.x.tine_tone = ep->tine_tone; dst->body.ep.x.amp_drive = ep->amp_drive;
        dst->body.ep.x.atk_smp = ep->atk_smp;     dst->body.ep.x.atk_lvl = ep->atk_lvl;
        dst->body.ep.x.body_smp = ep->body_smp;   dst->body.ep.x.body_lvl = ep->body_lvl;
        dst->body.ep.x.phys_lvl = ep->phys_lvl;   dst->body.ep.x.atk_dec = ep->atk_dec;
        dst->body.ep.x.body_tone = ep->body_tone;
        dst->body.ep.x.valid = PATCH_EXTRA_VALID;
    } else {
        dst->cat = CAT_PIANO;
    }
    if (fx)
        dst->fx = fx->p;
    else
        stage_fx_defaults(&dst->fx);
    if (name) {
        int i;
        for (i = 0; i < 11 && name[i]; i++)
            dst->name[i] = name[i];
        dst->name[i] = '\0';
    }
}

void user_patch_apply_slot(stage_mix_t *mix, stage_fx_t *fx, int slot_idx, const user_patch_t *src, int patch_remain)
{
    stage_slot_t *s;
    if (!mix || !src || !src->used || slot_idx < 0 || slot_idx >= STAGE_NSLOTS)
        return;
    stage_mix_set_slot(mix, slot_idx, (stage_eng_t)src->eng, 0, patch_remain);
    s = &mix->slot[slot_idx];
    if (src->eng == ENG_FM) {
        fm_state_t *fm = &s->u.fm;
        fm->patch = src->body.fm.patch;
        if (src->body.fm.x.valid == PATCH_EXTRA_VALID) {
            const fm_extra_t *x = &src->body.fm.x;
            fm->cutoff = x->cutoff;         fm->reso = x->reso;
            fm->filt_type = x->filt_type;   fm->filt_env = x->filt_env;
            fm->filt_dec = x->filt_dec;     fm->key_track = x->key_track;
            fm->drive = x->drive;           fm->env_dec = x->env_dec;
            fm->detune_amt = x->detune_amt; fm->mod_ratio = x->mod_ratio;
            fm->dac_mode = x->dac_mode;     fm->analog_drift = x->analog_drift;
            fm->poly_mode = x->poly_mode;   fm->glide = x->glide;
        }
    } else if (src->eng == ENG_VA) {
        va_state_t *va = &s->u.va;
        va->p = src->body.va.p;
        if (src->body.va.x.valid == PATCH_EXTRA_VALID) {
            const va_extra_t *x = &src->body.va.x;
            va->osc2 = x->osc2;             va->osc3 = x->osc3;
            va->lfo_rate = x->lfo_rate;     va->lfo_depth = x->lfo_depth;
            va->poly_mod = x->poly_mod;     va->stereo_spread = x->stereo_spread;
            va->osc_xmod = x->osc_xmod;     va->dwgs_idx = x->dwgs_idx;
            va->lfo_wave = x->lfo_wave;     va->osc1_level = x->osc1_level;
            memcpy(va->vpatch, x->vpatch, sizeof(va->vpatch));
            va->filt_drive = x->filt_drive; va->key_track = x->key_track;
            va->filt_env_bip = x->filt_env_bip;
            va->lfo_fade_time = x->lfo_fade_time; va->lfo2_rate = x->lfo2_rate;
            va->pitch_env_amt = x->pitch_env_amt; va->analog_drift = x->analog_drift;
        }
    } else if (src->eng == ENG_ORGAN) {
        organ_state_t *og = &s->u.organ;
        og->p = src->body.organ.p;
        if (src->body.organ.x.valid == PATCH_EXTRA_VALID) {
            const organ_extra_t *x = &src->body.organ.x;
            og->cv_mode = x->cv_mode;             og->rot_slow_dhz = x->rot_slow_dhz;
            og->rot_fast_dhz = x->rot_fast_dhz;   og->pre_glue = x->pre_glue;
            og->grit_amt = x->grit_amt;           og->cab_tone = x->cab_tone;
            og->cab_body = x->cab_body;           og->tape_warm = x->tape_warm;
            og->rot_width = x->rot_width;         og->horn_bal = x->horn_bal;
            og->xt_leak = x->xt_leak;             og->od_type = x->od_type;
            og->od_bass = x->od_bass;             og->od_mid = x->od_mid;
            og->od_treb = x->od_treb;             og->perc_vol = x->perc_vol;
            og->glue_amt = x->glue_amt;           og->lim_amt = x->lim_amt;
            og->leslie_depth = x->leslie_depth;   og->air_amt = x->air_amt;
        }
    } else if (src->eng == ENG_EP) {
        ep_state_t *ep = &s->u.ep;
        ep->p = src->body.ep.p;
        if (src->body.ep.x.valid == PATCH_EXTRA_VALID) {
            const ep_extra_t *x = &src->body.ep.x;
            ep->amp_type = x->amp_type;     ep->tone = x->tone;
            ep->symmetry = x->symmetry;     ep->key_off = x->key_off;
            ep->tine_tone = x->tine_tone;   ep->amp_drive = x->amp_drive;
            ep->atk_smp = x->atk_smp;       ep->atk_lvl = x->atk_lvl;
            ep->body_smp = x->body_smp;     ep->body_lvl = x->body_lvl;
            ep->phys_lvl = x->phys_lvl;     ep->atk_dec = x->atk_dec;
            ep->body_tone = x->body_tone;
        }
    }
    if (fx)
        stage_fx_set_params(fx, &src->fx);
}

/* 7-bit nibble packing so raw 8-bit structs travel cleanly inside MIDI SysEx (0x00..0x7F bytes only). */
static uint32_t pack_nibbles(const uint8_t *src, uint32_t n, uint8_t *dst)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        dst[2u * i]      = (uint8_t)(src[i] & 0x0Fu);
        dst[2u * i + 1u] = (uint8_t)((src[i] >> 4) & 0x0Fu);
    }
    return 2u * n;
}

static void unpack_nibbles(const uint8_t *src, uint32_t n_bytes, uint8_t *dst)
{
    uint32_t i;
    for (i = 0; i < n_bytes; i++) {
        dst[i] = (uint8_t)((src[2u * i] & 0x0Fu) | ((src[2u * i + 1u] & 0x0Fu) << 4));
    }
}

int stage_sysex_handle(const uint8_t *p, uint32_t n,
                       stage_mix_t *mix, stage_fx_t *fx, fmdrum_state_t *drum,
                       stage_user_patches_t *up, stage_setlist_store_t *sl,
                       int sd_ready, sysex_send_cb send_fn,
                       store_save_cb save_up_fn, store_save_cb save_sl_fn, store_save_cb save_drum_fn)
{
    uint8_t resp[344];   /* GET_USER's 6 + 2*sizeof(user_patch_t) nibble-packed reply is the largest: 342 B */
    uint8_t cmd;

    if (!p || n < 3u || !mix || !up || !sl)
        return 0;

    /* Accept native Yamaha DX7 single voice SysEx directly (43 00 00 01 1B <155 bytes> <chk>) */
    if (p[0] == 0x43u && p[2] == 0x00u && n >= 160u) {
        stage_mix_set_slot(mix, 0, ENG_FM, 0, 1);
        if (fm_load_syx_voice(&mix->slot[0].u.fm, p + 5u, 155u) == 0)
            return 1;
        return 0;
    }

    /* Master Stage custom SysEx: 7D 37 <cmd> ... */
    if (p[0] != SYSEX_MFR_ID || p[1] != SYSEX_DEV_ID)
        return 0;
    cmd = p[2];

    if (cmd == SYX_CMD_PING) {
        if (send_fn) {
            static const char FW_NAME[13] = "Master Stage";
            uint32_t k;
            resp[0] = 0xF0u; resp[1] = SYSEX_MFR_ID; resp[2] = SYSEX_DEV_ID; resp[3] = 0x81u;
            resp[4] = 1u; resp[5] = 5u; /* Master Stage v1.5 */
            resp[6] = sd_ready ? 1u : 0u;
            resp[7] = sl->ble_enabled ? 1u : 0u;
            resp[8] = (uint8_t)mix->slot[0].eng;
            for (k = 0; k < 12u; k++)
                resp[9u + k] = (uint8_t)FW_NAME[k];
            resp[21] = 0xF7u;
            send_fn(resp, 22u);
        }
        return 1;
    }

    if (cmd == SYX_CMD_PATCH_SET_LIVE || cmd == SYX_CMD_PATCH_SAVE_USER) {
        uint32_t need = 4u + 2u * (uint32_t)sizeof(user_patch_t);
        user_patch_t tmp;
        uint8_t slot;
        if (n < need)
            return 1;
        slot = p[3];
        unpack_nibbles(p + 4u, (uint32_t)sizeof(user_patch_t), (uint8_t *)&tmp);
        tmp.used = 1u;
        tmp.name[11] = '\0';
        if (cmd == SYX_CMD_PATCH_SET_LIVE) {
            user_patch_apply_slot(mix, fx, slot < STAGE_NSLOTS ? (int)slot : 0, &tmp, 1);
            if (send_fn) {
                resp[0] = 0xF0u; resp[1] = SYSEX_MFR_ID; resp[2] = SYSEX_DEV_ID; resp[3] = 0x90u;
                resp[4] = slot < STAGE_NSLOTS ? slot : 0u;
                resp[5] = tmp.eng & 0x7Fu;
                resp[6] = 0xF7u;
                send_fn(resp, 7u);
            }
        } else if (slot < UPATCH_NSLOTS) {
            up->p[slot] = tmp;
            if (save_up_fn) save_up_fn();
            if (send_fn) {
                resp[0] = 0xF0u; resp[1] = SYSEX_MFR_ID; resp[2] = SYSEX_DEV_ID; resp[3] = 0x91u;
                resp[4] = slot;
                resp[5] = 0xF7u;
                send_fn(resp, 6u);
            }
        }
        return 1;
    }

    if (cmd == SYX_CMD_VA_EXT && n >= 4u + 32u) {
        uint8_t slot = p[3] < STAGE_NSLOTS ? p[3] : 0u;
        uint8_t buf[17];
        uint32_t nb = n >= 4u + 34u ? 17u : 16u;
        unpack_nibbles(p + 4u, nb, buf);
        if (mix->slot[slot].eng == ENG_VA) {
            va_state_t *vs = &mix->slot[slot].u.va;
            vs->lfo_rate      = buf[0] > 100u ? 100u : buf[0];
            vs->lfo_depth     = buf[1] > 100u ? 100u : buf[1];
            vs->poly_mod      = buf[2] > 100u ? 100u : buf[2];
            vs->stereo_spread = buf[3] > 100u ? 100u : buf[3];
            vs->osc_xmod      = buf[4] < 3u ? buf[4] : 0u;
            vs->dwgs_idx      = buf[5] & 7u;
            vs->lfo_wave      = buf[6] < 3u ? buf[6] : 0u;
            vs->vpatch[2].amt = (int8_t)buf[7];
            vs->osc2.wave     = buf[8] & 3u;
            vs->osc2.semi     = (int8_t)buf[9];
            vs->osc2.detune   = buf[10] > 100u ? 100u : buf[10];
            vs->osc2.level    = buf[11] > 100u ? 100u : buf[11];
            vs->osc3.wave     = buf[12] & 3u;
            vs->osc3.semi     = (int8_t)buf[13];
            vs->osc3.detune   = buf[14] > 100u ? 100u : buf[14];
            vs->osc3.level    = buf[15] > 100u ? 100u : buf[15];
            if (nb >= 17u)
                vs->osc1_level = buf[16] > 100u ? 100u : buf[16];
        }
        return 1;
    }

    if (cmd == SYX_CMD_PATCH_GET_USER && n >= 4u) {
        uint8_t slot = p[3];
        user_patch_t tmp;
        uint32_t len;
        if (slot == 0x7Fu) {
            user_patch_capture_slot(mix, fx, 0, "LIVE PATCH", &tmp);
        } else if (slot < UPATCH_NSLOTS) {
            tmp = up->p[slot];
        } else {
            return 1;
        }
        if (send_fn) {
            resp[0] = 0xF0u; resp[1] = SYSEX_MFR_ID; resp[2] = SYSEX_DEV_ID; resp[3] = 0x92u;
            resp[4] = slot;
            len = pack_nibbles((const uint8_t *)&tmp, (uint32_t)sizeof(user_patch_t), resp + 5u);
            resp[5u + len] = 0xF7u;
            send_fn(resp, 6u + len);
        }
        return 1;
    }

    if (cmd == SYX_CMD_DX7_VOICE_LOAD && n >= 4u + 128u) {
        uint8_t slot = p[3];
        uint32_t vlen = n - 4u;
        if (vlen >= 155u) vlen = 155u;
        else vlen = 128u;
        stage_mix_set_slot(mix, 0, ENG_FM, 0, 1);
        if (fm_load_syx_voice(&mix->slot[0].u.fm, p + 4u, vlen) == 0) {
            if (slot < UPATCH_NSLOTS) {
                user_patch_capture_slot(mix, fx, 0, mix->slot[0].u.fm.patch.name, &up->p[slot]);
                if (save_up_fn) save_up_fn();
            }
            if (send_fn) {
                resp[0] = 0xF0u; resp[1] = SYSEX_MFR_ID; resp[2] = SYSEX_DEV_ID; resp[3] = 0xA0u;
                resp[4] = slot & 0x7Fu;
                resp[5] = 0xF7u;
                send_fn(resp, 6u);
            }
        }
        return 1;
    }

    if (cmd == SYX_CMD_SETLIST_SET && n >= 4u + 2u * (uint32_t)sizeof(setlist_slot_t)) {
        uint8_t slot = p[3];
        if (slot < SETLIST_NSLOTS) {
            setlist_slot_t tmp;
            unpack_nibbles(p + 4u, (uint32_t)sizeof(setlist_slot_t), (uint8_t *)&tmp);
            tmp.name[11] = '\0';
            stage_setlist_save_slot(sl, slot, &tmp);
            if (save_sl_fn) save_sl_fn();
        }
        return 1;
    }

    if (cmd == SYX_CMD_SETLIST_GET && n >= 4u) {
        uint8_t slot = p[3];
        if (slot < SETLIST_NSLOTS && send_fn) {
            uint32_t len;
            resp[0] = 0xF0u; resp[1] = SYSEX_MFR_ID; resp[2] = SYSEX_DEV_ID; resp[3] = 0xB1u;
            resp[4] = slot;
            len = pack_nibbles((const uint8_t *)&sl->slot[slot], (uint32_t)sizeof(setlist_slot_t), resp + 5u);
            resp[5u + len] = 0xF7u;
            send_fn(resp, 6u + len);
        }
        return 1;
    }

    if (cmd == SYX_CMD_DRUM_PIECE_SET && drum && n >= 4u + 2u * (uint32_t)sizeof(fmdrum_piece_t)) {
        uint8_t piece = p[3];
        if (piece < FMDRUM_NPIECES) {
            fmdrum_piece_t tmp;
            unpack_nibbles(p + 4u, (uint32_t)sizeof(fmdrum_piece_t), (uint8_t *)&tmp);
            if (tmp.pitch > 127u) tmp.pitch = 127u;
            if (tmp.sweep > 100u) tmp.sweep = 100u;
            if (tmp.decay > 100u) tmp.decay = 100u;
            if (tmp.mod_index > 100u) tmp.mod_index = 100u;
            if (tmp.noise_fb > 100u) tmp.noise_fb = 100u;
            if (tmp.volume > 127u) tmp.volume = 127u;
            if (tmp.ratio_num < 1u) tmp.ratio_num = 1u;
            if (tmp.ratio_den < 1u) tmp.ratio_den = 1u;
            if (tmp.tone_mode > FMDRUM_MODE_METALLIC) tmp.tone_mode = FMDRUM_MODE_TONE;
            tmp.name[11] = '\0';
            drum->kit.p[piece] = tmp;
            drum->last_piece = piece;
            fmdrum_trigger_piece(drum, (int)piece, 110);
            if (send_fn) {
                resp[0] = 0xF0u; resp[1] = SYSEX_MFR_ID; resp[2] = SYSEX_DEV_ID; resp[3] = 0xC0u;
                resp[4] = piece;
                resp[5] = 0xF7u;
                send_fn(resp, 6u);
            }
        }
        return 1;
    }

    if (cmd == SYX_CMD_DRUMKIT_SAVE && drum) {
        uint8_t flags = (n >= 4u) ? p[3] : 0u;
        if (flags == 1u)
            fmdrum_factory_kit(&drum->kit);
        else if (flags == 2u)
            drum->use_pcm_sd = 0u;
        else if (flags == 3u)
            drum->use_pcm_sd = 1u;
        if (save_drum_fn) save_drum_fn();
        if (send_fn) {
            resp[0] = 0xF0u; resp[1] = SYSEX_MFR_ID; resp[2] = SYSEX_DEV_ID; resp[3] = 0xC1u;
            resp[4] = flags & 0x7Fu;
            resp[5] = 0xF7u;
            send_fn(resp, 6u);
        }
        return 1;
    }

    if (cmd == SYX_CMD_DRUMKIT_GET && drum && n >= 4u) {
        uint8_t piece = p[3];
        if (piece < FMDRUM_NPIECES && send_fn) {
            uint32_t len;
            resp[0] = 0xF0u; resp[1] = SYSEX_MFR_ID; resp[2] = SYSEX_DEV_ID; resp[3] = 0xC2u;
            resp[4] = piece;
            len = pack_nibbles((const uint8_t *)&drum->kit.p[piece], (uint32_t)sizeof(fmdrum_piece_t), resp + 5u);
            resp[5u + len] = 0xF7u;
            send_fn(resp, 6u + len);
        }
        return 1;
    }

    return 1;
}
