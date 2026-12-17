/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Phase 4 Host Unit Test:
 *  - Chord Detection (MAJ, MIN, 7, M7, m7, SUS, DIM) + Chord Pads + LOCK
 *  - Mini Arranger (.STY load, Sync Start, Intro->VarA->Fill->VarB->Ending, transposition, zero stuck notes)
 *  - Arpeggiator (UP/DOWN/UPDOWN/RANDOM/CHORD, BPM, gate, swing, hold) + Phrase Loop Sequencer
 *  - 16-Pad Setlists, Category RGB Colors, Global LED Brightness (25%..100%) & BLE Toggle */
#define STAGE_HOST_TEST 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../seq/chord_detect.h"
#include "../seq/arranger.h"
#include "../seq/arp_seq.h"
#include "../stage/stage_setlist.h"

#define CHECK(cond, msg) do { if (!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); return 1; } printf("  ok   %s\n", msg); } while (0)

typedef struct {
    int note_ons;
    int note_offs;
    int drum_ons;
    int bass_ons;
    int last_note;
    int held_balance;
    int saw_notes[64];
    int saw_n;
} ev_log_t;

static void log_arr(void *ctx, sty_track_t trk, int note, int vel)
{
    ev_log_t *l = (ev_log_t *)ctx;
    if (vel > 0) {
        l->note_ons++;
        l->held_balance++;
        if (trk == STY_TRK_DRUM) l->drum_ons++;
        if (trk == STY_TRK_BASS) l->bass_ons++;
        l->last_note = note;
        if (l->saw_n < 64) l->saw_notes[l->saw_n++] = note;
    } else {
        l->note_offs++;
        l->held_balance--;
    }
}

static void log_arp(void *ctx, int note, int vel)
{
    ev_log_t *l = (ev_log_t *)ctx;
    if (vel > 0) {
        l->note_ons++;
        l->held_balance++;
        l->last_note = note;
        if (l->saw_n < 64) l->saw_notes[l->saw_n++] = note;
    } else {
        l->note_offs++;
        l->held_balance--;
    }
}

int main(void)
{
    /* 1. Chord Detection + Chord Pads + LOCK */
    {
        chord_state_t cs;
        chord_init(&cs);
        /* D minor: D3(50), F3(53), A3(57) */
        chord_key_on(&cs, 50); chord_key_on(&cs, 53); chord_key_on(&cs, 57);
        CHECK(cs.valid && cs.root == 2 && cs.qual == CHORD_MIN, "Detects D minor (root=2, MIN)");
        CHECK(chord_transpose_note(&cs, 64) == 65, "Transposes E4(3rd) to F4 in D minor");
        chord_key_off(&cs, 50); chord_key_off(&cs, 53); chord_key_off(&cs, 57);

        /* G7: G3(55), B3(59), D4(62), F4(65) */
        chord_key_on(&cs, 55); chord_key_on(&cs, 59); chord_key_on(&cs, 62); chord_key_on(&cs, 65);
        CHECK(cs.valid && cs.root == 7 && cs.qual == CHORD_7, "Detects G7 (root=7, 7)");
        chord_key_off(&cs, 55); chord_key_off(&cs, 59); chord_key_off(&cs, 62); chord_key_off(&cs, 65);

        /* Chord Pad: press M7 pad (index 3) + play single root A2(45) -> A maj7 */
        chord_pad_press(&cs, CHORD_M7);
        chord_key_on(&cs, 45);
        CHECK(cs.root == 9 && cs.qual == CHORD_M7, "Chord Pad M7 + single root A -> A M7");
        /* Press LOCK pad (index 7) -> subsequent keys do not change chord */
        chord_pad_press(&cs, CHORD_PAD_LOCK);
        chord_key_off(&cs, 45);
        chord_key_on(&cs, 48); /* C */
        CHECK(cs.locked == 1 && cs.root == 9 && cs.qual == CHORD_M7, "Chord Pad LOCK holds A M7 against new keys");
    }

    /* 2. Mini Arranger (.STY load, Sync Start, Intro->VarA->Fill->VarB->Ending, zero stuck notes) */
    {
        arranger_t arr;
        sty_file_t sty_copy;
        ev_log_t log;
        int ms;
        memset(&log, 0, sizeof log);
        arranger_init(&arr, log_arr, &log);
        sty_copy = arr.style;
        CHECK(arranger_load_sty(&arr, &sty_copy, sizeof(sty_copy)) == 0, "Mini Arranger loads binary .STY (MST1) image");

        arranger_set_sync_start(&arr, 1);
        CHECK(arr.running == 0, "Sync Start waits until a key is played");
        arranger_key_on(&arr, 50); /* D root -> starts arranger */
        CHECK(arr.running == 1, "Sync Start triggers arranger on first key");

        arranger_request_section(&arr, STY_SEC_FILL);
        arranger_request_section(&arr, STY_SEC_VAR_B);
        for (ms = 0; ms < 2500; ms++)
            arranger_tick_ms(&arr, 1);
        CHECK(log.drum_ons > 10 && log.bass_ons > 4, "Arranger fires Samba drums & transposed bass events");
        CHECK(arr.cur_sec == STY_SEC_VAR_B, "Arranger transitions smoothly into Variation B");

        arranger_request_section(&arr, STY_SEC_ENDING);
        for (ms = 0; ms < 3000 && arr.running; ms++)
            arranger_tick_ms(&arr, 1);
        CHECK(arr.running == 0 && log.held_balance == 0, "Arranger Ending stops cleanly with zero stuck notes");
    }

    /* 3. Arpeggiator (UP, DOWN, UPDOWN, CHORD, Swing, Hold) & Phrase Sequencer */
    {
        arp_t arp;
        ev_log_t log;
        int ms;
        memset(&log, 0, sizeof log);
        arp_init(&arp, log_arp, &log);
        arp_set_enabled(&arp, 1);
        arp_set_params(&arp, ARP_UP, 120, 60, 62, 1, 1); /* Hold=1, Swing=62% */
        arp_key_on(&arp, 60); arp_key_on(&arp, 64); arp_key_on(&arp, 67);
        arp_key_off(&arp, 60); arp_key_off(&arp, 64); arp_key_off(&arp, 67);
        for (ms = 0; ms < 1000; ms++)
            arp_tick_ms(&arp, 1);
        CHECK(log.saw_n >= 4 && log.saw_notes[0] == 60 && log.saw_notes[1] == 64 && log.saw_notes[2] == 67,
              "Arpeggiator UP + Hold + Swing plays C4->E4->G4 after keys released");
        arp_set_enabled(&arp, 0);
        CHECK(log.held_balance == 0, "Arpeggiator stop leaves zero stuck notes");

        /* Phrase Loop Sequencer */
        {
            seq_lite_t seq;
            memset(&log, 0, sizeof log);
            seq_lite_init(&seq, log_arp, &log);
            seq_lite_set_bpm(&seq, 120);
            seq_lite_set_length(&seq, 16);
            seq_lite_record(&seq, 1);
            seq_lite_input_note(&seq, 60, 100);
            seq_lite_tick_ms(&seq, 130); /* advance 1 step */
            seq_lite_input_note(&seq, 67, 110);
            seq_lite_record(&seq, 0);
            /* Loop for 2.5 seconds */
            for (ms = 0; ms < 2500; ms++)
                seq_lite_tick_ms(&seq, 1);
            CHECK(log.note_ons >= 2, "Phrase Loop Sequencer replays recorded loop notes");
            seq_lite_play(&seq, 0);
            CHECK(log.held_balance == 0, "Phrase Sequencer stop leaves zero stuck notes");
        }
    }

    /* 4. 16-Pad Setlists, Category RGB Colors, Global Brightness (25%..100%) & BLE Toggle */
    {
        stage_setlist_store_t st;
        uint8_t r1, g1, b1, r2, g2, b2;
        stage_setlist_defaults(&st);
        CHECK(stage_setlist_valid(&st) == 1, "Default 16-pad setlist store validates cleanly");
        CHECK(sizeof(st) <= 3840u, "Setlist store fits comfortably inside PLAT_STORE_MAX (3840 B)");

        stage_setlist_set_brightness(&st, 100);
        stage_setlist_pad_rgb(&st, 0, 1, &r1, &g1, &b1); /* Piano Gold @ 100% */
        stage_setlist_set_brightness(&st, 25);
        stage_setlist_pad_rgb(&st, 0, 1, &r2, &g2, &b2); /* Piano Gold @ 25% */
        CHECK(r1 > 180 && g1 > 140 && r2 <= (r1 / 4 + 2), "Global LED brightness scales RGB smoothly (100% -> 25%)");
        stage_setlist_set_brightness(&st, 5); /* clamp floor to 25% */
        CHECK(st.led_brightness == 25, "Global LED brightness clamps to 25%..100% range");

        CHECK(st.ble_enabled == 0, "BLE-MIDI defaults to Off for stage battery/RAM savings");
        stage_setlist_set_ble(&st, 1);
        CHECK(st.ble_enabled == 1, "BLE-MIDI toggle updates persisted store state");
    }

    printf("stage4_test passed (sizeof arranger_t = %u B, sizeof stage_setlist_store_t = %u B)\n",
           (unsigned)sizeof(arranger_t), (unsigned)sizeof(stage_setlist_store_t));
    return 0;
}
