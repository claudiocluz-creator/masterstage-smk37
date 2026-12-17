/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — 16-Pad Setlist/Favorites, Category RGB Colors, Global Brightness & BLE Toggle (Phase 4).
 *
 * Persisted safely in FL_DATA (0x9D000..0xAEFFF) via plat_store_save(OBJ_SETLIST, ...). */
#ifndef STAGE_SETLIST_H
#define STAGE_SETLIST_H

#include <stdint.h>
#include "../dsp/stage_mix.h"

#define SETLIST_MAGIC   0x314C534Du  /* "MSL1" */
#define SETLIST_NSLOTS  16u

typedef enum {
    PAD_MODE_SETLIST  = 0,  /* 16 Favorites / Performances with category RGB colors */
    PAD_MODE_ARRANGER = 1,  /* Top row: Chord Pads (MAJ..LOCK); Bottom row: Var A..D, Fill, Intro, Sync, Start */
    PAD_MODE_DRUMS    = 2,  /* 16 direct drum/percussion triggers (e.g. Samba kit) */
    PAD_MODE_SEQ      = 3,  /* Phrase sequencer step/track control */
    PAD_NMODES        = 4
} stage_pad_mode_t;

typedef enum {
    CAT_EMPTY    = 0,
    CAT_PIANO    = 1,  /* Gold */
    CAT_ORGAN    = 2,  /* Red-Orange */
    CAT_FM_EP    = 3,  /* Cyan */
    CAT_VA_SYNTH = 4,  /* Purple */
    CAT_BRASS    = 5,  /* Emerald Green */
    CAT_DRUMS    = 6,  /* Amber */
    CAT_SPLIT    = 7,  /* Ice Blue */
    CAT_N        = 8
} stage_cat_t;

typedef struct {
    uint8_t used;
    uint8_t cat;            /* stage_cat_t */
    uint8_t perf_mode;      /* stage_perf_mode_t */
    uint8_t split_note;     /* 24..96 */
    uint8_t eng_a;          /* stage_eng_t */
    uint8_t preset_a;
    uint8_t vol_a;
    uint8_t eng_b;          /* stage_eng_t */
    uint8_t preset_b;
    uint8_t vol_b;
    int8_t  local_override; /* -1 inherit, 0 off, 1 on */
    uint8_t sd_bank_idx;    /* index in /BANKS or /DX7 */
    char    name[12];       /* 11-char ASCII + NUL */
} setlist_slot_t;

typedef struct {
    uint32_t       magic;          /* SETLIST_MAGIC */
    uint8_t        led_brightness; /* 25..100 % */
    uint8_t        ble_enabled;    /* 0 = off (saves battery/RAM), 1 = on */
    uint8_t        pad_mode;       /* stage_pad_mode_t */
    uint8_t        active_slot;    /* 0..15 */
    setlist_slot_t slot[SETLIST_NSLOTS];
} stage_setlist_store_t;

void stage_setlist_defaults(stage_setlist_store_t *st);
int  stage_setlist_valid(const stage_setlist_store_t *st);
void stage_setlist_set_brightness(stage_setlist_store_t *st, uint8_t pct_25_100);
void stage_setlist_set_ble(stage_setlist_store_t *st, int on);
void stage_setlist_save_slot(stage_setlist_store_t *st, uint8_t idx, const setlist_slot_t *src);
/* Compute RGB888 LED color for pad_idx (0..15) based on pad_mode, category, selected state & global brightness. */
void stage_setlist_pad_rgb(const stage_setlist_store_t *st, int pad_idx, int selected,
                           uint8_t *r, uint8_t *g, uint8_t *b);

#endif /* STAGE_SETLIST_H */
