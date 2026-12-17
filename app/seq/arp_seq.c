/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Arpeggiator & Lightweight Phrase Loop Sequencer (Phase 4). */
#if defined(PLAT_HOST) || defined(STAGE_HOST_TEST)
#include <string.h>
#endif
#include "arp_seq.h"

/* ---------------------------------------------------------------- Arpeggiator */

static void arp_silence(arp_t *a)
{
    uint8_t i;
    for (i = 0; i < a->nsounding; i++) {
        if (a->cb)
            a->cb(a->cb_ctx, a->sounding[i], 0);
    }
    a->nsounding = 0;
    a->gate_rem_us = 0;
}

static void arp_sort_held(arp_t *a)
{
    uint8_t i, j;
    for (i = 1; i < a->nheld; i++) {
        uint8_t v = a->held[i];
        j = i;
        while (j > 0 && a->held[j - 1] > v) {
            a->held[j] = a->held[j - 1];
            j--;
        }
        a->held[j] = v;
    }
}

void arp_init(arp_t *a, arp_note_cb cb, void *ctx)
{
    memset(a, 0, sizeof(*a));
    a->bpm       = 120;
    a->gate_pct  = 70;
    a->swing_pct = 50;
    a->octaves   = 1;
    a->dir       = 1;
    a->rng       = 0x2468ACE1u;
    a->cb        = cb;
    a->cb_ctx    = ctx;
}

void arp_set_enabled(arp_t *a, int on)
{
    a->enabled = on ? 1u : 0u;
    if (!a->enabled) {
        arp_silence(a);
        a->nheld = 0;
        a->phys_held = 0;
    }
}

void arp_set_params(arp_t *a, arp_mode_t mode, uint8_t bpm, uint8_t gate_pct, uint8_t swing_pct, uint8_t octaves, int hold)
{
    a->mode      = mode < ARP_NMODES ? mode : ARP_UP;
    a->bpm       = bpm < 40 ? 40 : bpm > 240 ? 240 : bpm;
    a->gate_pct  = gate_pct < 10 ? 10 : gate_pct > 100 ? 100 : gate_pct;
    a->swing_pct = swing_pct < 50 ? 50 : swing_pct > 75 ? 75 : swing_pct;
    a->octaves   = octaves < 1 ? 1 : octaves > 3 ? 3 : octaves;
    a->hold      = hold ? 1u : 0u;
    if (!a->hold && a->phys_held == 0) {
        arp_silence(a);
        a->nheld = 0;
    }
}

void arp_key_on(arp_t *a, int note)
{
    uint8_t i;
    if (note < 0 || note > 127)
        return;
    /* In Hold mode, pressing a new key when no physical keys were held starts a fresh latched chord */
    if (a->hold && a->phys_held == 0) {
        arp_silence(a);
        a->nheld = 0;
        a->step_idx = 0;
        a->acc_us = 0;
    }
    a->phys_held++;
    for (i = 0; i < a->nheld; i++) {
        if (a->held[i] == (uint8_t)note)
            return;
    }
    if (a->nheld < ARP_MAX_HELD) {
        a->held[a->nheld++] = (uint8_t)note;
        arp_sort_held(a);
    }
}

void arp_key_off(arp_t *a, int note)
{
    uint8_t i;
    if (a->phys_held > 0)
        a->phys_held--;
    if (a->hold)
        return;
    for (i = 0; i < a->nheld; i++) {
        if (a->held[i] == (uint8_t)note) {
            uint8_t j;
            for (j = i; j + 1u < a->nheld; j++)
                a->held[j] = a->held[j + 1u];
            a->nheld--;
            break;
        }
    }
    if (a->nheld == 0)
        arp_silence(a);
}

static uint32_t arp_step_us(const arp_t *a)
{
    /* 16th-note step duration with swing (50% = straight, 66% = triplet feel) */
    uint32_t pair_us = 30000000u / (uint32_t)(a->bpm ? a->bpm : 120u); /* two 16ths = 1 eighth */
    if (a->parity == 0)
        return (pair_us * (uint32_t)a->swing_pct) / 100u;
    return (pair_us * (100u - (uint32_t)a->swing_pct)) / 100u;
}

static void arp_fire_step(arp_t *a, uint32_t step_dur_us)
{
    uint8_t total;
    arp_silence(a);
    if (a->nheld == 0)
        return;
    total = (uint8_t)(a->nheld * a->octaves);
    if (a->mode == ARP_CHORD) {
        uint8_t i;
        for (i = 0; i < a->nheld; i++) {
            a->sounding[a->nsounding++] = a->held[i];
            if (a->cb) a->cb(a->cb_ctx, a->held[i], 100);
        }
    } else {
        uint8_t idx = a->step_idx % total;
        uint8_t note_pos, oct, note;
        if (a->mode == ARP_DOWN) {
            idx = (uint8_t)(total - 1u - idx);
        } else if (a->mode == ARP_RANDOM) {
            a->rng = a->rng * 1664525u + 1013904223u;
            idx = (uint8_t)((a->rng >> 16) % total);
        }
        note_pos = idx % a->nheld;
        oct      = idx / a->nheld;
        note     = (uint8_t)(a->held[note_pos] + oct * 12u);
        if (note > 127) note = 127;
        a->sounding[0] = note;
        a->nsounding = 1;
        if (a->cb) a->cb(a->cb_ctx, note, 100);

        if (a->mode == ARP_UPDOWN && total > 1u) {
            int next = (int)a->step_idx + (int)a->dir;
            if (next >= (int)total) {
                a->dir = -1;
                next = (int)total - 2;
            } else if (next < 0) {
                a->dir = 1;
                next = 1;
            }
            a->step_idx = (uint8_t)next;
        } else {
            a->step_idx = (uint8_t)((a->step_idx + 1u) % total);
        }
    }
    a->gate_rem_us = (step_dur_us * (uint32_t)a->gate_pct) / 100u;
    if (a->gate_rem_us < 5000u)
        a->gate_rem_us = 5000u;
}

void arp_tick_ms(arp_t *a, uint32_t delta_ms)
{
    uint32_t du = delta_ms * 1000u;
    if (!a || !a->enabled || a->nheld == 0)
        return;
    if (a->gate_rem_us > 0u) {
        if (du >= a->gate_rem_us)
            arp_silence(a);
        else
            a->gate_rem_us -= du;
    }
    a->acc_us += du;
    for (;;) {
        uint32_t sd = arp_step_us(a);
        if (a->acc_us < sd)
            break;
        a->acc_us -= sd;
        arp_fire_step(a, sd);
        a->parity ^= 1u;
    }
}

/* ---------------------------------------------------------------- Lightweight Loop Phrase Sequencer */

static void seq_silence(seq_lite_t *s)
{
    uint8_t i;
    for (i = 0; i < s->nsounding; i++) {
        if (s->cb)
            s->cb(s->cb_ctx, s->sounding[i], 0);
    }
    s->nsounding = 0;
    s->gate_rem_us = 0;
}

void seq_lite_init(seq_lite_t *s, arp_note_cb cb, void *ctx)
{
    memset(s, 0, sizeof(*s));
    s->bpm    = 120;
    s->nsteps = 16;
    s->cb     = cb;
    s->cb_ctx = ctx;
}

void seq_lite_clear(seq_lite_t *s)
{
    seq_silence(s);
    memset(s->steps, 0, sizeof(s->steps));
    s->cur_step = 0;
    s->cur_layer = 0;
}

void seq_lite_undo(seq_lite_t *s)
{
    uint8_t st_i;
    if (!s || s->cur_layer == 0u)
        return;
    for (st_i = 0; st_i < SEQ_MAX_STEPS; st_i++) {
        seq_step_t *st = &s->steps[st_i];
        uint8_t r = 0, w = 0;
        for (r = 0; r < st->count; r++) {
            if (st->layer[r] != s->cur_layer) {
                st->note[w]  = st->note[r];
                st->vel[w]   = st->vel[r];
                st->layer[w] = st->layer[r];
                w++;
            }
        }
        st->count = w;
    }
    s->cur_layer--;
}

void seq_lite_set_bpm(seq_lite_t *s, uint8_t bpm)
{
    s->bpm = bpm < 40 ? 40 : bpm > 240 ? 240 : bpm;
}

void seq_lite_set_length(seq_lite_t *s, uint8_t nsteps)
{
    if (nsteps == 16 || nsteps == 32 || nsteps == 64)
        s->nsteps = nsteps;
}

void seq_lite_play(seq_lite_t *s, int on)
{
    s->playing = on ? 1u : 0u;
    if (!s->playing) {
        s->recording = 0;
        seq_silence(s);
        s->cur_step = 0;
        s->acc_us = 0;
    }
}

void seq_lite_record(seq_lite_t *s, int on)
{
    uint8_t prev = s->recording;
    s->recording = on ? 1u : 0u;
    if (s->recording && !prev) {
        if (s->cur_layer < 250u)
            s->cur_layer++;
        if (!s->playing)
            s->playing = 1;
    }
}

void seq_lite_input_note(seq_lite_t *s, int note, int vel)
{
    seq_step_t *st;
    uint32_t step_us;
    uint8_t target_step, i;
    if (!s || !s->recording || vel <= 0 || note < 0 || note > 127)
        return;
    /* Nearest-16th quantization: early hits past the midpoint snap cleanly to the next 16th */
    step_us = 15000000u / (uint32_t)(s->bpm ? s->bpm : 120u);
    target_step = (s->acc_us > (step_us >> 1))
        ? (uint8_t)((s->cur_step + 1u) % s->nsteps)
        : (uint8_t)(s->cur_step % s->nsteps);
    st = &s->steps[target_step];
    /* Avoid duplicate identical notes on the same step (overdub replaces velocity) */
    for (i = 0; i < st->count; i++) {
        if (st->note[i] == (uint8_t)note) {
            st->vel[i]   = (uint8_t)vel;
            st->layer[i] = s->cur_layer;
            return;
        }
    }
    if (st->count < SEQ_MAX_POLY) {
        st->note[st->count]  = (uint8_t)note;
        st->vel[st->count]   = (uint8_t)vel;
        st->layer[st->count] = s->cur_layer;
        st->count++;
    }
}

void seq_lite_tick_ms(seq_lite_t *s, uint32_t delta_ms)
{
    uint32_t du = delta_ms * 1000u;
    uint32_t step_us;
    if (!s || !s->playing)
        return;
    step_us = 15000000u / (uint32_t)(s->bpm ? s->bpm : 120u); /* 16th note */
    if (s->gate_rem_us > 0u) {
        if (du >= s->gate_rem_us)
            seq_silence(s);
        else
            s->gate_rem_us -= du;
    }
    s->acc_us += du;
    while (s->acc_us >= step_us) {
        const seq_step_t *st = &s->steps[s->cur_step % s->nsteps];
        uint8_t i;
        s->acc_us -= step_us;
        seq_silence(s);
        for (i = 0; i < st->count; i++) {
            s->sounding[s->nsounding++] = st->note[i];
            if (s->cb)
                s->cb(s->cb_ctx, st->note[i], st->vel[i]);
        }
        if (s->nsounding > 0)
            s->gate_rem_us = (step_us * 75u) / 100u;
        s->cur_step = (uint8_t)((s->cur_step + 1u) % s->nsteps);
    }
}
