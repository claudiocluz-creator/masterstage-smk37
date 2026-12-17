/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Lean MicroSD Mini Arranger (STYLES .STY, Phase 4).
 *
 * Features:
 *  - Binary .STY format ("MST1"): 4 Variations (A..D) + Fill + Intro + Ending
 *  - Drum/Percussion track (e.g. Samba/Pop/Rock) + Chord-transposed Bass/Comp track
 *  - Sync Start, bar-quantized variation/fill/ending transitions, zero stuck notes
 *  - Built-in fallback Samba style when no SD card is present */
#ifndef ARRANGER_H
#define ARRANGER_H

#include <stdint.h>
#include "chord_detect.h"

#define STY_MAGIC       0x3154534Du  /* "MST1" */
#define STY_PPQN        24u          /* 24 ticks per quarter note (96 ticks per 4/4 bar) */
#define STY_MAX_EVENTS  64u          /* per section */

typedef enum {
    STY_SEC_VAR_A  = 0,
    STY_SEC_VAR_B  = 1,
    STY_SEC_VAR_C  = 2,
    STY_SEC_VAR_D  = 3,
    STY_SEC_FILL   = 4,
    STY_SEC_INTRO  = 5,
    STY_SEC_ENDING = 6,
    STY_NSEC       = 7
} sty_section_t;

typedef enum {
    STY_TRK_DRUM = 0,
    STY_TRK_BASS = 1,
    STY_TRK_COMP = 2,
} sty_track_t;

typedef struct {
    uint16_t tick;       /* 0 .. bar_ticks-1 */
    uint8_t  track;      /* STY_TRK_* */
    uint8_t  note;       /* MIDI note (drum key or C-major template note) */
    uint8_t  vel;        /* 1..127 */
    uint8_t  dur_ticks;  /* gate duration in ticks */
} sty_event_t;

typedef struct {
    uint16_t    len_ticks;           /* e.g. 96 for 1 bar of 4/4, 48 for 2/4 samba */
    uint16_t    nevents;
    sty_event_t ev[STY_MAX_EVENTS];
} sty_sec_data_t;

typedef struct {
    uint32_t       magic;            /* STY_MAGIC ("MST1") */
    char           name[16];         /* e.g. "SAMBA BOSSA" */
    uint8_t        default_bpm;      /* 40..240 */
    uint8_t        beats_per_bar;    /* 2, 3, 4, 6 */
    uint16_t       flags;
    sty_sec_data_t sec[STY_NSEC];
} sty_file_t;

typedef void (*arr_note_cb)(void *ctx, sty_track_t trk, int note, int vel);

#define ARR_MAX_ACTIVE 16

typedef struct {
    uint8_t active;
    uint8_t track;
    uint8_t note;
    uint16_t rem_ticks;
} arr_active_note_t;

typedef struct {
    sty_file_t        style;
    chord_state_t     chord;
    uint8_t           running;
    uint8_t           sync_start;
    uint8_t           bpm;
    sty_section_t     cur_sec;
    sty_section_t     next_sec;      /* queued for next bar boundary */
    sty_section_t     return_var;    /* variation to resume after Intro/Fill */
    uint16_t          tick_pos;
    uint32_t          tick_acc_us;   /* microsecond accumulator (1 kHz tick = +1000 us) */
    arr_active_note_t active[ARR_MAX_ACTIVE];
    arr_note_cb       cb;
    void             *cb_ctx;
} arranger_t;

void arranger_init(arranger_t *a, arr_note_cb cb, void *ctx);
void arranger_load_builtin_samba(arranger_t *a);
int  arranger_load_sty(arranger_t *a, const void *buf, uint32_t len);
void arranger_set_bpm(arranger_t *a, uint8_t bpm);
void arranger_set_sync_start(arranger_t *a, int on);
void arranger_start(arranger_t *a, int with_intro);
void arranger_stop(arranger_t *a);
void arranger_request_section(arranger_t *a, sty_section_t sec);
/* Feed left-hand key events (also triggers Sync Start if armed). */
void arranger_key_on(arranger_t *a, int midi_note);
void arranger_key_off(arranger_t *a, int midi_note);
/* Advance by delta_ms (e.g. 1 ms from APP_TICK). */
void arranger_tick_ms(arranger_t *a, uint32_t delta_ms);

#endif /* ARRANGER_H */
