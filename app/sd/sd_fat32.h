/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Lean Read-Only FAT32 Filesystem (Phase 2).
 *
 * Supports 8.3 paths (e.g. "/BANKS/PIANO.MSB", "/DX7/ROM1A.SYX", "/STYLES/SAMBA.STY"),
 * MBR or superfloppy FAT32 volumes, and chunked reads with yield callback. */
#ifndef SD_FAT32_H
#define SD_FAT32_H

#include <stdint.h>

typedef struct {
    uint8_t  mounted;
    uint32_t spc;           /* sectors per cluster */
    uint32_t fat_lba;       /* first FAT sector */
    uint32_t data_lba;      /* cluster 2 sector */
    uint32_t root_cluster;  /* root directory first cluster */
    uint8_t  sec[512];      /* scratch sector buffer */
} sd_fat32_t;

typedef struct {
    uint32_t first_cluster;
    uint32_t size;
    uint8_t  is_dir;
} sd_file_t;

typedef void (*sd_yield_fn)(void);

/* Mount FAT32 volume via sd_spi. Returns 0 on success, < 0 on error. */
int sd_fat32_mount(sd_fat32_t *fs);

/* Resolve an 8.3 path like "/BANKS/PIANO.MSB" (case-insensitive). Returns 0 on success. */
int sd_fat32_open(sd_fat32_t *fs, const char *path, sd_file_t *out);

/* Read up to max_bytes from file into dst. Calls yield_fn every ~8 KiB if non-NULL.
 * Returns bytes read (>= 0) or < 0 on I/O error. */
int32_t sd_fat32_read(sd_fat32_t *fs, const sd_file_t *file, void *dst, uint32_t max_bytes, sd_yield_fn yield_fn);

#endif /* SD_FAT32_H */
