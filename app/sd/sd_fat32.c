/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Lean Read-Only FAT32 Filesystem (Phase 2). */
#if defined(PLAT_HOST) || defined(SD_HOST_TEST)
#include <string.h>
#endif
#include "sd_fat32.h"
#include "sd_spi.h"

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int cluster_valid(uint32_t c)
{
    return c >= 2u && c < 0x0FFFFFF8u;
}

static uint32_t next_cluster(sd_fat32_t *fs, uint32_t c)
{
    uint32_t fat_sec = fs->fat_lba + (c >> 7);
    uint32_t off = (c & 127u) << 2;
    if (sd_spi_read_sector(fat_sec, fs->sec) != SD_OK)
        return 0;
    return rd32(fs->sec + off) & 0x0FFFFFFFu;
}

static char upcase(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

/* Format a path component (up to '/' or NUL) into 11-byte FAT 8.3 uppercase name. */
static int to_83(const char *seg, uint32_t len, uint8_t out[11])
{
    uint32_t i = 0, j = 0;
    memset(out, ' ', 11);
    if (len == 0)
        return -1;
    while (i < len && seg[i] != '.') {
        if (j < 8)
            out[j++] = (uint8_t)upcase(seg[i]);
        i++;
    }
    if (i < len && seg[i] == '.') {
        i++;
        j = 8;
        while (i < len) {
            if (j < 11)
                out[j++] = (uint8_t)upcase(seg[i]);
            i++;
        }
    }
    return 0;
}

static int find_in_dir(sd_fat32_t *fs, uint32_t dir_cluster, const uint8_t name83[11], sd_file_t *out)
{
    uint32_t c = dir_cluster;
    while (cluster_valid(c)) {
        uint32_t s;
        for (s = 0; s < fs->spc; s++) {
            uint32_t lba = fs->data_lba + (c - 2u) * fs->spc + s;
            uint32_t off;
            if (sd_spi_read_sector(lba, fs->sec) != SD_OK)
                return -2;
            for (off = 0; off < 512u; off += 32u) {
                const uint8_t *e = fs->sec + off;
                if (e[0] == 0x00u)
                    return -1;
                if (e[0] == 0xE5u || (e[11] & 0x08u)) /* deleted or volume label/LFN */
                    continue;
                if (memcmp(e, name83, 11) == 0) {
                    out->first_cluster = (uint32_t)rd16(e + 26) | ((uint32_t)rd16(e + 20) << 16);
                    out->size = rd32(e + 28);
                    out->is_dir = (e[11] & 0x10u) ? 1u : 0u;
                    return 0;
                }
            }
        }
        c = next_cluster(fs, c);
    }
    return -1;
}

int sd_fat32_mount(sd_fat32_t *fs)
{
    uint32_t base = 0;
    if (!fs)
        return -1;
    memset(fs, 0, sizeof(*fs));
    if (sd_spi_init() != SD_OK)
        return -2;
    if (sd_spi_read_sector(0u, fs->sec) != SD_OK)
        return -3;
    if (rd16(fs->sec + 510) != 0xAA55u)
        return -4;
    if (rd16(fs->sec + 11) != 512u) {
        /* MBR partition 0 */
        base = rd32(fs->sec + 454);
        if (base == 0 || sd_spi_read_sector(base, fs->sec) != SD_OK)
            return -5;
    }
    if (rd16(fs->sec + 11) != 512u || rd16(fs->sec + 17) != 0u || fs->sec[13] == 0u)
        return -6; /* not FAT32 */
    fs->spc = fs->sec[13];
    fs->fat_lba = base + (uint32_t)rd16(fs->sec + 14);
    fs->data_lba = fs->fat_lba + (uint32_t)fs->sec[16] * rd32(fs->sec + 36);
    fs->root_cluster = rd32(fs->sec + 44);
    if (!cluster_valid(fs->root_cluster))
        return -7;
    fs->mounted = 1;
    return 0;
}

int sd_fat32_open(sd_fat32_t *fs, const char *path, sd_file_t *out)
{
    uint32_t cur;
    const char *p;
    if (!fs || !fs->mounted || !path || !out)
        return -1;
    cur = fs->root_cluster;
    p = path;
    while (*p == '/')
        p++;
    if (*p == '\0')
        return -2;
    for (;;) {
        const char *q = p;
        uint8_t name83[11];
        sd_file_t ent;
        while (*q && *q != '/')
            q++;
        if (to_83(p, (uint32_t)(q - p), name83) != 0)
            return -3;
        if (find_in_dir(fs, cur, name83, &ent) != 0)
            return -4;
        while (*q == '/')
            q++;
        if (*q == '\0') {
            *out = ent;
            return 0;
        }
        if (!ent.is_dir)
            return -5;
        cur = ent.first_cluster;
        p = q;
    }
}

int32_t sd_fat32_read(sd_fat32_t *fs, const sd_file_t *file, void *dst, uint32_t max_bytes, sd_yield_fn yield_fn)
{
    uint8_t *out = (uint8_t *)dst;
    uint32_t to_read, done = 0, c, since_yield = 0;
    if (!fs || !fs->mounted || !file || file->is_dir || !dst)
        return -1;
    to_read = file->size < max_bytes ? file->size : max_bytes;
    c = file->first_cluster;
    while (done < to_read) {
        uint32_t s;
        if (!cluster_valid(c))
            return -2;
        for (s = 0; s < fs->spc && done < to_read; s++) {
            uint32_t lba = fs->data_lba + (c - 2u) * fs->spc + s;
            uint32_t chunk = to_read - done;
            if (chunk >= 512u) {
                if (sd_spi_read_sector(lba, out + done) != SD_OK)
                    return -3;
                done += 512u;
            } else {
                if (sd_spi_read_sector(lba, fs->sec) != SD_OK)
                    return -3;
                memcpy(out + done, fs->sec, chunk);
                done += chunk;
            }
            since_yield += 512u;
            if (yield_fn && since_yield >= 8192u) {
                since_yield = 0;
                yield_fn();
            }
        }
        if (done < to_read)
            c = next_cluster(fs, c);
    }
    return (int32_t)done;
}
