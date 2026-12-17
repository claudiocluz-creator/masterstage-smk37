/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Real-Time Chord Detector + Chord Pads (Phase 4). */
#if defined(PLAT_HOST) || defined(STAGE_HOST_TEST)
#include <string.h>
#endif
#include "chord_detect.h"

/* Pitch-class bitmasks relative to root (bit 0 = root) */
static const uint16_t CHORD_MASKS[CHORD_NQUAL] = {
    (1u << 0) | (1u << 4) | (1u << 7),               /* MAJ: 0, 4, 7 */
    (1u << 0) | (1u << 3) | (1u << 7),               /* MIN: 0, 3, 7 */
    (1u << 0) | (1u << 4) | (1u << 7) | (1u << 10),  /* 7:   0, 4, 7, 10 */
    (1u << 0) | (1u << 4) | (1u << 7) | (1u << 11),  /* M7:  0, 4, 7, 11 */
    (1u << 0) | (1u << 3) | (1u << 7) | (1u << 10),  /* m7:  0, 3, 7, 10 */
    (1u << 0) | (1u << 5) | (1u << 7),               /* SUS: 0, 5, 7 (sus4) */
    (1u << 0) | (1u << 3) | (1u << 6),               /* DIM: 0, 3, 6 */
};

static const char *const CHORD_NAMES[CHORD_NQUAL] = {
    "MAJ", "MIN", "7", "M7", "m7", "SUS", "DIM"
};

static uint16_t rot12(uint16_t mask, int r)
{
    r %= 12;
    if (r < 0) r += 12;
    return (uint16_t)(((mask >> r) | (mask << (12 - r))) & 0x0FFFu);
}

static void chord_eval(chord_state_t *cs)
{
    int r, q, best_r = -1, best_q = CHORD_MAJ, best_score = -100;
    if (cs->locked || cs->pc_mask == 0u)
        return;

    /* If a Chord Pad quality is selected, combine it with the lowest held key as root */
    if (cs->pad_qual >= 0 && cs->pad_qual < CHORD_NQUAL) {
        cs->root  = (uint8_t)(cs->lowest_note % 12u);
        cs->qual  = (chord_qual_t)cs->pad_qual;
        cs->valid = 1;
        return;
    }

    /* Single finger (1 pitch class): default Major on that root */
    if ((cs->pc_mask & (cs->pc_mask - 1u)) == 0u) {
        cs->root  = (uint8_t)(cs->lowest_note % 12u);
        cs->qual  = CHORD_MAJ;
        cs->valid = 1;
        return;
    }

    /* Score all 12 roots x 7 qualities; prefer exact match & lowest-note root */
    for (r = 0; r < 12; r++) {
        uint16_t norm = rot12(cs->pc_mask, r);
        if (!(norm & 1u))
            continue;
        for (q = 0; q < CHORD_NQUAL; q++) {
            uint16_t tmpl = CHORD_MASKS[q];
            uint16_t hit  = norm & tmpl;
            uint16_t miss = tmpl & ~norm;
            uint16_t ext  = norm & ~tmpl;
            int sc = 0, b;
            for (b = 0; b < 12; b++) {
                if (hit  & (1u << b)) sc += 6;
                if (miss & (1u << b)) sc -= 5;
                if (ext  & (1u << b)) sc -= 4;
            }
            if (r == (int)(cs->lowest_note % 12u))
                sc += 3;
            if (sc > best_score) {
                best_score = sc;
                best_r = r;
                best_q = q;
            }
        }
    }

    if (best_r >= 0) {
        cs->root  = (uint8_t)best_r;
        cs->qual  = (chord_qual_t)best_q;
        cs->valid = 1;
    }
}

void chord_init(chord_state_t *cs)
{
    memset(cs, 0, sizeof(*cs));
    cs->root     = 0; /* C */
    cs->qual     = CHORD_MAJ;
    cs->pad_qual = -1;
    cs->lowest_note = 48;
}

void chord_key_on(chord_state_t *cs, int midi_note)
{
    int pc;
    if (!cs || midi_note < 0 || midi_note > 127)
        return;
    pc = midi_note % 12;
    if (cs->pc_mask == 0u || (uint8_t)midi_note < cs->lowest_note)
        cs->lowest_note = (uint8_t)midi_note;
    if (cs->key_cnt[pc] < 255u)
        cs->key_cnt[pc]++;
    cs->pc_mask |= (uint16_t)(1u << pc);
    chord_eval(cs);
}

void chord_key_off(chord_state_t *cs, int midi_note)
{
    int pc;
    if (!cs || midi_note < 0 || midi_note > 127)
        return;
    pc = midi_note % 12;
    if (cs->key_cnt[pc] > 0u) {
        cs->key_cnt[pc]--;
        if (cs->key_cnt[pc] == 0u)
            cs->pc_mask &= (uint16_t)~(1u << pc);
    }
}

void chord_pad_press(chord_state_t *cs, int pad_idx)
{
    if (!cs)
        return;
    if (pad_idx == CHORD_PAD_LOCK) {
        cs->locked = cs->locked ? 0u : 1u;
        return;
    }
    if (pad_idx >= 0 && pad_idx < CHORD_NQUAL) {
        cs->pad_qual = (int8_t)pad_idx;
        cs->qual     = (chord_qual_t)pad_idx;
        cs->valid    = 1;
    }
}

void chord_clear_pad_override(chord_state_t *cs)
{
    if (cs)
        cs->pad_qual = -1;
}

int chord_transpose_note(const chord_state_t *cs, int rel_midi_note)
{
    /* Template notes are authored in C Major (0=C, 4=E, 7=G, 11=B).
     * Map 3rd, 5th, and 7th intervals according to detected chord quality! */
    int oct = rel_midi_note / 12;
    int deg = rel_midi_note % 12;
    int out;
    if (cs) {
        if (deg == 4) { /* 3rd */
            if (cs->qual == CHORD_MIN || cs->qual == CHORD_m7 || cs->qual == CHORD_DIM) deg = 3;
            else if (cs->qual == CHORD_SUS) deg = 5;
        } else if (deg == 7) { /* 5th */
            if (cs->qual == CHORD_DIM) deg = 6;
        } else if (deg == 11 || deg == 10) { /* 7th */
            if (cs->qual == CHORD_7 || cs->qual == CHORD_m7) deg = 10;
            else if (cs->qual == CHORD_M7) deg = 11;
            else if (cs->qual == CHORD_DIM) deg = 9;
        }
        out = oct * 12 + deg + (int)cs->root;
    } else {
        out = rel_midi_note;
    }
    return out < 0 ? 0 : out > 127 ? 127 : out;
}

const char *chord_qual_name(chord_qual_t q)
{
    return (q < CHORD_NQUAL) ? CHORD_NAMES[q] : "?";
}
