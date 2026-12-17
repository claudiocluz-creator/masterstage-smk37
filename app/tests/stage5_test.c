/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Phase 5 Host Unit Test:
 *  - 16 FM presets, 12 VA presets, 8 Organ presets
 *  - 16 Editable User Patches in FL_DATA
 *  - Bidirectional MIDI SysEx (F0 7D 37 ... F7): PING, LIVE, USER SAVE/GET, DX7 128B/155B, SETLIST
 *  - Validation of generated fallback_stage.bank & SD_CARD_TEMPLATE assets */
#define STAGE_HOST_TEST 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../dsp/dsp_math.h"
#include "../dsp/ms_bank.h"
#include "../dsp/stage_mix.h"
#include "../dsp/stage_fx.h"
#include "../seq/arranger.h"
#include "../stage/stage_setlist.h"
#include "../stage/stage_user_patches.h"

#define CHECK(cond, msg) do { if (!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); return 1; } printf("  ok   %s\n", msg); } while (0)

static uint8_t last_tx[320];
static uint32_t last_tx_len;
static int up_saves, sl_saves, drm_saves;

static void mock_syx_send(const uint8_t *frame, uint32_t len)
{
    if (len <= sizeof(last_tx)) {
        memcpy(last_tx, frame, len);
        last_tx_len = len;
    }
}
static void mock_save_up(void)  { up_saves++; }
static void mock_save_sl(void)  { sl_saves++; }
static void mock_save_drm(void) { drm_saves++; }

static uint8_t *read_file_all(const char *path, uint32_t *out_len)
{
    FILE *f = fopen(path, "rb");
    long sz;
    uint8_t *b;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = (uint8_t *)malloc((size_t)sz);
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        free(b);
        b = 0;
    }
    fclose(f);
    if (out_len) *out_len = (uint32_t)sz;
    return b;
}

int main(void)
{
    stage_mix_t mix;
    stage_fx_t fx;
    fmdrum_state_t drum;
    stage_user_patches_t up;
    stage_setlist_store_t sl;
    int32_t L[DSP_BLOCK], R[DSP_BLOCK];
    int i, ok_all = 1;

    stage_mix_init(&mix);
    stage_fx_init(&fx);
    fmdrum_init(&drum);
    user_patches_defaults(&up);
    stage_setlist_defaults(&sl);

    /* 1. Verify all 16 FM, 12 VA, 8 Organ built-in presets produce audio & valid names */
    for (i = 0; i < FM_NPRESETS; i++) {
        int64_t e = 0;
        int b, s;
        stage_mix_set_slot(&mix, 0, ENG_FM, i, 0);
        stage_mix_note_on(&mix, 60, 100);
        for (b = 0; b < 10; b++) {
            memset(L, 0, sizeof L); memset(R, 0, sizeof R);
            stage_mix_render_block(&mix, L, R);
            for (s = 0; s < (int)DSP_BLOCK; s++) e += (int64_t)L[s] * L[s];
        }
        if (e == 0 || !fm_preset_name(i)[0]) ok_all = 0;
    }
    CHECK(ok_all, "All 16 built-in FM presets render non-zero audio");

    for (i = 0; i < VA_NPRESETS; i++) {
        int64_t e = 0;
        int b, s;
        stage_mix_set_slot(&mix, 0, ENG_VA, i, 0);
        stage_mix_note_on(&mix, 60, 100);
        for (b = 0; b < 10; b++) {
            memset(L, 0, sizeof L); memset(R, 0, sizeof R);
            stage_mix_render_block(&mix, L, R);
            for (s = 0; s < (int)DSP_BLOCK; s++) e += (int64_t)L[s] * L[s];
        }
        if (e == 0 || !va_preset_name(i)[0]) ok_all = 0;
    }
    CHECK(ok_all, "All 12 built-in VA presets render non-zero audio");

    for (i = 0; i < ORG_NPRESETS; i++) {
        int64_t e = 0;
        int b, s;
        stage_mix_set_slot(&mix, 0, ENG_ORGAN, i, 0);
        stage_mix_note_on(&mix, 60, 100);
        for (b = 0; b < 10; b++) {
            memset(L, 0, sizeof L); memset(R, 0, sizeof R);
            stage_mix_render_block(&mix, L, R);
            for (s = 0; s < (int)DSP_BLOCK; s++) e += (int64_t)L[s] * L[s];
        }
        if (e == 0 || !organ_preset_name(i)[0]) ok_all = 0;
    }
    CHECK(ok_all, "All 8 built-in Organ drawbar presets render non-zero audio");

    /* 2. 16 Editable User Patches size & capture/apply (with 4 FX + 4-Band EQ + Limiter) */
    CHECK(sizeof(stage_fx_params_t) == 24u, "stage_fx_params_t is packed 24 bytes exact");
    CHECK(sizeof(user_patch_t) == 148u, "user_patch_t is 148 bytes exact (aligned with Web MIDI editor)");
    CHECK(sizeof(stage_user_patches_t) <= 3840u, "16 User Patches store fits inside PLAT_STORE_MAX (3840 B)");
    stage_mix_set_slot(&mix, 0, ENG_VA, 3, 0);
    mix.slot[0].u.va.p.cutoff = 88;
    fx.p.chorus_mix = 55; fx.p.delay_mix = 40; fx.p.mod_type = FX_MOD_PHASER; fx.p.eq_gain[0] = 6; fx.p.eq_gain[3] = -4;
    user_patch_capture_slot(&mix, &fx, 0, "MY LEAD", &up.p[5]);
    stage_mix_set_slot(&mix, 0, ENG_ORGAN, 0, 0);
    stage_fx_defaults(&fx.p);
    user_patch_apply_slot(&mix, &fx, 0, &up.p[5], 1);
    CHECK(mix.slot[0].eng == ENG_VA && mix.slot[0].u.va.p.cutoff == 88 &&
          fx.p.chorus_mix == 55 && fx.p.mod_type == FX_MOD_PHASER && fx.p.eq_gain[0] == 6,
          "User Patch capture/apply restores VA + Chorus/Delay/Phaser + 4-Band EQ");

    /* 2b. Verify FX Chain (Chorus + Delay Normal vs Ping-Pong + Phaser + 4-Band EQ + Soft-Limiter) */
    {
        int32_t buf[2 * 64];
        int k, clipped = 0;
        for (k = 0; k < 64; k++) {
            buf[2 * k]     = 8000000; /* hot +0 dBFS input to engage soft-limiter */
            buf[2 * k + 1] = -8000000;
        }
        fx.p.limiter_on = 1;
        stage_fx_process_24(&fx, buf, 64);
        for (k = 0; k < 128; k++)
            if (buf[k] > 8388607 || buf[k] < -8388607) clipped = 1;
        CHECK(!clipped && buf[120] < 7900000, "Master FX + 4-Band EQ + Soft-Limiter processes safely without clipping");

        /* Delay Normal (L->L only) vs Ping-Pong (L->R cross-feedback) */
        stage_fx_init(&fx);
        fx.p.delay_mix = 80; fx.p.delay_time = 0; fx.p.delay_fb = 60; fx.p.reverb_mix = 0; fx.p.limiter_on = 0;
        fx.p.delay_pingpong = 0; /* Normal: impulse on L must NOT leak to R */
        {
            int32_t tap[2 * 2400];
            int64_t r_norm = 0, r_pp = 0;
            memset(tap, 0, sizeof tap);
            tap[0] = 4000000; tap[2] = 4000000; /* L-only impulse */
            stage_fx_process_24(&fx, tap, 2400);
            for (k = 0; k < 2400; k++) r_norm += tap[2 * k + 1] < 0 ? -tap[2 * k + 1] : tap[2 * k + 1];

            stage_fx_clear(&fx);
            fx.p.delay_pingpong = 1; /* Ping-Pong: L impulse crosses into R on feedback */
            memset(tap, 0, sizeof tap);
            tap[0] = 4000000; tap[2] = 4000000;
            stage_fx_process_24(&fx, tap, 2400);
            for (k = 0; k < 2400; k++) r_pp += tap[2 * k + 1] < 0 ? -tap[2 * k + 1] : tap[2 * k + 1];
            CHECK(r_norm == 0 && r_pp > 0, "Delay Normal keeps L/R isolated; Ping-Pong cross-feeds L <-> R");
        }
    }

    /* 2c. Verify VA Poly / Mono / Legato + Last-Note Priority & Default Monophonic Presets */
    {
        va_state_t va;
        int32_t env_before;
        va_init(&va);
        va_preset(&va, 4); /* Mini Lead -> VA_LEGATO */
        CHECK(va.p.poly_mode == VA_LEGATO, "Mini Lead defaults to VA_LEGATO");
        va_preset(&va, 6); /* Sub/Moog Bass -> VA_MONO */
        CHECK(va.p.poly_mode == VA_MONO, "Sub/Moog Bass defaults to VA_MONO");

        va_preset(&va, 4); /* VA_LEGATO test */
        va_note_on(&va, 60, 100);
        for (i = 0; i < 12; i++) { memset(L, 0, sizeof L); memset(R, 0, sizeof R); va_render_block(&va, L, R, 32767); }
        env_before = va.v[0].amp_env;
        va_note_on(&va, 67, 100); /* overlap while C4 held -> legato, no envelope reset, single voice */
        CHECK(va_active(&va) == 1 && va.v[0].key == 67 && va.v[0].amp_env == env_before,
              "VA Legato glides single voice without resetting envelope");
        va_note_off(&va, 67); /* release G4 -> last-note priority returns to C4! */
        CHECK(va_active(&va) == 1 && va.v[0].key == 60,
              "VA Last-Note Priority returns cleanly to previous held note (C4)");
    }

    /* 2d. Verify 16-Piece Editable FM Drum Kit (all 16 pieces, choke group, knob edit, FL_DATA store size) */
    {
        int d_ok = 1;
        CHECK(sizeof(fmdrum_piece_t) == 24u, "fmdrum_piece_t is packed 24 bytes exact");
        CHECK(sizeof(fmdrum_kit_store_t) == 392u && sizeof(fmdrum_kit_store_t) <= 3840u,
              "fmdrum_kit_store_t (392 B) fits cleanly in FL_DATA (OBJ_FM_DRUMKIT)");
        for (i = 0; i < (int)FMDRUM_NPIECES; i++) {
            int64_t e = 0;
            int b, s;
            fmdrum_panic(&drum);
            fmdrum_trigger_piece(&drum, i, 110);
            for (b = 0; b < 8; b++) {
                memset(L, 0, sizeof L); memset(R, 0, sizeof R);
                fmdrum_render_block(&drum, L, R, 32767);
                for (s = 0; s < (int)DSP_BLOCK; s++) e += (int64_t)L[s] * L[s] + (int64_t)R[s] * R[s];
            }
            if (e == 0 || !drum.kit.p[i].name[0]) d_ok = 0;
        }
        CHECK(d_ok, "All 16 FM Drum Kit pieces render non-zero stereo audio");

        /* Hi-Hat Choke Group: Open HH (6) choked immediately by Closed HH (5) */
        fmdrum_panic(&drum);
        fmdrum_trigger_piece(&drum, 6, 110); /* Open HH (choke=1) */
        fmdrum_trigger_piece(&drum, 5, 110); /* Closed HH (choke=1) */
        CHECK(fmdrum_active(&drum) == 1 && drum.last_piece == 5u,
              "FM Drum Kit Closed HH chokes Open HH (choke group 1)");

        /* Panel encoder K1..K8 edit on last triggered piece (Closed HH factory pitch = 86 -> +5 = 91) */
        fmdrum_edit_knob(&drum, 0, 5); /* Pitch +5 */
        CHECK(drum.kit.p[5].pitch == 91u, "Panel encoder K1 edits last FM drum piece pitch live");
        fmdrum_factory_kit(&drum.kit);
    }

    /* 3. SysEx Protocol: PING, PATCH_GET_USER, PATCH_SAVE_USER, DX7 155B VCED, SETLIST_GET, DRUMKIT 0x40-0x42 */
    {
        uint8_t ping[3] = {SYSEX_MFR_ID, SYSEX_DEV_ID, SYX_CMD_PING};
        last_tx_len = 0;
        CHECK(stage_sysex_handle(ping, 3, &mix, &fx, &drum, &up, &sl, 1, mock_syx_send, mock_save_up, mock_save_sl, mock_save_drm) == 1 &&
              last_tx_len == 22 && last_tx[3] == 0x81u && last_tx[6] == 1u &&
              memcmp(last_tx + 9, "Master Stage", 12) == 0,
              "SysEx PING replies with Master Stage v1.5 + SD/BLE/engine status");

        uint8_t get_u[4] = {SYSEX_MFR_ID, SYSEX_DEV_ID, SYX_CMD_PATCH_GET_USER, 5u};
        last_tx_len = 0;
        CHECK(stage_sysex_handle(get_u, 4, &mix, &fx, &drum, &up, &sl, 1, mock_syx_send, mock_save_up, mock_save_sl, mock_save_drm) == 1 &&
              last_tx[3] == 0x92u && last_tx_len == 6u + 2u * (uint32_t)sizeof(user_patch_t),
              "SysEx PATCH_GET_USER dumps nibble-packed 148-byte User Patch (with FX & EQ)");

        /* Round-trip that dump into User Patch slot 9 via PATCH_SAVE_USER */
        last_tx[3] = SYX_CMD_PATCH_SAVE_USER;
        last_tx[4] = 9u;
        CHECK(stage_sysex_handle(last_tx + 1, last_tx_len - 2, &mix, &fx, &drum, &up, &sl, 1, mock_syx_send, mock_save_up, mock_save_sl, mock_save_drm) == 1 &&
              up_saves == 1 && up.p[9].used == 1 && up.p[9].body.va.cutoff == 88 && up.p[9].fx.eq_gain[0] == 6,
              "SysEx PATCH_SAVE_USER round-trips VA + FX + 4-Band EQ to FL_DATA");

        /* DX7 155-byte unpacked VCED voice load -> User Patch slot 2 */
        uint8_t dx7_msg[4 + 155];
        memset(dx7_msg, 0, sizeof dx7_msg);
        dx7_msg[0] = SYSEX_MFR_ID; dx7_msg[1] = SYSEX_DEV_ID; dx7_msg[2] = SYX_CMD_DX7_VOICE_LOAD; dx7_msg[3] = 2u;
        dx7_msg[4 + 134] = 4; /* Alg 5 */
        dx7_msg[4 + 135] = 6; /* FB 6 */
        memcpy(dx7_msg + 4 + 145, "WEB DX7 EP", 10);
        CHECK(stage_sysex_handle(dx7_msg, sizeof dx7_msg, &mix, &fx, &drum, &up, &sl, 1, mock_syx_send, mock_save_up, mock_save_sl, mock_save_drm) == 1 &&
              up_saves == 2 && mix.slot[0].eng == ENG_FM && strcmp(mix.slot[0].u.fm.patch.name, "WEB DX7 EP") == 0,
              "SysEx DX7_VOICE_LOAD parses 155-byte VCED and saves to User Patch");

        /* Setlist GET */
        uint8_t get_s[4] = {SYSEX_MFR_ID, SYSEX_DEV_ID, SYX_CMD_SETLIST_GET, 0u};
        last_tx_len = 0;
        CHECK(stage_sysex_handle(get_s, 4, &mix, &fx, &drum, &up, &sl, 1, mock_syx_send, mock_save_up, mock_save_sl, mock_save_drm) == 1 &&
              last_tx[3] == 0xB1u && last_tx_len == 6u + 2u * (uint32_t)sizeof(setlist_slot_t),
              "SysEx SETLIST_GET dumps RGB Setlist slot");

        /* FM Drum Kit GET (0x42), SET (0x40), SAVE/RESET (0x41) */
        uint8_t get_d[4] = {SYSEX_MFR_ID, SYSEX_DEV_ID, SYX_CMD_DRUMKIT_GET, 0u};
        last_tx_len = 0;
        CHECK(stage_sysex_handle(get_d, 4, &mix, &fx, &drum, &up, &sl, 1, mock_syx_send, mock_save_up, mock_save_sl, mock_save_drm) == 1 &&
              last_tx[3] == 0xC2u && last_tx_len == 6u + 2u * (uint32_t)sizeof(fmdrum_piece_t),
              "SysEx DRUMKIT_GET (0x42) dumps 24-byte FM drum piece");

        /* Modify pitch in dump to 44 (0x2C -> nibbles 0x0C, 0x02) and send back as DRUM_PIECE_SET (0x40) on piece 1 */
        last_tx[3] = SYX_CMD_DRUM_PIECE_SET;
        last_tx[4] = 1u;
        last_tx[5] = 0x0Cu; last_tx[6] = 0x02u;
        CHECK(stage_sysex_handle(last_tx + 1, last_tx_len - 2, &mix, &fx, &drum, &up, &sl, 1, mock_syx_send, mock_save_up, mock_save_sl, mock_save_drm) == 1 &&
              drum.kit.p[1].pitch == 44u && drum.last_piece == 1u,
              "SysEx DRUM_PIECE_SET (0x40) updates piece live and auditions");

        uint8_t save_d[4] = {SYSEX_MFR_ID, SYSEX_DEV_ID, SYX_CMD_DRUMKIT_SAVE, 1u}; /* factory reset + save */
        CHECK(stage_sysex_handle(save_d, 4, &mix, &fx, &drum, &up, &sl, 1, mock_syx_send, mock_save_up, mock_save_sl, mock_save_drm) == 1 &&
              drm_saves == 1 && drum.kit.p[1].pitch == 29u,
              "SysEx DRUMKIT_SAVE (0x41) resets factory kit and persists to FL_DATA");
    }

    /* 4. Validate generated fallback_stage.bank & SD_CARD_TEMPLATE assets */
    {
        uint32_t len = 0;
        uint8_t *buf;
        ms_bank mb;
        arranger_t arr;

        buf = read_file_all("app/assets/fallback_stage.bank", &len);
        CHECK(buf != 0 && len < 80000u && ms_bank_open(&mb, buf, len) == 0 && mb.nzones == 9,
              "fallback_stage.bank (~70 KiB) opens cleanly via ms_bank");
        free(buf);

        buf = read_file_all("SD_CARD_TEMPLATE/BANKS/DRUMS.MSB", &len);
        CHECK(buf != 0 && ms_bank_open(&mb, buf, len) == 0 && mb.is_msb1 == 1 && mb.kind == MS_KIND_DRUMKIT,
              "SD_CARD_TEMPLATE/BANKS/DRUMS.MSB validates as MSB1 Drum Kit");
        free(buf);

        buf = read_file_all("SD_CARD_TEMPLATE/DX7/CLASSICS.SYX", &len);
        CHECK(buf != 0 && len == 4104u && fm_load_syx(&mix.slot[0].u.fm, buf, len, 0) == 0,
              "SD_CARD_TEMPLATE/DX7/CLASSICS.SYX (4104 B) loads cleanly");
        free(buf);

        buf = read_file_all("SD_CARD_TEMPLATE/STYLES/SAMBA.STY", &len);
        arranger_init(&arr, 0, 0);
        CHECK(buf != 0 && arranger_load_sty(&arr, buf, len) == 0,
              "SD_CARD_TEMPLATE/STYLES/SAMBA.STY validates as MST1 style");
        free(buf);
    }

    printf("stage5_test passed (sizeof stage_user_patches_t = %u B)\n", (unsigned)sizeof(stage_user_patches_t));
    return 0;
}
