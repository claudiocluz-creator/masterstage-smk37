/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Generalized Multi-Sampler Bank Abstraction (Phase 2).
 *
 * Wraps erik37's ERK1 Block-ADPCM bank format (app/dsp/erk_bank.h) and extends it with MSB1
 * for chromatic instruments (Piano, Brass, Sax, Trumpet, Trombone, Bass) and Drum/Percussion
 * kits (Samba, Pop, Rock) loaded either from XIP Flash (fallback) or into .pool RAM from MicroSD. */
#ifndef MS_BANK_H
#define MS_BANK_H

#include <stdint.h>
#include "erk_bank.h"

#define MS_MAGIC 0x3142534Du       /* "MSB1" */
#define MS_MAX_KEYS 128

enum {
    MS_KIND_PIANO     = 0,         /* chromatic with damper/sympathetic resonance semantics */
    MS_KIND_CHROMATIC = 1,         /* brass, sax, trumpet, trombone, strings, bass */
    MS_KIND_DRUMKIT   = 2,         /* one-shot percussion/samba kits with choke groups */
};

#define MS_KEY_NODAMP      0x01u   /* rings out without damper (piano treble / cymbals) */
#define MS_KEY_ONESHOT     0x02u   /* ignore note-off, play to sample end (drums) */
#define MS_KEY_FIXED_PITCH 0x04u   /* do not transpose pitch wheel / key offset */

typedef struct {
    uint32_t magic;                /* MS_MAGIC ("MSB1") */
    uint8_t  kind;                 /* MS_KIND_* */
    uint8_t  key_min;              /* first MIDI note mapped (e.g. 21 for A0, 36 for C2 drum kit) */
    uint8_t  key_count;            /* number of ms_key entries (1..128) */
    uint8_t  nlayers;              /* velocity layers per zone (1..ERK_MAXL) */
    uint16_t nzones;               /* number of sample zones */
    uint16_t nrel;                 /* number of release-noise samples */
    uint32_t data_size;            /* byte size of Block-ADPCM payload */
    uint16_t rel_gain;             /* Q15 */
    uint16_t default_att_ms;       /* default attack time (ms) for chromatic patches */
    uint16_t default_rel_ms;       /* default release time (ms) */
    uint16_t flags;                /* reserved (0) */
} ms_bank_hdr;

typedef struct {
    erk_key  base;                 /* compatible envelope/inc/pan/filter/zone fields */
    uint8_t  choke_group;          /* 0 = none; 1..15 = mutually exclusive percussion group */
    uint8_t  ms_flags;             /* MS_KEY_* */
    uint16_t reserved;
} ms_key;

typedef struct {
    uint8_t  is_msb1;              /* 0 = legacy ERK1, 1 = MSB1 */
    uint8_t  kind;                 /* MS_KIND_* */
    uint8_t  key_min;
    uint8_t  key_count;
    uint16_t nzones;
    uint16_t nlayers;
    uint16_t nrel;
    uint16_t rel_gain;
    uint32_t data_size;
    uint32_t total_size;           /* validated image size in bytes */
    const erk_key *erk_keys;       /* valid when !is_msb1 */
    const ms_key  *ms_keys;        /* valid when  is_msb1 */
    const erk_vel *vel;            /* 128 velocity entries */
    const erk_smp *smp;            /* nzones * nlayers */
    const erk_smp *rel;            /* nrel */
    const uint8_t *data;           /* Block-ADPCM sample payload */
    erk_bank       legacy;         /* populated when !is_msb1 for direct erk_init() use */
} ms_bank;

/* Open and bounds-check either an ERK1 or MSB1 bank from Flash XIP or RAM (.pool).
 * Returns 0 on success, < 0 on invalid magic or truncated image. */
static inline int ms_bank_open(ms_bank *b, const void *img, uint32_t max_bytes)
{
    const uint8_t *p = (const uint8_t *)img;
    uint32_t magic, need;

    if (!b || !img || max_bytes < 16u)
        return -1;
    magic = *(const uint32_t *)p;

    if (magic == ERK_MAGIC) {
        const erk_bank_hdr *h = (const erk_bank_hdr *)p;
        if (max_bytes < (uint32_t)sizeof(erk_bank_hdr))
            return -2;
        if (h->nzones == 0 || h->nlayers == 0 || h->nlayers > ERK_MAXL || h->nrel > ERK_MAXREL)
            return -3;
        need = (uint32_t)sizeof(erk_bank_hdr) +
               (uint32_t)sizeof(erk_key) * ERK_KEYS +
               (uint32_t)sizeof(erk_vel) * 128u +
               (uint32_t)sizeof(erk_smp) * (uint32_t)h->nzones * (uint32_t)h->nlayers +
               (uint32_t)sizeof(erk_smp) * (uint32_t)h->nrel +
               h->data_size;
        if (need > max_bytes)
            return -4;
        if (erk_bank_open(&b->legacy, img) != 0)
            return -5;
        b->is_msb1    = 0;
        b->kind       = MS_KIND_PIANO;
        b->key_min    = ERK_KEY0;
        b->key_count  = ERK_KEYS;
        b->nzones     = h->nzones;
        b->nlayers    = h->nlayers;
        b->nrel       = h->nrel;
        b->rel_gain   = h->rel_gain;
        b->data_size  = h->data_size;
        b->total_size = need;
        b->erk_keys   = b->legacy.key;
        b->ms_keys    = 0;
        b->vel        = b->legacy.vel;
        b->smp        = b->legacy.smp;
        b->rel        = b->legacy.rel;
        b->data       = b->legacy.data;
        return 0;
    }

    if (magic == MS_MAGIC) {
        const ms_bank_hdr *h = (const ms_bank_hdr *)p;
        if (max_bytes < (uint32_t)sizeof(ms_bank_hdr))
            return -2;
        if (h->key_count == 0 || h->key_count > MS_MAX_KEYS ||
            (uint32_t)h->key_min + (uint32_t)h->key_count > MS_MAX_KEYS ||
            h->nzones == 0 || h->nlayers == 0 || h->nlayers > ERK_MAXL || h->nrel > ERK_MAXREL)
            return -3;
        need = (uint32_t)sizeof(ms_bank_hdr) +
               (uint32_t)sizeof(ms_key) * (uint32_t)h->key_count +
               (uint32_t)sizeof(erk_vel) * 128u +
               (uint32_t)sizeof(erk_smp) * (uint32_t)h->nzones * (uint32_t)h->nlayers +
               (uint32_t)sizeof(erk_smp) * (uint32_t)h->nrel +
               h->data_size;
        if (need > max_bytes)
            return -4;
        p += sizeof(ms_bank_hdr);
        b->ms_keys    = (const ms_key *)p;
        p += sizeof(ms_key) * h->key_count;
        b->vel        = (const erk_vel *)p;
        p += sizeof(erk_vel) * 128u;
        b->smp        = (const erk_smp *)p;
        p += sizeof(erk_smp) * h->nzones * h->nlayers;
        b->rel        = (const erk_smp *)p;
        p += sizeof(erk_smp) * h->nrel;
        b->data       = p;
        b->is_msb1    = 1;
        b->kind       = h->kind;
        b->key_min    = h->key_min;
        b->key_count  = h->key_count;
        b->nzones     = h->nzones;
        b->nlayers    = h->nlayers;
        b->nrel       = h->nrel;
        b->rel_gain   = h->rel_gain;
        b->data_size  = h->data_size;
        b->total_size = need;
        b->erk_keys   = 0;
        return 0;
    }

    return -1;
}

/* Lookup key descriptor for MIDI note (0..127). Returns NULL if out of range. */
static inline const erk_key *ms_bank_key(const ms_bank *b, int midi_note, uint8_t *choke_out, uint8_t *flags_out)
{
    int idx;
    if (!b || midi_note < (int)b->key_min)
        return 0;
    idx = midi_note - (int)b->key_min;
    if (idx >= (int)b->key_count)
        return 0;
    if (b->is_msb1) {
        if (choke_out) *choke_out = b->ms_keys[idx].choke_group;
        if (flags_out) *flags_out = b->ms_keys[idx].ms_flags;
        return &b->ms_keys[idx].base;
    }
    if (choke_out) *choke_out = 0;
    if (flags_out) *flags_out = b->erk_keys[idx].flags;
    return &b->erk_keys[idx];
}

#endif /* MS_BANK_H */
