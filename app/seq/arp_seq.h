/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Arpeggiator & Lightweight Phrase Loop Sequencer (Phase 4). */
#ifndef ARP_SEQ_H
#define ARP_SEQ_H

#include <stdint.h>

typedef enum {
    ARP_UP     = 0,
    ARP_DOWN   = 1,
    ARP_UPDOWN = 2,
    ARP_RANDOM = 3,
    ARP_CHORD  = 4,
    ARP_NMODES = 5
} arp_mode_t;

typedef void (*arp_note_cb)(void *ctx, int note, int vel);

#define ARP_MAX_HELD 12

typedef struct {
    uint8_t     enabled;
    uint8_t     hold;
    arp_mode_t  mode;
    uint8_t     bpm;           /* 40..240 */
    uint8_t     gate_pct;      /* 10..100 */
    uint8_t     swing_pct;     /* 50..75 */
    uint8_t     octaves;       /* 1..3 */
    uint8_t     held[ARP_MAX_HELD];
    uint8_t     nheld;
    uint8_t     phys_held;     /* count of physically pressed keys (for Hold latch) */
    uint8_t     step_idx;
    int8_t      dir;           /* +1 / -1 for UPDOWN */
    uint8_t     parity;        /* 0 = even step, 1 = odd swung step */
    uint32_t    acc_us;
    uint32_t    gate_rem_us;
    uint8_t     sounding[ARP_MAX_HELD];
    uint8_t     nsounding;
    uint32_t    rng;
    arp_note_cb cb;
    void       *cb_ctx;
} arp_t;

void arp_init(arp_t *a, arp_note_cb cb, void *ctx);
void arp_set_enabled(arp_t *a, int on);
void arp_set_params(arp_t *a, arp_mode_t mode, uint8_t bpm, uint8_t gate_pct, uint8_t swing_pct, uint8_t octaves, int hold);
void arp_key_on(arp_t *a, int note);
void arp_key_off(arp_t *a, int note);
void arp_tick_ms(arp_t *a, uint32_t delta_ms);

/* ---------------------------------------------------------------- SLOOP-style Quantized Overdub MIDI Looper */
#define SEQ_MAX_STEPS 64u      /* up to 4 bars of 16th notes */
#define SEQ_MAX_POLY  8u       /* up to 8 simultaneous overdubbed notes per step (512 events total) */

typedef struct {
    uint8_t note[SEQ_MAX_POLY];
    uint8_t vel[SEQ_MAX_POLY];
    uint8_t layer[SEQ_MAX_POLY]; /* overdub pass id for single-layer Undo */
    uint8_t count;
} seq_step_t;

typedef struct {
    uint8_t     playing;
    uint8_t     recording;
    uint8_t     bpm;
    uint8_t     nsteps;        /* 16, 32, or 64 */
    uint8_t     cur_step;
    uint8_t     cur_layer;     /* increments each overdub pass */
    uint32_t    acc_us;
    uint32_t    gate_rem_us;
    seq_step_t  steps[SEQ_MAX_STEPS];
    uint8_t     sounding[SEQ_MAX_POLY];
    uint8_t     nsounding;
    arp_note_cb cb;
    void       *cb_ctx;
} seq_lite_t;

void seq_lite_init(seq_lite_t *s, arp_note_cb cb, void *ctx);
void seq_lite_clear(seq_lite_t *s);
void seq_lite_undo(seq_lite_t *s); /* remove only the last overdub layer */
void seq_lite_set_bpm(seq_lite_t *s, uint8_t bpm);
void seq_lite_set_length(seq_lite_t *s, uint8_t nsteps);
void seq_lite_play(seq_lite_t *s, int on);
void seq_lite_record(seq_lite_t *s, int on);
void seq_lite_input_note(seq_lite_t *s, int note, int vel);
void seq_lite_tick_ms(seq_lite_t *s, uint32_t delta_ms);

#endif /* ARP_SEQ_H */
