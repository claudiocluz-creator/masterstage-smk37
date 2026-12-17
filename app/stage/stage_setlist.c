/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — 16-Pad Setlist/Favorites, Category RGB Colors, Global Brightness & BLE Toggle (Phase 4). */
#if defined(PLAT_HOST) || defined(STAGE_HOST_TEST)
#include <string.h>
#endif
#include "stage_setlist.h"

/* Category base RGB colors */
static const uint8_t CAT_RGB[CAT_N][3] = {
    { 40,  38,  34}, /* CAT_EMPTY:    dim warm grey */
    {220, 175,  60}, /* CAT_PIANO:    gold */
    {235,  65,  25}, /* CAT_ORGAN:    red-orange */
    { 35, 200, 235}, /* CAT_FM_EP:    cyan */
    {175,  60, 240}, /* CAT_VA_SYNTH: purple */
    { 45, 210,  95}, /* CAT_BRASS:    emerald green */
    {240, 145,  20}, /* CAT_DRUMS:    amber */
    { 90, 165, 250}, /* CAT_SPLIT:    ice blue */
};

static void set_factory(setlist_slot_t *s, stage_cat_t cat, stage_perf_mode_t pm, uint8_t split,
                        stage_eng_t ea, uint8_t pa, stage_eng_t eb, uint8_t pb, const char *name)
{
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->cat = (uint8_t)cat;
    s->perf_mode = (uint8_t)pm;
    s->split_note = split;
    s->eng_a = (uint8_t)ea;
    s->preset_a = pa;
    s->vol_a = 105;
    s->eng_b = (uint8_t)eb;
    s->preset_b = pb;
    s->vol_b = 90;
    s->local_override = -1;
    memcpy(s->name, name, 11);
    s->name[11] = '\0';
}

void stage_setlist_defaults(stage_setlist_store_t *st)
{
    memset(st, 0, sizeof(*st));
    st->magic          = SETLIST_MAGIC;
    st->led_brightness = 80; /* 25..100 % */
    st->ble_enabled    = 0;  /* off by default on stage to save battery/RAM */
    st->pad_mode       = PAD_MODE_SETLIST;
    st->active_slot    = 0;

    set_factory(&st->slot[0], CAT_PIANO,    PERF_SINGLE, 60, ENG_SAMPLER, 0, ENG_NONE,    0, "CONCERT PNO");
    set_factory(&st->slot[1], CAT_FM_EP,    PERF_SINGLE, 60, ENG_FM,      0, ENG_NONE,    0, "RHODES EP1 ");
    set_factory(&st->slot[2], CAT_ORGAN,    PERF_SINGLE, 60, ENG_ORGAN,   0, ENG_NONE,    0, "JAZZ 888   ");
    set_factory(&st->slot[3], CAT_ORGAN,    PERF_SINGLE, 60, ENG_ORGAN,   1, ENG_NONE,    0, "GOSPEL ORG ");
    set_factory(&st->slot[4], CAT_VA_SYNTH, PERF_SINGLE, 60, ENG_VA,      0, ENG_NONE,    0, "SUPERSAW   ");
    set_factory(&st->slot[5], CAT_BRASS,    PERF_SINGLE, 60, ENG_FM,      1, ENG_NONE,    0, "STAGE BRASS");
    set_factory(&st->slot[6], CAT_SPLIT,    PERF_LAYER,  60, ENG_SAMPLER, 0, ENG_VA,      0, "PNO + PAD  ");
    set_factory(&st->slot[7], CAT_SPLIT,    PERF_SPLIT,  60, ENG_FM,      0, ENG_ORGAN,   0, "ORG / EP   ");
}

int stage_setlist_valid(const stage_setlist_store_t *st)
{
    if (!st || st->magic != SETLIST_MAGIC)
        return 0;
    if (st->led_brightness < 25 || st->led_brightness > 100)
        return 0;
    if (st->ble_enabled > 1 || st->pad_mode >= PAD_NMODES || st->active_slot >= SETLIST_NSLOTS)
        return 0;
    return 1;
}

void stage_setlist_set_brightness(stage_setlist_store_t *st, uint8_t pct_25_100)
{
    if (!st)
        return;
    if (pct_25_100 < 25) pct_25_100 = 25;
    if (pct_25_100 > 100) pct_25_100 = 100;
    st->led_brightness = pct_25_100;
}

void stage_setlist_set_ble(stage_setlist_store_t *st, int on)
{
    if (!st)
        return;
    st->ble_enabled = on ? 1u : 0u;
}

void stage_setlist_save_slot(stage_setlist_store_t *st, uint8_t idx, const setlist_slot_t *src)
{
    if (!st || !src || idx >= SETLIST_NSLOTS)
        return;
    st->slot[idx] = *src;
    st->slot[idx].used = 1;
    st->active_slot = idx;
}

void stage_setlist_pad_rgb(const stage_setlist_store_t *st, int pad_idx, int selected,
                           uint8_t *r, uint8_t *g, uint8_t *b)
{
    uint32_t br = st ? st->led_brightness : 80u;
    uint32_t rr = 0, gg = 0, bb = 0;

    if (!st || pad_idx < 0 || pad_idx >= (int)SETLIST_NSLOTS) {
        if (r) *r = 0;
        if (g) *g = 0;
        if (b) *b = 0;
        return;
    }

    if (st->pad_mode == PAD_MODE_SETLIST) {
        const setlist_slot_t *sl = &st->slot[pad_idx];
        uint8_t cat = (sl->used && sl->cat < CAT_N) ? sl->cat : CAT_EMPTY;
        uint32_t scale = selected ? 100u : (sl->used ? 45u : 20u);
        rr = (CAT_RGB[cat][0] * scale) / 100u;
        gg = (CAT_RGB[cat][1] * scale) / 100u;
        bb = (CAT_RGB[cat][2] * scale) / 100u;
    } else if (st->pad_mode == PAD_MODE_ARRANGER) {
        if (pad_idx < 7) {          /* Chord Quality Pads: MAJ..DIM (cyan/blue) */
            rr = selected ? 70u  : 20u;
            gg = selected ? 220u : 85u;
            bb = selected ? 255u : 120u;
        } else if (pad_idx == 7) {  /* LOCK Pad (red when locked) */
            rr = selected ? 255u : 70u;
            gg = selected ? 40u  : 25u;
            bb = selected ? 40u  : 25u;
        } else if (pad_idx < 12) {  /* Variations A..D (gold) */
            rr = selected ? 255u : 95u;
            gg = selected ? 190u : 70u;
            bb = selected ? 40u  : 15u;
        } else {                    /* Fill / Intro / Sync / Start-Stop (green/amber) */
            rr = selected ? 60u  : 25u;
            gg = selected ? 240u : 95u;
            bb = selected ? 90u  : 35u;
        }
    } else if (st->pad_mode == PAD_MODE_DRUMS) {
        rr = selected ? 255u : 110u;
        gg = selected ? 155u : 60u;
        bb = selected ? 25u  : 10u;
    } else { /* PAD_MODE_SEQ */
        rr = selected ? 220u : 75u;
        gg = selected ? 80u  : 30u;
        bb = selected ? 255u : 115u;
    }

    if (r) *r = (uint8_t)((rr * br) / 100u);
    if (g) *g = (uint8_t)((gg * br) / 100u);
    if (b) *b = (uint8_t)((bb * br) / 100u);
}
