/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — 16 Editable User Patches in FL_DATA + MIDI SysEx Protocol (Phase 5).
 *
 * Persisted in FL_DATA via plat_store_save(OBJ_USER_PATCHES, ...).
 * Total size: 16 * sizeof(user_patch_t) + 8 B header = 16 * 168 B + 8 B = 2,696 B
 * (well within PLAT_STORE_MAX = 3,840 B).
 *
 * SysEx Protocol (F0 7D 37 <cmd> <slot> <payload...> F7):
 *   0x01 = PING / INFO       -> replies F0 7D 37 81 <ver_maj> <ver_min> <sd_ok> <ble_on> <active_eng> F7
 *   0x10 = PATCH_SET_LIVE    -> payload = sizeof(user_patch_t)-byte body (7-bit packed) -> applies live
 *   0x11 = PATCH_SAVE_USER   -> slot 0..15 + sizeof(user_patch_t)-byte body -> saves to FL_DATA
 *   0x12 = PATCH_GET_USER    -> slot 0..15 (or 0x7F = live) -> replies F0 7D 37 92 <slot> <packed body> F7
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

/* Each engine grew "character" controls straight on its *_state_t (PARA screens reach them directly),
 * outside the small *_params_t a patch used to capture. Patches silently lost them on recall. Each of
 * these *_extra_t mirrors the missing fields 1:1, with a trailing `valid` marker: an older patch has
 * zeroes here (pre-dates this struct), and 0 != PATCH_EXTRA_VALID, so apply_slot leaves the engine's
 * own preset/init default in place for that whole block instead of slamming in zeroes (e.g. OFF Leslie,
 * silent percussion) that nobody ever actually chose. Mod-wheel-driven live state (organ rot_mod, VA/EP
 * morph_val) is intentionally left out, same as sustain/bend/voice arrays: it is performance state, not
 * a saved patch parameter. */
#define PATCH_EXTRA_VALID 0xA5u

typedef struct {
    uint8_t cv_mode, rot_slow_dhz, rot_fast_dhz, pre_glue, grit_amt, cab_tone, cab_body,
            tape_warm, rot_width, horn_bal, xt_leak, od_type, od_bass, od_mid, od_treb,
            perc_vol, glue_amt, lim_amt, leslie_depth, air_amt;
    uint8_t valid;
} organ_extra_t;                 /* 21 B */

typedef struct {
    organ_params_t p;            /* 17 B */
    organ_extra_t  x;            /* 21 B */
} organ_patch_full_t;            /* 38 B */

typedef struct {
    va_osc_t    osc2, osc3;                                  /* 4 + 4 */
    uint8_t     lfo_rate, lfo_depth, poly_mod, stereo_spread; /* 4 */
    uint8_t     osc_xmod, dwgs_idx, lfo_wave, osc1_level;     /* 4 */
    va_vpatch_t vpatch[VA_NVPATCH];                           /* 4 * 3 */
    uint8_t     filt_drive, key_track;
    int8_t      filt_env_bip;
    uint8_t     lfo_fade_time, lfo2_rate;
    int8_t      pitch_env_amt;
    uint8_t     analog_drift;
    uint8_t     valid;
} va_extra_t;                    /* 36 B */

typedef struct {
    va_params_t p;                /* 18 B */
    va_extra_t  x;                /* 36 B */
} va_patch_full_t;                /* 54 B */

typedef struct {
    uint8_t cutoff, reso, filt_type;
    int8_t  filt_env;
    uint8_t filt_dec, key_track, drive, env_dec, detune_amt;
    int8_t  mod_ratio;
    uint8_t dac_mode, analog_drift, poly_mode, glide;
    uint8_t valid;
} fm_extra_t;                     /* 15 B */

typedef struct {
    fm_patch_t patch;             /* 106 B */
    fm_extra_t x;                 /* 15 B */
} fm_patch_full_t;                /* 121 B */

typedef struct {
    uint8_t amp_type, tone, symmetry, key_off, tine_tone, amp_drive;
    uint8_t atk_smp, atk_lvl, body_smp, body_lvl, phys_lvl, atk_dec, body_tone;
    uint8_t valid;
} ep_extra_t;                     /* 14 B */

typedef struct {
    ep_params_t p;                 /* 8 B */
    ep_extra_t  x;                 /* 14 B */
} ep_patch_full_t;                 /* 22 B */

typedef union {
    fm_patch_full_t    fm;     /* 121 B (the largest member: sets raw[]'s size below) */
    va_patch_full_t    va;     /* 54 B */
    organ_patch_full_t organ;  /* 38 B */
    ep_patch_full_t    ep;     /* 22 B */
    uint8_t             raw[128];
} user_patch_body_u;

typedef struct {
    uint8_t           used;
    uint8_t           eng;       /* stage_eng_t (ENG_ORGAN / ENG_FM / ENG_VA) */
    uint8_t           cat;       /* stage_cat_t */
    uint8_t           reserved;
    char              name[12];  /* 11-char ASCII + NUL */
    user_patch_body_u body;      /* 128 bytes */
    stage_fx_params_t fx;        /* 24 bytes: Chorus, Delay, Reverb, Mod Insert, 4-Band EQ, Limiter -> 168 B total */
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
