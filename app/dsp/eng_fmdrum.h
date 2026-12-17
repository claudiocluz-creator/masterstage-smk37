/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — 16-Piece Editable FM Drum Kit Engine (Phase 5 Final).
 *
 * Pure mathematical FM synthesis (zero PCM samples required, ~384 B kit in Flash/FL_DATA):
 *   Mapped to Pads 0..15 in DRUMS mode, GM MIDI notes 36..51 (C1..D#2), and Arranger fallback drums.
 *   All 16 pieces are individually editable (Pitch, Sweep, Decay, Mod Index, Noise/FB, Volume, Pan)
 *   and persisted in FL_DATA (OBJ_FM_DRUMKIT), with live RAM state in .pool (0 B added to .bss). */
#ifndef ENG_FMDRUM_H
#define ENG_FMDRUM_H

#include <stdint.h>

#define FMDRUM_MAGIC   0x31444D46u  /* "FMD1" */
#define FMDRUM_NPIECES 16u
#define FMDRUM_NVOICES 6u
#define FMDRUM_GM_BASE 36           /* C1 (36) .. D#2 (51) */

enum {
    FMDRUM_MODE_TONE     = 0,  /* FM sine + pitch sweep (Kicks, Toms, Congas) */
    FMDRUM_MODE_SNARE    = 1,  /* FM body + shaped noise burst (Snare, Rimshot, Clap) */
    FMDRUM_MODE_METALLIC = 2,  /* Inharmonic FM feedback + noise (Hi-Hats, Crash, Ride, Cowbell, Shaker) */
};

/* Packed 24-byte editable drum piece descriptor (aligned with SysEx 0x40/0x42 & Web MIDI editor) */
typedef struct {
    uint8_t pitch;         /* 0..127 base pitch */
    uint8_t sweep;         /* 0..100 pitch envelope sweep on attack */
    uint8_t decay;         /* 0..100 amplitude decay */
    uint8_t mod_index;     /* 0..100 FM modulation depth / brightness */
    uint8_t noise_fb;      /* 0..100 noise mix / metallic feedback */
    uint8_t volume;        /* 0..127 */
    int8_t  pan;           /* -64..+63 stereo pan (0 = center) */
    uint8_t choke_group;   /* 0 = none, 1 = hi-hat choke */
    uint8_t ratio_num;     /* modulator ratio numerator (1..32) */
    uint8_t ratio_den;     /* modulator ratio denominator (1..16) */
    uint8_t tone_mode;     /* FMDRUM_MODE_* */
    uint8_t flags;         /* reserved */
    char    name[12];      /* 11-char ASCII + NUL */
} fmdrum_piece_t;

typedef struct {
    uint32_t       magic;      /* FMDRUM_MAGIC */
    uint32_t       version;    /* 1 */
    fmdrum_piece_t p[FMDRUM_NPIECES];
} fmdrum_kit_store_t;          /* 392 bytes total (fits easily in PLAT_STORE_MAX = 3840 B) */

typedef struct {
    uint32_t ph_c, ph_m;
    uint32_t inc_c, inc_m;
    uint32_t sweep_inc;
    int32_t  amp_env;      /* Q15 */
    int32_t  mod_env;      /* Q15 */
    int32_t  sweep_env;    /* Q15 */
    int32_t  fb_prev;
    int32_t  gain_l, gain_r; /* Q15 */
    uint8_t  piece;
    uint8_t  choke_group;
    uint8_t  active;
} fmdrum_voice_t;

typedef struct {
    fmdrum_kit_store_t kit;
    fmdrum_voice_t     v[FMDRUM_NVOICES];
    uint32_t           rng;
    uint8_t            last_piece;  /* last triggered piece (0..15) for panel encoder editing */
    uint8_t            use_pcm_sd;  /* 0 = FM Drum Kit (default/fallback), 1 = SD /BANKS/DRUMS.MSB */
} fmdrum_state_t;

void fmdrum_factory_kit(fmdrum_kit_store_t *kit);
int  fmdrum_kit_valid(const fmdrum_kit_store_t *kit);
void fmdrum_init(fmdrum_state_t *d);
void fmdrum_trigger_piece(fmdrum_state_t *d, int piece_0_15, int vel_1_127);
/* Trigger via GM MIDI drum note (36..51, plus standard GM aliases like 42->ClosedHH, 46->OpenHH). */
int  fmdrum_note_on(fmdrum_state_t *d, int midi_note, int vel);
void fmdrum_panic(fmdrum_state_t *d);
int  fmdrum_active(const fmdrum_state_t *d);
/* Panel encoder edit on last_piece (K1=Pitch, K2=Sweep, K3=Decay, K4=ModIdx, K5=Noise/FB, K6=Vol, K7=Pan, K8=Mode). */
void fmdrum_edit_knob(fmdrum_state_t *d, int knob_0_7, int delta);
/* Render DSP_BLOCK (32) stereo samples, ADDING into outL/outR (2^18 mix scale). Pure 32-bit hot loop. */
void fmdrum_render_block(fmdrum_state_t *d, int32_t *outL, int32_t *outR, int32_t gain_q15);

#endif /* ENG_FMDRUM_H */
