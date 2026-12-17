/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — On-Demand SD Bank Loader & .pool Sample Arena (Phase 2).
 *
 * Manages the 256 KiB sd_sample_arena in .pool RAM, partitions it dynamically across active
 * sampler slots (Single / Layer-Split / Arranger), and falls back seamlessly to a Flash XIP
 * emergency bank when no MicroSD card is present. */
#ifndef SD_LOADER_H
#define SD_LOADER_H

#include <stdint.h>
#include "../dsp/ms_bank.h"
#include "sd_fat32.h"

#define SD_ARENA_BYTES (184u * 1024u)   /* 188,416 B in .pool (keeps >12 KiB headroom with BLE + 4 FX + EQ + Limiter) */
#define SD_MAX_SLOTS   3u               /* Slot A (Main), Slot B (Layer/Split), Slot C (Accomp/Drums) */

typedef enum {
    SD_LAYOUT_SINGLE   = 0,  /* Slot 0: 184 KiB */
    SD_LAYOUT_DUAL     = 1,  /* Slot 0: 104 KiB, Slot 1: 80 KiB */
    SD_LAYOUT_ARRANGER = 2,  /* Slot 0: 88 KiB, Slot 1: 56 KiB (Drums), Slot 2: 40 KiB (Bass/Comp) */
} sd_arena_layout_t;

typedef enum {
    SD_SRC_NONE     = 0,
    SD_SRC_FLASH    = 1,
    SD_SRC_SD_ARENA = 2,
} sd_bank_src_t;

typedef struct {
    sd_bank_src_t src;
    ms_bank       bank;
    uint32_t      arena_off;
    uint32_t      arena_cap;
    uint32_t      bytes_used;
} sd_slot_t;

typedef struct {
    sd_fat32_t        fs;
    sd_arena_layout_t layout;
    sd_slot_t         slot[SD_MAX_SLOTS];
    const void       *fallback_img;
    uint32_t          fallback_size;
} sd_loader_t;

/* Initialize loader, register emergency Flash fallback bank, and probe MicroSD.
 * Returns 1 if SD mounted, 0 if running in Flash fallback mode. */
int sd_loader_init(sd_loader_t *ld, const void *fallback_img, uint32_t fallback_size);

/* Reconfigure arena partitioning across slots (clears SD-backed slots). */
void sd_loader_set_layout(sd_loader_t *ld, sd_arena_layout_t layout);

/* Load a bank (.MSB / .BNK) from MicroSD into slot_idx (0..2).
 * If SD is absent or file fails, optionally falls back to Flash emergency bank on slot 0.
 * Returns 0 on success (SD loaded), 1 if fell back to Flash, < 0 on hard error. */
int sd_loader_load_bank(sd_loader_t *ld, uint32_t slot_idx, const char *path, int allow_fallback, sd_yield_fn yield_fn);

/* Load raw file (e.g. DX7 .SYX 4104 B or Arranger .STY) into caller buffer. Returns bytes read or < 0. */
int32_t sd_loader_load_raw(sd_loader_t *ld, const char *path, void *dst, uint32_t max_bytes, sd_yield_fn yield_fn);

/* Access validated bank for slot_idx (returns NULL if slot empty). */
const ms_bank *sd_loader_bank(const sd_loader_t *ld, uint32_t slot_idx);

/* Direct pointer to the 256 KiB .pool arena (for diagnostics/tests). */
uint8_t *sd_loader_arena_ptr(void);

#endif /* SD_LOADER_H */
