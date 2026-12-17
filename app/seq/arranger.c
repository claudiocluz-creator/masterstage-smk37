/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Lean MicroSD Mini Arranger (STYLES .STY, Phase 4). */
#if defined(PLAT_HOST) || defined(STAGE_HOST_TEST)
#include <string.h>
#endif
#include "arranger.h"

static void arr_emit(arranger_t *a, sty_track_t trk, int note, int vel)
{
    if (a->cb)
        a->cb(a->cb_ctx, trk, note, vel);
}

static void arr_all_notes_off(arranger_t *a)
{
    int i;
    for (i = 0; i < ARR_MAX_ACTIVE; i++) {
        if (a->active[i].active) {
            arr_emit(a, (sty_track_t)a->active[i].track, a->active[i].note, 0);
            a->active[i].active = 0;
        }
    }
}

static void arr_track_note(arranger_t *a, sty_track_t trk, int note, int vel, uint16_t dur)
{
    int i, slot = -1;
    for (i = 0; i < ARR_MAX_ACTIVE; i++) {
        if (a->active[i].active && a->active[i].track == (uint8_t)trk && a->active[i].note == (uint8_t)note) {
            arr_emit(a, trk, note, 0);
            a->active[i].active = 0;
            slot = i;
            break;
        }
        if (!a->active[i].active && slot < 0)
            slot = i;
    }
    arr_emit(a, trk, note, vel);
    if (slot >= 0 && dur > 0u) {
        a->active[slot].active    = 1;
        a->active[slot].track     = (uint8_t)trk;
        a->active[slot].note      = (uint8_t)note;
        a->active[slot].rem_ticks = dur;
    }
}

static void add_ev(sty_sec_data_t *s, uint16_t tick, sty_track_t trk, uint8_t note, uint8_t vel, uint8_t dur)
{
    if (s->nevents < STY_MAX_EVENTS) {
        sty_event_t *e = &s->ev[s->nevents++];
        e->tick      = tick;
        e->track     = (uint8_t)trk;
        e->note      = note;
        e->vel       = vel;
        e->dur_ticks = dur;
    }
}

void arranger_load_builtin_samba(arranger_t *a)
{
    sty_file_t *st = &a->style;
    int s;
    memset(st, 0, sizeof(*st));
    st->magic = STY_MAGIC;
    memcpy(st->name, "SAMBA GROOVE", 13);
    st->default_bpm = 104;
    st->beats_per_bar = 2; /* 2/4 samba = 48 ticks/bar */

    for (s = 0; s < STY_NSEC; s++) {
        sty_sec_data_t *sd = &st->sec[s];
        sd->len_ticks = 48u;
        /* Surdo 1 (36) on beat 1 (tick 0), Surdo 2 accent (37) on beat 2 (tick 24) */
        add_ev(sd, 0,  STY_TRK_DRUM, 36, 95,  6);
        add_ev(sd, 24, STY_TRK_DRUM, 37, 118, 6);
        /* Shaker / Pandeiro 16ths */
        add_ev(sd, 0,  STY_TRK_DRUM, 42, 70,  3);
        add_ev(sd, 6,  STY_TRK_DRUM, 42, 55,  3);
        add_ev(sd, 12, STY_TRK_DRUM, 42, 85,  3);
        add_ev(sd, 18, STY_TRK_DRUM, 42, 65,  3);
        add_ev(sd, 24, STY_TRK_DRUM, 42, 75,  3);
        add_ev(sd, 30, STY_TRK_DRUM, 42, 55,  3);
        add_ev(sd, 36, STY_TRK_DRUM, 42, 90,  3);
        add_ev(sd, 42, STY_TRK_DRUM, 42, 65,  3);
        /* Tamborim syncopation in Variation B..D & Fill */
        if (s >= STY_SEC_VAR_B && s <= STY_SEC_FILL) {
            add_ev(sd, 6,  STY_TRK_DRUM, 38, 95,  4);
            add_ev(sd, 18, STY_TRK_DRUM, 38, 105, 4);
            add_ev(sd, 36, STY_TRK_DRUM, 38, 110, 4);
        }
        /* Bass line in C major template (C2=36, G2=43) transposed by chord */
        add_ev(sd, 0,  STY_TRK_BASS, 36, 100, 14);
        add_ev(sd, 18, STY_TRK_BASS, 43, 85,  6);
        add_ev(sd, 24, STY_TRK_BASS, 43, 105, 16);
        /* Comping triad stab (C4=60, E4=64, G4=67) */
        if (s != STY_SEC_ENDING) {
            add_ev(sd, 12, STY_TRK_COMP, 60, 75, 8);
            add_ev(sd, 12, STY_TRK_COMP, 64, 75, 8);
            add_ev(sd, 12, STY_TRK_COMP, 67, 75, 8);
        }
    }
    a->bpm = st->default_bpm;
}

void arranger_init(arranger_t *a, arr_note_cb cb, void *ctx)
{
    memset(a, 0, sizeof(*a));
    a->cb = cb;
    a->cb_ctx = ctx;
    a->cur_sec = STY_SEC_VAR_A;
    a->next_sec = STY_SEC_VAR_A;
    a->return_var = STY_SEC_VAR_A;
    chord_init(&a->chord);
    arranger_load_builtin_samba(a);
}

int arranger_load_sty(arranger_t *a, const void *buf, uint32_t len)
{
    const sty_file_t *in = (const sty_file_t *)buf;
    if (!a || !buf || len < (uint32_t)sizeof(sty_file_t) || in->magic != STY_MAGIC)
        return -1;
    arr_all_notes_off(a);
    memcpy(&a->style, in, sizeof(sty_file_t));
    a->bpm = (in->default_bpm >= 40 && in->default_bpm <= 240) ? in->default_bpm : 100;
    a->tick_pos = 0;
    return 0;
}

void arranger_set_bpm(arranger_t *a, uint8_t bpm)
{
    if (bpm < 40) bpm = 40;
    if (bpm > 240) bpm = 240;
    a->bpm = bpm;
}

void arranger_set_sync_start(arranger_t *a, int on)
{
    a->sync_start = on ? 1u : 0u;
}

void arranger_start(arranger_t *a, int with_intro)
{
    arr_all_notes_off(a);
    a->cur_sec     = with_intro ? STY_SEC_INTRO : a->return_var;
    a->next_sec    = a->return_var;
    a->tick_pos    = 0;
    a->tick_acc_us = 0;
    a->running     = 1;
    a->sync_start  = 0;
}

void arranger_stop(arranger_t *a)
{
    a->running = 0;
    arr_all_notes_off(a);
}

void arranger_request_section(arranger_t *a, sty_section_t sec)
{
    if (sec >= STY_NSEC)
        return;
    if (sec <= STY_SEC_VAR_D) {
        a->return_var = sec;
        a->next_sec   = sec;
    } else if (sec == STY_SEC_FILL) {
        a->cur_sec  = STY_SEC_FILL;
        a->next_sec = a->return_var;
    } else if (sec == STY_SEC_ENDING) {
        a->next_sec = STY_SEC_ENDING;
    } else if (sec == STY_SEC_INTRO) {
        arranger_start(a, 1);
    }
}

void arranger_key_on(arranger_t *a, int midi_note)
{
    chord_key_on(&a->chord, midi_note);
    if (!a->running && a->sync_start)
        arranger_start(a, 0);
}

void arranger_key_off(arranger_t *a, int midi_note)
{
    chord_key_off(&a->chord, midi_note);
}

static void step_one_tick(arranger_t *a)
{
    const sty_sec_data_t *sd = &a->style.sec[a->cur_sec];
    uint16_t i;

    /* 1. Decrement active note gates */
    for (i = 0; i < ARR_MAX_ACTIVE; i++) {
        if (a->active[i].active) {
            if (a->active[i].rem_ticks <= 1u) {
                arr_emit(a, (sty_track_t)a->active[i].track, a->active[i].note, 0);
                a->active[i].active = 0;
            } else {
                a->active[i].rem_ticks--;
            }
        }
    }

    /* 2. Fire all events at tick_pos */
    for (i = 0; i < sd->nevents; i++) {
        const sty_event_t *e = &sd->ev[i];
        if (e->tick == a->tick_pos) {
            int note = (e->track == STY_TRK_DRUM) ? (int)e->note : chord_transpose_note(&a->chord, (int)e->note);
            arr_track_note(a, (sty_track_t)e->track, note, (int)e->vel, e->dur_ticks);
        }
    }

    /* 3. Advance tick & handle bar boundary transitions */
    a->tick_pos++;
    if (a->tick_pos >= (sd->len_ticks ? sd->len_ticks : 48u)) {
        a->tick_pos = 0;
        if (a->cur_sec == STY_SEC_ENDING) {
            arranger_stop(a);
        } else {
            a->cur_sec = a->next_sec;
            if (a->cur_sec == STY_SEC_FILL || a->cur_sec == STY_SEC_INTRO)
                a->next_sec = a->return_var;
        }
    }
}

void arranger_tick_ms(arranger_t *a, uint32_t delta_ms)
{
    uint32_t us_per_tick;
    if (!a || !a->running)
        return;
    /* 1 beat = 60,000,000 / bpm us; 24 ticks/beat -> us_per_tick = 2,500,000 / bpm */
    us_per_tick = 2500000u / (uint32_t)(a->bpm ? a->bpm : 100u);
    a->tick_acc_us += delta_ms * 1000u;
    while (a->tick_acc_us >= us_per_tick && a->running) {
        a->tick_acc_us -= us_per_tick;
        step_one_tick(a);
    }
}
