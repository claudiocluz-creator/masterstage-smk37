/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — On-Demand SD Bank Loader & .pool Sample Arena (Phase 2). */
#if defined(PLAT_HOST) || defined(SD_HOST_TEST)
#include <string.h>
#endif
#include "sd_loader.h"

#if defined(PLAT_HOST) || defined(SD_HOST_TEST)
#define SD_POOL_ATTR
#else
#define SD_POOL_ATTR __attribute__((section(".pool")))
#endif

static uint8_t sd_sample_arena[SD_ARENA_BYTES] SD_POOL_ATTR;

uint8_t *sd_loader_arena_ptr(void) { return sd_sample_arena; }

static void apply_layout(sd_loader_t *ld, sd_arena_layout_t layout)
{
    uint32_t i;
    ld->layout = layout;
    for (i = 0; i < SD_MAX_SLOTS; i++) {
        memset(&ld->slot[i], 0, sizeof(ld->slot[i]));
    }
    if (layout == SD_LAYOUT_SINGLE) {
        ld->slot[0].arena_off = 0u;
        ld->slot[0].arena_cap = SD_ARENA_BYTES;
    } else if (layout == SD_LAYOUT_DUAL) {
        ld->slot[0].arena_off = 0u;
        ld->slot[0].arena_cap = 104u * 1024u;
        ld->slot[1].arena_off = 104u * 1024u;
        ld->slot[1].arena_cap = 80u * 1024u;
    } else {
        ld->slot[0].arena_off = 0u;
        ld->slot[0].arena_cap = 88u * 1024u;
        ld->slot[1].arena_off = 88u * 1024u;
        ld->slot[1].arena_cap = 56u * 1024u;
        ld->slot[2].arena_off = 144u * 1024u;
        ld->slot[2].arena_cap = 40u * 1024u;
    }
}

int sd_loader_init(sd_loader_t *ld, const void *fallback_img, uint32_t fallback_size)
{
    if (!ld)
        return 0;
    memset(ld, 0, sizeof(*ld));
    ld->fallback_img = fallback_img;
    ld->fallback_size = fallback_size;
    apply_layout(ld, SD_LAYOUT_SINGLE);
    return sd_fat32_mount(&ld->fs) == 0 ? 1 : 0;
}

void sd_loader_set_layout(sd_loader_t *ld, sd_arena_layout_t layout)
{
    if (!ld)
        return;
    apply_layout(ld, layout);
}

static int open_fallback(sd_loader_t *ld, uint32_t slot_idx)
{
    sd_slot_t *s = &ld->slot[slot_idx];
    if (!ld->fallback_img || ld->fallback_size == 0u)
        return -1;
    if (ms_bank_open(&s->bank, ld->fallback_img, ld->fallback_size) != 0)
        return -2;
    s->src = SD_SRC_FLASH;
    s->bytes_used = s->bank.total_size;
    return 1;
}

int sd_loader_load_bank(sd_loader_t *ld, uint32_t slot_idx, const char *path, int allow_fallback, sd_yield_fn yield_fn)
{
    sd_slot_t *s;
    sd_file_t f;
    int32_t n;

    if (!ld || slot_idx >= SD_MAX_SLOTS)
        return -1;
    s = &ld->slot[slot_idx];
    s->src = SD_SRC_NONE;
    s->bytes_used = 0;

    if (ld->fs.mounted && path && s->arena_cap > 0u) {
        if (sd_fat32_open(&ld->fs, path, &f) == 0 && !f.is_dir && f.size > 0u && f.size <= s->arena_cap) {
            uint8_t *dst = sd_sample_arena + s->arena_off;
            n = sd_fat32_read(&ld->fs, &f, dst, s->arena_cap, yield_fn);
            if (n > 0 && ms_bank_open(&s->bank, dst, (uint32_t)n) == 0) {
                s->src = SD_SRC_SD_ARENA;
                s->bytes_used = (uint32_t)n;
                return 0;
            }
        }
    }

    if (allow_fallback)
        return open_fallback(ld, slot_idx);
    return -2;
}

int32_t sd_loader_load_raw(sd_loader_t *ld, const char *path, void *dst, uint32_t max_bytes, sd_yield_fn yield_fn)
{
    sd_file_t f;
    if (!ld || !ld->fs.mounted || !path || !dst || max_bytes == 0u)
        return -1;
    if (sd_fat32_open(&ld->fs, path, &f) != 0 || f.is_dir || f.size == 0u || f.size > max_bytes)
        return -2;
    return sd_fat32_read(&ld->fs, &f, dst, max_bytes, yield_fn);
}

const ms_bank *sd_loader_bank(const sd_loader_t *ld, uint32_t slot_idx)
{
    if (!ld || slot_idx >= SD_MAX_SLOTS || ld->slot[slot_idx].src == SD_SRC_NONE)
        return 0;
    return &ld->slot[slot_idx].bank;
}
