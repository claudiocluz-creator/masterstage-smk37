/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — RAM, Stack & Worst-Case Polyphony/Subsystem Stress Test. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "../dsp/dsp_math.h"
#include "../dsp/stage_mix.h"
#include "../dsp/stage_fx.h"
#include "../dsp/eng_fmdrum.h"
#include "../seq/arranger.h"
#include "../seq/arp_seq.h"
#include "../seq/chord_detect.h"
#include "../stage/stage_setlist.h"
#include "../stage/stage_user_patches.h"
#include "../sd/sd_loader.h"

#define STACK_PROBE_BYTES 16384

static __attribute__((noinline)) void stack_paint_below(void)
{
    volatile uint8_t buf[STACK_PROBE_BYTES];
    int i;
    for (i = 0; i < STACK_PROBE_BYTES; i++) buf[i] = 0xA5u;
}

static __attribute__((noinline)) int stack_measure_below(void)
{
    volatile uint8_t buf[STACK_PROBE_BYTES];
    int i;
    for (i = 0; i < STACK_PROBE_BYTES; i++) {
        if (buf[i] != 0xA5u)
            return STACK_PROBE_BYTES - i;
    }
    return 0;
}

static void dummy_arr_cb(void *ctx, sty_track_t track, int note, int vel)
{
    (void)ctx; (void)track; (void)note; (void)vel;
}

static void dummy_arp_cb(void *ctx, int note, int vel)
{
    (void)ctx; (void)note; (void)vel;
}

static void dummy_syx_send(const uint8_t *frame, uint32_t len) { (void)frame; (void)len; }
static void dummy_save(void) {}

static __attribute__((noinline)) int run_worst_case_stress(
    stage_mix_t *mix, stage_fx_t *fx, fmdrum_state_t *drum,
    arranger_t *arr, arp_t *arp, seq_lite_t *seq,
    stage_user_patches_t *up, stage_setlist_store_t *sl)
{
    int32_t outL[DSP_BLOCK], outR[DSP_BLOCK], lr[DSP_BLOCK * 2];
    int b, k, i, peak_lr = 0;
    uint8_t syx_frame[320];

    /* 1. Max Layer: VA (Supersaw + OSC2 + OSC3 + Ladder 24dB) + FM (12 voices) + FM Drums (16 pcs) */
    stage_mix_init(mix);
    stage_fx_init(fx);
    fmdrum_init(drum);
    arranger_init(arr, dummy_arr_cb, mix);
    arp_init(arp, dummy_arp_cb, mix);
    seq_lite_init(seq, dummy_arp_cb, mix);
    user_patches_defaults(up);
    stage_setlist_defaults(sl);

    mix->mode = PERF_ACCOMP;
    stage_mix_set_slot(mix, 0, ENG_VA, 19, 0);   /* Shine Solina: Supersaw + OSC2 + OSC3 */
    mix->slot[0].u.va.p.filt_type = VA_FILT_LADDER;
    mix->slot[0].u.va.p.reso = 65;
    stage_mix_set_slot(mix, 1, ENG_FM, 13, 0);   /* Warm FM Pad (Alg 5 + LFO + Spread) */
    stage_mix_set_slot(mix, 2, ENG_FM, 14, 0);   /* Slot C */

    /* All FX + 4-Band EQ + Limiter active */
    fx->p.chorus_mix = 60; fx->p.delay_mix = 50; fx->p.delay_pingpong = 1;
    fx->p.reverb_mix = 60; fx->p.mod_type = FX_MOD_PHASER; fx->p.mod_depth = 70;
    fx->p.eq_gain[0] = 6; fx->p.eq_gain[1] = -4; fx->p.eq_gain[2] = 5; fx->p.eq_gain[3] = 6;
    fx->p.limiter_on = 1;

    /* Fill Overdub Looper to full 512 events (64 steps * 8 poly) */
    seq_lite_record(seq, 1);
    for (i = 0; i < (int)(SEQ_MAX_STEPS * SEQ_MAX_POLY); i++) {
        seq_lite_input_note(seq, 48 + (i % 24), 100);
        seq_lite_tick_ms(seq, 125u);
    }
    seq_lite_record(seq, 0);
    seq_lite_play(seq, 1);

    /* Start Arp + Arranger */
    arp_set_enabled(arp, 1);
    arp_set_params(arp, ARP_UPDOWN, 120, 80, 58, 2, 1);
    for (k = 0; k < 6; k++) arp_key_on(arp, 48 + k * 4);
    arr->running = 1;

    /* Trigger 12-note chord across Layer + all 16 FM Drum pieces */
    stage_mix_sustain(mix, 127);
    for (k = 0; k < 12; k++)
        stage_mix_note_on(mix, 48 + k, 120);
    for (k = 0; k < 16; k++)
        fmdrum_trigger_piece(drum, k, 127);

    /* Render 1,000 blocks (~667 ms) under full load + rapid Patch Remain + SysEx bursts */
    for (b = 0; b < 1000; b++) {
        memset(outL, 0, sizeof(outL));
        memset(outR, 0, sizeof(outR));
        stage_mix_render_block(mix, outL, outR);
        fmdrum_render_block(drum, outL, outR, 28000);
        for (i = 0; i < (int)DSP_BLOCK; i++) {
            lr[2 * i]     = outL[i] << 6;
            lr[2 * i + 1] = outR[i] << 6;
        }
        stage_fx_process_24(fx, lr, DSP_BLOCK);
        for (i = 0; i < (int)(DSP_BLOCK * 2); i++) {
            int32_t a = lr[i] < 0 ? -lr[i] : lr[i];
            if (a > peak_lr) peak_lr = a;
        }
        if ((b % 10) == 0) {
            arp_tick_ms(arp, 10u);
            seq_lite_tick_ms(seq, 10u);
            arranger_tick_ms(arr, 10u);
        }
        if ((b % 50) == 0) {
            static const uint8_t ENGS[4] = {ENG_VA, ENG_FM, ENG_ORGAN, ENG_EP};
            stage_mix_set_slot(mix, 0, ENGS[(b / 50) & 3], (b / 50) & 7, 1);
            stage_mix_note_on(mix, 60 + ((b / 50) & 7), 115);
            syx_frame[0] = SYSEX_MFR_ID; syx_frame[1] = SYSEX_DEV_ID;
            syx_frame[2] = SYX_CMD_PATCH_GET_USER; syx_frame[3] = 0x7Fu;
            stage_sysex_handle(syx_frame, 4u, mix, fx, drum, up, sl, 0,
                               dummy_syx_send, dummy_save, dummy_save, dummy_save);
        }
    }
    return (peak_lr <= 8388608) ? 0 : -1;
}

static __attribute__((noinline)) int probe_stack_depth(
    stage_mix_t *mix, stage_fx_t *fx, fmdrum_state_t *drum,
    arranger_t *arr, arp_t *arp, seq_lite_t *seq,
    stage_user_patches_t *up, stage_setlist_store_t *sl, int *rc_out)
{
    stack_paint_below();
    *rc_out = run_worst_case_stress(mix, fx, drum, arr, arp, seq, up, sl);
    return stack_measure_below();
}

int main(void)
{
    static stage_mix_t mix;
    static stage_fx_t fx;
    static fmdrum_state_t drum;
    static arranger_t arr;
    static arp_t arp;
    static seq_lite_t seq;
    static stage_user_patches_t up;
    static stage_setlist_store_t sl;
    static sd_loader_t sdl;
    int rc = 0, stack_used;

    printf("=== Master Stage RAM Struct Sizes (bytes) ===\n");
    printf("  stage_mix_t           : %5zu B (fm=%zu, va=%zu, org=%zu, ep=%zu)\n",
           sizeof(mix), sizeof(fm_state_t), sizeof(va_state_t), sizeof(organ_state_t), sizeof(ep_state_t));
    printf("  stage_fx_t            : %5zu B\n", sizeof(fx));
    printf("  fmdrum_state_t        : %5zu B\n", sizeof(drum));
    printf("  arranger_t            : %5zu B\n", sizeof(arr));
    printf("  arp_t                 : %5zu B\n", sizeof(arp));
    printf("  seq_lite_t            : %5zu B\n", sizeof(seq));
    printf("  stage_user_patches_t  : %5zu B (user_patch_t=%zu B)\n", sizeof(up), sizeof(user_patch_t));
    printf("  stage_setlist_store_t : %5zu B\n", sizeof(sl));
    printf("  sd_loader_t           : %5zu B\n", sizeof(sdl));

    stack_used = probe_stack_depth(&mix, &fx, &drum, &arr, &arp, &seq, &up, &sl, &rc);
    printf("=== Worst-Case Stress & Stack High-Water Mark ===\n");
    printf("  stress_result         : %s\n", rc == 0 ? "PASS (24-bit bounded, zero overflow)" : "FAIL");
    printf("  peak_stack_used       : %d B / %d B user stack (AC791N)\n",
           stack_used, 24320);
    return rc;
}
