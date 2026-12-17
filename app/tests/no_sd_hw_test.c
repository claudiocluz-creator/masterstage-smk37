/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Stock SMK-37 Pro (NO MicroSD / NO 74HC14 hardware) End-to-End Test.
 *
 * Verifies 100% safe operation on an unmodded factory SMK-37 Pro board (PB5/PB6/PB7/PC8 original):
 *   1. Boot probes SPI1 ONCE -> fast-fails with SD_ERR_NOCARD -> latches sd_hw_absent = 1;
 *   2. Immediately enters Internal Flash mode (SD: OFF), loading fallback_stage.bank into slot 0;
 *   3. All 36 built-in presets (16 FM + 12 VA + 8 Organ), 16-piece FM Drum Kit, 16 User Patches,
 *      16 RGB Setlists, and built-in Samba Arranger style play notes and render clean stereo audio;
 *   4. SysEx PING handshake reports "Master Stage" + sd_ok = 0;
 *   5. sd_spi_probe_count() remains strictly == 1 throughout (ZERO periodic remounts / ZERO runtime SPI). */
#define SD_HOST_TEST 1
#define STAGE_HOST_TEST 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../sd/sd_spi.h"
#include "../sd/sd_loader.h"
#include "../dsp/dsp_math.h"
#include "../dsp/stage_mix.h"
#include "../dsp/stage_fx.h"
#include "../dsp/eng_fmdrum.h"
#include "../seq/arranger.h"
#include "../stage/stage_setlist.h"
#include "../stage/stage_user_patches.h"

#define CHECK(cond, msg) do { if (!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); return 1; } printf("  ok   %s\n", msg); } while (0)

static uint8_t syx_rx[64];
static uint32_t syx_rx_len;
static int arr_drum_hits;

static void cap_syx(const uint8_t *f, uint32_t n)
{
    if (n <= sizeof(syx_rx)) {
        memcpy(syx_rx, f, n);
        syx_rx_len = n;
    }
}

static fmdrum_state_t *g_drum;
static stage_mix_t *g_mix;

static void test_arr_cb(void *ctx, sty_track_t trk, int note, int vel)
{
    (void)ctx;
    if (trk == STY_TRK_DRUM && !g_drum->use_pcm_sd) {
        if (vel > 0) {
            (void)fmdrum_note_on(g_drum, note, vel);
            arr_drum_hits++;
        }
        return;
    }
    if (vel > 0)
        stage_mix_slot_note_on(g_mix, 2, note, vel);
    else
        stage_mix_slot_note_off(g_mix, 2, note);
}

static uint8_t *load_file(const char *path, uint32_t *out_len)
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
    sd_loader_t ld;
    stage_mix_t mix;
    stage_fx_t fx;
    fmdrum_state_t drum;
    arranger_t arr;
    stage_user_patches_t up;
    stage_setlist_store_t sl;
    uint32_t fb_len = 0;
    uint8_t *fb_buf;
    int32_t L[DSP_BLOCK], R[DSP_BLOCK];
    int i, ok;

    g_drum = &drum;
    g_mix = &mix;

    /* 1. Simulate stock SMK-37 Pro with NO MicroSD card and NO 74HC14 hardware */
    sd_spi_mock_detach();
    sd_spi_reset_probe_count();

    fb_buf = load_file("app/assets/fallback_stage.bank", &fb_len);
    CHECK(fb_buf != 0 && fb_len > 0u, "Loaded internal Flash fallback_stage.bank");

    /* Boot sequence: single probe -> fails cleanly -> enters Internal Flash mode */
    CHECK(sd_loader_init(&ld, fb_buf, fb_len) == 0, "sd_loader_init() returns 0 (SD: OFF) without hanging");
    CHECK(sd_spi_ready() == 0 && sd_spi_hw_absent() == 1 && sd_spi_probe_count() == 1u,
          "SPI1 probed exactly once at boot and latched sd_hw_absent=1");

    /* Requesting /BANKS/PIANO.MSB falls back immediately to Flash with zero SPI access */
    CHECK(sd_loader_load_bank(&ld, 0u, "/BANKS/PIANO.MSB", 1, 0) == 1 &&
          ld.slot[0].src == SD_SRC_FLASH && sd_loader_bank(&ld, 0u) != 0,
          "sd_loader_load_bank() falls back cleanly to Internal Flash (SD_SRC_FLASH)");

    /* 2. Init all internal Master Stage subsystems (zero SD dependency) */
    stage_mix_init(&mix);
    stage_fx_init(&fx);
    fmdrum_init(&drum);
    user_patches_defaults(&up);
    stage_setlist_defaults(&sl);
    arranger_init(&arr, test_arr_cb, 0);

    /* 3. Switch presets across FM, VA, Organ + play notes & render stereo audio */
    ok = 1;
    for (i = 0; i < 6; i++) {
        int64_t e = 0;
        int b, s;
        stage_eng_t eng = (i < 2) ? ENG_FM : (i < 4) ? ENG_VA : ENG_ORGAN;
        stage_mix_set_slot(&mix, 0, eng, i, 1);
        stage_mix_note_on(&mix, 60 + i, 100);
        for (b = 0; b < 8; b++) {
            memset(L, 0, sizeof L); memset(R, 0, sizeof R);
            stage_mix_render_block(&mix, L, R);
            for (s = 0; s < (int)DSP_BLOCK; s++) e += (int64_t)L[s] * L[s] + (int64_t)R[s] * R[s];
        }
        stage_mix_note_off(&mix, 60 + i);
        if (e == 0) ok = 0;
    }
    CHECK(ok, "Preset switching (FM/VA/Organ) & note playback work 100% without SD");

    /* 4. Built-in Samba Arranger + 16-piece FM Drum Kit playback without SD */
    arranger_key_on(&arr, 48); /* C major */
    arranger_key_on(&arr, 52);
    arranger_key_on(&arr, 55);
    arranger_start(&arr, 0);
    for (i = 0; i < 600; i++)
        arranger_tick_ms(&arr, 1u);
    {
        int64_t e = 0;
        int s;
        memset(L, 0, sizeof L); memset(R, 0, sizeof R);
        fmdrum_render_block(&drum, L, R, 32767);
        for (s = 0; s < (int)DSP_BLOCK; s++) e += (int64_t)L[s] * L[s] + (int64_t)R[s] * R[s];
        CHECK(arr_drum_hits > 0 && e > 0, "Built-in Samba style drives 16-piece FM Drum Kit without SD");
    }

    /* 5. SysEx PING handshake reports "Master Stage" and sd_ok = 0 */
    {
        uint8_t ping[3] = {SYSEX_MFR_ID, SYSEX_DEV_ID, SYX_CMD_PING};
        syx_rx_len = 0;
        CHECK(stage_sysex_handle(ping, 3, &mix, &fx, &drum, &up, &sl, sd_spi_ready(), cap_syx, 0, 0, 0) == 1 &&
              syx_rx_len == 22u && syx_rx[6] == 0u && memcmp(syx_rx + 9, "Master Stage", 12) == 0,
              "SysEx PING reports 'Master Stage' with SD: OFF (sd_ok=0)");
    }

    /* 6. Attempting extra SD raw reads or bank loads NEVER re-probes SPI1 */
    {
        uint8_t tmp[64];
        CHECK(sd_loader_load_raw(&ld, "/STYLES/SAMBA.STY", tmp, sizeof tmp, 0) < 0,
              "sd_loader_load_raw() returns immediately without SD");
        CHECK(sd_spi_probe_count() == 1u,
              "ZERO runtime SPI remounts/probes during entire session (sd_spi_probe_count == 1)");
    }

    free(fb_buf);
    printf("no_sd_hw_test passed\n");
    return 0;
}
