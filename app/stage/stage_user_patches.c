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
        dst->cat = CAT_FM_EP;
        dst->body.fm = s->u.fm.patch;
    } else if (s->eng == ENG_VA) {
        uint8_t *ex = dst->body.raw + 20u;
        dst->cat = CAT_VA_SYNTH;
        dst->body.va = s->u.va.p;
        ex[0]  = s->u.va.osc2.wave;  ex[1] = (uint8_t)s->u.va.osc2.semi;
        ex[2]  = s->u.va.osc2.detune;ex[3] = s->u.va.osc2.level;
        ex[4]  = s->u.va.osc3.wave;  ex[5] = (uint8_t)s->u.va.osc3.semi;
        ex[6]  = s->u.va.osc3.detune;ex[7] = s->u.va.osc3.level;
        ex[8]  = s->u.va.lfo_rate;   ex[9] = s->u.va.lfo_depth;
        ex[10] = s->u.va.poly_mod;   ex[11] = s->u.va.stereo_spread;
        ex[12] = s->u.va.osc_xmod;   ex[13] = s->u.va.dwgs_idx;
        ex[14] = s->u.va.lfo_wave;   ex[15] = s->u.va.osc1_level;
        ex[16] = (uint8_t)s->u.va.vpatch[2].amt;
        ex[17] = 0x5Au; /* VA extended params present */
    } else if (s->eng == ENG_ORGAN) {
        dst->cat = CAT_ORGAN;
        dst->body.organ = s->u.organ.p;
    } else if (s->eng == ENG_EP) {
        dst->cat = CAT_FM_EP;
        memcpy(dst->body.raw, &s->u.ep.p, sizeof(ep_params_t));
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
        s->u.fm.patch = src->body.fm;
    } else if (src->eng == ENG_VA) {
        const uint8_t *ex = src->body.raw + 20u;
        s->u.va.p = src->body.va;
        if (ex[17] == 0x5Au) {
            s->u.va.osc2.wave   = ex[0]; s->u.va.osc2.semi   = (int8_t)ex[1];
            s->u.va.osc2.detune = ex[2]; s->u.va.osc2.level  = ex[3];
            s->u.va.osc3.wave   = ex[4]; s->u.va.osc3.semi   = (int8_t)ex[5];
            s->u.va.osc3.detune = ex[6]; s->u.va.osc3.level  = ex[7];
            s->u.va.lfo_rate      = ex[8];  s->u.va.lfo_depth     = ex[9];
            s->u.va.poly_mod      = ex[10]; s->u.va.stereo_spread = ex[11];
            s->u.va.osc_xmod      = ex[12]; s->u.va.dwgs_idx      = ex[13];
            s->u.va.lfo_wave      = ex[14]; s->u.va.osc1_level    = ex[15];
            s->u.va.vpatch[2].amt = (int8_t)ex[16];
        }
    } else if (src->eng == ENG_ORGAN) {
        s->u.organ.p = src->body.organ;
    } else if (src->eng == ENG_EP) {
        memcpy(&s->u.ep.p, src->body.raw, sizeof(ep_params_t));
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
    uint8_t resp[320];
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
