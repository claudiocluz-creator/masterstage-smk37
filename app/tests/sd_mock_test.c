/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Phase 2 Host Unit Test (FAT32 + SD Loader + MSB1/ERK1 + Flash Fallback). */
#define SD_HOST_TEST 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../dsp/ms_bank.h"
#include "../sd/sd_spi.h"
#include "../sd/sd_fat32.h"
#include "../sd/sd_loader.h"

/* Build a minimal valid FAT32 disk image in RAM (64 sectors = 32 KiB) for deterministic testing. */
#define IMG_SECTORS 128u
static uint8_t disk_img[IMG_SECTORS * 512u];
static int yield_calls;

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static int mock_disk_read(void *ctx, uint32_t lba, uint8_t *dst)
{
    (void)ctx;
    if (lba >= IMG_SECTORS)
        return -1;
    memcpy(dst, disk_img + lba * 512u, 512u);
    return 0;
}

static void on_yield(void) { yield_calls++; }

static void fat_set(uint32_t fat_lba, uint32_t cluster, uint32_t val)
{
    wr32(disk_img + fat_lba * 512u + cluster * 4u, val);
}

static void dir_entry(uint8_t *dir, int idx, const char name83[11], uint8_t attr, uint32_t cluster, uint32_t size)
{
    uint8_t *e = dir + idx * 32;
    memcpy(e, name83, 11);
    e[11] = attr;
    wr16(e + 20, (uint16_t)(cluster >> 16));
    wr16(e + 26, (uint16_t)(cluster & 0xFFFFu));
    wr32(e + 28, size);
}

/* Construct a minimal valid MSB1 Samba Drum Kit bank in memory. */
static uint32_t make_msb1_samba(uint8_t *buf)
{
    uint8_t *p = buf;
    ms_bank_hdr h;
    ms_key keys[16];
    erk_vel vel[128];
    erk_smp smp[2];
    uint8_t payload[68]; /* 4 ADPCM blocks */

    memset(&h, 0, sizeof h);
    h.magic = MS_MAGIC;
    h.kind = MS_KIND_DRUMKIT;
    h.key_min = 36; /* C2 */
    h.key_count = 16;
    h.nlayers = 1;
    h.nzones = 2;
    h.nrel = 0;
    h.data_size = sizeof payload;

    memset(keys, 0, sizeof keys);
    keys[0].base.zone = 0; /* Surdo open */
    keys[0].choke_group = 1;
    keys[0].ms_flags = MS_KEY_ONESHOT | MS_KEY_FIXED_PITCH;
    keys[1].base.zone = 1; /* Surdo mute (same choke group) */
    keys[1].choke_group = 1;
    keys[1].ms_flags = MS_KEY_ONESHOT | MS_KEY_FIXED_PITCH;

    memset(vel, 0, sizeof vel);
    vel[100].amp = 32767;
    memset(smp, 0, sizeof smp);
    smp[0].off = 0;  smp[0].len = 64; smp[0].rate = 22050; smp[0].gain = 4096;
    smp[1].off = 34; smp[1].len = 64; smp[1].rate = 22050; smp[1].gain = 4096;
    memset(payload, 0x88, sizeof payload);

    memcpy(p, &h, sizeof h); p += sizeof h;
    memcpy(p, keys, sizeof keys); p += sizeof keys;
    memcpy(p, vel, sizeof vel); p += sizeof vel;
    memcpy(p, smp, sizeof smp); p += sizeof smp;
    memcpy(p, payload, sizeof payload); p += sizeof payload;
    return (uint32_t)(p - buf);
}

/* Construct a minimal valid ERK1 Flash fallback piano bank in memory. */
static uint32_t make_erk1_fallback(uint8_t *buf)
{
    uint8_t *p = buf;
    erk_bank_hdr h;
    erk_key keys[ERK_KEYS];
    erk_vel vel[128];
    erk_smp smp[1];
    uint8_t payload[34];

    memset(&h, 0, sizeof h);
    h.magic = ERK_MAGIC;
    h.nzones = 1;
    h.nlayers = 1;
    h.nrel = 0;
    h.data_size = sizeof payload;

    memset(keys, 0, sizeof keys);
    memset(vel, 0, sizeof vel);
    memset(smp, 0, sizeof smp);
    smp[0].len = 64; smp[0].rate = 22050; smp[0].gain = 4096;
    memset(payload, 0x88, sizeof payload);

    memcpy(p, &h, sizeof h); p += sizeof h;
    memcpy(p, keys, sizeof keys); p += sizeof keys;
    memcpy(p, vel, sizeof vel); p += sizeof vel;
    memcpy(p, smp, sizeof smp); p += sizeof smp;
    memcpy(p, payload, sizeof payload); p += sizeof payload;
    return (uint32_t)(p - buf);
}

static void build_test_fat32(const uint8_t *samba, uint32_t samba_sz, const uint8_t *syx, uint32_t syx_sz)
{
    /* Superfloppy FAT32: 1 sector/cluster, reserved=2, 1 FAT of 2 sectors -> data_lba = 4 */
    uint32_t fat_lba = 2u, data_lba = 4u, c, left, off;
    memset(disk_img, 0, sizeof disk_img);
    wr16(disk_img + 11, 512u);   /* bytes/sector */
    disk_img[13] = 1u;           /* sectors/cluster */
    wr16(disk_img + 14, 2u);     /* reserved sectors */
    disk_img[16] = 1u;           /* num FATs */
    wr16(disk_img + 17, 0u);     /* root entries (0 for FAT32) */
    wr32(disk_img + 36, 2u);     /* FAT size in sectors */
    wr32(disk_img + 44, 2u);     /* root cluster = 2 */
    wr16(disk_img + 510, 0xAA55u);

    fat_set(fat_lba, 0, 0x0FFFFFF8u);
    fat_set(fat_lba, 1, 0x0FFFFFFFu);
    fat_set(fat_lba, 2, 0x0FFFFFFFu); /* root dir cluster 2 */
    fat_set(fat_lba, 3, 0x0FFFFFFFu); /* /BANKS dir cluster 3 */
    fat_set(fat_lba, 4, 0x0FFFFFFFu); /* /DX7 dir cluster 4 */

    /* Root dir (cluster 2 -> LBA 4) */
    dir_entry(disk_img + (data_lba + 0) * 512u, 0, "BANKS      ", 0x10u, 3u, 0u);
    dir_entry(disk_img + (data_lba + 0) * 512u, 1, "DX7        ", 0x10u, 4u, 0u);

    /* /BANKS/SAMBA.MSB starting at cluster 5 */
    dir_entry(disk_img + (data_lba + 1) * 512u, 0, "SAMBA   MSB", 0x20u, 5u, samba_sz);
    c = 5u; left = samba_sz; off = 0u;
    while (left > 0u) {
        uint32_t n = left > 512u ? 512u : left;
        memcpy(disk_img + (data_lba + (c - 2u)) * 512u, samba + off, n);
        left -= n; off += n;
        fat_set(fat_lba, c, left > 0u ? c + 1u : 0x0FFFFFFFu);
        c++;
    }

    /* /DX7/ROM1A.SYX starting at cluster c */
    dir_entry(disk_img + (data_lba + 2) * 512u, 0, "ROM1A   SYX", 0x20u, c, syx_sz);
    left = syx_sz; off = 0u;
    while (left > 0u) {
        uint32_t n = left > 512u ? 512u : left;
        memcpy(disk_img + (data_lba + (c - 2u)) * 512u, syx + off, n);
        left -= n; off += n;
        fat_set(fat_lba, c, left > 0u ? c + 1u : 0x0FFFFFFFu);
        c++;
    }
}

#define CHECK(cond, msg) do { if (!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); return 1; } printf("  ok   %s\n", msg); } while (0)

int main(void)
{
    static uint8_t samba_buf[8192], fallback_buf[8192], syx_src[4104], syx_dst[4104];
    uint32_t samba_sz, fallback_sz;
    sd_loader_t ld;
    const ms_bank *b;
    const erk_key *k;
    uint8_t choke = 0, flags = 0;
    int32_t n;

    samba_sz = make_msb1_samba(samba_buf);
    fallback_sz = make_erk1_fallback(fallback_buf);
    memset(syx_src, 0x42, sizeof syx_src);
    syx_src[0] = 0xF0; syx_src[4103] = 0xF7;

    /* 1. No SD card -> Flash fallback works */
    sd_spi_mock_detach();
    CHECK(sd_loader_init(&ld, fallback_buf, fallback_sz) == 0, "no SD card detected -> fallback mode");
    CHECK(sd_loader_load_bank(&ld, 0, "/BANKS/SAMBA.MSB", 1, on_yield) == 1, "slot 0 falls back to Flash ERK1 bank");
    b = sd_loader_bank(&ld, 0);
    CHECK(b != 0 && b->is_msb1 == 0 && b->kind == MS_KIND_PIANO && b->key_count == 88, "ERK1 fallback bank opens cleanly via ms_bank");

    /* 2. Attach FAT32 mock SD image -> mount + multi-slot Arranger layout */
    build_test_fat32(samba_buf, samba_sz, syx_src, sizeof syx_src);
    sd_spi_mock_attach(mock_disk_read, 0);
    CHECK(sd_loader_init(&ld, fallback_buf, fallback_sz) == 1, "FAT32 mock SD mounts cleanly");
    sd_loader_set_layout(&ld, SD_LAYOUT_ARRANGER);
    CHECK(ld.slot[0].arena_cap == 88u * 1024u && ld.slot[1].arena_cap == 56u * 1024u && ld.slot[2].arena_cap == 40u * 1024u,
          "arranger arena layout (88 + 56 + 40 = 184 KiB)");

    /* 3. Load MSB1 Samba Drum Kit into Slot 1 (Drums) */
    CHECK(sd_loader_load_bank(&ld, 1, "/banks/samba.msb", 0, on_yield) == 0, "case-insensitive FAT32 load /banks/samba.msb into .pool arena");
    b = sd_loader_bank(&ld, 1);
    CHECK(b != 0 && b->is_msb1 == 1 && b->kind == MS_KIND_DRUMKIT && b->key_min == 36 && b->key_count == 16,
          "MSB1 Samba Drum Kit parsed & bounds-checked");
    k = ms_bank_key(b, 36, &choke, &flags);
    CHECK(k != 0 && k->zone == 0 && choke == 1 && (flags & MS_KEY_ONESHOT) && (flags & MS_KEY_FIXED_PITCH),
          "MSB1 drum key lookup returns choke_group & one-shot flags");

    /* 4. Load raw DX7 .SYX (4104 bytes) */
    n = sd_loader_load_raw(&ld, "/DX7/ROM1A.SYX", syx_dst, sizeof syx_dst, on_yield);
    CHECK(n == 4104 && memcmp(syx_src, syx_dst, 4104) == 0, "DX7 .SYX (4104 B) loaded byte-exact from FAT32");

    /* 5. Verify Flash fallback on Slot 0 coexists with SD Drum Kit on Slot 1 */
    CHECK(sd_loader_load_bank(&ld, 0, "/BANKS/MISSING.MSB", 1, on_yield) == 1, "missing SD file gracefully falls back to Flash on slot 0");
    CHECK(sd_loader_bank(&ld, 0)->kind == MS_KIND_PIANO && sd_loader_bank(&ld, 1)->kind == MS_KIND_DRUMKIT,
          "Flash fallback (slot 0) + SD arena (slot 1) coexist cleanly");

    printf("sd_mock_test passed\n");
    return 0;
}
