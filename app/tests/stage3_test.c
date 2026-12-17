/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Phase 3 Host Unit Test:
 *  - Tonewheel Organ (drawbars, percussion, drive, Rotary/Leslie Mod Wheel ramp)
 *  - 6-Op FM Synth + 4,104-byte DX7 .syx parser
 *  - Virtual Analog / Supersaw (stereo width, SVF, ADSR, glide)
 *  - stage_mix (Layer, Split, Accomp cap, union RAM, Patch Remain)
 *  - stage_ctrl (Pickup/Soft Takeover across 3 fader banks, Local Control, Knob Latch) */
#define STAGE_HOST_TEST 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../dsp/dsp_math.h"
#include "../dsp/stage_mix.h"
#include "../stage/stage_ctrl.h"

#define CHECK(cond, msg) do { if (!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); return 1; } printf("  ok   %s\n", msg); } while (0)

static int64_t energy_of(const int32_t *buf, int n)
{
    int i;
    int64_t e = 0;
    for (i = 0; i < n; i++) {
        int64_t v = buf[i];
        e += v * v;
    }
    return e;
}

static void build_test_dx7_syx(uint8_t syx[FM_SYX_SIZE])
{
    uint8_t *v;
    int op;
    memset(syx, 0, FM_SYX_SIZE);
    syx[0] = 0xF0; syx[1] = 0x43; syx[2] = 0x00; syx[3] = 0x09; syx[4] = 0x20; syx[5] = 0x00;
    syx[4103] = 0xF7;
    /* Populate voice #3 (offset 6 + 3*128) */
    v = syx + 6 + 3 * 128;
    for (op = 0; op < 6; op++) {
        uint8_t *b = v + (5 - op) * 17;
        b[0] = 95; b[1] = 50; b[2] = 25; b[3] = 60;
        b[4] = 99; b[5] = 80; b[6] = 0;  b[7] = 0;
        b[12] = (uint8_t)(7 << 3); /* detune 0 */
        b[14] = (op == 0 || op == 2) ? 99 : 65;
        b[15] = (uint8_t)((op == 3 ? 14 : 1) << 1); /* ratio */
    }
    v[110] = 4; /* Alg 5 */
    v[111] = 5; /* Feedback 5 */
    memcpy(v + 118, "STAGE EP  ", 10);
}

int main(void)
{
    stage_mix_t mix;
    stage_ctrl_t ctrl;
    int32_t L[DSP_BLOCK], R[DSP_BLOCK];
    int b;
    int64_t eL = 0, eR = 0, eDiff = 0;

    /* 1. Tonewheel Organ + Rotary/Leslie ramp */
    stage_mix_init(&mix);
    stage_mix_set_slot(&mix, 0, ENG_ORGAN, 0, 0);
    stage_mix_note_on(&mix, 60, 100);
    stage_mix_note_on(&mix, 64, 100);
    stage_mix_note_on(&mix, 67, 100);
    {
        int32_t spd_slow = mix.slot[0].u.organ.horn_spd;
        stage_mix_mod_wheel(&mix, 127); /* fast rotary */
        for (b = 0; b < 600; b++) { /* ~0.43s of ~1s Leslie mechanical ramp */
            memset(L, 0, sizeof L); memset(R, 0, sizeof R);
            stage_mix_render_block(&mix, L, R);
            eL += energy_of(L, DSP_BLOCK);
            eR += energy_of(R, DSP_BLOCK);
        }
        CHECK(eL > 0 && eR > 0, "Tonewheel Organ renders non-zero stereo audio");
        CHECK(mix.slot[0].u.organ.horn_spd > (spd_slow * 5) / 4, "Rotary/Leslie horn ramps up smoothly on Mod Wheel");
    }

    /* 2. FM 6-Op DX7 + .syx 4104-byte bank parse */
    {
        uint8_t syx[FM_SYX_SIZE];
        build_test_dx7_syx(syx);
        stage_mix_set_slot(&mix, 0, ENG_FM, 0, 0);
        CHECK(fm_load_syx(&mix.slot[0].u.fm, syx, FM_SYX_SIZE, 3) == 0, "DX7 4104-byte .syx bank parses cleanly");
        CHECK(strcmp(mix.slot[0].u.fm.patch.name, "STAGE EP  ") == 0 &&
              mix.slot[0].u.fm.patch.algorithm == 4 &&
              mix.slot[0].u.fm.patch.feedback == 5, "DX7 .syx patch name, algorithm and feedback decoded");
        stage_mix_note_on(&mix, 60, 110);
        eL = 0;
        for (b = 0; b < 40; b++) {
            memset(L, 0, sizeof L); memset(R, 0, sizeof R);
            stage_mix_render_block(&mix, L, R);
            eL += energy_of(L, DSP_BLOCK);
        }
        CHECK(eL > 0, "FM 6-Op engine renders audio from .syx patch");
    }

    /* 3. VA / Supersaw (stereo spread + glide + SVF) */
    {
        uint32_t inc_start;
        stage_mix_set_slot(&mix, 0, ENG_VA, 0, 0); /* Supersaw Pad */
        mix.slot[0].u.va.p.glide = 40;
        stage_mix_note_on(&mix, 48, 100);
        stage_mix_note_on(&mix, 60, 100);
        inc_start = mix.slot[0].u.va.v[1].cur_inc;
        eL = eR = eDiff = 0;
        for (b = 0; b < 40; b++) {
            int s;
            memset(L, 0, sizeof L); memset(R, 0, sizeof R);
            stage_mix_render_block(&mix, L, R);
            eL += energy_of(L, DSP_BLOCK);
            eR += energy_of(R, DSP_BLOCK);
            for (s = 0; s < (int)DSP_BLOCK; s++)
                eDiff += (int64_t)(L[s] - R[s]) * (int64_t)(L[s] - R[s]);
        }
        CHECK(eL > 0 && eR > 0 && eDiff > 0, "VA Supersaw renders wide stereo audio (L != R)");
        CHECK(mix.slot[0].u.va.v[1].cur_inc > inc_start, "VA Glide/Portamento advances pitch smoothly");
    }

    /* 4. Layer / Split routing & Accompaniment 3-sound cap */
    stage_mix_init(&mix);
    stage_mix_set_mode(&mix, PERF_SPLIT, 60);
    stage_mix_set_slot(&mix, 0, ENG_FM, 0, 0);    /* Right hand (>= C4) */
    stage_mix_set_slot(&mix, 1, ENG_ORGAN, 0, 0); /* Left hand (< C4) */
    stage_mix_note_on(&mix, 48, 100); /* C3 -> Slot 1 Organ */
    stage_mix_note_on(&mix, 72, 100); /* C5 -> Slot 0 FM */
    CHECK(organ_active(&mix.slot[1].u.organ) == 1 && fm_active(&mix.slot[0].u.fm) == 1,
          "Split routes left hand to Slot B (Organ) and right hand to Slot A (FM)");
    stage_mix_set_mode(&mix, PERF_ACCOMP, 60);
    CHECK(mix.slot[1].muted == 1, "Accompaniment mode pauses Slot B layer to enforce max 3 active sounds");

    /* 5. Patch Remain across engine switch (Organ -> FM while sustain held) */
    stage_mix_init(&mix);
    stage_mix_set_mode(&mix, PERF_SINGLE, 60);
    stage_mix_set_slot(&mix, 0, ENG_ORGAN, 0, 0);
    stage_mix_sustain(&mix, 127);
    stage_mix_note_on(&mix, 60, 100);
    stage_mix_note_off(&mix, 60);
    stage_mix_set_slot(&mix, 0, ENG_FM, 0, 1); /* patch_remain = 1 */
    CHECK(mix.slot[1].is_remain_tail == 1 && mix.slot[1].eng == ENG_ORGAN && organ_active(&mix.slot[1].u.organ) == 1,
          "Patch Remain preserves sustained Organ voice when switching to FM");
    stage_mix_note_on(&mix, 67, 100);
    CHECK(fm_active(&mix.slot[0].u.fm) == 1 && stage_mix_active_voices(&mix) == 2,
          "New note plays on FM while old Organ voice remains active");
    stage_mix_sustain(&mix, 0);
    for (b = 0; b < 80; b++) {
        memset(L, 0, sizeof L); memset(R, 0, sizeof R);
        stage_mix_render_block(&mix, L, R);
    }
    CHECK(mix.slot[1].is_remain_tail == 0 && mix.slot[1].eng == ENG_NONE,
          "Patch Remain tail slot auto-releases after sustain lifted and voices decay");

    /* 6. Pickup / Soft Takeover across 3 Fader Banks */
    stage_ctrl_init(&ctrl);
    {
        uint8_t val = 0;
        /* Mixer fader 0 target is 100. Physical starts at 20 -> must NOT jump! */
        CHECK(stage_ctrl_fader_input(&ctrl, 0, 20, &val) == 0 && val == 100 && ctrl.pickup[0].dir == 1,
              "Soft Takeover blocks jump when physical fader (20) is below target (100), dir=+1");
        CHECK(stage_ctrl_fader_input(&ctrl, 0, 60, &val) == 0 && val == 100,
              "Soft Takeover still waiting at 60 (target 100)");
        CHECK(stage_ctrl_fader_input(&ctrl, 0, 105, &val) == 1 && val == 105 && ctrl.pickup[0].caught == 1,
              "Soft Takeover catches when crossing target (60 -> 105)");
        /* Switch to Drawbars bank -> pickup disarms! */
        stage_ctrl_set_fader_bank(&ctrl, FADER_BANK_DRAWBARS);
        CHECK(ctrl.pickup[0].caught == 0, "Switching fader bank disarms Soft Takeover");
        CHECK(stage_ctrl_fader_input(&ctrl, 0, 90, &val) == 0 && val == 127,
              "Drawbar 0 (127) protected from jump when fader moves to 90");
    }

    /* 7. Local Control & Knob Latch */
    CHECK(stage_ctrl_local_effective(&ctrl) == 1, "Local Control defaults to On");
    stage_ctrl_set_local_global(&ctrl, 0);
    CHECK(stage_ctrl_local_effective(&ctrl) == 0, "Local Control Global Off decouples internal engines");
    stage_ctrl_set_local_preset(&ctrl, 1);
    CHECK(stage_ctrl_local_effective(&ctrl) == 1, "Local Control Per-Preset override takes precedence");
    {
        uint8_t cc = 0, cv = 0;
        CHECK(stage_ctrl_knob_delta(&ctrl, 0, 3, &cc, &cv) == 0, "Knob Latch off -> encoder drives internal engine");
        stage_ctrl_set_knob_latch(&ctrl, KNOB_MODE_MIDI_CC);
        CHECK(stage_ctrl_knob_delta(&ctrl, 0, 3, &cc, &cv) == 1 && cc == 16 && cv == 70,
              "Knob Latch on -> encoder transmits external MIDI CC 16 (64 -> 70)");
    }

    printf("stage3_test passed (sizeof stage_synth_u = %u B, sizeof stage_mix_t = %u B)\n",
           (unsigned)sizeof(stage_synth_u), (unsigned)sizeof(stage_mix_t));
    return 0;
}
