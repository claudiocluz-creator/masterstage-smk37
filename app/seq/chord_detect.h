/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Real-Time Chord Detector + Chord Pads (Phase 4).
 *
 * Supports:
 *  - Automatic chord detection on left-hand keys (MAJ, MIN, 7, M7, m7, SUS, DIM)
 *  - Direct Chord Pads (Pads 1..8 in Arranger mode: MAJ, MIN, 7, M7, m7, SUS, DIM, LOCK)
 *    combined with the root note played on the keyboard. */
#ifndef CHORD_DETECT_H
#define CHORD_DETECT_H

#include <stdint.h>

typedef enum {
    CHORD_MAJ  = 0,
    CHORD_MIN  = 1,
    CHORD_7    = 2,
    CHORD_M7   = 3,
    CHORD_m7   = 4,
    CHORD_SUS  = 5,
    CHORD_DIM  = 6,
    CHORD_NQUAL = 7
} chord_qual_t;

#define CHORD_PAD_LOCK 7  /* Pad 8 (index 7): toggle LOCK on current root/quality */

typedef struct {
    uint8_t      root;        /* 0..11 (C..B) */
    chord_qual_t qual;
    uint8_t      valid;       /* 1 = chord detected or latched */
    uint8_t      locked;      /* 1 = LOCK pad active (ignores key changes until unlocked) */
    int8_t       pad_qual;    /* -1 = auto-detect from keys; 0..6 = forced by Chord Pad */
    uint16_t     pc_mask;     /* pitch-class bitmask (bits 0..11) of currently held left-hand keys */
    uint8_t      key_cnt[12]; /* refcount per pitch class */
    uint8_t      lowest_note; /* MIDI note of lowest held key (root hint) */
} chord_state_t;

void chord_init(chord_state_t *cs);
void chord_key_on(chord_state_t *cs, int midi_note);
void chord_key_off(chord_state_t *cs, int midi_note);
/* Handle Chord Pad press (pad_idx 0..6 = MAJ/MIN/7/M7/m7/SUS/DIM, 7 = LOCK toggle). */
void chord_pad_press(chord_state_t *cs, int pad_idx);
void chord_clear_pad_override(chord_state_t *cs);
/* Transpose a relative semitone offset (0..11 from C major template) to match current chord quality & root. */
int  chord_transpose_note(const chord_state_t *cs, int rel_midi_note);
const char *chord_qual_name(chord_qual_t q);

#endif /* CHORD_DETECT_H */
