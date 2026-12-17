/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — 16 Editable User Patches in FL_DATA + MIDI SysEx Protocol (Phase 5).
 *
 * Persisted in FL_DATA via plat_store_save(OBJ_USER_PATCHES, ...).
 * Total size: 16 * 128 B + 8 B header = 2,056 B (well within PLAT_STORE_MAX = 3,840 B).
 *
 * SysEx Protocol (F0 7D 37 <cmd> <slot> <payload...> F7):
 *   0x01 = PING / INFO       -> replies F0 7D 37 81 <ver_maj> <ver_min> <sd_ok> <ble_on> <active_eng> F7
 *   0x10 = PATCH_SET_LIVE    -> payload = 128-byte user_patch_t (7-bit packed) -> applies to active slot
 *   0x11 = PATCH_SAVE_USER   -> slot 0..15 + 128-byte user_patch_t -> saves to User Patch bank in FL_DATA
 *   0x12 = PATCH_GET_USER    -> slot 0..15 (or 0x7F = live) -> replies F0 7D 37 92 <slot> <128B packed> F7
 *   0x20 = DX7_VOICE_LOAD    -> slot (0x7F = live, 0..15 = save to User Patch) + 128B packed or 155B VCED
 *   0x30 = SETLIST_SET_SLOT  -> slot 0..15 + setlist_slot_t bytes -> saves Setlist slot to FL_DATA
 *   0x31 = SETLIST_GET_SLOT  -> slot 0..15 -> replies F0 7D 37 B1 <slot> <setlist_slot_t> F7
 *   0x40 = DRUM_PIECE_SET    -> piece 0..15 + 48B nibble-packed fmdrum_piece_t -> applies live & auditions
 *   0x41 = DRUMKIT_SAVE      -> flags (0=save current, 1=reset factory & save) -> persists OBJ_FM_DRUMKIT
 *   0x42 = DRUMKIT_GET       -> piece 0..15 -> replies F0 7D 37 C2 <piece> <48B nibble-packed fmdrum_piece_t> F7 */
#ifndef STAGE_USER_PATCHES_H
#define STAGE_USER_PATCHES_H

#include <stdint.h>
#include "../dsp/stage_mix.h"
#include "../dsp/stage_fx.h"
#include "../dsp/eng_fmdrum.h"
#include "stage_setlist.h"

#define UPATCH_MAGIC  0x3150554Du  /* "MUP1" */
#define UPATCH_NSLOTS 16u
#define SYSEX_MFR_ID  0x7Du        /* Educational/Custom SysEx ID */
#define SYSEX_DEV_ID  0x37u        /* SMK-37 Master Stage */

enum {
    SYX_CMD_PING            = 0x01u,
    SYX_CMD_PATCH_SET_LIVE  = 0x10u,
    SYX_CMD_PATCH_SAVE_USER = 0x11u,
    SYX_CMD_PATCH_GET_USER  = 0x12u,
    SYX_CMD_VA_EXT          = 0x13u, /* live update of OSC2, OSC3, XMod, DWGS, LFO, Spread, VPatch */
    SYX_CMD_DX7_VOICE_LOAD  = 0x20u,
    SYX_CMD_SETLIST_SET     = 0x30u,
    SYX_CMD_SETLIST_GET     = 0x31u,
    SYX_CMD_DRUM_PIECE_SET  = 0x40u,
    SYX_CMD_DRUMKIT_SAVE    = 0x41u,
    SYX_CMD_DRUMKIT_GET     = 0x42u,
};

typedef union {
    fm_patch_t     fm;     /* ~99 bytes */
    va_params_t    va;     /* 17 bytes */
    organ_params_t organ;  /* 16 bytes */
    uint8_t        raw[108];
} user_patch_body_u;

typedef struct {
    uint8_t           used;
    uint8_t           eng;       /* stage_eng_t (ENG_ORGAN / ENG_FM / ENG_VA) */
    uint8_t           cat;       /* stage_cat_t */
    uint8_t           reserved;
    char              name[12];  /* 11-char ASCII + NUL */
    user_patch_body_u body;      /* 108 bytes */
    stage_fx_params_t fx;        /* 24 bytes: Chorus, Delay, Reverb, Mod Insert, 4-Band EQ, Limiter -> 148 B total */
} user_patch_t;

typedef struct {
    uint32_t     magic;          /* UPATCH_MAGIC */
    uint32_t     version;        /* 1 */
    user_patch_t p[UPATCH_NSLOTS];
} stage_user_patches_t;

typedef void (*sysex_send_cb)(const uint8_t *frame, uint32_t len);
typedef void (*store_save_cb)(void);

void user_patches_defaults(stage_user_patches_t *up);
int  user_patches_valid(const stage_user_patches_t *up);
void user_patch_capture_slot(const stage_mix_t *mix, const stage_fx_t *fx, int slot_idx, const char *name, user_patch_t *dst);
void user_patch_apply_slot(stage_mix_t *mix, stage_fx_t *fx, int slot_idx, const user_patch_t *src, int patch_remain);

/* Handle incoming USB-MIDI SysEx frame (p = bytes between F0 and F7, n = length).
 * Returns 1 if handled by Master Stage protocol, 0 otherwise. */
int stage_sysex_handle(const uint8_t *p, uint32_t n,
                       stage_mix_t *mix, stage_fx_t *fx, fmdrum_state_t *drum,
                       stage_user_patches_t *up, stage_setlist_store_t *sl,
                       int sd_ready, sysex_send_cb send_fn,
                       store_save_cb save_up_fn, store_save_cb save_sl_fn, store_save_cb save_drum_fn);

#endif /* STAGE_USER_PATCHES_H */
