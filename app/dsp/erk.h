/* SPDX-License-Identifier: MPL-2.0
 * Erik37: Copyright (C) 2026 M. Geisler (genkigenki/makkuro) */
/* The piano engine: fixed point, 44.1 kHz stereo, blocks of ERK_BLOCK samples. Every call runs in the audio
 * context (the app feeds it from app_render); the erk_set_* setters may come from the main loop (word writes). */
#ifndef ERK_H
#define ERK_H
#include <stdint.h>
#include "erk_bank.h"
#include "ms_bank.h"
#ifndef ERK_MODAL
#define ERK_MODAL 0            /* the hybrid and modelled modes: the host prototype only */
#endif
#if ERK_MODAL
#include "erk_modal.h"
#endif

#define ERK_FS 44100
#define ERK_BLOCK 32
#ifndef ERK_VOICES
#define ERK_VOICES 20          /* notes that may sound at once (tools/target_budget.py: the CPU) */
#endif
#define ERK_DYING 4            /* extra slots for stolen / re-struck notes fading out */
#ifndef ERK_XF_MAX
#define ERK_XF_MAX 6           /* notes crossfading two velocity layers at once (the attack's first 0.3 s) */
#endif
#define ERK_RELV 4             /* release-noise voices */
#define ERK_PADV 8             /* the pad layer's notes (erik37#6: voices of their own, two oscillators each) */
#define ERK_BODYV 16           /* the (tuned) body layer's notes: one oscillator each, pitched to the key --
                                 * more than ERK_PADV since a held chord plus sustain pedal plus a new note
                                 * can easily pass 8 at once, each one far cheaper than a sampled voice */
#define ERK_NV (ERK_VOICES + ERK_DYING + ERK_RELV)

enum { ERK_REV_OFF, ERK_REV_CHAMBER, ERK_REV_HALL, ERK_REV_CHURCH };
enum { ERK_SAMPLED, ERK_HYBRID, ERK_MODELLED };   /* sample streams only / sampled attack + modal sustain / modal */
enum { ERK_CONCERT, ERK_STUDIO, ERK_VINTAGE, ERK_JAZZ, ERK_NTONES };

typedef struct {
    int reverb;                /* ERK_REV_* */
    int rev_mix;               /* Q15 */
    int res_level;             /* Q15, sympathetic resonance (pedal down) */
    int master;                /* Q15 */
    int rel_level;             /* Q15, release noise */
    int mode;                  /* ERK_SAMPLED, ERK_HYBRID, ERK_MODELLED */
#if ERK_MODAL
    const erkm_bank *modal;    /* the partial tables (hybrid, modelled) */
#else
    const void *modal;
#endif
} erk_cfg;

void erk_init(const erk_bank *b, const erk_cfg *cfg);
void erk_init_ms(const ms_bank *mb, const erk_cfg *cfg); /* Generalized Multi-Zone Sampler (MSB1 + ERK1) */
void erk_set_sampler_env(int att_ms, int rel_ms);        /* 0 = bank native; >0 = custom Attack/Release ms */
void erk_set_cutoff_vel(int on, int floor_pct, int top_pct); /* piano only: per-note filter fixed by the
                                                               * strike's velocity, not by time -- a soft hit
                                                               * settles at floor_pct open, a hard one at
                                                               * top_pct, and it never moves after that; off
                                                               * by default */
void erk_set_layer2(int cutoff_0_100, int release_ms); /* the additive attack layer (Layer 1) only: cutoff
                                                          * 100 = open (bank default, exact bypass), 0 = dark;
                                                          * release_ms 0 = bank native fade time, >0 = custom */
void erk_note_on(int key, int vel);           /* MIDI key, velocity 1..127 */
void erk_note_off(int key);
void erk_sustain(int val);                    /* 0..127: half pedal in between */
void erk_sostenuto(int on);
void erk_soft(int val);                       /* una corda, 0..127 */
void erk_all_off(void);                       /* every note released (dampers) */
void erk_panic(void);                         /* silence now */
void erk_click(int accent);                   /* the metronome's tick */
void erk_shed(void);                          /* overload: drop the quietest released voices */
void erk_render(int32_t *lr, int frames);     /* interleaved stereo, 24 bit (+-2^23), frames a multiple of ERK_BLOCK */
void erk_render_gain(int32_t *lr, int frames, int32_t master_q12);   /* the same at the platform's MASTER gain */
int erk_active(void);

/* sound settings (any time; the reverb's change clears its tail) */
void erk_set_room(int type, int size_q15, int amount_q15);   /* size: the decay, 0 short .. 1 long */
void erk_set_width(int width_q15);
void erk_set_tone(int tone, int brilliance_q15, int una_q15);   /* brilliance 0..1 (0.5 neutral); una corda depth */
void erk_set_resonance(int level_q15);
void erk_bend(int ratio_q16);                  /* the pitch wheel: the strings' rate ratio, Q16 (65536 none) */
void erk_set_rel_level(int level_q15);
void erk_set_master(int q15);
/* the pad layer under the piano (erik37#6): its level (0: off, no pad note starts), attack and release (ms), its tone
 * (a low pass, Hz) */
void erk_set_pad(int level_q15, int attack_ms, int release_ms, int tone_hz);
int erk_pad_active(void);                     /* pad notes sounding */
/* WOOD (piano-kind banks only): a handful of fixed resonant modes excited at each note-on, decaying on their own
 * -- the cheap, Salamander-style "computed body" rather than a recorded one, at fixed pitches regardless of the
 * key struck. level_q15 0 = off (no cost at all, same as before this existed) */
void erk_set_wood(int level_q15);
/* BODY (piano-kind banks only): one small harmonic wavetable a note, pitched to the key struck and enveloped like
 * the pad layer -- the Rhodes engine's body-loop trick (eng_ep.c), reused here: unlike WOOD it tracks the note
 * and dies with it, so it can't linger as a fixed drone. A full ADSR, not just attack/release, but with no
 * sustain plateau: a struck body never holds at one level, it keeps settling the whole time the key's down, at
 * decay_ms's pace, shaped by shape_pct (0..100: 0 pure exponential/natural, 100 pure linear/constant rate, a
 * harder stop) -- then release_ms's own pace once note-off starts a fresh fall toward silence. Its own tone is
 * a peaking/bell EQ (freq_hz 60..6000, gain_db -15..+15, q_x10 3..50 i.e. Q 0.3..5.0) that bumps one frequency
 * and its neighbors, rather than a plain open/closed lowpass -- plus, after that EQ, a plain one-pole lowpass
 * cutoff (cutoff_hz 200..10000) to just open or close the whole thing */
void erk_set_body(int level_q15, int attack_ms, int decay_ms, int shape_pct, int release_ms,
                  int freq_hz, int gain_db, int q_x10, int cutoff_hz);
/* the raw sampled voices' own output level (Nord etc.), independent of WOOD and BODY, which are their own
 * separate buses and keep sounding at their own level even if this is turned all the way down */
void erk_set_sample_level(int level_q15);
/* a compressor across the whole motor-1 bus (sample + resonance + WOOD + BODY + reverb): thresh 0-100% of a
 * single full-velocity voice's own scale, ratio 1 (transparent, no cost at all) .. 20 (:1), attack/release ms */
void erk_set_compressor(int thresh_pct, int ratio, int attack_ms, int release_ms);
float erk_room_seconds(int type, int size_q15);   /* the decay the screen shows */

/* what the screen shows (written by the render once a block) */
extern volatile uint16_t erk_key_lvl[ERK_KEYS];    /* each key's sound, Q15 */
extern volatile uint32_t erk_sost_keys[3];         /* keys held up by the sostenuto (bit k - ERK_KEY0) */
extern volatile int32_t erk_sus_q15, erk_soft_q15;

/* counters for the cost model (host only) */
typedef struct {
    uint64_t voice_blocks, stream_blocks, partial_blocks, blocks, pad_blocks;
} erk_stats;
extern erk_stats erk_st;
void erk_ram(int *voices, int *modal_part, int *res, int *rev);
#endif
