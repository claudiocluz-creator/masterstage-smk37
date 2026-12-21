/* SPDX-License-Identifier: MPL-2.0
 * Erik37: Copyright (C) 2026 M. Geisler (genkigenki/makkuro) */
/* Erik37: a grand piano for the M-Vave SMK-37 (and the FM-1). The keys (velocity through the touch curve), the
 * pedals (the PEDAL jack, SEQ REC, SCALE, CHORD, the mod wheel, MIDI), the pitch wheel, the voices and the user
 * presets (the pads), the settings and their pages; the engine (dsp/erk.c) renders in the audio interrupt. Part of
 * fm1-base's unity build (device/unity.c, host/plat_host.c): gfx.c and announce.c are in scope; draw.c, ui.c and
 * boot.c are this app's. */
#include "dsp/erk.h"
#include "erk_bank_data.h"
#if BOARD_SMK37
#include "dsp/stage_mix.h"
#include "dsp/stage_fx.h"
#include "dsp/eng_fmdrum.h"
/* the user-uploaded bank's home: plat_data's own window (boards/smk37/fm1_flash_map.h's FL_BIG_LO/HI) --
 * a literal, not an include, because the host build (base/tools/build.py build_host) never puts boards/ on
 * its include path (it simulates plat_data generically, with no real flash map at all) */
#define USER_BANK_LO 0x000C2000u
#define USER_BANK_HI 0x000EA000u
#if defined(__has_include) && __has_include("dsp/local_banks/nord_grand1_bank.h")
#define MS_LOCAL_BANKS 1
#include "dsp/local_banks/nord_grand1_bank.h"
#include "dsp/local_banks/brass_ens_bank.h"
#else
#define MS_LOCAL_BANKS 0
#endif
#if MS_LOCAL_BANKS
#define MS_LOCAL_NPRESETS 3  /* 0: Nord Grand 1, 1: Brass Ens, 2: SD / USB RAM (Piano 1 / Nord Piano 5 removed to free ~174 KB Flash) */
#else
#define MS_LOCAL_NPRESETS 4  /* 0: Concert, 1: Bright, 2: M1 Piano, 3: Felt (M1_BANK fallback board) */
#endif
#include "sd/sd_spi.c"
#include "sd/sd_fat32.c"
#include "sd/sd_loader.c"
#include "stage/stage_ctrl.c"
#include "seq/arp_seq.c"
#include "stage/stage_setlist.c"
#include "stage/stage_user_patches.c"
#endif
#include "draw.c"
#if BOARD_SMK37
#include "stage/stage_ui.c"
#endif

/* ---------------------------------------------------------------- settings */
#define SET_MAGIC 0x334B5245u            /* "ERK3" (1.3: the pad layer) */
#define SET_MAGIC2 0x324B5245u           /* "ERK2": 1.2's (the release noise, the pad light, the wheel and the jack), 4
                                          * bytes shorter: kept, the pad layer at its defaults (off) */
#define SET_MAGIC1 0x314B5245u           /* "ERK1": 1.0 / 1.1, 1.2's size: kept, the new ones at their defaults */
#define SET_SIZE12 20                    /* 1.0 .. 1.2's settings, bytes */
typedef struct {
    uint32_t magic;
    uint8_t tone, room, curve, una;      /* tone 0..3, room 0..3 (dry, chamber, hall, church), touch 0..3, una 0..100 */
    uint8_t size, amount, width, brill;  /* 0..100 */
    uint8_t reso, reso_on, bpm, pad;     /* resonance 0..100; the metronome's tempo (bpm); the voice or preset chosen
                                          * last (1..16 as the pads, 0 none) */
    int8_t octave;                       /* -2 .. +2 */
    uint8_t relnoise;                    /* the release (damper) noise, 0 (off) .. 100 (1.1's level) */
    uint8_t padlight;                    /* the pads' brightness, 0..3 (PADL_PCT) */
    uint8_t flags;                       /* SF_WHEEL: the mod wheel holds notes; the PEDAL jack (SF_JACK_SH): 0 auto,
                                          * 1 open at rest, 2 closed at rest */
    uint8_t layer, lay_att, lay_rel, lay_tone;   /* the pad layer (1.3): its level (0 off), attack, release, tone,
                                          * 0..100 each */
} settings_t;
#define SF_WHEEL 1u
#define SF_JACK_SH 1
#define JACK_MODE() ((set.flags >> SF_JACK_SH) & 3u)
#define RELNOISE_DEF 40                  /* 1.1 had 100 (-8 dB now) */
#define LAY_ATT_DEF 55                   /* the pad layer's attack 0.25 s, release 0.9 s, tone 1.1 kHz */
#define LAY_REL_DEF 60
#define LAY_TONE_DEF 40
static settings_t set;
static uint8_t set_dirty;
static uint32_t set_changed_at;

static void settings_defaults(void)
{
    memset(&set, 0, sizeof set);
    set.magic = SET_MAGIC;
    set.tone = 0;
    set.room = 2;                        /* hall */
    set.curve = 1;
    set.una = 50;
    set.size = 50;
    set.amount = 38;
    set.width = 80;
    set.brill = 50;
#ifndef PLAT_HOST
    set.reso = 0;
    set.reso_on = 0;
#else
    set.reso = 50;
    set.reso_on = 1;
#endif
    set.bpm = 96;
    set.pad = 1;
    set.octave = 0;
#ifndef PLAT_HOST
    set.relnoise = 0;
#else
    set.relnoise = RELNOISE_DEF;
#endif
    set.padlight = 3;
    set.flags = 0;                       /* only the pedal holds notes (the mod wheel not); the jack learnt */
    set.layer = 0;                       /* the pad layer off */
    set.lay_att = LAY_ATT_DEF;
    set.lay_rel = LAY_REL_DEF;
    set.lay_tone = LAY_TONE_DEF;
}

static int settings_ok(void)
{
    return set.magic == SET_MAGIC && set.tone < 4 && set.room < 4 && set.curve < 4 && set.una <= 100 &&
           set.size <= 100 && set.amount <= 100 && set.width <= 100 && set.brill <= 100 && set.reso <= 100 &&
           set.reso_on <= 1 && set.bpm >= 30 && set.bpm <= 240 && set.octave >= -2 && set.octave <= 2 && set.pad <= 16 &&
           set.relnoise <= 100 && set.padlight <= 3 && set.flags <= (SF_WHEEL | 2u << SF_JACK_SH) && set.layer <= 100 &&
           set.lay_att <= 100 && set.lay_rel <= 100 && set.lay_tone <= 100;
}

static void settings_load(void)
{
    int n;
    memset(&set, 0, sizeof set);
    n = plat_store_load(OBJ_SETTINGS, &set, sizeof set);
    if (n == SET_SIZE12 && (set.magic == SET_MAGIC1 || set.magic == SET_MAGIC2)) {
        if (set.magic == SET_MAGIC1) {       /* 1.1's: its sound and choices, 1.2's settings at their defaults */
            set.relnoise = RELNOISE_DEF;
            set.padlight = 3;
            set.flags = 0;
        }
        set.magic = SET_MAGIC;               /* 1.2's (and 1.1's): the pad layer off */
        set.layer = 0;
        set.lay_att = LAY_ATT_DEF;
        set.lay_rel = LAY_REL_DEF;
        set.lay_tone = LAY_TONE_DEF;
    } else if (n != (int)sizeof set) {
        set.magic = 0;
    }
    if (!settings_ok())
        settings_defaults();
}

/* ---------------------------------------------------------------- the voices and the user presets */
/* the four voices (pads 1-4): a tone in the room that suits it */
static const struct {
    uint8_t tone, room, size, amount, brill;
} VOICE[4] = {
    {ERK_CONCERT, 2, 50, 38, 50},        /* the concert grand in the hall */
    {ERK_STUDIO, 1, 35, 22, 58},         /* close and bright in the chamber */
    {ERK_VINTAGE, 1, 55, 30, 42},        /* the old grand, darker, in a warmer room */
    {ERK_JAZZ, 1, 25, 18, 46},           /* round, in a small club */
};

/* the user presets (pads 5-16, USER 1-12): the whole sound, kept in their own store object */
#define NSLOT 12
#define SLOT_PAD0 4                      /* pad 5 (index 4) is USER 1 */
#define SLOT_MAGIC 0x32505245u           /* "ERP2" (1.3: the pad layer) */
#define SLOT_MAGIC1 0x31505245u          /* "ERP1": 1.0 .. 1.2's, 12 bytes a preset: kept, the pad layer off */
#define SLOT_SIZE1 12
typedef struct {
    uint8_t used, tone, room, curve, una, size, amount, width, brill, reso, reso_on, rel1;   /* rel1: the release
                                          * noise + 1 (0: saved by 1.1, which had none: the current one stays) */
    uint8_t layer, lay_att, lay_rel, lay_tone;   /* the pad layer (1.3; a preset saved before: off) */
} slot_t;
static struct {
    uint32_t magic;
    slot_t s[NSLOT];
} slots;

static int slots_ok(void)
{
    int i;
    if (slots.magic != SLOT_MAGIC)
        return 0;
    for (i = 0; i < NSLOT; i++) {
        const slot_t *p = &slots.s[i];
        if (p->used > 1 || (p->used && (p->tone > 3 || p->room > 3 || p->curve > 3 || p->una > 100 || p->size > 100 ||
                                        p->amount > 100 || p->width > 100 || p->brill > 100 || p->reso > 100 ||
                                        p->reso_on > 1 || p->rel1 > 101 || p->layer > 100 || p->lay_att > 100 ||
                                        p->lay_rel > 100 || p->lay_tone > 100)))
            return 0;
    }
    return 1;
}

static const char *const CURVE_NAME[4] = {"Soft", "Normal", "Hard", "Fixed"};
static const float CURVE_EXP[4] = {0.55f, 0.95f, 1.7f, 0.0f};

static float curve_of(int c, float t)
{
    return c == 3 ? 0.78f : fpow(t, CURVE_EXP[c]);
}

static uint8_t touch_tab[128];               /* the touch curve: the key's velocity to the hammer's */

static void touch_build(void)
{
    int v;
    for (v = 0; v < 128; v++) {
        float t = (v < 1 ? 1 : v) / 127.0f;
        int o = set.curve == 3 ? 100 : (int)(1 + 126 * curve_of(set.curve, t) + 0.5f);
        touch_tab[v] = (uint8_t)(o < 1 ? 1 : o > 127 ? 127 : o);
    }
}

static int q15_of(int pct) { return pct * 32767 / 100; }
#define REL_FULL 9000                    /* the release noise at 100: 1.1's level (Q15) */
static uint8_t stage_wood_lvl = 25u;      /* Multi-Sampler WOOD: fixed-pitch soundboard resonance, 0..100 (erk_set_wood) */
static uint8_t stage_body_lvl = 70u;     /* Multi-Sampler BODY: per-note tuned body, 0..100 (erk_set_body) */
static uint8_t stage_smp_lvl = 100u;     /* Multi-Sampler raw sample (Nord etc.) level, 0..100 (erk_set_sample_level) */
/* Multi-Sampler compressor (whole motor-1 bus): threshold %, ratio N:1 (1 = off, no cost), attack/release ms.
 * On by default (unlike the pad layer): the auto makeup gain this low a threshold brings lifts a short sample's
 * fast-decaying tail back up, so a short note still reads as a sustained one -- the whole point of adding it. */
static uint8_t stage_comp_thresh = 35u;
static uint8_t stage_comp_ratio = 4u;
static uint16_t stage_comp_att_ms = 8u;
static uint16_t stage_comp_rel_ms = 300u;
/* BODY's own ADSR (attack/decay/shape/release, no sustain plateau -- a struck body keeps settling the whole
 * time the key's down, same as a real piano string) and its tone, a peaking/bell EQ rather than a plain
 * open/closed lowpass: freq (where the bump sits), gain (how much; 50 = flat/no-op) and q (how wide/narrow it
 * is). All seven are 0..100 knob positions, mapped below the same log-scale-knob recipe as the pad layer's own
 * lay_*_ms/lay_tone_hz -- except shape, which is already the percentage erk_set_body itself wants. Decay is how
 * fast it settles toward silence while held; shape is its curve, 0 exponential (trails off near the end) to
 * 100 linear (constant rate, a harder stop). Release (how long it keeps falling after note-off) tops out at
 * 20s; see erk_set_body. */
static uint8_t stage_body_att = 13u;
static uint8_t stage_body_dec = 50u;
static uint8_t stage_body_shape = 0u;
static uint8_t stage_body_rel = 40u;
static uint8_t stage_body_freq = 55u;
static uint8_t stage_body_gain = 75u;
static uint8_t stage_body_q = 43u;
static uint8_t stage_body_cut = 100u;

/* the pad layer's knobs (0..100) as the engine takes them: the level squared (50 is -12 dB of 100), the attack
 * 0.02 .. 2 s, the release 0.1 .. 4 s, the tone 300 Hz .. 8 kHz, each on a log scale */
static int lay_att_ms(int v) { return (int)(20.0f * fpow(100.0f, v / 100.0f) + 0.5f); }
static int lay_rel_ms(int v) { return (int)(100.0f * fpow(40.0f, v / 100.0f) + 0.5f); }
static int lay_tone_hz(int v) { return (int)(300.0f * fpow(27.0f, v / 100.0f) + 0.5f); }
/* BODY's own envelope (attack 2..2000ms, decay 10..8000ms, release 0.05..20s, all log) and its peaking EQ:
 * freq 60 Hz .. 6 kHz (log), gain -15 .. +15 dB (linear, 50 = 0 dB), Q (width) 0.3 .. 5.0 as Q*10 (log) --
 * see erk_set_body */
static int body_att_ms(int v) { return (int)(2.0f * fpow(1000.0f, v / 100.0f) + 0.5f); }
static int body_dec_ms(int v) { return (int)(10.0f * fpow(800.0f, v / 100.0f) + 0.5f); }
static int body_rel_ms(int v) { return (int)(50.0f * fpow(400.0f, v / 100.0f) + 0.5f); }
static int body_freq_hz(int v) { return (int)(60.0f * fpow(100.0f, v / 100.0f) + 0.5f); }
static int body_gain_db(int v) { return (int)((v - 50) * 0.3f + (v >= 50 ? 0.5f : -0.5f)); }
static int body_q_x10(int v) { return (int)(3.0f * fpow(16.667f, v / 100.0f) + 0.5f); }
static int body_cutoff_hz(int v) { return (int)(200.0f * fpow(50.0f, v / 100.0f) + 0.5f); }

static void apply_settings(void)
{
    touch_build();
    erk_set_pad(set.layer * set.layer * 32767 / 10000, lay_att_ms(set.lay_att), lay_rel_ms(set.lay_rel),
                lay_tone_hz(set.lay_tone));
    erk_set_wood(q15_of(stage_wood_lvl));
    erk_set_body(q15_of(stage_body_lvl), body_att_ms((int)stage_body_att), body_dec_ms((int)stage_body_dec),
                 (int)stage_body_shape, body_rel_ms((int)stage_body_rel), body_freq_hz((int)stage_body_freq),
                 body_gain_db((int)stage_body_gain), body_q_x10((int)stage_body_q), body_cutoff_hz((int)stage_body_cut));
    erk_set_sample_level(q15_of(stage_smp_lvl));
    erk_set_compressor((int)stage_comp_thresh, (int)stage_comp_ratio, (int)stage_comp_att_ms, (int)stage_comp_rel_ms);
    erk_set_tone(set.tone, q15_of(set.brill), q15_of(set.una));
#ifndef PLAT_HOST
    erk_set_room(set.room, q15_of(set.size), 0);
    erk_set_width(q15_of(set.width));
    erk_set_resonance(set.reso_on ? set.reso * 2600 / 100 : 0);
    erk_set_rel_level(0);
#else
    erk_set_room(set.room, q15_of(set.size), set.amount * 20000 / 100);
    erk_set_width(q15_of(set.width));
    erk_set_resonance(set.reso_on ? set.reso * 2600 / 100 : 0);
    erk_set_rel_level(set.relnoise * REL_FULL / 100);
#endif
}

static void changed(void)
{
    set_dirty = 1;
    set_changed_at = plat_ms();
    apply_settings();
}

/* ---------------------------------------------------------------- the main loop -> the audio interrupt */
enum { EV_SUS_PAD, EV_SOST, EV_SOFT, EV_ALL_OFF, EV_METRO, EV_NOTE_ON, EV_NOTE_OFF, EV_JACK_LEARN };
#define EVQ 64u
static volatile uint32_t evq[EVQ];
static volatile uint32_t evq_w, evq_r;

static void ev_put(uint32_t type, uint32_t val)
{
    uint32_t w = evq_w;
    if (w - evq_r >= EVQ)
        return;
    evq[w % EVQ] = type << 24 | (val & 0xFFFFFFu);
    evq_w = w + 1u;
}

/* ---------------------------------------------------------------- the audio side */
static struct {
#if BOARD_SMK37
    uint8_t key_note[SMK_NKEYBED];       /* the MIDI note each keybed key started (the octave may change while held) */
#endif
    uint64_t held;                       /* keybed keys down, as the render saw them */
    uint32_t kb_note[4];                 /* the MIDI notes the keybed holds (an echo from the computer is ignored) */
    int sus_pad, sus_jack, sus_midi, sus_wheel, sus_now;   /* 0..127 each; the pedal is the strongest */
    int sost_pad, sost_midi, soft_pad, soft_midi, sost_now, soft_now;
    int jack_rest, jack_init, jack_cand, jack_n;   /* the PEDAL jack: its rest reading (auto: learnt once steady) */
    int metro_on;
    int bend, bend_sent;                 /* the pitch wheel, -127..127; what went out over MIDI */
    uint32_t metro_acc, metro_beat;
    volatile uint32_t last_vel, notes;   /* the last velocity (after the curve), notes played */
} au;

static int touch(int v) { return touch_tab[v < 0 ? 0 : v > 127 ? 127 : v]; }

static void midi_out(uint32_t st, uint32_t d1, uint32_t d2)
{
    plat_midi_send((st >> 4) | st << 8 | d1 << 16 | d2 << 24, TO_USB);
}

#ifndef SMK_NATIVE_STAGE
#if BOARD_SMK37 && !defined(PLAT_HOST)
#define SMK_NATIVE_STAGE 1
#else
#define SMK_NATIVE_STAGE 0
#endif
#endif

static uint8_t stage_bend_semis = 2u;    /* 1..12 semitones Pitch Bend range (12 for Prayer Lead) */

#if BOARD_SMK37
static stage_mix_t stage_mix PLAT_POOL;
static stage_fx_t stage_fx PLAT_POOL;
static fmdrum_state_t stage_fmdrum PLAT_POOL;
static stage_ctrl_t stage_ctrl;
static arp_t stage_arp;
static seq_lite_t stage_seq PLAT_POOL;
static stage_setlist_store_t stage_setlist;
static stage_user_patches_t stage_upatches PLAT_POOL;
static uint8_t stage_preset_idx[6];      /* last preset chosen per engine (1..5) */
static uint8_t stage_preset_b_idx[6];    /* last preset chosen per engine for Slot B */
static uint8_t stage_pad_mode;           /* 0=Setlist RGB, 1=FM Drums (16pc) */
static uint8_t stage_edit_slot;          /* 0 = editing Slot A, 1 = editing Slot B (Layer/Split) */
static uint8_t stage_fx_sub;             /* 0..6: Mix, Rotary, Chorus, Delay, Reverb, EQ 4B, Insert */
static uint8_t stage_para_sub;           /* 0..6: engine parameter subpages */
static uint16_t stage_smp_att_ms;        /* Multi-Sampler live Attack (0..1200 ms) */
static uint16_t stage_smp_rel_ms = 250u; /* Multi-Sampler live Release (0..2500 ms) */
static uint8_t stage_cf_on;              /* Multi-Sampler velocity cutoff (piano): off by default */
static uint8_t stage_cf_floor_pct = 13u;   /* how closed a pianissimo hit settles at, 0..100% */
static uint8_t stage_cf_top_pct = 100u;    /* how open a fortissimo hit settles at, 0..100% */
static uint8_t stage_l2_cut = 100u;      /* Multi-Sampler Layer 2 (the additive attack layer) cutoff: 100 = open */
static uint16_t stage_l2_rel_ms;         /* Multi-Sampler Layer 2 fade time override: 0 = bank native (0..4000) */
static uint8_t stage_split_learn;        /* 1 while SCALE held: next key sets split_note */
static uint8_t stage_split_set;          /* 1 if a key set split_note during this SCALE hold */
static uint8_t stage_sys_sub;            /* 0 = System, 1 = Tuning, 2 = Shortcuts Help */
#if SMK_NATIVE_STAGE
static uint8_t stage_chord_pads;         /* reserved */
static uint8_t org_pad_active = 15u;     /* 0..14 = 15 B3 drawbar registrations, 15 = USER (Pad 16) */
static uint8_t org_pad_saved[9];         /* saved user drawbars before picking a pad registration */
static uint8_t org_pad_has_saved;
static uint32_t stage_para_at;           /* long-press timer for PARA (save FM drum kit) */
static uint8_t stage_para_saved;
#endif
static uint8_t piano_bank_is_m1 = 255u;  /* active sampler bank index (0..3) */
static uint8_t syx_ui_dirty;             /* set by app_sysex() to refresh screen & toast in input() */
static void stage_select_piano_bank(int bank_idx);
#endif

static void pedals_update(void)
{
    int s = au.sus_pad, so = au.sost_pad || au.sost_midi, sf = au.soft_pad > au.soft_midi ? au.soft_pad : au.soft_midi;
    if (au.sus_jack > s)
        s = au.sus_jack;
    if (au.sus_midi > s)
        s = au.sus_midi;
    if (au.sus_wheel > s)
        s = au.sus_wheel;
    if (s != au.sus_now) {
        if ((s >= 64) != (au.sus_now >= 64) || s == 0 || s == 127)
            midi_out(0xB0u, 64u, (uint32_t)s);
        au.sus_now = s;
        erk_sustain(s);
#if BOARD_SMK37
        stage_mix_sustain(&stage_mix, s);
#endif
    }
    if (so != au.sost_now) {
        au.sost_now = so;
        erk_sostenuto(so);
        midi_out(0xB0u, 66u, so ? 127u : 0u);
    }
    if (sf != au.soft_now) {
        au.soft_now = sf;
        erk_soft(sf);
        midi_out(0xB0u, 67u, (uint32_t)sf);
    }
}

/* the pitch wheel (and MIDI pitch bend): +/-stage_bend_semis (1..12 semitones, 2^(x) in Q16) */
static void bend_set(int v, int full, int send)
{
    int32_t l, l2, l3, l4, r;
    int semis = (int)(stage_bend_semis < 1u ? 2u : stage_bend_semis > 12u ? 12u : stage_bend_semis);
    int32_t scale_q16 = (45426 * semis) / 12; /* 65536 * ln(2) * semis / 12 */
    v = v < -full ? -full : v > full ? full : v;
    l  = ((int32_t)v * scale_q16) / full;
    l2 = (l * l) >> 17;
    l3 = ((l2 >> 1) * l) / 196608;
    l4 = (((l2 >> 4) * (l2 >> 4)) / 6) >> 8;
    r  = 65536 + l + l2 + l3 + l4;
    if (r < 16384) r = 16384;
    erk_bend(v ? (int)r : 65536);
#if BOARD_SMK37
    stage_mix_bend(&stage_mix, (uint32_t)(v ? r : 65536));
#endif
    au.bend = v * 127 / full;
    /* out over USB-MIDI as pitch bend, 14 bits: on a change of 2 steps or more (and at rest and the ends), so that
     * a wheel held off centre (its reading jitters) does not stream bends to the computer */
    if (send && au.bend != au.bend_sent &&
        (au.bend - au.bend_sent >= 2 || au.bend_sent - au.bend >= 2 || au.bend == 0 || au.bend == 127 || au.bend == -127)) {
        uint32_t b = (uint32_t)(8192 + au.bend * 8191 / 127);
        au.bend_sent = au.bend;
        midi_out(0xE0u, b & 0x7Fu, b >> 7);
    }
}

#if BOARD_SMK37
/* the mod wheel: the sustain pedal, half pedal in between: at rest (and a little above) exactly off, full near the
 * top. The pitch wheel's dead zone keeps a wheel at rest exactly in tune */
#define MOD_DEAD 8
#define MOD_FULL 119
#define PITCH_DEAD 3
static int wheel_sustain(int32_t mw)
{
    if (mw <= MOD_DEAD)
        return 0;
    if (mw >= MOD_FULL)
        return 127;
    return (int)((mw - MOD_DEAD) * 127 / (MOD_FULL - MOD_DEAD));
}
#endif

#if BOARD_SMK37
/* the PEDAL jack, pressed = away from its rest reading; a continuous pedal gives half pedal. Auto: the rest is learnt
 * once the reading has been steady for JACK_STEADY polls (~0.2 s) near either end (1.1 took the very first reading:
 * taken before the scan had read the jack, it held the sustain down for good); a reading in the middle (no jack, a
 * floating input) is never taken. Or fixed: open at rest (most pedals) or closed at rest */
#define JACK_STEADY 128
static void jack_poll(void)
{
    int raw = plat_pedal_raw(), d, mode = (int)JACK_MODE();
    if (raw < 0) {
        au.sus_jack = 0;
        return;
    }
    if (mode == 1) {
        d = 1023 - raw;
    } else if (mode == 2) {
        d = raw;
    } else if (!au.jack_init) {
        d = raw - au.jack_cand;
        if (d < -24 || d > 24) {
            au.jack_cand = raw;
            au.jack_n = 0;
        } else if (++au.jack_n >= JACK_STEADY && (au.jack_cand < 200 || au.jack_cand > 823)) {
            au.jack_rest = au.jack_cand;
            au.jack_init = 1;
        }
        au.sus_jack = 0;
        return;
    } else {
        d = raw - au.jack_rest;
        d = d < 0 ? -d : d;
        if (d < 40)
            au.jack_rest += (raw - au.jack_rest) / 32;   /* the rest drifts slowly */
    }
    d = (d - 80) * 127 / 500;
    au.sus_jack = d < 0 ? 0 : d > 127 ? 127 : d;
}
#endif

#if BOARD_SMK37
static void stage_apply_piano_voicing(int idx)
{
#if MS_LOCAL_BANKS
    /* 0: Nord Stage 2 Grand 1, 1: Stereo Brass Ensemble, 2: SD / USB RAM */
    static const int8_t EQ_VOICING[MS_LOCAL_NPRESETS][4] = {
        {  0,  0,  2,  2 }, /* 0: Nord Grand 1 (brighter stage grand) */
        {  1,  1,  2,  1 }, /* 1: Stereo Brass Ensemble (punchy brass) */
        {  0,  0,  0,  0 }, /* 2: SD / USB RAM (flat neutral) */
    };
    static const uint8_t BRILL_V[MS_LOCAL_NPRESETS] = { 76, 84, 65 };
    static const uint8_t REV_V[MS_LOCAL_NPRESETS]   = {  8,  8,  8 };
    int j, v = idx < 0 ? 0 : idx > MS_LOCAL_NPRESETS - 1 ? MS_LOCAL_NPRESETS - 1 : idx;
    stage_select_piano_bank(v);
    set.tone  = (uint8_t)v;
    set.brill = BRILL_V[v];
    set.amount = REV_V[v];
    for (j = 0; j < 4; j++)
        stage_fx.p.eq_gain[j] = EQ_VOICING[v][j];
    stage_fx.p.chorus_mix = 0u;
    stage_fx.p.reverb_mix = REV_V[v];
    changed();
#else
    /* #01 Concert (Salamander), #02 Bright (Salamander pop EQ), #03 M1 Piano (dedicated M1_BANK!), #04 Felt (dark) */
    static const int8_t EQ_VOICING[4][4] = {
        {  1,  0,  1,  2 }, /* 0: Concert Grand (Salamander natural) */
        { -3, -2,  5,  6 }, /* 1: Bright Stage / Pop (clean brilliance without boosting high noise floor) */
        {  0,  1,  3,  4 }, /* 2: M1 Piano (real Korg M1 sample bank!) */
        {  6,  2, -7,-11 }, /* 3: Felt / Warm Jazz (Salamander dark/velvety) */
    };
    static const uint8_t BRILL_V[4]  = { 58, 96, 82, 12 };
    static const uint8_t CHORUS_V[4] = {  0,  0,  0,  0 };
    static const uint8_t REV_V[4]    = {  8,  8,  8,  8 };
    int j, v = idx < 0 ? 0 : idx > 3 ? 3 : idx;
    stage_select_piano_bank(v == 2);
    set.tone  = (uint8_t)v;
    set.brill = BRILL_V[v];
    set.amount = REV_V[v];
    for (j = 0; j < 4; j++)
        stage_fx.p.eq_gain[j] = EQ_VOICING[v][j];
    stage_fx.p.chorus_mix = CHORUS_V[v];
    stage_fx.p.reverb_mix = REV_V[v];
    changed();
#endif
}

static void stage_reset_eq_flat(void)
{
    int j;
    for (j = 0; j < 4; j++)
        stage_fx.p.eq_gain[j] = 0;
    stage_fx.p.chorus_mix = 0u;
}

static void stage_route_note_on(int note, int vel)
{
    if (stage_split_learn) {
        stage_mix_set_mode(&stage_mix, PERF_SPLIT, (uint8_t)note);
        if (stage_mix.slot[1].eng == ENG_NONE)
            stage_mix_set_slot(&stage_mix, 1, ENG_VA, 0, 1);
        stage_split_set = 1u;
        syx_ui_dirty = 2u; /* trigger SPLIT AT toast in main loop */
        return;
    }
    if (stage_seq.recording)
        seq_lite_input_note(&stage_seq, note, vel);
    if (!stage_ctrl_local_effective(&stage_ctrl))
        return;
    if (stage_mix.slot[0].eng == ENG_SAMPLER) {
        erk_note_on(note, vel);
        if (stage_mix.mode == PERF_LAYER || stage_mix.mode == PERF_SPLIT)
            stage_mix_note_on(&stage_mix, note, vel);
    } else {
        stage_mix_note_on(&stage_mix, note, vel);
    }
}

static void stage_route_note_off(int note)
{
    if (stage_mix.slot[0].eng == ENG_SAMPLER || erk_active() > 0)
        erk_note_off(note);
    if (stage_mix.slot[0].eng != ENG_SAMPLER || stage_mix_active_voices(&stage_mix) > 0)
        stage_mix_note_off(&stage_mix, note);
}
#endif

static void keybed_poll(void)
{
#if BOARD_SMK37
    uint64_t hits = plat_keybed_hits(), now = plat_keybed(), off = au.held & ~now;
    uint32_t k;
    for (k = 0; (hits | off) && k < SMK_NKEYBED; k++) {   /* (nothing new: no loop) */
        uint64_t b = (uint64_t)1u << k;
        if ((off & b) || ((hits & b) && (au.held & b))) {   /* released (or struck again before we saw it go) */
            au.kb_note[au.key_note[k] >> 5] &= ~(1u << (au.key_note[k] & 31));
            stage_route_note_off(au.key_note[k]);
            midi_out(0x80u, au.key_note[k], 0u);
        }
        if (hits & b) {
            int note = 48 + (int)k + 12 * set.octave, v = touch(plat_keybed_vel((int)k));
            if (note < 21 || note > 108)
                continue;
            au.key_note[k] = (uint8_t)note;
            au.kb_note[note >> 5] |= 1u << (note & 31);
            stage_route_note_on(note, v);
            midi_out(0x90u, (uint32_t)note, (uint32_t)v);
            au.last_vel = (uint32_t)v;
            au.notes++;
            if (!(now & b)) {                 /* a tap already over */
                au.kb_note[note >> 5] &= ~(1u << (note & 31));
                stage_route_note_off(note);
                midi_out(0x80u, (uint32_t)note, 0u);
            }
        }
    }
    au.held = now;
    jack_poll();
    {
        static int32_t last_mw = -1;
        int32_t pw, mw;
        if (plat_wheels(&pw, &mw)) {
            if (last_mw < 0)
                last_mw = mw;
            else if (mw != last_mw) {
                last_mw = mw;
                if (stage_mix.slot[0].eng == ENG_ORGAN)
                    organ_set_rotary_mod(&stage_mix.slot[0].u.organ, (int)mw);
            }
            au.sus_wheel = (set.flags & SF_WHEEL) ? wheel_sustain(mw) : 0;   /* (off by default: a wheel left up
                                                                               * held every note) */
            bend_set(pw < -PITCH_DEAD ? (int)pw + PITCH_DEAD : pw > PITCH_DEAD ? (int)pw - PITCH_DEAD : 0,
                     127 - PITCH_DEAD, 1);
        }
    }
#endif
}

static void midi_poll(void)
{
    uint32_t pkt;
    int port;
    while (plat_midi_in(&pkt, &port)) {
        uint32_t st = (pkt >> 8) & 0xFFu, d1 = (pkt >> 16) & 0x7Fu, d2 = (pkt >> 24) & 0x7Fu;
        if (((st & 0xF0u) == 0x90u || (st & 0xF0u) == 0x80u) && (au.kb_note[d1 >> 5] >> (d1 & 31) & 1u))
            continue;                         /* a note the keys hold: the computer echoing it back (MIDI thru) would
                                               * strike the string twice */
        if ((st & 0xF0u) == 0x90u && d2) {
#if BOARD_SMK37
            if ((st & 0x0Fu) == 9u && !stage_fmdrum.use_pcm_sd && fmdrum_note_on(&stage_fmdrum, (int)d1, (int)d2)) {
                au.last_vel = d2;
                continue;
            }
            stage_route_note_on((int)d1, touch((int)d2));
#else
            erk_note_on((int)d1, touch((int)d2));
#endif
            au.last_vel = d2;
        } else if ((st & 0xF0u) == 0x80u || (st & 0xF0u) == 0x90u) {
#if BOARD_SMK37
            stage_route_note_off((int)d1);
#else
            erk_note_off((int)d1);
#endif
        } else if ((st & 0xF0u) == 0xB0u) {
            if (d1 == 64u)
                au.sus_midi = (int)d2;
            else if (d1 == 66u)
                au.sost_midi = d2 >= 64u;
            else if (d1 == 67u)
                au.soft_midi = (int)d2;
            else if (d1 == 120u || d1 == 123u) {
                erk_all_off();
#if BOARD_SMK37
                stage_mix_panic(&stage_mix);
                fmdrum_panic(&stage_fmdrum);
#endif
            }
        } else if ((st & 0xF0u) == 0xE0u) {
            bend_set((int)(d1 | d2 << 7) - 8192, 8191, 0);
        }
    }
}

static void events_poll(void)
{
    while (evq_r != evq_w) {
        uint32_t e = evq[evq_r % EVQ], v = e & 0xFFFFFFu;
        evq_r = evq_r + 1u;
        switch (e >> 24) {
        case EV_SUS_PAD: au.sus_pad = (int)v; break;
        case EV_SOST: au.sost_pad = (int)v; break;
        case EV_SOFT: au.soft_pad = (int)v; break;
        case EV_ALL_OFF:
            erk_all_off();
#if BOARD_SMK37
            stage_mix_panic(&stage_mix);
            fmdrum_panic(&stage_fmdrum);
#endif
            break;
        case EV_NOTE_ON: erk_note_on((int)(v & 0xFFu), (int)(v >> 8 & 0xFFu)); break;
        case EV_NOTE_OFF: erk_note_off((int)v); break;
        case EV_JACK_LEARN:
            au.jack_init = 0;
            au.jack_n = 0;
            break;
        case EV_METRO:
            au.metro_on = (int)v;
            au.metro_acc = 0xFFFFFFFFu;       /* the first tick at once */
            au.metro_beat = 0;
            break;
        }
    }
}

#define SUBBLK 64u
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t s;
    for (s = 0; s < n; s += SUBBLK) {         /* the keys every 64 frames: ~1.5 ms */
        events_poll();
        keybed_poll();
        midi_poll();
        pedals_update();
        if (au.metro_on) {
            uint32_t per = 44100u * 60u / (set.bpm ? set.bpm : 96u);
            if (au.metro_acc >= per) {
                au.metro_acc = au.metro_acc == 0xFFFFFFFFu ? 0 : au.metro_acc - per;
                erk_click(au.metro_beat % 4u == 0u);
                au.metro_beat++;
            }
            au.metro_acc += SUBBLK;
        }
        erk_render_gain(lr + 2u * s, (int)(n - s < SUBBLK ? n - s : SUBBLK), (int32_t)master_q12);
#if BOARD_SMK37
        if (stage_mix_active_voices(&stage_mix) > 0 || fmdrum_active(&stage_fmdrum) > 0) {
            uint32_t k, i;
            int32_t mq = (int32_t)master_q12;
            uint32_t sub = n - s < SUBBLK ? n - s : SUBBLK;
            int mix_on = stage_mix_active_voices(&stage_mix) > 0;
            int drm_on = fmdrum_active(&stage_fmdrum) > 0;
            for (k = 0; k < sub; k += ERK_BLOCK) {
                int32_t sl[ERK_BLOCK], sr[ERK_BLOCK];
                memset(sl, 0, sizeof sl);
                memset(sr, 0, sizeof sr);
                if (mix_on)
                    stage_mix_render_block(&stage_mix, sl, sr);
                if (drm_on)
                    fmdrum_render_block(&stage_fmdrum, sl, sr, 32767);
                for (i = 0; i < ERK_BLOCK && (k + i) < sub; i++) {
                    int32_t addL = (sl[i] >> 7) * mq;
                    int32_t addR = (sr[i] >> 7) * mq;
                    int32_t oL = lr[2u * (s + k + i)] + addL;
                    int32_t oR = lr[2u * (s + k + i) + 1u] + addR;
                    lr[2u * (s + k + i)]      = oL < -8388607 ? -8388607 : oL > 8388607 ? 8388607 : oL;
                    lr[2u * (s + k + i) + 1u] = oR < -8388607 ? -8388607 : oR > 8388607 ? 8388607 : oR;
                }
            }
        }
        stage_fx_process_24(&stage_fx, lr + 2u * s, n - s < SUBBLK ? n - s : SUBBLK);
#endif
    }
}

#if BOARD_SMK37
int stage_ble_at_boot(void) { return (int)stage_setlist.ble_enabled; }

static void stage_save_upatches(void) { (void)plat_store_save(OBJ_USER_PATCHES, &stage_upatches, sizeof(stage_upatches)); }
static void stage_save_setlist(void)  { (void)plat_store_save(OBJ_SETLIST, &stage_setlist, sizeof(stage_setlist)); }
static void stage_save_fmdrum(void)   { (void)plat_store_save(OBJ_FM_DRUMKIT, &stage_fmdrum.kit, sizeof(stage_fmdrum.kit)); }

static void stage_upatches_load(void)
{
    int n = plat_store_load(OBJ_USER_PATCHES, &stage_upatches, sizeof(stage_upatches));
    if (n != (int)sizeof(stage_upatches) || !user_patches_valid(&stage_upatches))
        user_patches_defaults(&stage_upatches);
}

static void stage_fmdrum_load(void)
{
    int n;
    fmdrum_init(&stage_fmdrum);
    n = plat_store_load(OBJ_FM_DRUMKIT, &stage_fmdrum.kit, sizeof(stage_fmdrum.kit));
    if (n != (int)sizeof(stage_fmdrum.kit) || !fmdrum_kit_valid(&stage_fmdrum.kit))
        fmdrum_factory_kit(&stage_fmdrum.kit);
}

static ms_bank usb_ms_bank;
static uint8_t usb_ms_loaded;
static uint32_t usb_msb_pos, usb_msb_expected;
static uint32_t usb_eph_pos, usb_eph_expected;
static const erk_cfg ENGINE;

int app_sysex(const uint8_t *p, uint32_t n)
{
    uint8_t prev_eng = (uint8_t)stage_mix.slot[0].eng;
    /* Master Stage Multi-Zone Sampler (MSB1) live USB-MIDI RAM Upload: 7D 4D 53 <cmd> ...
     * p/n are already stripped of the SysEx F0/F7 wrapper (plat.h's app_sysex doc comment;
     * base/bsp/chip/usb.c's sysex_byte never stores either into the frame it hands up) --
     * this used to check for a phantom leading 0xF0 that can never be there, so this whole
     * 0x60..0x6B block (the Multi-Sampler upload, and the "Edicao ao Vivo" remote GET/SET)
     * never actually matched a single real USB-MIDI frame; every index below is shifted by
     * -1 and every length check by -2 from what it was, to match the real, stripped p/n. */
    if (n >= 4u && p[0] == 0x7Du && p[1] == 0x4Du && p[2] == 0x53u) {
        uint8_t cmd = p[3];
        if (cmd == 0x60u && n >= 8u) {
            /* Start MSB1 upload: 4 x 7-bit size bytes */
            uint32_t sz = (uint32_t)(p[4] & 0x7Fu) | ((uint32_t)(p[5] & 0x7Fu) << 7) |
                          ((uint32_t)(p[6] & 0x7Fu) << 14) | ((uint32_t)(p[7] & 0x7Fu) << 21);
            uint8_t ack[7] = {0xF0u, 0x7Du, 0x4Du, 0x53u, 0x63u, 0u, 0xF7u};
            if (sz > 16u && sz <= SD_ARENA_BYTES) {
                erk_panic();
                usb_msb_pos = 0u;
                usb_msb_expected = sz;
                ack[5] = 1u;
            }
            plat_sysex_send(ack, 7u);
            return 1;
        } else if (cmd == 0x61u && n >= 6u) {
            /* Data chunk: pairs of nibbles (hi, lo) -> raw bytes into sd_sample_arena.
             * Acked (0x6C) so the sender waits for each chunk to drain: the USB-MIDI SysEx
             * mailbox (base/bsp/chip/usb.c sx_collect/sx_ready) holds only one frame at a
             * time and silently drops the next one if it starts arriving before the main
             * loop consumes the last -- flooding chunks without this handshake corrupts
             * usb_msb_pos (and can drop the final 0x62 commit itself) under real USB-MIDI
             * timing, even though nothing in this function looks wrong in isolation. */
            uint8_t *dst = sd_loader_arena_ptr();
            uint8_t ack[9] = {0xF0u, 0x7Du, 0x4Du, 0x53u, 0x6Cu, 0u, 0u, 0u, 0xF7u};
            uint32_t i;
            for (i = 4u; i + 1u < n && usb_msb_pos < SD_ARENA_BYTES; i += 2u) {
                dst[usb_msb_pos++] = (uint8_t)(((p[i] & 0x0Fu) << 4) | (p[i + 1u] & 0x0Fu));
            }
            ack[5] = (uint8_t)(usb_msb_pos & 0x7Fu);
            ack[6] = (uint8_t)((usb_msb_pos >> 7) & 0x7Fu);
            ack[7] = (uint8_t)((usb_msb_pos >> 14) & 0x7Fu);
            plat_sysex_send(ack, 9u);
            return 1;
        } else if (cmd == 0x62u && n >= 8u) {
            /* Commit & activate live MSB1 bank from RAM arena */
            int att_ms = (int)(p[4] & 0x7Fu) | ((int)(p[5] & 0x7Fu) << 7);
            int rel_ms = (int)(p[6] & 0x7Fu) | ((int)(p[7] & 0x7Fu) << 7);
            uint8_t ack[7] = {0xF0u, 0x7Du, 0x4Du, 0x53u, 0x63u, 0u, 0xF7u};
            if (usb_msb_pos >= 16u && ms_bank_open(&usb_ms_bank, sd_loader_arena_ptr(), usb_msb_pos) == 0) {
                erk_init_ms(&usb_ms_bank, &ENGINE);
                erk_set_sampler_env(att_ms, rel_ms);
                stage_mix_set_slot(&stage_mix, 0, ENG_SAMPLER, 0, 0);
#if MS_LOCAL_BANKS
                usb_ms_loaded = 1u;
                piano_bank_is_m1 = MS_LOCAL_NPRESETS - 1u;
                stage_preset_idx[ENG_SAMPLER] = MS_LOCAL_NPRESETS - 1u;
#endif
                if (usb_msb_pos <= USER_BANK_HI - USER_BANK_LO) {   /* persist it too, no SD card needed: a
                     * power cycle still finds it (user_bank_try, app_init) -- too big just stays RAM-only
                     * for this session, same as before this was added */
                    uint32_t off;
                    for (off = 0u; off < usb_msb_pos; off += 0x1000u)
                        (void)plat_data_erase(USER_BANK_LO + off);
                    (void)plat_data_write(USER_BANK_LO, sd_loader_arena_ptr(), usb_msb_pos);
                }
                syx_ui_dirty = 1u;
                ack[5] = 1u;
            }
            plat_sysex_send(ack, 7u);
            return 1;
        } else if (cmd == 0x64u && n >= 8u) {
            /* Live Sampler Attack/Release envelope update (ms) */
            int att_ms = (int)(p[4] & 0x7Fu) | ((int)(p[5] & 0x7Fu) << 7);
            int rel_ms = (int)(p[6] & 0x7Fu) | ((int)(p[7] & 0x7Fu) << 7);
            erk_set_sampler_env(att_ms, rel_ms);
            return 1;
        } else if (cmd == 0x65u && n >= 8u) {
            /* Start EP Hybrid (EPH1) 16 KiB RAM upload */
            uint32_t sz = (uint32_t)(p[4] & 0x7Fu) | ((uint32_t)(p[5] & 0x7Fu) << 7) |
                          ((uint32_t)(p[6] & 0x7Fu) << 14) | ((uint32_t)(p[7] & 0x7Fu) << 21);
            uint8_t ack[7] = {0xF0u, 0x7Du, 0x4Du, 0x53u, 0x68u, 0u, 0xF7u};
            if (sz >= EP_HYB_HDR_BYTES && sz <= EP_HYB_RAM_BYTES) {
                usb_eph_pos = 0u;
                usb_eph_expected = sz;
                ack[5] = 1u;
            }
            plat_sysex_send(ack, 7u);
            return 1;
        } else if (cmd == 0x66u && n >= 6u) {
            /* EP Hybrid data chunk: pairs of nibbles (hi, lo) -> ep_hyb_ram */
            uint8_t *dst = ep_hybrid_ram_ptr();
            uint32_t i;
            for (i = 4u; i + 1u < n && usb_eph_pos < EP_HYB_RAM_BYTES; i += 2u) {
                dst[usb_eph_pos++] = (uint8_t)(((p[i] & 0x0Fu) << 4) | (p[i + 1u] & 0x0Fu));
            }
            return 1;
        } else if (cmd == 0x67u && n >= 4u) {
            /* Commit & activate EP Hybrid EPH1 sample in 16 KiB RAM slot */
            uint8_t ack[7] = {0xF0u, 0x7Du, 0x4Du, 0x53u, 0x68u, 0u, 0xF7u};
            if (usb_eph_pos >= EP_HYB_HDR_BYTES && ep_hybrid_validate()) {
                if (stage_mix.slot[0].eng != ENG_EP)
                    stage_mix_set_slot(&stage_mix, 0, ENG_EP, 0, 1);
                ep_hybrid_on_loaded(&stage_mix.slot[0].u.ep);
                syx_ui_dirty = 1u;
                ack[5] = 1u;
            }
            plat_sysex_send(ack, 7u);
            return 1;
        } else if (cmd == 0x69u && n >= 14u) {
            /* Live Sampler Tone/Brill/Pad/Curve/Cutoff-Env(+Layer2+Wood+Body) update: p[4..13] =
             * tone, brill, pad_lv, pad_br, curve, cf_on, cf_start_lo, cf_start_hi, cf_time_lo, cf_time_hi;
             * p[14..16] (optional, n>=17) = l2_cut, l2_rel_lo, l2_rel_hi; p[17] (optional, n>=18) = wood_lvl;
             * p[18] (optional, n>=19) = body_lvl; p[19] (optional, n>=20) = smp_lvl; p[20] (optional, n>=21) =
             * comp_thresh; p[21] (optional, n>=22) = comp_ratio; p[22..23] (optional, n>=24) = comp_att_lo/hi;
             * p[24..25] (optional, n>=26) = comp_rel_lo/hi; p[26] (optional, n>=27) = body_rel; p[27]
             * (optional, n>=28) = body_freq; p[28] (optional, n>=29) = body_gain; p[29] (optional, n>=30) =
             * body_q; p[30] (optional, n>=31) = body_att; p[31] (optional, n>=32) = body_dec; p[32]
             * (optional, n>=33) = body_shape; p[33] (optional, n>=34) = body_cut */
            set.tone     = (uint8_t)clamp((int)(p[4] & 0x7Fu), 0, 3);
            set.brill    = (uint8_t)clamp((int)(p[5] & 0x7Fu), 0, 100);
            set.layer    = (uint8_t)clamp((int)(p[6] & 0x7Fu), 0, 100);
            set.lay_tone = (uint8_t)clamp((int)(p[7] & 0x7Fu), 0, 100);
            set.curve    = (uint8_t)clamp((int)(p[8] & 0x7Fu), 0, 3);
            changed();
            stage_cf_on = (uint8_t)(p[9] ? 1u : 0u);
            stage_cf_floor_pct = (uint8_t)clamp((int)(p[10] & 0x7Fu) | ((int)(p[11] & 0x7Fu) << 7), 0, 100);
            stage_cf_top_pct   = (uint8_t)clamp((int)(p[12] & 0x7Fu) | ((int)(p[13] & 0x7Fu) << 7), 0, 100);
            erk_set_cutoff_vel(stage_cf_on, (int)stage_cf_floor_pct, (int)stage_cf_top_pct);
            if (n >= 17u) {
                stage_l2_cut    = (uint8_t)clamp((int)(p[14] & 0x7Fu), 0, 100);
                stage_l2_rel_ms = (uint16_t)clamp((int)(p[15] & 0x7Fu) | ((int)(p[16] & 0x7Fu) << 7), 0, 4000);
                erk_set_layer2((int)stage_l2_cut, (int)stage_l2_rel_ms);
            }
            if (n >= 18u) {
                stage_wood_lvl = (uint8_t)clamp((int)(p[17] & 0x7Fu), 0, 100);
                erk_set_wood(q15_of((int)stage_wood_lvl));
            }
            if (n >= 19u)
                stage_body_lvl = (uint8_t)clamp((int)(p[18] & 0x7Fu), 0, 100);
            if (n >= 20u) {
                stage_smp_lvl = (uint8_t)clamp((int)(p[19] & 0x7Fu), 0, 100);
                erk_set_sample_level(q15_of((int)stage_smp_lvl));
            }
            if (n >= 21u)
                stage_comp_thresh = (uint8_t)clamp((int)(p[20] & 0x7Fu), 0, 100);
            if (n >= 22u)
                stage_comp_ratio = (uint8_t)clamp((int)(p[21] & 0x7Fu), 1, 20);
            if (n >= 24u)
                stage_comp_att_ms = (uint16_t)clamp((int)(p[22] & 0x7Fu) | ((int)(p[23] & 0x7Fu) << 7), 1, 500);
            if (n >= 26u)
                stage_comp_rel_ms = (uint16_t)clamp((int)(p[24] & 0x7Fu) | ((int)(p[25] & 0x7Fu) << 7), 10, 4000);
            if (n >= 21u)
                erk_set_compressor((int)stage_comp_thresh, (int)stage_comp_ratio,
                                    (int)stage_comp_att_ms, (int)stage_comp_rel_ms);
            if (n >= 27u)
                stage_body_rel = (uint8_t)clamp((int)(p[26] & 0x7Fu), 0, 100);
            if (n >= 28u)
                stage_body_freq = (uint8_t)clamp((int)(p[27] & 0x7Fu), 0, 100);
            if (n >= 29u)
                stage_body_gain = (uint8_t)clamp((int)(p[28] & 0x7Fu), 0, 100);
            if (n >= 30u)
                stage_body_q = (uint8_t)clamp((int)(p[29] & 0x7Fu), 0, 100);
            if (n >= 31u)
                stage_body_att = (uint8_t)clamp((int)(p[30] & 0x7Fu), 0, 100);
            if (n >= 32u)
                stage_body_dec = (uint8_t)clamp((int)(p[31] & 0x7Fu), 0, 100);
            if (n >= 33u)
                stage_body_shape = (uint8_t)clamp((int)(p[32] & 0x7Fu), 0, 100);
            if (n >= 34u)
                stage_body_cut = (uint8_t)clamp((int)(p[33] & 0x7Fu), 0, 100);
            if (n >= 19u)
                erk_set_body(q15_of((int)stage_body_lvl), body_att_ms((int)stage_body_att),
                             body_dec_ms((int)stage_body_dec), (int)stage_body_shape,
                             body_rel_ms((int)stage_body_rel), body_freq_hz((int)stage_body_freq),
                             body_gain_db((int)stage_body_gain), body_q_x10((int)stage_body_q),
                             body_cutoff_hz((int)stage_body_cut));
            syx_ui_dirty = 1u;
            return 1;
        } else if (cmd == 0x6Au && n >= 4u) {
            /* Live Sampler params GET -> reply 0x6B with the same payload as 0x69 (now 30 bytes) */
            uint8_t ack[36] = {0xF0u, 0x7Du, 0x4Du, 0x53u, 0x6Bu,
                                set.tone, set.brill, set.layer, set.lay_tone, set.curve, stage_cf_on,
                                (uint8_t)(stage_cf_floor_pct & 0x7Fu), (uint8_t)((stage_cf_floor_pct >> 7) & 0x7Fu),
                                (uint8_t)(stage_cf_top_pct & 0x7Fu), (uint8_t)((stage_cf_top_pct >> 7) & 0x7Fu),
                                stage_l2_cut,
                                (uint8_t)(stage_l2_rel_ms & 0x7Fu), (uint8_t)((stage_l2_rel_ms >> 7) & 0x7Fu),
                                stage_wood_lvl,
                                stage_body_lvl,
                                stage_smp_lvl,
                                stage_comp_thresh,
                                stage_comp_ratio,
                                (uint8_t)(stage_comp_att_ms & 0x7Fu), (uint8_t)((stage_comp_att_ms >> 7) & 0x7Fu),
                                (uint8_t)(stage_comp_rel_ms & 0x7Fu), (uint8_t)((stage_comp_rel_ms >> 7) & 0x7Fu),
                                stage_body_rel,
                                stage_body_freq,
                                stage_body_gain,
                                stage_body_q,
                                stage_body_att,
                                stage_body_dec,
                                stage_body_shape,
                                stage_body_cut,
                                0xF7u};
            plat_sysex_send(ack, 36u);
            return 1;
        }
    }
    int rc = stage_sysex_handle(p, n, &stage_mix, &stage_fx, &stage_fmdrum, &stage_upatches, &stage_setlist,
                                sd_spi_ready(), plat_sysex_send, stage_save_upatches, stage_save_setlist, stage_save_fmdrum);
    if (rc && (uint8_t)stage_mix.slot[0].eng != prev_eng) {
        if (stage_mix.slot[0].eng != ENG_SAMPLER)
            erk_all_off();
        if (stage_mix.slot[0].eng == ENG_ORGAN) {
            stage_fx_clear(&stage_fx);
        }
        syx_ui_dirty = 1u;
    }
    return rc;
}

void app_tick(void)
{
    arp_tick_ms(&stage_arp, 1u);
    seq_lite_tick_ms(&stage_seq, 1u);
}

static void stage_arp_cb(void *ctx, int note, int vel)
{
    (void)ctx;
    if (vel > 0)
        stage_mix_note_on(&stage_mix, note, vel);
    else
        stage_mix_note_off(&stage_mix, note);
}

static void stage_setlist_load(void)
{
    int n = plat_store_load(OBJ_SETLIST, &stage_setlist, sizeof(stage_setlist));
    if (n != (int)sizeof(stage_setlist) || !stage_setlist_valid(&stage_setlist))
        stage_setlist_defaults(&stage_setlist);
}

void app_panic(void) { erk_panic(); stage_mix_panic(&stage_mix); fmdrum_panic(&stage_fmdrum); }
void app_overload(void) { erk_shed(); stage_mix_shed(&stage_mix); }

static const erk_cfg ENGINE = {ERK_REV_HALL, 7600, 1300, 16000, 9000, ERK_SAMPLED, 0};
static erk_bank bank, bank_m1;
#if MS_LOCAL_BANKS
static ms_bank local_ms[MS_LOCAL_NPRESETS - 1]; /* local flash banks, one fewer than MS_LOCAL_NPRESETS (last preset = SD / USB RAM) */
#endif
static sd_loader_t sd_ld;
static ms_bank user_mb;    /* a bank the user sent over SysEx (erk_set_user_bank), living in plat_data (FL_BIG) --
                             * stock hardware, no MicroSD or soldering: plat_data_write() is already flash-guarded */

/* The site-uploaded bank: valid MSB1 data sitting in plat_data (FL_BIG) from an earlier SysEx upload, read in
 * place (no RAM copy -- plat_data() is already XIP). Returns it, or 0 if none was ever uploaded (or it failed
 * validation: a torn upload, say). Using this space costs the stock M-VAVE firmware its own saved settings if
 * the unit is ever restored to stock (storage.c's st_stock_intact comment) -- recoverable, not a brick. */
static const ms_bank *user_bank_try(void)
{
    const uint8_t *p = plat_data(USER_BANK_LO);
    if (!p || ms_bank_open(&user_mb, p, USER_BANK_HI - USER_BANK_LO) != 0 || !user_mb.is_msb1)
        return 0;
    return &user_mb;
}

static void stage_select_piano_bank(int bank_idx)
{
#if MS_LOCAL_BANKS
    uint8_t want = (uint8_t)(bank_idx < 0 ? 0 : bank_idx > MS_LOCAL_NPRESETS - 1 ? MS_LOCAL_NPRESETS - 1 : bank_idx);
    const ms_bank *target;
    if (want == piano_bank_is_m1)
        return;
    if (want < MS_LOCAL_NPRESETS - 1u) {
        target = &local_ms[want];
    } else if (usb_ms_loaded) {
        target = &usb_ms_bank;
    } else {
        const ms_bank *sdb = sd_loader_bank(&sd_ld, 0u);
        target = (sdb && sdb->is_msb1) ? sdb : &local_ms[0];
    }
    {
        uint32_t lk = plat_lock();
        erk_init_ms(target, &ENGINE);
        piano_bank_is_m1 = want;
        plat_unlock(lk);
    }
#else
    uint8_t want = bank_idx ? 1u : 0u;
    if (want == piano_bank_is_m1)
        return;
    {
        uint32_t lk = plat_lock();
        erk_init(want ? &bank_m1 : &bank, &ENGINE);
        piano_bank_is_m1 = want;
        plat_unlock(lk);
    }
#endif
}
#else
int stage_ble_at_boot(void) { return 0; }
int app_sysex(const uint8_t *p, uint32_t n) { (void)p; (void)n; return 0; }
void app_tick(void) {}
void app_panic(void) { erk_panic(); }
void app_overload(void) { erk_shed(); }

static const erk_cfg ENGINE = {ERK_REV_HALL, 7600, 1300, 16000, 9000, ERK_SAMPLED, 0};
static erk_bank bank;
#endif

/* the user presets: 1.3's, or 1.0 .. 1.2's (12 bytes a preset) moved over, the pad layer off in them */
static void slots_load(void)
{
    static uint8_t raw[sizeof slots];
    int n = plat_store_load(OBJ_PRESETS, raw, sizeof raw), i;
    uint32_t magic;
    memset(&slots, 0, sizeof slots);
    memcpy(&magic, raw, 4);
    if (n == (int)sizeof slots && magic == SLOT_MAGIC) {
        memcpy(&slots, raw, sizeof slots);
    } else if (n == 4 + NSLOT * SLOT_SIZE1 && magic == SLOT_MAGIC1) {
        slots.magic = SLOT_MAGIC;
        for (i = 0; i < NSLOT; i++) {
            memcpy(&slots.s[i], raw + 4 + i * SLOT_SIZE1, SLOT_SIZE1);
            slots.s[i].lay_att = LAY_ATT_DEF;
            slots.s[i].lay_rel = LAY_REL_DEF;
            slots.s[i].lay_tone = LAY_TONE_DEF;
        }
    }
    if (!slots_ok()) {
        memset(&slots, 0, sizeof slots);
        slots.magic = SLOT_MAGIC;
    }
}

void app_init(void)
{
    settings_load();
    slots_load();
#if BOARD_SMK37
#if SMK_NATIVE_STAGE
    int user_or_sd_bank = 0;   /* an SD-card or site-uploaded bank is already live: boot must not force index 0 */
#endif
    {
        const ms_bank *mb;
        stage_setlist_load();
        stage_upatches_load();
        stage_fmdrum_load();
        stage_mix_init(&stage_mix);
        stage_fx_init(&stage_fx);
        stage_ctrl_init(&stage_ctrl);
        arp_init(&stage_arp, stage_arp_cb, 0);
        seq_lite_init(&stage_seq, stage_arp_cb, 0);
#if FM1B_BLE
        plat_ble_enable(stage_setlist.ble_enabled);
#endif
#if SMK_NATIVE_STAGE
#if MS_LOCAL_BANKS
        /* SMK-37 Pro Local 2-Bank Flash Pack (Nord Grand 1 + Brass Ens; M1_BANK dead-stripped!) */
        (void)ms_bank_open(&local_ms[0], LOCAL_NORD_G1_DATA, (uint32_t)sizeof(LOCAL_NORD_G1_DATA));
        (void)ms_bank_open(&local_ms[1], LOCAL_BRASS_ENS_DATA, (uint32_t)sizeof(LOCAL_BRASS_ENS_DATA));
        (void)sd_loader_init(&sd_ld, LOCAL_NORD_G1_DATA, (uint32_t)sizeof(LOCAL_NORD_G1_DATA));
        (void)sd_loader_load_bank(&sd_ld, 0u, "/BANKS/PIANO.MSB", 1, plat_yield);
        mb = sd_loader_bank(&sd_ld, 0u);
        if (!mb || !mb->is_msb1)
            mb = user_bank_try();
        user_or_sd_bank = mb && mb->is_msb1;
        erk_init_ms(user_or_sd_bank ? mb : &local_ms[0], &ENGINE);
#else
        /* SMK-37 Pro: M1_BANK is the built-in Flash fallback (ERK_BANK Salamander removed to free 39.7 KB Flash) */
        (void)sd_loader_init(&sd_ld, M1_BANK, (uint32_t)sizeof(M1_BANK));
        (void)sd_loader_load_bank(&sd_ld, 0u, "/BANKS/PIANO.MSB", 1, plat_yield);
        mb = sd_loader_bank(&sd_ld, 0u);
        if (!mb || !mb->is_msb1)
            mb = user_bank_try();
        user_or_sd_bank = mb && mb->is_msb1;
        erk_bank_open(&bank_m1, M1_BANK);
        if (mb && !mb->is_msb1)
            bank = mb->legacy;
        else
            bank = bank_m1;
        if (user_or_sd_bank)
            erk_init_ms(mb, &ENGINE);
        else
            erk_init(&bank, &ENGINE);
#endif
#else
        (void)sd_loader_init(&sd_ld, ERK_BANK, (uint32_t)sizeof(ERK_BANK));
        (void)sd_loader_load_bank(&sd_ld, 0u, "/BANKS/PIANO.MSB", 1, plat_yield);
        mb = sd_loader_bank(&sd_ld, 0u);
        if (!mb || !mb->is_msb1)
            mb = user_bank_try();
        if (mb && !mb->is_msb1)
            bank = mb->legacy;
        else
            erk_bank_open(&bank, ERK_BANK);
        erk_bank_open(&bank_m1, M1_BANK);
        if (mb && mb->is_msb1)
            erk_init_ms(mb, &ENGINE);
        else
            erk_init(&bank, &ENGINE);
#endif
    }
#else
    erk_bank_open(&bank, ERK_BANK);
    erk_init(&bank, &ENGINE);
#endif
    apply_settings();
#if SMK_NATIVE_STAGE
    if (!user_or_sd_bank)          /* don't force preset 0 over an SD-card or site-uploaded bank already live */
        stage_apply_piano_voicing(0);
#endif
}

/* ---------------------------------------------------------------- the UI */
#if BOARD_SMK37
enum { PG_PLAY, PG_TONE, PG_ROOM, PG_LAYER, PG_SETUP, PG_ABOUT, PG_STAGE, PG_PARA, PG_FX, PG_SYSTEM, NPAGES };
#else
enum { PG_PLAY, PG_TONE, PG_ROOM, PG_LAYER, PG_SETUP, PG_ABOUT, NPAGES };
#endif
enum { ST_BOOT, ST_RUN };
enum { PD_SOFT, PD_SOST, PD_SUS, NPD };      /* the pedal buttons: SCALE, CHORD, SEQ REC (FM-1: SEL, ENV, REC) */
static const uint8_t PD_BTN[NPD] = {B_SEL, B_ENV, B_REC};
#define LONG_MS 1000u                        /* a long press: save */
#define PAD_DEBOUNCE_MS 180u
static struct {
    int state, page, drawn_page;
    uint32_t boot_t0;
    int boot_frame;
    int active;                          /* the knob being turned (-1 none) */
    uint32_t active_at;
    uint32_t btn, sbtn;                  /* held at the last input */
    uint8_t pd_latch[NPD], pd_hold[NPD]; /* the pedal buttons: a tap latches, held is down while held */
    uint32_t pd_at[NPD];
    uint32_t pads_prev, pads_down, pads_done;   /* pads: held at the last input, presses taken, long presses done */
    uint32_t pad_at[16];
    uint32_t pad_rgb[16];                /* the pads' colours as lit (the SETUP page shows them) */
    uint32_t lit;                        /* the button lights as lit */
    uint32_t setup_q;                    /* what the SETUP page shows live (redrawn when it changes) */
    int metro;
    uint32_t home_at, save_at, quiet_at, rec_at;
    int save_done;
    uint8_t rec_undone;
    int slot_sel;                        /* the FM-1: the user preset PRESETS points at */
    uint32_t fm_keys;                    /* the FM-1: the keys held */
    uint8_t fm_note[NKEYS];
    int debug;
    uint32_t debug_drawn;
    /* what is on the screen (redraw when it changes) */
    uint8_t lv_q[37], held_q[37], damp_q[37];
    int sus_q, sost_q, soft_q, vel_q, oct_q, strip_q, head_q;
    char msg[2][24];
    uint32_t msg_until;
    int full;                            /* the whole page again */
    uint32_t strings_at;                 /* the strings' last redraw */
} ui;

static int ui_note(int i) { return 48 + 12 * set.octave + i; }
static int note_sost(int note)
{
    int k = note - ERK_KEY0;
    return k >= 0 && k < ERK_KEYS && (erk_sost_keys[k >> 5] >> (k & 31) & 1u);
}

void app_say(const char *a, const char *b)
{
    uint32_t i;
    char t[48];
    for (i = 0; i < 23u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.msg_until = plat_ms() + 1300u;
    ui.head_q = -1;
    if (ann_on()) {
        t[0] = 0;
        cat_s(t, ui.msg[0]);
        if (ui.msg[1][0]) {
            cat_s(t, " ");
            cat_s(t, ui.msg[1]);
        }
        ann_say(t, 0, ANN_NOW);
    }
}

#include "ui.c"
#include "boot.c"
#if SMK_NATIVE_STAGE
#include "stage/stage_ui_modern.c"
#endif

/* ---------------------------------------------------------------- the voices and the presets, chosen */
static void sound_changed(void)              /* tone, room ... all at once: every page and the header again */
{
    changed();
    ui.head_q = ui.strip_q = -1;
    ui.full |= ui.page != PG_PLAY;
}

static void voice_select(int v)
{
    set.tone = VOICE[v].tone;
    set.room = VOICE[v].room;
    set.size = VOICE[v].size;
    set.amount = VOICE[v].amount;
    set.brill = VOICE[v].brill;
    set.pad = (uint8_t)(v + 1);
    sound_changed();
    app_say(TONE_NAME[set.tone], ROOM_NAME[set.room]);
}

static void slot_name(char *t, int i)
{
    t[0] = 0;
    cat_s(t, "USER ");
    itoa_s(i + 1, t + 5);
}

static void slot_recall(int i)
{
    const slot_t *p = &slots.s[i];
    char t[12];
    slot_name(t, i);
    if (!p->used) {                          /* (a pad held a second, the FM-1's SAVE held: saved there) */
#if BOARD_SMK37
        app_say(t, "HOLD TO SAVE");
#else
        app_say(t, "EMPTY");
#endif
        return;
    }
    set.tone = p->tone;
    set.room = p->room;
    set.curve = p->curve;
    set.una = p->una;
    set.size = p->size;
    set.amount = p->amount;
    set.width = p->width;
    set.brill = p->brill;
    set.reso = p->reso;
    set.reso_on = p->reso_on;
    if (p->rel1)
        set.relnoise = (uint8_t)(p->rel1 - 1);
    set.layer = p->layer;
    set.lay_att = p->lay_att;
    set.lay_rel = p->lay_rel;
    set.lay_tone = p->lay_tone;
    set.pad = (uint8_t)(SLOT_PAD0 + i + 1);
    sound_changed();
    app_say(t, TONE_NAME[set.tone]);
}

static void slot_save(int i)
{
    slot_t *p = &slots.s[i];
    char t[12];
    p->used = 1;
    p->tone = set.tone;
    p->room = set.room;
    p->curve = set.curve;
    p->una = set.una;
    p->size = set.size;
    p->amount = set.amount;
    p->width = set.width;
    p->brill = set.brill;
    p->reso = set.reso;
    p->reso_on = set.reso_on;
    p->rel1 = (uint8_t)(set.relnoise + 1);
    p->layer = set.layer;
    p->lay_att = set.lay_att;
    p->lay_rel = set.lay_rel;
    p->lay_tone = set.lay_tone;
    slot_name(t, i);
    if (plat_store_save(OBJ_PRESETS, &slots, sizeof slots) == 0) {
        set.pad = (uint8_t)(SLOT_PAD0 + i + 1);
        set_dirty = 1;
        set_changed_at = plat_ms();
        app_say("SAVED", t);
    } else {
        app_say("SAVE FAILED", t);
    }
}

/* ---------------------------------------------------------------- the knobs of each page */
static void knobs_of(int page, knob_t *k)
{
    int i;
    memset(k, 0, sizeof(knob_t) * 4);
    for (i = 0; i < 4; i++)
        k[i].amt = -1;
    if (page == PG_PLAY) {
        k[0].label = "tone";
        cat_s(k[0].value, TONE_TITLE[set.tone]);
        k[0].n = 4;
        k[0].cur = set.tone;
        k[1].label = "room";
        cat_s(k[1].value, ROOM_TITLE[set.room]);
        k[1].n = 4;
        k[1].cur = set.room;
        k[2].label = "reverb";
        pct_text(k[2].value, set.amount);
        k[2].amt = set.amount / 100.0f;
        k[3].label = "tempo";
        itoa_s(set.bpm, k[3].value);
        cat_s(k[3].value, " bpm");
        k[3].amt = (set.bpm - 30) / 210.0f;
    } else if (page == PG_TONE) {
        k[0].label = "touch";
        cat_s(k[0].value, CURVE_NAME[set.curve]);
        k[0].n = 4;
        k[0].cur = set.curve;
        k[1].label = "brilliance";
        pct_text(k[1].value, set.brill);
        k[1].amt = set.brill / 100.0f;
        k[2].label = "resonance";
        if (set.reso_on)
            pct_text(k[2].value, set.reso);
        else
            cat_s(k[2].value, "off");
        k[2].amt = set.reso_on ? set.reso / 100.0f : 0;
        k[3].label = "rel. noise";
        if (set.relnoise)
            pct_text(k[3].value, set.relnoise);
        else
            cat_s(k[3].value, "off");
        k[3].amt = set.relnoise / 100.0f;
    } else if (page == PG_LAYER) {                /* the pad layer under the piano */
        k[0].label = "pad";
        if (set.layer)
            pct_text(k[0].value, set.layer);
        else
            cat_s(k[0].value, "off");
        k[0].amt = set.layer / 100.0f;
        k[1].label = "attack";
        secs_text(k[1].value, lay_att_ms(set.lay_att));
        k[1].amt = set.lay_att / 100.0f;
        k[2].label = "release";
        secs_text(k[2].value, lay_rel_ms(set.lay_rel));
        k[2].amt = set.lay_rel / 100.0f;
        k[3].label = "tone";
        hz_text(k[3].value, lay_tone_hz(set.lay_tone));
        k[3].amt = set.lay_tone / 100.0f;
    } else if (page == PG_SETUP) {                /* the pedals and the pads */
        k[0].label = "una corda";
        pct_text(k[0].value, set.una);
        k[0].amt = set.una / 100.0f;
#if BOARD_SMK37
        k[1].label = "mod wheel";
        cat_s(k[1].value, (set.flags & SF_WHEEL) ? "sustain" : "off");
        k[1].n = 2;
        k[1].cur = (int)(set.flags & SF_WHEEL);
        k[2].label = "pedal jack";
        cat_s(k[2].value, JACK_NAME[JACK_MODE()]);
        k[2].n = 3;
        k[2].cur = (int)JACK_MODE();
        k[3].label = "pad light";
        itoa_s(PADL_PCT[set.padlight], k[3].value);
        cat_s(k[3].value, " %");
        k[3].n = 4;
        k[3].cur = set.padlight;
#endif
    } else if (page == PG_ABOUT) {                /* what to check on a unit: the audio's load, the voices */
        static int vmax;
        int v = erk_active();
        vmax = v > vmax ? v : vmax;
        k[0].label = "audio";
        itoa_s((int)plat_cpu_pct(), k[0].value);
        cat_s(k[0].value, " %");
        k[0].amt = plat_cpu_pct() / 100.0f;
        k[1].label = "voices";
        itoa_s(v, k[1].value);
        k[1].amt = v / (float)ERK_NV;
        k[2].label = "most";
        itoa_s(vmax, k[2].value);
        k[2].amt = vmax / (float)ERK_NV;
        k[3].label = "xruns";
        itoa_s((int)plat_xruns(), k[3].value);
        k[3].amt = 0;
#if BOARD_SMK37
    } else if (page == PG_STAGE) {
        static const uint8_t ENG_NAV[5] = {ENG_SAMPLER, ENG_EP, ENG_ORGAN, ENG_FM, ENG_VA};
        static const char *const ENG_LBL[5] = {"Sampler", "Rhodes EP", "Organ", "FM 6-Op", "VA Synth"};
        static const char *const PAD_LBL[3] = {"Setlist", "FM Drum", "Arrang"};
        int es = (stage_edit_slot && (stage_mix.mode == PERF_LAYER || stage_mix.mode == PERF_SPLIT)) ? 1 : 0;
        int e = (int)stage_mix.slot[es].eng;
        int ei = 0, j;
        int pi = (int)(es ? stage_preset_b_idx[e >= 1 && e <= 5 ? e : 1] : stage_preset_idx[e >= 1 && e <= 5 ? e : 1]);
        for (j = 0; j < 5; j++) if ((int)ENG_NAV[j] == e) { ei = j; break; }
        k[0].label = es ? "eng B" : "eng A";
        cat_s(k[0].value, ENG_LBL[ei]);
        k[0].n = 5; k[0].cur = ei;
        k[1].label = es ? "pre B" : "pre A";
        {
            int np = (e == ENG_ORGAN) ? ORG_NPRESETS : (e == ENG_FM) ? FM_NPRESETS : (e == ENG_VA) ? VA_NPRESETS : (e == ENG_EP) ? EP_NPRESETS : MS_LOCAL_NPRESETS;
            if (e == ENG_ORGAN) cat_s(k[1].value, organ_preset_name(pi));
            else if (e == ENG_FM) cat_s(k[1].value, fm_preset_name(pi));
            else if (e == ENG_VA) cat_s(k[1].value, va_preset_name(pi));
            else if (e == ENG_EP) cat_s(k[1].value, ep_preset_name(pi));
#if MS_LOCAL_BANKS
            else cat_s(k[1].value, pi == 1 ? "Brass Ens" : pi == 2 ? "SD / RAM" : "Nord G1");
#else
            else cat_s(k[1].value, pi == 1 ? "Bright" : pi == 2 ? "M1 Piano" : pi == 3 ? "Felt" : "Concert");
#endif
            k[1].amt = np > 1 ? (float)pi / (float)(np - 1) : 0.0f;
        }
        k[2].label = "mode";
        cat_s(k[2].value, stage_mode_name(stage_mix.mode));
        k[2].n = 4; k[2].cur = (int)stage_mix.mode;
        k[3].label = "pads";
        cat_s(k[3].value, PAD_LBL[stage_pad_mode < 3u ? stage_pad_mode : 0u]);
        k[3].n = 3; k[3].cur = (int)stage_pad_mode;
    } else if (page == PG_PARA) {
        if (stage_pad_mode == 1u) {
            const fmdrum_piece_t *pc = &stage_fmdrum.kit.p[stage_fmdrum.last_piece & 15u];
            if (stage_para_sub == 1u) {
                static const char *const DM[3] = {"Tone", "Snare", "Metal"};
                k[0].label = "noise"; itoa_s((int)pc->noise_fb, k[0].value); k[0].amt = pc->noise_fb / 100.0f;
                k[1].label = "vol";   itoa_s((int)pc->volume, k[1].value);   k[1].amt = pc->volume / 127.0f;
                k[2].label = "pan";   itoa_s((int)pc->pan, k[2].value);      k[2].amt = (pc->pan + 64) / 127.0f;
                k[3].label = "mode";  cat_s(k[3].value, DM[pc->tone_mode < 3u ? pc->tone_mode : 0u]);
                k[3].n = 3; k[3].cur = (int)pc->tone_mode;
            } else {
                k[0].label = "pitch";  itoa_s((int)pc->pitch, k[0].value);     k[0].amt = pc->pitch / 127.0f;
                k[1].label = "sweep";  itoa_s((int)pc->sweep, k[1].value);     k[1].amt = pc->sweep / 100.0f;
                k[2].label = "decay";  itoa_s((int)pc->decay, k[2].value);     k[2].amt = pc->decay / 100.0f;
                k[3].label = "mod";    itoa_s((int)pc->mod_index, k[3].value); k[3].amt = pc->mod_index / 100.0f;
            }
        } else if (stage_mix.slot[0].eng == ENG_ORGAN) {
            static const char *const DBL[9] = {"16'", "5 1/3", "8'", "4'", "2 2/3", "2'", "1 3/5", "1 1/3", "1'"};
            const organ_state_t *og = &stage_mix.slot[0].u.organ;
            const organ_params_t *p = &og->p;
            if (stage_para_sub == 0u) {
                /* 1/5 DRAW 1-7: K1..K4 = 16', 5-1/3', 8', 4' */
                int j;
                for (j = 0; j < 4; j++) {
                    k[j].label = DBL[j];
                    itoa_s((int)p->drawbar[j], k[j].value);
                    k[j].amt = p->drawbar[j] / 8.0f;
                }
            } else if (stage_para_sub == 1u) {
                /* 2/5 DB8-9+B3: K1..K4 = 1-1/3', 1', CLICK, PERC */
                k[0].label = DBL[7]; itoa_s((int)p->drawbar[7], k[0].value); k[0].amt = p->drawbar[7] / 8.0f;
                k[1].label = DBL[8]; itoa_s((int)p->drawbar[8], k[1].value); k[1].amt = p->drawbar[8] / 8.0f;
                k[2].label = "click"; itoa_s((int)p->key_click, k[2].value); k[2].amt = p->key_click / 100.0f;
                k[3].label = "perc";
                cat_s(k[3].value, !p->perc_on ? "OFF" : p->perc_3rd ? "3RD" : "2ND");
                k[3].n = 3; k[3].cur = !p->perc_on ? 0 : p->perc_3rd ? 2 : 1;
            } else if (stage_para_sub == 2u) {
                /* 3/5 BODY+COLOR: K1..K4 = BODY, WOOD, CAB, TAPE (WOOD runs after CAB in the signal chain) */
                k[0].label = "body"; pct_text(k[0].value, og->cab_body); k[0].amt = og->cab_body / 100.0f;
                k[1].label = "wood";
                if (og->pre_glue == 0) cat_s(k[1].value, "OFF"); else pct_text(k[1].value, og->pre_glue);
                k[1].amt = og->pre_glue / 100.0f;
                k[2].label = "cab";
                if (og->cab_tone == 0) cat_s(k[2].value, "OFF"); else pct_text(k[2].value, og->cab_tone);
                k[2].amt = og->cab_tone / 100.0f;
                k[3].label = "tape";
                pct_text(k[3].value, og->tape_warm);
                k[3].amt = og->tape_warm / 100.0f;
            } else if (stage_para_sub == 3u) {
                /* 4/5 LESLIE CORE: K1..K4 = LESDPTH, HORN, R.SLOW, R.FAST */
                int hb = (int)og->horn_bal - 6;
                int rs = (int)og->rot_slow_dhz, rf = (int)og->rot_fast_dhz;
                char nb[8];
                k[0].label = "lesdpth";
                if (og->leslie_depth == 0) cat_s(k[0].value, "OFF"); else pct_text(k[0].value, og->leslie_depth);
                k[0].amt = og->leslie_depth / 100.0f;
                k[1].label = "horn";
                if (hb > 0) cat_s(k[1].value, "+");
                itoa_s(hb, nb); cat_s(k[1].value, nb); cat_s(k[1].value, "dB");
                k[1].amt = og->horn_bal / 12.0f;
                k[2].label = "r.slow";
                itoa_s(rs / 10, nb); cat_s(k[2].value, nb); cat_s(k[2].value, ".");
                itoa_s(rs % 10, nb); cat_s(k[2].value, nb); cat_s(k[2].value, "Hz");
                k[2].amt = (float)(rs - 3) / 57.0f;
                k[3].label = "r.fast";
                if (rf >= 100) {
                    cat_s(k[3].value, "10Hz");
                } else {
                    itoa_s(rf / 10, nb); cat_s(k[3].value, nb); cat_s(k[3].value, ".");
                    itoa_s(rf % 10, nb); cat_s(k[3].value, nb); cat_s(k[3].value, "Hz");
                }
                k[3].amt = (float)(rf - 40) / 60.0f;
            } else {
                /* 5/5 AMP+DRIVE: K1..K4 = GRIT, DRIVE, AMP (122/JCM900), LIMIT */
                k[0].label = "grit";
                if (og->grit_amt == 0) cat_s(k[0].value, "OFF"); else pct_text(k[0].value, og->grit_amt);
                k[0].amt = og->grit_amt / 100.0f;
                k[1].label = "drive";
                if (p->drive == 0) cat_s(k[1].value, "OFF"); else itoa_s((int)p->drive, k[1].value);
                k[1].amt = p->drive / 100.0f;
                k[2].label = "amp";
                cat_s(k[2].value, og->od_type ? "MAJOR" : "122");
                k[2].n = 2; k[2].cur = og->od_type ? 1 : 0;
                k[3].label = "limit";
                if (og->lim_amt == 0) cat_s(k[3].value, "OFF"); else pct_text(k[3].value, og->lim_amt);
                k[3].amt = og->lim_amt / 100.0f;
            }
        } else if (stage_mix.slot[0].eng == ENG_VA) {
            const va_state_t *vs = &stage_mix.slot[0].u.va;
            const va_params_t *p = &vs->p;
            if (stage_para_sub == 0u) {
                /* 1/4 FILTER: K1..K4 = CUTOFF, RESO, F.DRV, F.ENV (-100..+100) */
                int fe = (int)vs->filt_env_bip;
                k[0].label = "cutoff"; itoa_s((int)p->cutoff, k[0].value); k[0].amt = p->cutoff / 100.0f;
                k[1].label = "reso";   itoa_s((int)p->reso, k[1].value);   k[1].amt = p->reso / 100.0f;
                k[2].label = "f.drv";
                if (vs->filt_drive == 0) cat_s(k[2].value, "OFF"); else itoa_s((int)vs->filt_drive, k[2].value);
                k[2].amt = vs->filt_drive / 100.0f;
                k[3].label = "f.env";
                if (fe > 0) cat_s(k[3].value, "+");
                { char nb[8]; itoa_s(fe, nb); cat_s(k[3].value, nb); }
                k[3].amt = (float)(fe + 100) / 200.0f;
            } else if (stage_para_sub == 1u) {
                /* 2/4 OSC 1-3: K1..K4 = WAVE 1, PW/DET, DWGS (1..16), XMOD */
                static const char *const W1[7] = {"Saw", "Pulse", "Tri", "SSaw", "DWGS", "Sine", "Morph"};
                static const char *const DW[16] = {
                    "Organ", "Bell", "Vox", "Brass", "EP", "Reed", "Bass", "Air",
                    "Clav", "Metal", "Digi", "Choir", "Acid", "Pluck", "Lead", "Glass"
                };
                static const char *const XM[3] = {"OFF", "Sync", "Ring"};
                k[0].label = "wave 1"; cat_s(k[0].value, W1[p->wave < 7u ? p->wave : 0u]); k[0].n = 7; k[0].cur = (int)p->wave;
                if (p->wave == VA_WAVE_SUPERSAW) {
                    k[1].label = "detune"; itoa_s((int)p->detune, k[1].value); k[1].amt = p->detune / 100.0f;
                } else if (p->wave == VA_WAVE_MORPH) {
                    k[1].label = "shape"; pct_text(k[1].value, p->pw); k[1].amt = p->pw / 100.0f;
                } else {
                    k[1].label = "pw"; pct_text(k[1].value, p->pw); k[1].amt = (float)(p->pw - 10) / 80.0f;
                }
                k[2].label = "dwgs"; cat_s(k[2].value, DW[vs->dwgs_idx & 15u]); k[2].n = 16; k[2].cur = (int)(vs->dwgs_idx & 15u);
                k[3].label = "xmod"; cat_s(k[3].value, XM[vs->osc_xmod < 3u ? vs->osc_xmod : 0u]); k[3].n = 3; k[3].cur = (int)vs->osc_xmod;
            } else if (stage_para_sub == 2u) {
                /* 3/4 ENV ADSR: K1..K4 = A.ATK, A.DEC, A.SUS, A.REL */
                k[0].label = "a.atk"; itoa_s((int)p->amp_a, k[0].value); k[0].amt = p->amp_a / 100.0f;
                k[1].label = "a.dec"; itoa_s((int)p->amp_d, k[1].value); k[1].amt = p->amp_d / 100.0f;
                k[2].label = "a.sus"; itoa_s((int)p->amp_s, k[2].value); k[2].amt = p->amp_s / 100.0f;
                k[3].label = "a.rel"; itoa_s((int)p->amp_r, k[3].value); k[3].amt = p->amp_r / 100.0f;
            } else {
                /* 4/4 MOD+ANA: K1..K4 = LFO1 RT, LFO1 DP, LFO1 FD, LFO2 RT */
                k[0].label = "lfo1 r"; itoa_s((int)vs->lfo_rate, k[0].value);      k[0].amt = vs->lfo_rate / 100.0f;
                k[1].label = "lfo1 d"; itoa_s((int)vs->lfo_depth, k[1].value);     k[1].amt = vs->lfo_depth / 100.0f;
                k[2].label = "lfo fd"; itoa_s((int)vs->lfo_fade_time, k[2].value); k[2].amt = vs->lfo_fade_time / 100.0f;
                k[3].label = "lfo2 r"; itoa_s((int)vs->lfo2_rate, k[3].value);     k[3].amt = vs->lfo2_rate / 100.0f;
            }
        } else if (stage_mix.slot[0].eng == ENG_EP) {
            static const char *const EPATKN[6] = {"OFF", "Mk1", "Wurl", "Clav", "CP80", "USER"};
            static const char *const EPBDYN[6] = {"OFF", "Suit", "Mk1", "Wurl", "Dyno", "USER"};
            const ep_state_t *ep = &stage_mix.slot[0].u.ep;
            const ep_params_t *p = &ep->p;
            if (stage_para_sub == 2u) {
                /* 3/3 EP HYBRID: K1..K4 = ATK SM, ATK LV, BDY SM, BDY LV */
                k[0].label = "atk sm"; cat_s(k[0].value, EPATKN[ep->atk_smp < 6u ? ep->atk_smp : 0u]);
                k[0].n = 6; k[0].cur = (int)(ep->atk_smp < 6u ? ep->atk_smp : 0u);
                k[1].label = "atk lv"; pct_text(k[1].value, ep->atk_lvl); k[1].amt = ep->atk_lvl / 100.0f;
                k[2].label = "bdy sm"; cat_s(k[2].value, EPBDYN[ep->body_smp < 6u ? ep->body_smp : 0u]);
                k[2].n = 6; k[2].cur = (int)(ep->body_smp < 6u ? ep->body_smp : 0u);
                k[3].label = "bdy lv"; pct_text(k[3].value, ep->body_lvl); k[3].amt = ep->body_lvl / 100.0f;
            } else if (stage_para_sub == 1u) {
                /* 2/3 EP PHYS: K1..K4 = SYMM, THUMP, KEYOFF, STEREO */
                k[0].label = "symm";   pct_text(k[0].value, ep->symmetry); k[0].amt = ep->symmetry / 100.0f;
                k[1].label = "thump";  pct_text(k[1].value, p->thump);     k[1].amt = p->thump / 100.0f;
                k[2].label = "keyoff"; pct_text(k[2].value, ep->key_off);  k[2].amt = ep->key_off / 100.0f;
                k[3].label = "stereo"; cat_s(k[3].value, p->stereo_pan ? "Pan" : "Mono");
                k[3].n = 2; k[3].cur = p->stereo_pan ? 1 : 0;
            } else {
                /* 1/3 EP STAGE: K1..K4 = TINE, BARK, TREM, RATE */
                k[0].label = "tine";   pct_text(k[0].value, p->tine);       k[0].amt = p->tine / 100.0f;
                k[1].label = "bark";   pct_text(k[1].value, p->bark);       k[1].amt = p->bark / 100.0f;
                k[2].label = "trem";   pct_text(k[2].value, p->trem_depth); k[2].amt = p->trem_depth / 100.0f;
                k[3].label = "rate";   pct_text(k[3].value, p->trem_rate);  k[3].amt = p->trem_rate / 100.0f;
            }
        } else if (stage_mix.slot[0].eng == ENG_FM) {
            static const char *const FMFT[4] = {"LP12", "LP24", "BP", "HP"};
            static const char *const FMVM[3] = {"Poly", "Mono", "Leg"};
            const fm_state_t *fs = &stage_mix.slot[0].u.fm;
            const fm_patch_t *p = &fs->patch;
            if (stage_para_sub == 0u) {
                /* 1/4 FM LIVE: K1..K4 = CUTOFF, RESO, BRIGHT, DRIVE */
                k[0].label = "cutoff"; pct_text(k[0].value, fs->cutoff);     k[0].amt = fs->cutoff / 100.0f;
                k[1].label = "reso";   pct_text(k[1].value, fs->reso);       k[1].amt = fs->reso / 100.0f;
                k[2].label = "bright"; pct_text(k[2].value, p->mod_bright);  k[2].amt = p->mod_bright / 100.0f;
                k[3].label = "drive";  pct_text(k[3].value, fs->drive);      k[3].amt = fs->drive / 100.0f;
            } else if (stage_para_sub == 1u) {
                /* 2/4 FM FILT+LFO: K1..K4 = F.TYPE, F.ENV, F.DEC, K.TRK */
                int fe = (int)fs->filt_env;
                k[0].label = "f.type"; cat_s(k[0].value, FMFT[fs->filt_type & 3u]); k[0].n = 4; k[0].cur = (int)(fs->filt_type & 3u);
                k[1].label = "f.env";
                if (fe > 0) { k[1].value[0] = '+'; itoa_s(fe, k[1].value + 1); } else itoa_s(fe, k[1].value);
                k[1].amt = (float)(fe + 100) / 200.0f;
                k[2].label = "f.dec";  pct_text(k[2].value, fs->filt_dec);   k[2].amt = fs->filt_dec / 100.0f;
                k[3].label = "k.trk";  pct_text(k[3].value, fs->key_track);  k[3].amt = fs->key_track / 100.0f;
            } else if (stage_para_sub == 2u) {
                /* 3/4 FM PLAY: K1..K4 = DECAY, VEL, VOICE, GLIDE */
                k[0].label = "decay";  pct_text(k[0].value, fs->env_dec);          k[0].amt = fs->env_dec / 100.0f;
                k[1].label = "vel";    itoa_s((int)p->op[1].vel_sens, k[1].value); k[1].amt = p->op[1].vel_sens / 7.0f;
                k[2].label = "voice";  cat_s(k[2].value, FMVM[fs->poly_mode < 3u ? fs->poly_mode : 0u]);
                k[2].n = 3; k[2].cur = (int)(fs->poly_mode < 3u ? fs->poly_mode : 0u);
                k[3].label = "glide";  pct_text(k[3].value, fs->glide);            k[3].amt = fs->glide / 100.0f;
            } else {
                /* 4/4 FM CORE: K1..K4 = ALGO, FDBK, MOD 2, M.RATI */
                int mr = (int)fs->mod_ratio;
                k[0].label = "algo";   itoa_s((int)p->algorithm + 1, k[0].value); k[0].amt = p->algorithm / 31.0f;
                k[1].label = "fdbk";   itoa_s((int)p->feedback, k[1].value);      k[1].amt = p->feedback / 7.0f;
                k[2].label = "mod 2";  itoa_s((int)p->op[1].level, k[2].value);   k[2].amt = p->op[1].level / 99.0f;
                k[3].label = "m.rati";
                if (mr > 0) { k[3].value[0] = '+'; itoa_s(mr, k[3].value + 1); } else itoa_s(mr, k[3].value);
                k[3].amt = (float)(mr + 2) / 6.0f;
            }
        } else if (stage_para_sub == 0u) {
            /* 1/2 MULTI-SAMPLER: K1..K4 = TONE, BRILL, ATTACK, RELEASE */
            k[0].label = "tone";   cat_s(k[0].value, TONE_TITLE[set.tone]);   k[0].n = 4; k[0].cur = set.tone;
            k[1].label = "brill";  pct_text(k[1].value, set.brill);           k[1].amt = set.brill / 100.0f;
            k[2].label = "attack"; itoa_s((int)stage_smp_att_ms, k[2].value); cat_s(k[2].value, "m");
            k[2].amt = stage_smp_att_ms / 1200.0f;
            k[3].label = "releas"; itoa_s((int)stage_smp_rel_ms, k[3].value); cat_s(k[3].value, "m");
            k[3].amt = stage_smp_rel_ms / 2500.0f;
        } else if (stage_para_sub == 1u) {
            /* 2/7 CUTOFF VEL (piano): K1 = ON/OFF, K2 = floor (soft hit), K3 = top (hard hit) */
            k[0].label = "cf.on"; cat_s(k[0].value, stage_cf_on ? "ON" : "OFF"); k[0].n = 2; k[0].cur = stage_cf_on;
            k[1].label = "cf.flr"; pct_text(k[1].value, stage_cf_floor_pct); k[1].amt = stage_cf_floor_pct / 100.0f;
            k[2].label = "cf.top"; pct_text(k[2].value, stage_cf_top_pct); k[2].amt = stage_cf_top_pct / 100.0f;
        } else if (stage_para_sub == 2u) {
            /* 3/6 LAYER 2 (the additive attack layer): K1 = cutoff, K2 = release/fade time */
            k[0].label = "l2.cut"; pct_text(k[0].value, stage_l2_cut); k[0].amt = stage_l2_cut / 100.0f;
            k[1].label = "l2.rel";
            if (stage_l2_rel_ms == 0u) cat_s(k[1].value, "NATIVE");
            else { itoa_s((int)stage_l2_rel_ms, k[1].value); cat_s(k[1].value, "m"); }
            k[1].amt = stage_l2_rel_ms / 4000.0f;
        } else if (stage_para_sub == 3u) {
            /* 4/6 LEVELS: K1 = raw sample (Nord etc.), K2 = WOOD (fixed soundboard resonance),
             * K3 = BODY (per-note tuned body) -- three independent output levels */
            k[0].label = "smp.lv"; pct_text(k[0].value, stage_smp_lvl); k[0].amt = stage_smp_lvl / 100.0f;
            k[1].label = "wood"; pct_text(k[1].value, stage_wood_lvl); k[1].amt = stage_wood_lvl / 100.0f;
            k[2].label = "body"; pct_text(k[2].value, stage_body_lvl); k[2].amt = stage_body_lvl / 100.0f;
        } else if (stage_para_sub == 4u) {
            /* 5/7 BODY ENV: a full ADSR with no sustain plateau -- decay keeps falling the whole time the key's
             * down, shape sets its curve (0 exponential .. 100 linear, a harder stop) */
            k[0].label = "b.att"; secs_text(k[0].value, body_att_ms((int)stage_body_att));
            k[0].amt = stage_body_att / 100.0f;
            k[1].label = "b.dec"; secs_text(k[1].value, body_dec_ms((int)stage_body_dec));
            k[1].amt = stage_body_dec / 100.0f;
            k[2].label = "b.shp"; pct_text(k[2].value, stage_body_shape); k[2].amt = stage_body_shape / 100.0f;
            k[3].label = "b.rel"; secs_text(k[3].value, body_rel_ms((int)stage_body_rel));
            k[3].amt = stage_body_rel / 100.0f;
        } else if (stage_para_sub == 5u) {
            /* 6/7 BODY TONE: its own peaking/bell EQ -- freq (where the bump sits), gain (how much; 50 =
             * flat/no-op) and Q (how wide/narrow it is) */
            int qx = body_q_x10((int)stage_body_q), gdb = body_gain_db((int)stage_body_gain);
            char t[4];
            k[0].label = "b.freq"; hz_text(k[0].value, body_freq_hz((int)stage_body_freq));
            k[0].amt = stage_body_freq / 100.0f;
            k[1].label = "b.gain";
            if (gdb > 0) { k[1].value[0] = '+'; itoa_s(gdb, k[1].value + 1); } else itoa_s(gdb, k[1].value);
            cat_s(k[1].value, "dB");
            k[1].amt = stage_body_gain / 100.0f;
            k[2].label = "b.q";
            itoa_s(qx / 10, k[2].value); cat_s(k[2].value, "."); itoa_s(qx % 10, t); cat_s(k[2].value, t);
            k[2].amt = stage_body_q / 100.0f;
            k[3].label = "b.cut"; hz_text(k[3].value, body_cutoff_hz((int)stage_body_cut));
            k[3].amt = stage_body_cut / 100.0f;
        } else {
            /* 7/7 COMPRESSOR (the whole motor-1 bus): K1 = threshold, K2 = ratio, K3 = attack, K4 = release;
             * ratio 1:1 (lowest) is transparent, no cost -- the knob's own off position */
            k[0].label = "c.thr"; pct_text(k[0].value, stage_comp_thresh); k[0].amt = stage_comp_thresh / 100.0f;
            k[1].label = "c.rat"; itoa_s((int)stage_comp_ratio, k[1].value); cat_s(k[1].value, ":1");
            k[1].amt = (stage_comp_ratio - 1) / 19.0f;
            k[2].label = "c.att"; itoa_s((int)stage_comp_att_ms, k[2].value); cat_s(k[2].value, "m");
            k[2].amt = stage_comp_att_ms / 500.0f;
            k[3].label = "c.rel"; itoa_s((int)stage_comp_rel_ms, k[3].value); cat_s(k[3].value, "m");
            k[3].amt = stage_comp_rel_ms / 4000.0f;
        }
    } else if (page == PG_FX) {
        if (stage_fx_sub == 1u) {
            /* 2/7 Dedicated ROTARY / LESLIE edit page */
            const organ_state_t *og = &stage_mix.slot[0].u.organ;
            int shz = og->rot_slow_dhz ? (int)og->rot_slow_dhz : 8;
            int fhz = og->rot_fast_dhz ? (int)og->rot_fast_dhz : 68;
            char t[8];
            k[0].label = "rotary";
            cat_s(k[0].value, !og->p.rotary_on ? "OFF" : og->p.rotary_fast ? "FAST" : "SLOW");
            k[0].n = 3; k[0].cur = !og->p.rotary_on ? 0 : og->p.rotary_fast ? 2 : 1;
            k[1].label = "drive";
            if (og->p.drive == 0) cat_s(k[1].value, "OFF"); else itoa_s((int)og->p.drive, k[1].value);
            k[1].amt = og->p.drive / 100.0f;
            k[2].label = "slow";
            itoa_s(shz / 10, t); cat_s(k[2].value, t); cat_s(k[2].value, "."); itoa_s(shz % 10, t); cat_s(k[2].value, t);
            k[2].amt = (shz - 5) / 55.0f;
            k[3].label = "fast";
            itoa_s(fhz / 10, t); cat_s(k[3].value, t); cat_s(k[3].value, "."); itoa_s(fhz % 10, t); cat_s(k[3].value, t);
            k[3].amt = (fhz - 40) / 60.0f;
        } else if (stage_fx_sub == 2u) {
            /* 3/7 Dedicated CHORUS edit page */
            k[0].label = "mix";    pct_text(k[0].value, stage_fx.p.chorus_mix);   k[0].amt = stage_fx.p.chorus_mix / 100.0f;
            k[1].label = "rate";   pct_text(k[1].value, stage_fx.p.chorus_rate);  k[1].amt = stage_fx.p.chorus_rate / 100.0f;
            k[2].label = "depth";  pct_text(k[2].value, stage_fx.p.chorus_depth); k[2].amt = stage_fx.p.chorus_depth / 100.0f;
            k[3].label = "chorus"; cat_s(k[3].value, stage_fx.p.chorus_mix ? "ON" : "OFF");
            k[3].n = 2; k[3].cur = stage_fx.p.chorus_mix ? 1 : 0;
        } else if (stage_fx_sub == 3u) {
            /* 4/7 Dedicated DELAY edit page */
            k[0].label = "mix";    pct_text(k[0].value, stage_fx.p.delay_mix);  k[0].amt = stage_fx.p.delay_mix / 100.0f;
            k[1].label = "time";   pct_text(k[1].value, stage_fx.p.delay_time); k[1].amt = stage_fx.p.delay_time / 100.0f;
            k[2].label = "fb";     pct_text(k[2].value, stage_fx.p.delay_fb);   k[2].amt = stage_fx.p.delay_fb / 100.0f;
            k[3].label = "mode";   cat_s(k[3].value, stage_fx.p.delay_pingpong ? "PingP" : "Norm");
            k[3].n = 2; k[3].cur = stage_fx.p.delay_pingpong ? 1 : 0;
        } else if (stage_fx_sub == 4u) {
            /* 5/7 Dedicated REVERB edit page */
            k[0].label = "mix";    pct_text(k[0].value, stage_fx.p.reverb_mix);  k[0].amt = stage_fx.p.reverb_mix / 100.0f;
            k[1].label = "size";   pct_text(k[1].value, stage_fx.p.reverb_size); k[1].amt = stage_fx.p.reverb_size / 100.0f;
            k[2].label = "damp";   pct_text(k[2].value, stage_fx.p.reverb_damp); k[2].amt = stage_fx.p.reverb_damp / 100.0f;
            k[3].label = "reverb"; cat_s(k[3].value, stage_fx.p.reverb_mix ? "ON" : "OFF");
            k[3].n = 2; k[3].cur = stage_fx.p.reverb_mix ? 1 : 0;
        } else if (stage_fx_sub == 5u) {
            /* 6/7 Dedicated 4-BAND EQ page */
            static const char *const EQL[4] = {"low", "l-mid", "h-mid", "high"};
            int j;
            for (j = 0; j < 4; j++) {
                int g = (int)stage_fx.p.eq_gain[j];
                k[j].label = EQL[j];
                if (g > 0) { k[j].value[0] = '+'; itoa_s(g, k[j].value + 1); }
                else itoa_s(g, k[j].value);
                k[j].amt = (g + 12) / 24.0f;
            }
        } else if (stage_fx_sub == 6u) {
            /* 7/7 Dedicated MOD INSERT & LIMITER page */
            static const char *const MN[4] = {"OFF", "Trem", "Pan", "Phas"};
            k[0].label = "insert"; cat_s(k[0].value, MN[stage_fx.p.mod_type & 3u]);
            k[0].n = 4; k[0].cur = (int)(stage_fx.p.mod_type & 3u);
            k[1].label = "rate";   pct_text(k[1].value, stage_fx.p.mod_rate);  k[1].amt = stage_fx.p.mod_rate / 100.0f;
            k[2].label = "depth";  pct_text(k[2].value, stage_fx.p.mod_depth); k[2].amt = stage_fx.p.mod_depth / 100.0f;
            k[3].label = "limit";  cat_s(k[3].value, stage_fx.p.limiter_on ? "ON" : "OFF");
            k[3].n = 2; k[3].cur = stage_fx.p.limiter_on ? 1 : 0;
        } else {
            /* 1/7 Main FX MIX overview */
            k[0].label = "chorus"; pct_text(k[0].value, stage_fx.p.chorus_mix); k[0].amt = stage_fx.p.chorus_mix / 100.0f;
            k[1].label = "delay";  pct_text(k[1].value, stage_fx.p.delay_mix);  k[1].amt = stage_fx.p.delay_mix / 100.0f;
            k[2].label = "reverb"; pct_text(k[2].value, stage_fx.p.reverb_mix); k[2].amt = stage_fx.p.reverb_mix / 100.0f;
            k[3].label = "limit";  cat_s(k[3].value, stage_fx.p.limiter_on ? "ON" : "OFF");
            k[3].n = 2; k[3].cur = stage_fx.p.limiter_on ? 1 : 0;
        }
    } else if (page == PG_SYSTEM) {
        if (stage_sys_sub == 1u) {
            /* 2/3 TUNING & PITCH BEND */
            static const char *const NN[12] = {"C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B"};
            char ob[6];
            int sn = (int)stage_mix.split_note;
            k[0].label = "bend"; itoa_s((int)stage_bend_semis, k[0].value); cat_s(k[0].value, " st");
            k[0].amt = (stage_bend_semis - 1) / 11.0f;
            k[1].label = "split";
            k[1].value[0] = 0; cat_s(k[1].value, NN[sn % 12]); itoa_s(sn / 12 - 1, ob); cat_s(k[1].value, ob);
            k[1].amt = (sn - 36) / 60.0f;
            k[2].label = "transp";
            if (stage_mix.slot[0].transpose > 0) { k[2].value[0] = '+'; itoa_s((int)stage_mix.slot[0].transpose, k[2].value + 1); }
            else itoa_s((int)stage_mix.slot[0].transpose, k[2].value);
            k[2].amt = (stage_mix.slot[0].transpose + 12) / 24.0f;
            k[3].label = "reset"; cat_s(k[3].value, "2st/C4"); k[3].n = 2; k[3].cur = 0;
        } else {
            k[0].label = "local";
            cat_s(k[0].value, stage_ctrl_local_effective(&stage_ctrl) ? "ON" : "OFF");
            k[0].n = 2; k[0].cur = stage_ctrl_local_effective(&stage_ctrl) ? 1 : 0;
            k[1].label = "leds";
            itoa_s((int)stage_setlist.led_brightness, k[1].value); cat_s(k[1].value, "%");
            k[1].amt = stage_setlist.led_brightness / 100.0f;
            k[2].label = "drums";
            cat_s(k[2].value, stage_fmdrum.use_pcm_sd ? "SD PCM" : "FM Kit");
            k[2].n = 2; k[2].cur = stage_fmdrum.use_pcm_sd ? 1 : 0;
            k[3].label = "ble";
            cat_s(k[3].value, stage_setlist.ble_enabled ? "ON" : "OFF");
            k[3].n = 2; k[3].cur = stage_setlist.ble_enabled ? 1 : 0;
        }
#endif
    } else {
        float secs = erk_room_seconds(set.room, q15_of(set.size));
        int ds = (int)(secs * 10 + 0.5f);
        char t[8];
        k[0].label = "room";
        cat_s(k[0].value, ROOM_TITLE[set.room]);
        k[0].n = 4;
        k[0].cur = set.room;
        k[1].label = "size";
        itoa_s(ds / 10, t);
        cat_s(k[1].value, t);
        cat_s(k[1].value, ".");
        itoa_s(ds % 10, t);
        cat_s(k[1].value, t);
        cat_s(k[1].value, " s");
        k[1].amt = set.size / 100.0f;
        k[2].label = "amount";
        pct_text(k[2].value, set.amount);
        k[2].amt = set.amount / 100.0f;
        k[3].label = "width";
        pct_text(k[3].value, set.width);
        k[3].amt = set.width / 100.0f;
    }
}

/* a page knob by detents. Resonance turned down past 0 is off, turned up again on */
static void knob_turn(int page, int i, int d)
{
    uint8_t *v = 0;
    int lo = 0, hi = 100, step = 2, choice = 0;
    if (page == PG_ABOUT)
        return;
#if BOARD_SMK37
    if (page == PG_STAGE) {
        int es = (stage_edit_slot && (stage_mix.mode == PERF_LAYER || stage_mix.mode == PERF_SPLIT)) ? 1 : 0;
        int e = (int)stage_mix.slot[es].eng;
        if (e < 1 || e > 5) e = es ? ENG_VA : ENG_SAMPLER;
        if (i == 0) {
            static const uint8_t ENG_NAV[5] = {ENG_SAMPLER, ENG_EP, ENG_ORGAN, ENG_FM, ENG_VA};
            int cur_idx = es ? 1 : 0, j;
            for (j = 0; j < 5; j++) if ((int)ENG_NAV[j] == e) { cur_idx = j; break; }
            int next_idx = clamp(cur_idx + d, es ? 1 : 0, 4);
            int ne = (int)ENG_NAV[next_idx];
            if (ne != e) {
                uint8_t *ptab = es ? stage_preset_b_idx : stage_preset_idx;
                uint32_t lk = plat_lock();
                if (!es && ne != ENG_SAMPLER) erk_all_off();
                stage_mix_set_slot(&stage_mix, es, (stage_eng_t)ne, (int)ptab[ne], 1);
                if (!es) {
                    if (ne == ENG_ORGAN) {
                        stage_reset_eq_flat();
                        stage_fx_clear(&stage_fx);
                    } else if (ne == ENG_SAMPLER) {
                        stage_apply_piano_voicing((int)ptab[ENG_SAMPLER]);
                    } else if (ne == ENG_FM || ne == ENG_EP || ne == ENG_VA) {
                        if (e == ENG_SAMPLER) stage_reset_eq_flat();
                        if (stage_fx.p.reverb_mix == 0u) {
                            stage_fx.p.reverb_mix  = (ne == ENG_EP) ? 24u : 28u;
                            stage_fx.p.reverb_size = 52u;
                            stage_fx.p.reverb_damp = 48u;
                        }
                    } else {
                        if (e == ENG_SAMPLER) stage_reset_eq_flat();
                        if (e == ENG_ORGAN && stage_fx.p.reverb_mix == 0u)
                            stage_fx.p.reverb_mix = set.amount;
                    }
                }
                plat_unlock(lk);
                app_say(es ? "SLOT B" : "SLOT A", stage_eng_short((uint8_t)ne));
            }
        } else if (i == 1) {
            int np = (e == ENG_ORGAN) ? ORG_NPRESETS : (e == ENG_FM) ? FM_NPRESETS : (e == ENG_VA) ? VA_NPRESETS : (e == ENG_EP) ? EP_NPRESETS : MS_LOCAL_NPRESETS;
            uint8_t *ptab = es ? stage_preset_b_idx : stage_preset_idx;
            int pi = clamp((int)ptab[e] + d, 0, np - 1);
            ptab[e] = (uint8_t)pi;
            if (!es && e == ENG_SAMPLER) {
                stage_apply_piano_voicing(pi);
            } else {
                uint32_t lk = plat_lock();
                stage_mix_set_slot(&stage_mix, es, (stage_eng_t)e, pi, 1);
                plat_unlock(lk);
                if (!es && e == ENG_VA)
                    stage_bend_semis = (pi == 18) ? 12u : 2u; /* Prayer Lead: +/-12 st octave dive! */
            }
        } else if (i == 2) {
            int nm = clamp((int)stage_mix.mode + d, 0, 3);
            stage_mix_set_mode(&stage_mix, (stage_perf_mode_t)nm, stage_mix.split_note);
            if (nm == PERF_LAYER || nm == PERF_SPLIT) {
                if (stage_mix.slot[1].eng == ENG_NONE)
                    stage_mix_set_slot(&stage_mix, 1, ENG_VA, 0, 1);
            } else {
                stage_edit_slot = 0u;
            }
        } else if (i == 3) {
            stage_pad_mode = (uint8_t)clamp((int)stage_pad_mode + d, 0, 2);
        }
        ui.active = i; ui.active_at = plat_ms(); ui.strip_q = -1; ui.full = 1; ui.head_q = -1;
        return;
    }
    if (page == PG_PARA) {
        if (stage_pad_mode == 1u) {
            fmdrum_edit_knob(&stage_fmdrum, (stage_para_sub == 1u ? 4 : 0) + i, d * 2);
            fmdrum_trigger_piece(&stage_fmdrum, (int)stage_fmdrum.last_piece, 100);
        } else if (stage_mix.slot[0].eng == ENG_ORGAN) {
            organ_state_t *og = &stage_mix.slot[0].u.organ;
            organ_params_t *p = &og->p;
            if (stage_para_sub == 0u) {
                organ_set_drawbar(og, i, (int)p->drawbar[i] + d);
            } else if (stage_para_sub == 1u) {
                if (i == 0) organ_set_drawbar(og, 7, (int)p->drawbar[7] + d);
                else if (i == 1) organ_set_drawbar(og, 8, (int)p->drawbar[8] + d);
                else if (i == 2) p->key_click = (uint8_t)clamp((int)p->key_click + d * 4, 0, 100);
                else if (i == 3) {
                    int pc = clamp((!p->perc_on ? 0 : p->perc_3rd ? 2 : 1) + d, 0, 2);
                    p->perc_on = (uint8_t)(pc > 0); p->perc_3rd = (uint8_t)(pc == 2);
                }
            } else if (stage_para_sub == 2u) {
                if (i == 0) og->cab_body = (uint8_t)clamp((int)og->cab_body + d * 4, 0, 100);
                else if (i == 1) og->pre_glue = (uint8_t)clamp((int)og->pre_glue + d * 4, 0, 100);
                else if (i == 2) og->cab_tone = (uint8_t)clamp((int)og->cab_tone + d * 4, 0, 100);
                else if (i == 3) og->tape_warm = (uint8_t)clamp((int)og->tape_warm + d * 4, 0, 100);
            } else if (stage_para_sub == 3u) {
                if (i == 0) og->leslie_depth = (uint8_t)clamp((int)og->leslie_depth + d * 4, 0, 100);
                else if (i == 1) og->horn_bal = (uint8_t)clamp((int)og->horn_bal + d, 0, 12);
                else if (i == 2) og->rot_slow_dhz = (uint8_t)clamp((int)og->rot_slow_dhz + d, 3, 60);
                else if (i == 3) og->rot_fast_dhz = (uint8_t)clamp((int)og->rot_fast_dhz + d * 2, 40, 100);
            } else {
                if (i == 0) og->grit_amt = (uint8_t)clamp((int)og->grit_amt + d * 4, 0, 100);
                else if (i == 1) p->drive = (uint8_t)clamp((int)p->drive + d * 2, 0, 100);
                else if (i == 2) og->od_type = (uint8_t)clamp((int)og->od_type + d, 0, 1);
                else if (i == 3) og->lim_amt = (uint8_t)clamp((int)og->lim_amt + d * 4, 0, 100);
            }
        } else if (stage_mix.slot[0].eng == ENG_VA) {
            va_state_t *vs = &stage_mix.slot[0].u.va;
            va_params_t *p = &vs->p;
            if (stage_para_sub == 0u) {
                if (i == 0) p->cutoff = (uint8_t)clamp((int)p->cutoff + d * 3, 0, 100);
                else if (i == 1) p->reso = (uint8_t)clamp((int)p->reso + d * 3, 0, 100);
                else if (i == 2) vs->filt_drive = (uint8_t)clamp((int)vs->filt_drive + d * 4, 0, 100);
                else if (i == 3) {
                    vs->filt_env_bip = (int8_t)clamp((int)vs->filt_env_bip + d * 4, -100, 100);
                    p->filt_env_amt = (uint8_t)(vs->filt_env_bip > 0 ? vs->filt_env_bip : 0);
                }
            } else if (stage_para_sub == 1u) {
                if (i == 0) p->wave = (uint8_t)clamp((int)p->wave + d, 0, 6);
                else if (i == 1) {
                    if (p->wave == VA_WAVE_SUPERSAW)
                        p->detune = (uint8_t)clamp((int)p->detune + d * 3, 0, 100);
                    else if (p->wave == VA_WAVE_MORPH)
                        p->pw = (uint8_t)clamp((int)p->pw + d * 3, 0, 100);
                    else
                        p->pw = (uint8_t)clamp((int)p->pw + d * 3, 10, 90);
                } else if (i == 2) vs->dwgs_idx = (uint8_t)clamp((int)vs->dwgs_idx + d, 0, 15);
                else if (i == 3) vs->osc_xmod = (uint8_t)clamp((int)vs->osc_xmod + d, 0, 2);
            } else if (stage_para_sub == 2u) {
                if (i == 0) p->amp_a = (uint8_t)clamp((int)p->amp_a + d * 3, 0, 100);
                else if (i == 1) p->amp_d = (uint8_t)clamp((int)p->amp_d + d * 3, 0, 100);
                else if (i == 2) p->amp_s = (uint8_t)clamp((int)p->amp_s + d * 3, 0, 100);
                else if (i == 3) p->amp_r = (uint8_t)clamp((int)p->amp_r + d * 3, 0, 100);
            } else {
                if (i == 0) vs->lfo_rate = (uint8_t)clamp((int)vs->lfo_rate + d * 3, 0, 100);
                else if (i == 1) vs->lfo_depth = (uint8_t)clamp((int)vs->lfo_depth + d * 3, 0, 100);
                else if (i == 2) vs->lfo_fade_time = (uint8_t)clamp((int)vs->lfo_fade_time + d * 4, 0, 100);
                else if (i == 3) vs->lfo2_rate = (uint8_t)clamp((int)vs->lfo2_rate + d * 3, 0, 100);
            }
        } else if (stage_mix.slot[0].eng == ENG_EP) {
            ep_state_t *ep = &stage_mix.slot[0].u.ep;
            ep_params_t *p = &ep->p;
            if (stage_para_sub == 2u) {
                if (i == 0) ep->atk_smp = (uint8_t)clamp((int)ep->atk_smp + d, 0, 5);
                else if (i == 1) ep->atk_lvl = (uint8_t)clamp((int)ep->atk_lvl + d * 4, 0, 100);
                else if (i == 2) ep->body_smp = (uint8_t)clamp((int)ep->body_smp + d, 0, 5);
                else if (i == 3) ep->body_lvl = (uint8_t)clamp((int)ep->body_lvl + d * 4, 0, 100);
            } else if (stage_para_sub == 1u) {
                if (i == 0) ep->symmetry = (uint8_t)clamp((int)ep->symmetry + d * 4, 0, 100);
                else if (i == 1) p->thump = (uint8_t)clamp((int)p->thump + d * 4, 0, 100);
                else if (i == 2) ep->key_off = (uint8_t)clamp((int)ep->key_off + d * 4, 0, 100);
                else if (i == 3) p->stereo_pan = d > 0 ? 1u : d < 0 ? 0u : p->stereo_pan;
            } else {
                if (i == 0) p->tine = (uint8_t)clamp((int)p->tine + d * 3, 0, 100);
                else if (i == 1) p->bark = (uint8_t)clamp((int)p->bark + d * 3, 0, 100);
                else if (i == 2) p->trem_depth = (uint8_t)clamp((int)p->trem_depth + d * 4, 0, 100);
                else if (i == 3) p->trem_rate = (uint8_t)clamp((int)p->trem_rate + d * 4, 0, 100);
            }
        } else if (stage_mix.slot[0].eng == ENG_FM) {
            fm_state_t *fs = &stage_mix.slot[0].u.fm;
            fm_patch_t *p = &fs->patch;
            if (stage_para_sub == 0u) {
                if (i == 0) fs->cutoff = (uint8_t)clamp((int)fs->cutoff + d * 3, 0, 100);
                else if (i == 1) fs->reso = (uint8_t)clamp((int)fs->reso + d * 3, 0, 100);
                else if (i == 2) p->mod_bright = (uint8_t)clamp((int)p->mod_bright + d * 4, 0, 100);
                else if (i == 3) fs->drive = (uint8_t)clamp((int)fs->drive + d * 4, 0, 100);
            } else if (stage_para_sub == 1u) {
                if (i == 0) fs->filt_type = (uint8_t)clamp((int)fs->filt_type + d, 0, 3);
                else if (i == 1) fs->filt_env = (int8_t)clamp((int)fs->filt_env + d * 4, -100, 100);
                else if (i == 2) fs->filt_dec = (uint8_t)clamp((int)fs->filt_dec + d * 4, 0, 100);
                else if (i == 3) fs->key_track = (uint8_t)clamp((int)fs->key_track + d * 4, 0, 100);
            } else if (stage_para_sub == 2u) {
                if (i == 0) fs->env_dec = (uint8_t)clamp((int)fs->env_dec + d * 4, 0, 100);
                else if (i == 1) p->op[1].vel_sens = (uint8_t)clamp((int)p->op[1].vel_sens + d, 0, 7);
                else if (i == 2) fs->poly_mode = (uint8_t)clamp((int)fs->poly_mode + d, 0, 2);
                else if (i == 3) fs->glide = (uint8_t)clamp((int)fs->glide + d * 4, 0, 100);
            } else {
                if (i == 0) p->algorithm = (uint8_t)clamp((int)p->algorithm + d, 0, 31);
                else if (i == 1) p->feedback = (uint8_t)clamp((int)p->feedback + d, 0, 7);
                else if (i == 2) p->op[1].level = (uint8_t)clamp((int)p->op[1].level + d * 2, 0, 99);
                else if (i == 3) fs->mod_ratio = (int8_t)clamp((int)fs->mod_ratio + d, -2, 4);
            }
        } else if (stage_para_sub == 0u) {
            if (i == 0) set.tone = (uint8_t)clamp((int)set.tone + d, 0, 3);
            else if (i == 1) set.brill = (uint8_t)clamp((int)set.brill + d * 3, 0, 100);
            else if (i == 2) {
                stage_smp_att_ms = (uint16_t)clamp((int)stage_smp_att_ms + d * 25, 0, 1200);
                erk_set_sampler_env((int)stage_smp_att_ms, (int)stage_smp_rel_ms);
            } else if (i == 3) {
                stage_smp_rel_ms = (uint16_t)clamp((int)stage_smp_rel_ms + d * 50, 0, 2500);
                erk_set_sampler_env((int)stage_smp_att_ms, (int)stage_smp_rel_ms);
            }
            changed();
        } else if (stage_para_sub == 1u) {
            if (i == 0) {
                stage_cf_on = (uint8_t)clamp((int)stage_cf_on + d, 0, 1);
                erk_set_cutoff_vel(stage_cf_on, (int)stage_cf_floor_pct, (int)stage_cf_top_pct);
            } else if (i == 1) {
                stage_cf_floor_pct = (uint8_t)clamp((int)stage_cf_floor_pct + d, 0, 100);
                erk_set_cutoff_vel(stage_cf_on, (int)stage_cf_floor_pct, (int)stage_cf_top_pct);
            } else if (i == 2) {
                stage_cf_top_pct = (uint8_t)clamp((int)stage_cf_top_pct + d, 0, 100);
                erk_set_cutoff_vel(stage_cf_on, (int)stage_cf_floor_pct, (int)stage_cf_top_pct);
            }
        } else if (stage_para_sub == 2u) {
            if (i == 0) {
                stage_l2_cut = (uint8_t)clamp((int)stage_l2_cut + d * 3, 0, 100);
                erk_set_layer2((int)stage_l2_cut, (int)stage_l2_rel_ms);
            } else if (i == 1) {
                stage_l2_rel_ms = (uint16_t)clamp((int)stage_l2_rel_ms + d * 50, 0, 4000);
                erk_set_layer2((int)stage_l2_cut, (int)stage_l2_rel_ms);
            }
        } else if (stage_para_sub == 3u) {
            if (i == 0) {
                stage_smp_lvl = (uint8_t)clamp((int)stage_smp_lvl + d * 3, 0, 100);
                erk_set_sample_level(q15_of((int)stage_smp_lvl));
            } else if (i == 1) {
                stage_wood_lvl = (uint8_t)clamp((int)stage_wood_lvl + d * 3, 0, 100);
                erk_set_wood(q15_of((int)stage_wood_lvl));
            } else if (i == 2) {
                stage_body_lvl = (uint8_t)clamp((int)stage_body_lvl + d * 3, 0, 100);
                erk_set_body(q15_of((int)stage_body_lvl), body_att_ms((int)stage_body_att),
                             body_dec_ms((int)stage_body_dec), (int)stage_body_shape,
                             body_rel_ms((int)stage_body_rel), body_freq_hz((int)stage_body_freq),
                             body_gain_db((int)stage_body_gain), body_q_x10((int)stage_body_q),
                             body_cutoff_hz((int)stage_body_cut));
            }
        } else if (stage_para_sub == 4u) {
            if (i == 0)
                stage_body_att = (uint8_t)clamp((int)stage_body_att + d * 3, 0, 100);
            else if (i == 1)
                stage_body_dec = (uint8_t)clamp((int)stage_body_dec + d * 3, 0, 100);
            else if (i == 2)
                stage_body_shape = (uint8_t)clamp((int)stage_body_shape + d * 3, 0, 100);
            else if (i == 3)
                stage_body_rel = (uint8_t)clamp((int)stage_body_rel + d * 3, 0, 100);
            erk_set_body(q15_of((int)stage_body_lvl), body_att_ms((int)stage_body_att),
                         body_dec_ms((int)stage_body_dec), (int)stage_body_shape,
                         body_rel_ms((int)stage_body_rel), body_freq_hz((int)stage_body_freq),
                         body_gain_db((int)stage_body_gain), body_q_x10((int)stage_body_q),
                         body_cutoff_hz((int)stage_body_cut));
        } else if (stage_para_sub == 5u) {
            if (i == 0)
                stage_body_freq = (uint8_t)clamp((int)stage_body_freq + d * 3, 0, 100);
            else if (i == 1)
                stage_body_gain = (uint8_t)clamp((int)stage_body_gain + d * 3, 0, 100);
            else if (i == 2)
                stage_body_q = (uint8_t)clamp((int)stage_body_q + d * 3, 0, 100);
            else if (i == 3)
                stage_body_cut = (uint8_t)clamp((int)stage_body_cut + d * 3, 0, 100);
            erk_set_body(q15_of((int)stage_body_lvl), body_att_ms((int)stage_body_att),
                         body_dec_ms((int)stage_body_dec), (int)stage_body_shape,
                         body_rel_ms((int)stage_body_rel), body_freq_hz((int)stage_body_freq),
                         body_gain_db((int)stage_body_gain), body_q_x10((int)stage_body_q),
                         body_cutoff_hz((int)stage_body_cut));
        } else {
            if (i == 0)
                stage_comp_thresh = (uint8_t)clamp((int)stage_comp_thresh + d * 3, 0, 100);
            else if (i == 1)
                stage_comp_ratio = (uint8_t)clamp((int)stage_comp_ratio + d, 1, 20);
            else if (i == 2)
                stage_comp_att_ms = (uint16_t)clamp((int)stage_comp_att_ms + d * 5, 1, 500);
            else if (i == 3)
                stage_comp_rel_ms = (uint16_t)clamp((int)stage_comp_rel_ms + d * 20, 10, 4000);
            erk_set_compressor((int)stage_comp_thresh, (int)stage_comp_ratio,
                                (int)stage_comp_att_ms, (int)stage_comp_rel_ms);
        }
        ui.active = i; ui.active_at = plat_ms(); ui.strip_q = -1; ui.full = 1;
        return;
    }
    if (page == PG_FX) {
        if (stage_fx_sub == 1u) {
            /* 2/7 ROTARY / LESLIE */
            organ_state_t *og = &stage_mix.slot[0].u.organ;
            if (i == 0) {
                int r = clamp((!og->p.rotary_on ? 0 : og->p.rotary_fast ? 2 : 1) + d, 0, 2);
                og->p.rotary_on = (uint8_t)(r > 0); og->p.rotary_fast = (uint8_t)(r == 2);
                og->rot_mod = og->p.rotary_fast ? 127u : 0u;
            } else if (i == 1) {
                og->p.drive = (uint8_t)clamp((int)og->p.drive + d * 2, 0, 100);
            } else if (i == 2) {
                int cur = og->rot_slow_dhz ? (int)og->rot_slow_dhz : 8;
                og->rot_slow_dhz = (uint8_t)clamp(cur + d * 2, 3, 60);
            } else if (i == 3) {
                int cur = og->rot_fast_dhz ? (int)og->rot_fast_dhz : 68;
                og->rot_fast_dhz = (uint8_t)clamp(cur + d * 2, 40, 100);
            }
        } else if (stage_fx_sub == 2u) {
            /* 3/7 CHORUS */
            if (i == 0) stage_fx.p.chorus_mix = (uint8_t)clamp((int)stage_fx.p.chorus_mix + d * 4, 0, 100);
            else if (i == 1) stage_fx.p.chorus_rate = (uint8_t)clamp((int)stage_fx.p.chorus_rate + d * 4, 0, 100);
            else if (i == 2) stage_fx.p.chorus_depth = (uint8_t)clamp((int)stage_fx.p.chorus_depth + d * 4, 0, 100);
            else stage_fx.p.chorus_mix = d > 0 ? (stage_fx.p.chorus_mix ? stage_fx.p.chorus_mix : 35u) : d < 0 ? 0u : stage_fx.p.chorus_mix;
        } else if (stage_fx_sub == 3u) {
            /* 4/7 DELAY */
            if (i == 0) stage_fx.p.delay_mix = (uint8_t)clamp((int)stage_fx.p.delay_mix + d * 4, 0, 100);
            else if (i == 1) stage_fx.p.delay_time = (uint8_t)clamp((int)stage_fx.p.delay_time + d * 4, 0, 100);
            else if (i == 2) stage_fx.p.delay_fb = (uint8_t)clamp((int)stage_fx.p.delay_fb + d * 4, 0, 95);
            else stage_fx.p.delay_pingpong = d > 0 ? 1u : d < 0 ? 0u : stage_fx.p.delay_pingpong;
        } else if (stage_fx_sub == 4u) {
            /* 5/7 REVERB (zero Flash-save glitch while turning!) */
            if (i == 0) {
                stage_fx.p.reverb_mix = (uint8_t)clamp((int)stage_fx.p.reverb_mix + d * 4, 0, 100);
                set.amount = stage_fx.p.reverb_mix;
            } else if (i == 1) {
                stage_fx.p.reverb_size = (uint8_t)clamp((int)stage_fx.p.reverb_size + d * 4, 0, 100);
                set.size = stage_fx.p.reverb_size;
            } else if (i == 2) {
                stage_fx.p.reverb_damp = (uint8_t)clamp((int)stage_fx.p.reverb_damp + d * 4, 0, 100);
            } else {
                stage_fx.p.reverb_mix = d > 0 ? (stage_fx.p.reverb_mix ? stage_fx.p.reverb_mix : 28u) : d < 0 ? 0u : stage_fx.p.reverb_mix;
                set.amount = stage_fx.p.reverb_mix;
            }
        } else if (stage_fx_sub == 5u) {
            /* 6/7 4-BAND EQ */
            stage_fx.p.eq_gain[i] = (int8_t)clamp((int)stage_fx.p.eq_gain[i] + d, -12, 12);
        } else if (stage_fx_sub == 6u) {
            /* 7/7 MOD INSERT & LIMITER */
            if (i == 0) stage_fx.p.mod_type = (uint8_t)clamp((int)stage_fx.p.mod_type + d, 0, 3);
            else if (i == 1) stage_fx.p.mod_rate = (uint8_t)clamp((int)stage_fx.p.mod_rate + d * 4, 0, 100);
            else if (i == 2) stage_fx.p.mod_depth = (uint8_t)clamp((int)stage_fx.p.mod_depth + d * 4, 0, 100);
            else stage_fx.p.limiter_on = d > 0 ? 1u : d < 0 ? 0u : stage_fx.p.limiter_on;
        } else {
            /* 1/7 Main FX MIX overview */
            if (i == 0) stage_fx.p.chorus_mix = (uint8_t)clamp((int)stage_fx.p.chorus_mix + d * 4, 0, 100);
            else if (i == 1) stage_fx.p.delay_mix = (uint8_t)clamp((int)stage_fx.p.delay_mix + d * 4, 0, 100);
            else if (i == 2) {
                stage_fx.p.reverb_mix = (uint8_t)clamp((int)stage_fx.p.reverb_mix + d * 4, 0, 100);
                set.amount = stage_fx.p.reverb_mix;
            } else stage_fx.p.limiter_on = d > 0 ? 1u : d < 0 ? 0u : stage_fx.p.limiter_on;
        }
        ui.active = i; ui.active_at = plat_ms(); ui.strip_q = -1; ui.full = 1;
        return;
    }
    if (page == PG_SYSTEM) {
        if (stage_sys_sub == 1u) {
            if (i == 0) stage_bend_semis = (uint8_t)clamp((int)stage_bend_semis + d, 1, 12);
            else if (i == 1) stage_mix.split_note = (uint8_t)clamp((int)stage_mix.split_note + d, 36, 96);
            else if (i == 2) stage_mix.slot[0].transpose = (int8_t)clamp((int)stage_mix.slot[0].transpose + d, -24, 24);
            else if (i == 3 && d != 0) {
                stage_bend_semis = 2u;
                stage_mix.split_note = 60u;
                stage_mix.slot[0].transpose = 0;
            }
        } else {
            if (i == 0) {
                stage_ctrl.local_global = d > 0 ? 1u : d < 0 ? 0u : stage_ctrl.local_global;
            } else if (i == 1) {
                stage_setlist_set_brightness(&stage_setlist, (uint8_t)clamp((int)stage_setlist.led_brightness + d * 15, 25, 100));
                stage_save_setlist();
            } else if (i == 2) {
                stage_fmdrum.use_pcm_sd = d > 0 ? 1u : d < 0 ? 0u : stage_fmdrum.use_pcm_sd;
            } else if (i == 3) {
                stage_setlist.ble_enabled = d > 0 ? 1u : d < 0 ? 0u : stage_setlist.ble_enabled;
#if FM1B_BLE
                plat_ble_enable(stage_setlist.ble_enabled);
#endif
                stage_save_setlist();
            }
        }
        ui.active = i; ui.active_at = plat_ms(); ui.strip_q = -1; ui.full = 1;
        return;
    }
#endif
    if (page == PG_PLAY) {
        static uint8_t *const P[4] = {&set.tone, &set.room, &set.amount, &set.bpm};
        v = P[i];
        choice = i < 2;
        if (i == 3) {
            lo = 30;
            hi = 240;
        }
    } else if (page == PG_SETUP) {
        if (i == 0) {
            v = &set.una;
        } else {
#if BOARD_SMK37
            int f = set.flags, old = (int)JACK_MODE();
            if (i == 1)
                f = d > 0 ? f | (int)SF_WHEEL : d < 0 ? f & ~(int)SF_WHEEL : f;
            else if (i == 2)
                f = (f & ~(3 << SF_JACK_SH)) | clamp(old + d, 0, 2) << SF_JACK_SH;
            else
                set.padlight = (uint8_t)clamp(set.padlight + d, 0, 3);
            if (f != set.flags) {
                set.flags = (uint8_t)f;
                if (i == 2 && JACK_MODE() == 0)
                    ev_put(EV_JACK_LEARN, 0);     /* back to auto: the rest learnt again (the pedal up now) */
            }
            changed();
            ui.active = i;
            ui.active_at = plat_ms();
            ui.strip_q = -1;
            ui.full = 1;
#endif
            return;
        }
    } else if (page == PG_LAYER) {
        static uint8_t *const P[4] = {&set.layer, &set.lay_att, &set.lay_rel, &set.lay_tone};
        v = P[i];
        step = 5;
    } else if (page == PG_TONE) {
        static uint8_t *const P[4] = {&set.curve, &set.brill, &set.reso, &set.relnoise};
        v = P[i];
        choice = i == 0;
        if (i == 3)
            step = 5;
        if (i == 2) {
            if (d < 0 && set.reso_on && set.reso == 0) {
                set.reso_on = 0;
                changed();
            } else if (d > 0 && !set.reso_on) {
                set.reso_on = 1;
                changed();
                d = 0;
            }
        }
    } else {
        static uint8_t *const P[4] = {&set.room, &set.size, &set.amount, &set.width};
        v = P[i];
        choice = i == 0;
    }
    if (choice) {
        hi = 3;
        step = 1;
    }
    {
        int nv = *v + d * step;
        nv = nv < lo ? lo : nv > hi ? hi : nv;
        if (nv != *v) {
            *v = (uint8_t)nv;
            changed();
        }
    }
    ui.active = i;
    ui.active_at = plat_ms();
    ui.strip_q = -1;
    if (page != PG_PLAY)
        ui.full = 1;                          /* the settings pages draw their pictures from the values */
    if (page == PG_PLAY && choice)
        ui.head_q = -1;
}

/* ---------------------------------------------------------------- pads and lights */
#if BOARD_SMK37
/* a pad in colour c, its brightest channel at m (the hue kept) */
static void pad_lit(int p, const uint8_t *c, int m)
{
    int top = c[0] > c[1] ? c[0] : c[1];
    uint32_t r, g, b;
    top = top > c[2] ? top : c[2];
    r = (uint32_t)((c[0] * m + top / 2) / top);
    g = (uint32_t)((c[1] * m + top / 2) / top);
    b = (uint32_t)((c[2] * m + top / 2) / top);
    plat_pad_rgb(p, (uint8_t)r, (uint8_t)g, (uint8_t)b);
    ui.pad_rgb[p] = r << 16 | g << 8 | b;
}
#endif

static void lights(uint32_t pads_held)
{
#if SMK_NATIVE_STAGE
    int p;
    for (p = 0; p < 16; p++) {
        uint8_t r = 0, g = 0, b = 0;
        int held = (int)((pads_held >> p) & 1u);
        if (stage_chord_pads && p < 8) {
            r = held ? 255 : 90; g = held ? 220 : 40; b = 220;
        } else if (stage_pad_mode == 1u) {
            int sel = (p == (int)(stage_fmdrum.last_piece & 15u));
            r = held ? 255 : sel ? 60 : 12;
            g = held ? 230 : sel ? 170 : 65;
            b = held ? 255 : sel ? 255 : 150;
        } else if (stage_pad_mode == 0u && stage_mix.slot[0].eng == ENG_ORGAN) {
            int sel = (p == (int)org_pad_active);
            if (p == 15) {
                r = held ? 255 : sel ? 40  : 10;
                g = held ? 255 : sel ? 220 : 55;
                b = held ? 255 : sel ? 170 : 45;
            } else {
                r = held ? 255 : sel ? 255 : 80;
                g = held ? 240 : sel ? 180 : 38;
                b = held ? 200 : sel ? 45  : 5;
            }
        } else if (stage_pad_mode == 0u && stage_mix.slot[0].eng == ENG_FM) {
            int sel = (p == (int)stage_preset_idx[ENG_FM]);
            int saved = (stage_upatches.p[p].used && stage_upatches.p[p].reserved == 0xA5u &&
                         stage_upatches.p[p].eng == ENG_FM);
            if (saved) {
                r = held ? 255 : sel ? 120 : 24;
                g = held ? 255 : sel ? 235 : 95;
                b = held ? 255 : sel ? 220 : 90;
            } else {
                r = held ? 255 : sel ? 210 : 58;
                g = held ? 240 : sel ? 105 : 22;
                b = held ? 255 : sel ? 255 : 92;
            }
        } else if (stage_pad_mode == 0u && stage_mix.slot[0].eng == ENG_VA) {
            int sel = (p == (int)stage_preset_idx[ENG_VA]);
            int saved = (stage_upatches.p[p].used && stage_upatches.p[p].reserved == 0xA5u &&
                         stage_upatches.p[p].eng == ENG_VA);
            if (saved) {
                r = held ? 255 : sel ? 110 : 20;
                g = held ? 255 : sel ? 245 : 98;
                b = held ? 255 : sel ? 200 : 82;
            } else {
                r = held ? 255 : sel ? 65  : 14;
                g = held ? 245 : sel ? 185 : 52;
                b = held ? 255 : sel ? 255 : 98;
            }
        } else if (stage_pad_mode == 0u && stage_mix.slot[0].eng == ENG_EP) {
            int sel = (p == (int)stage_preset_idx[ENG_EP]);
            int saved = (stage_upatches.p[p].used && stage_upatches.p[p].reserved == 0xA5u &&
                         stage_upatches.p[p].eng == ENG_EP);
            if (p == 15) {
                r = held ? 255 : sel ? 40  : 10;
                g = held ? 255 : sel ? 230 : 62;
                b = held ? 255 : sel ? 175 : 48;
            } else if (saved) {
                r = held ? 255 : sel ? 110 : 20;
                g = held ? 255 : sel ? 245 : 98;
                b = held ? 255 : sel ? 200 : 82;
            } else {
                r = held ? 255 : sel ? 255 : 88;
                g = held ? 240 : sel ? 195 : 54;
                b = held ? 190 : sel ? 40  : 6;
            }
        } else if (stage_pad_mode == 0u && stage_mix.slot[0].eng == ENG_SAMPLER && p < MS_LOCAL_NPRESETS) {
            int sel = (p == (int)stage_preset_idx[ENG_SAMPLER]);
            if (p == 1) { /* Brass Ens: warm gold/orange */
                r = held ? 255 : sel ? 255 : 85;
                g = held ? 235 : sel ? 165 : 42;
                b = held ? 180 : sel ? 30  : 6;
            } else if (p == 2) { /* SD / USB RAM: purple */
                r = held ? 255 : sel ? 190 : 52;
                g = held ? 220 : sel ? 95  : 20;
                b = held ? 255 : sel ? 255 : 90;
            } else { /* Nord Grand 1: mint/cyan */
                r = held ? 255 : sel ? 65  : 14;
                g = held ? 255 : sel ? 235 : 70;
                b = held ? 255 : sel ? 200 : 62;
            }
        } else {
            stage_setlist_pad_rgb(&stage_setlist, p, held || p == (int)stage_setlist.active_slot, &r, &g, &b);
        }
        plat_pad_rgb(p, r, g, b);
        ui.pad_rgb[p] = (uint32_t)r << 16 | (uint32_t)g << 8 | b;
    }
    {
        uint32_t lb = 0;
        if (ui.page == PG_STAGE) lb |= 1u << B_HOME;
        if (ui.page == PG_PARA)  lb |= 1u << B_EDIT;
        if (ui.page == PG_FX)    lb |= 1u << B_FX;
        if (ui.page == PG_SYSTEM) lb |= 1u << B_GLO;
        if (stage_mix.mode == PERF_LAYER || stage_mix.mode == PERF_SPLIT) lb |= 1u << B_SEL;
        if (stage_chord_pads) lb |= 1u << B_ENV;
        if (stage_arp.enabled) lb |= 1u << B_ARP;
        if (stage_pad_mode > 0u) lb |= 1u << B_SEQ;
        if (stage_seq.playing) lb |= LED_PLAY_GREEN;
        if (ui.pd_latch[PD_SUS]) lb |= 1u << B_REC;
        if (stage_setlist.ble_enabled) lb |= 1u << B_SAVE;
        if (set.octave < 0) lb |= 1u << B_OCTDN;
        if (set.octave > 0) lb |= 1u << B_OCTUP;
        ui.lit = lb;
        plat_lights(lb, 0, 0, 0, 0);
    }
    return;
#elif BOARD_SMK37
    /* the voices amber (dim) and bright gold (the one chosen); the presets: empty a pale warm grey, filled a brighter
     * one, the one chosen warm ivory. A pad held is bright. (Little blue: the LEDs turn warm tones cold,
     * design/DESIGN.md.) The pad light sets each level's brightest channel: the chosen pad at 45..100 %, the dim
     * levels less and with a floor, so that every level stays visible and apart from the next at every step (at
     * 100 %: 1.1's colours; an empty preset was dark there) */
    static const uint8_t VDIM[3] = {120, 72, 10}, VON[3] = {255, 140, 16}, SDIM[3] = {72, 54, 34},
                         SON[3] = {255, 190, 110};
    static const uint8_t PADL_ON[4] = {115, 153, 204, 255}, PADL_DIM[4] = {56, 72, 96, 120},
                         PADL_FILLED[4] = {52, 62, 74, 88}, PADL_EMPTY[4] = {26, 29, 32, 36};
    int p, l = set.padlight;
    for (p = 0; p < 16; p++) {
        int on = set.pad == p + 1 || (pads_held >> p & 1u);
        if (p < SLOT_PAD0)
            pad_lit(p, on ? VON : VDIM, on ? PADL_ON[l] : PADL_DIM[l]);
        else if (on)
            pad_lit(p, SON, PADL_ON[l]);
        else
            pad_lit(p, SDIM, slots.s[p - SLOT_PAD0].used ? PADL_FILLED[l] : PADL_EMPTY[l]);
    }
#else
    (void)pads_held;
#endif
    {
        uint32_t b = 0;
        int i;
        for (i = 0; i < NPD; i++)
            if (ui.pd_latch[i] || ui.pd_hold[i])
                b |= 1u << PD_BTN[i];
        if (ui.metro)
            b |= LED_PLAY_GREEN;
        if (set_dirty)
            b |= 1u << B_SAVE;
        if (set.octave < 0)
            b |= 1u << B_OCTDN;
        if (set.octave > 0)
            b |= 1u << B_OCTUP;
        ui.lit = b;
        plat_lights(b, 0, 0, 0, 0);
    }
}

static void pedals_send(void)
{
    ev_put(EV_SUS_PAD, (ui.pd_latch[PD_SUS] || ui.pd_hold[PD_SUS]) ? 127u : 0u);
    ev_put(EV_SOST, (uint32_t)(ui.pd_latch[PD_SOST] || ui.pd_hold[PD_SOST]));
    ev_put(EV_SOFT, (ui.pd_latch[PD_SOFT] || ui.pd_hold[PD_SOFT]) ? 127u : 0u);
}

/* the pedal buttons. SEQ REC (the FM-1's REC), the sustain: a toggle, each press on or off, its light on while on
 * (1.1's tap-or-hold was easily left on: every note then held). SCALE and CHORD: a tap latches the pedal (the next tap
 * lets go), held it is down while held */
static void pedal_buttons(uint32_t down, uint32_t up, uint32_t now)
{
    int i, chg = 0;
    for (i = 0; i < NPD; i++) {
        uint32_t b = 1u << PD_BTN[i];
        if (i == PD_SUS) {
            if ((down & b) && now - ui.pd_at[i] >= PAD_DEBOUNCE_MS) {
                ui.pd_latch[i] = (uint8_t)!ui.pd_latch[i];
                ui.pd_at[i] = now;
                app_say("SUSTAIN", ui.pd_latch[i] ? "ON" : "OFF");
                chg = 1;
            }
            continue;
        }
        if (down & b) {
            if (ui.pd_latch[i]) {
                ui.pd_latch[i] = 0;
            } else {
                ui.pd_hold[i] = 1;
                ui.pd_at[i] = now;
            }
            chg = 1;
        }
        if (up & b) {
            if (ui.pd_hold[i] && now - ui.pd_at[i] < 300u)
                ui.pd_latch[i] = 1;
            ui.pd_hold[i] = 0;
            chg = 1;
        }
    }
    if (chg)
        pedals_send();
}

/* the pads: 1-4 the voices (a press), 5-16 the user presets (a short press recalls, held a second saves). A press
 * counts once, and not again within PAD_DEBOUNCE_MS */
static void pads_input(void)
{
#if BOARD_SMK37
    uint32_t hits = plat_pad_hits(), held = plat_pads_held(), now = plat_ms();
    int p;
    for (p = 0; p < 16; p++) {
        uint32_t b = 1u << p;
        if ((hits & b) && !(ui.pads_down & b) && now - ui.pad_at[p] >= PAD_DEBOUNCE_MS) {
            ui.pads_down |= b;
            ui.pads_done &= ~b;
            ui.pad_at[p] = now;
#if SMK_NATIVE_STAGE
            if (stage_pad_mode == 1u) {
                fmdrum_trigger_piece(&stage_fmdrum, p, 115);
                ui.pads_done |= b;
                if (ui.page == PG_STAGE || ui.page == PG_PARA) ui.full = 1;
            } else if (stage_pad_mode == 0u && stage_mix.slot[0].eng == ENG_ORGAN) {
                static const uint8_t ORG_PAD_DB[15][9] = {
                    {8,0,0,0,0,0,0,0,0}, /* Pad 1: Sub Bass */
                    {8,0,0,0,0,0,0,0,8}, /* Pad 2: Whistle 16+1 */
                    {8,8,8,0,0,0,0,0,0}, /* Pad 3: Jazz 888 */
                    {8,8,8,8,0,0,0,0,0}, /* Pad 4: Blues/Rock 8888 */
                    {8,0,0,0,0,8,8,8,8}, /* Pad 5: Bright Reed */
                    {8,8,8,6,4,2,4,6,8}, /* Pad 6: Smooth Comp */
                    {8,8,8,8,8,8,8,8,8}, /* Pad 7: Full Shout */
                    {8,8,8,0,0,0,0,0,8}, /* Pad 8: Jimmy Smith */
                    {8,8,8,8,0,0,0,0,8}, /* Pad 9: Booker T */
                    {8,8,8,8,8,0,0,0,0}, /* Pad 10: Jon Lord */
                    {8,8,8,0,0,8,8,8,0}, /* Pad 11: Gospel Church */
                    {8,0,8,8,0,8,0,0,8}, /* Pad 12: Reggae Bubble */
                    {0,0,8,8,0,0,0,0,0}, /* Pad 13: Soul Ballad */
                    {0,0,8,0,8,0,8,0,0}, /* Pad 14: Flute / Doors */
                    {8,4,8,0,0,0,0,0,4}, /* Pad 15: Warm Pad */
                };
                static const char *const ORG_PAD_LBL[16] = {
                    "SUB BASS 800000000", "WHISTLE 800000008", "JAZZ 888000000", "BLUES 888800000",
                    "REED 800008888", "COMP 888642468", "SHOUT 888888888", "JIMMY 888000008",
                    "BOOKER T 888800008", "JON LORD 888880000", "GOSPEL 888008880", "REGGAE 808808008",
                    "SOUL 008800000", "FLUTE 008080800", "WARM PAD 848000004", "USER DRAWBARS"
                };
                organ_state_t *og = &stage_mix.slot[0].u.organ;
                int k;
                if (p < 15) {
                    if (org_pad_active == 15u || !org_pad_has_saved) {
                        for (k = 0; k < 9; k++) org_pad_saved[k] = og->p.drawbar[k];
                        org_pad_has_saved = 1u;
                    }
                    for (k = 0; k < 9; k++) organ_set_drawbar(og, k, ORG_PAD_DB[p][k]);
                } else if (org_pad_has_saved) {
                    for (k = 0; k < 9; k++) organ_set_drawbar(og, k, org_pad_saved[k]);
                }
                org_pad_active = (uint8_t)p;
                app_say("DRAWBARS", ORG_PAD_LBL[p]);
                ui.pads_done |= b;
                ui.full = 1;
            } else if (stage_pad_mode == 0u && stage_mix.slot[0].eng == ENG_SAMPLER && p < MS_LOCAL_NPRESETS) {
                static const char *const SMP_PAD_LBL[MS_LOCAL_NPRESETS] = {
#if MS_LOCAL_BANKS
                    "NORD GRAND 1", "BRASS ENS", "SD / USB RAM"
#else
                    "CONCERT", "BRIGHT", "M1 PIANO", "FELT"
#endif
                };
                stage_preset_idx[ENG_SAMPLER] = (uint8_t)p;
                stage_apply_piano_voicing(p);
                app_say("SAMPLER", SMP_PAD_LBL[p]);
                ui.pads_done |= b;
                ui.full = 1;
            }
            /* Setlist RGB mode (stage_pad_mode == 0): handled on hold (>=1s = SAVE) or release (<1s = RECALL) */
#else
            if (stage_pad_mode == 1u) {
                fmdrum_trigger_piece(&stage_fmdrum, p, 115);
                ui.pads_done |= b;
                if (ui.page == PG_STAGE) ui.full = 1;
            } else if (stage_pad_mode == 2u) {
                const setlist_slot_t *slp = &stage_setlist.slot[p];
                if (slp->used) {
                    stage_setlist.active_slot = (uint8_t)p;
                    if (slp->eng_a != ENG_SAMPLER) erk_all_off();
                    stage_mix_set_mode(&stage_mix, (stage_perf_mode_t)slp->perf_mode, slp->split_note);
                    stage_mix_set_slot(&stage_mix, 0, (stage_eng_t)slp->eng_a, slp->preset_a, 1);
                    if (slp->eng_b != ENG_NONE)
                        stage_mix_set_slot(&stage_mix, 1, (stage_eng_t)slp->eng_b, slp->preset_b, 1);
                    app_say("SETLIST", slp->name);
                    ui.full = 1;
                }
                ui.pads_done |= b;
            } else if (p < SLOT_PAD0) {
                voice_select(p);
                ui.pads_done |= b;
            }
#endif
        }
        if (!(ui.pads_down & b))
            continue;
        if ((held & b) && !(ui.pads_done & b) && now - ui.pad_at[p] >= LONG_MS) {
#if SMK_NATIVE_STAGE
            if (stage_pad_mode == 0u && !stage_chord_pads) {
                setlist_slot_t ns;
                int ea = (int)stage_mix.slot[0].eng, eb = (int)stage_mix.slot[1].eng;
                char nb[12];
                memset(&ns, 0, sizeof ns);
                ns.used = 1u;
                ns.cat = (ea == ENG_ORGAN) ? CAT_ORGAN : (ea == ENG_FM) ? CAT_FM_EP : (ea == ENG_VA) ? CAT_VA_SYNTH : CAT_PIANO;
                if (stage_mix.mode == PERF_LAYER || stage_mix.mode == PERF_SPLIT) ns.cat = CAT_SPLIT;
                ns.perf_mode = (uint8_t)stage_mix.mode;
                ns.split_note = stage_mix.split_note;
                ns.eng_a = (uint8_t)ea;
                ns.preset_a = (ea >= 1 && ea <= 5) ? stage_preset_idx[ea] : 0u;
                ns.vol_a = stage_mix.slot[0].volume;
                ns.eng_b = (uint8_t)eb;
                ns.preset_b = (eb >= 1 && eb <= 4) ? stage_preset_b_idx[eb] : 0u;
                ns.vol_b = stage_mix.slot[1].volume;
                ns.local_override = -1;
                ns.name[0] = 0; cat_s(ns.name, "PAD "); itoa_s(p + 1, nb); cat_s(ns.name, nb);
                stage_setlist_save_slot(&stage_setlist, (uint8_t)p, &ns);
                stage_setlist.active_slot = (uint8_t)p;
                stage_save_setlist();
                user_patch_capture_slot(&stage_mix, &stage_fx, 0, ns.name, &stage_upatches.p[p]);
                stage_upatches.p[p].reserved = 0xA5u;
                stage_save_upatches();
                app_say("SAVED", ns.name);
                ui.full = 1;
            }
#else
            slot_save(p - SLOT_PAD0);         /* held a second: the sound into the preset */
#endif
            ui.pads_done |= b;
        }
        if (!(held & b)) {                    /* let go (or a tap over before we looked) */
            if (!(ui.pads_done & b)) {
#if SMK_NATIVE_STAGE
                if (stage_pad_mode == 0u && !stage_chord_pads) {
                    if (stage_mix.slot[0].eng == ENG_FM) {
                        uint32_t lk = plat_lock();
                        stage_preset_idx[ENG_FM] = (uint8_t)p;
                        if (stage_fx.p.reverb_mix == 0u) {
                            stage_fx.p.reverb_mix  = 28u;
                            stage_fx.p.reverb_size = 52u;
                            stage_fx.p.reverb_damp = 48u;
                        }
                        if (stage_upatches.p[p].used && stage_upatches.p[p].reserved == 0xA5u &&
                            stage_upatches.p[p].eng == ENG_FM) {
                            user_patch_apply_slot(&stage_mix, &stage_fx, 0, &stage_upatches.p[p], 1);
                            plat_unlock(lk);
                            app_say("FM USER", stage_upatches.p[p].name);
                        } else {
                            stage_mix_set_slot(&stage_mix, 0, ENG_FM, p, 1);
                            plat_unlock(lk);
                            app_say("FM 6-OP", fm_preset_name(p));
                        }
                        ui.full = 1;
                    } else if (stage_mix.slot[0].eng == ENG_VA) {
                        uint32_t lk = plat_lock();
                        stage_preset_idx[ENG_VA] = (uint8_t)p;
                        if (stage_upatches.p[p].used && stage_upatches.p[p].reserved == 0xA5u &&
                            stage_upatches.p[p].eng == ENG_VA) {
                            user_patch_apply_slot(&stage_mix, &stage_fx, 0, &stage_upatches.p[p], 1);
                            plat_unlock(lk);
                            app_say("VA USER", stage_upatches.p[p].name);
                        } else {
                            stage_mix_set_slot(&stage_mix, 0, ENG_VA, p, 1);
                            plat_unlock(lk);
                            app_say("VA SYNTH", va_preset_name(p));
                        }
                        ui.full = 1;
                    } else if (stage_mix.slot[0].eng == ENG_EP) {
                        uint32_t lk = plat_lock();
                        stage_preset_idx[ENG_EP] = (uint8_t)p;
                        if (stage_fx.p.reverb_mix == 0u) {
                            stage_fx.p.reverb_mix  = 24u;
                            stage_fx.p.reverb_size = 48u;
                            stage_fx.p.reverb_damp = 52u;
                        }
                        if (stage_upatches.p[p].used && stage_upatches.p[p].reserved == 0xA5u &&
                            stage_upatches.p[p].eng == ENG_EP) {
                            user_patch_apply_slot(&stage_mix, &stage_fx, 0, &stage_upatches.p[p], 1);
                            plat_unlock(lk);
                            app_say("EP USER", stage_upatches.p[p].name);
                        } else {
                            stage_mix_set_slot(&stage_mix, 0, ENG_EP, p, 1);
                            plat_unlock(lk);
                            app_say("RHODES EP", ep_preset_name(p));
                        }
                        ui.full = 1;
                    } else {
                        const setlist_slot_t *slp = &stage_setlist.slot[p];
                        if (slp->used) {
                            stage_setlist.active_slot = (uint8_t)p;
                            if (slp->eng_a != ENG_SAMPLER) erk_all_off();
                            if (slp->eng_a == ENG_ORGAN) {
                                stage_fx_clear(&stage_fx);
                            }
                            stage_mix_set_mode(&stage_mix, (stage_perf_mode_t)slp->perf_mode, slp->split_note);
                            if (stage_upatches.p[p].used && stage_upatches.p[p].reserved == 0xA5u &&
                                stage_upatches.p[p].eng == slp->eng_a) {
                                user_patch_apply_slot(&stage_mix, &stage_fx, 0, &stage_upatches.p[p], 1);
                            } else {
                                stage_mix_set_slot(&stage_mix, 0, (stage_eng_t)slp->eng_a, slp->preset_a, 1);
                            }
                            if (slp->eng_a >= 1u && slp->eng_a <= 5u) stage_preset_idx[slp->eng_a] = slp->preset_a;
                            if (slp->eng_b != ENG_NONE) {
                                stage_mix_set_slot(&stage_mix, 1, (stage_eng_t)slp->eng_b, slp->preset_b, 1);
                                if (slp->eng_b >= 1u && slp->eng_b <= 4u) stage_preset_b_idx[slp->eng_b] = slp->preset_b;
                            }
                            app_say("SETLIST", slp->name);
                            ui.full = 1;
                        } else {
                            app_say("EMPTY PAD", "HOLD 1S SAVE");
                        }
                    }
                }
#else
                slot_recall(p - SLOT_PAD0);
#endif
            }
            ui.pads_down &= ~b;
        }
    }
    ui.pads_prev = held;
    lights(held);
#else
    lights(0);
#endif
}

#if !BOARD_SMK37
/* the FM-1's keys: F3..G5, velocity from lib/touch, through the touch curve; to the render as events */
static void keys_input(void)
{
    uint32_t keys, k;
    touch_poll();
    keys = touch_keys();
    for (k = 0; k < NKEYS; k++) {
        uint32_t bit = 1u << k;
        if ((keys & bit) && !(ui.fm_keys & bit)) {
            int note = 53 + (int)k + 12 * set.octave, v = touch(touch_vel(k));
            ui.fm_note[k] = (uint8_t)note;
            ev_put(EV_NOTE_ON, (uint32_t)note | (uint32_t)v << 8);
            midi_out(0x90u, (uint32_t)note, (uint32_t)v);
            au.last_vel = (uint32_t)v;
            au.notes++;
        } else if (!(keys & bit) && (ui.fm_keys & bit)) {
            ev_put(EV_NOTE_OFF, ui.fm_note[k]);
            midi_out(0x80u, ui.fm_note[k], 0u);
        }
    }
    ui.fm_keys = keys;
}
#endif

static void page_set(int pg)
{
    pg = (pg % NPAGES + NPAGES) % NPAGES;
    if (pg != ui.page) {
        ui.page = pg;
        ui.full = 1;
    }
}

static void settings_save(void)
{
    if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
        set_dirty = 0;
        app_say("SAVED", "");
    } else {
        app_say("SAVE FAILED", "");
    }
}

#if BOARD_SMK37
/* K6..K8 and the four faders have no job in Erik37's sound: they send MIDI CC on channel 1 (erik37#4), for a DAW or a
 * synth behind it. The knobs: CC 16, 17, 18 (general purpose 1-3), a value 0..127 that starts at 64, 2 a detent. The
 * faders: CC 80, 81, 82, 83 (general purpose 5-8), their position; a change of one step goes out once it has held
 * for 40 ms (a fader resting between two steps does not stream), two steps or an end at once. Nothing at boot */
static const uint8_t CC_KNOB[3] = {16, 17, 18}, CC_FADER[4] = {80, 81, 82, 83};
static struct {
    int knob[3], fad[4], cand[4];
    uint32_t cand_at[4];
} cc = {{64, 64, 64}, {-1, -1, -1, -1}, {-1, -1, -1, -1}, {0, 0, 0, 0}};

static void cc_controls(uint32_t now)
{
    static const uint8_t ENC[3] = {EN_SELECT, EN_ALGO, EN_PRESET};
    int i;
    for (i = 0; i < 3; i++) {
        int32_t e = plat_enc(ENC[i]);
        if (!e) continue;
#if SMK_NATIVE_STAGE
        /* Option 3: On Organ PARA screens, K6/K7/K8 directly edit bottom-row parameters (K5 = MASTER) */
        if (ui.page == PG_PARA && stage_pad_mode != 1u && stage_mix.slot[0].eng == ENG_ORGAN) {
            organ_state_t *og = &stage_mix.slot[0].u.organ;
            organ_params_t *p = &og->p;
            int d = (int)e;
            if (stage_para_sub == 0u) {
                int db_idx = 4 + i; /* K5->DB5(4), K6->DB6(5), K7->DB7(6) */
                organ_set_drawbar(og, db_idx, (int)p->drawbar[db_idx] + d);
            } else if (stage_para_sub == 1u) {
                if (i == 0) p->perc_fast = (uint8_t)clamp((int)p->perc_fast + d, 0, 1);
                else if (i == 1) p->perc_soft = (uint8_t)clamp((int)p->perc_soft + d, 0, 1);
                else if (i == 2) og->perc_vol = (uint8_t)clamp((int)og->perc_vol + d * 4, 0, 100);
            } else if (stage_para_sub == 2u) {
                if (i == 0) og->xt_leak = (uint8_t)clamp((int)og->xt_leak + d * 4, 0, 100);
                else if (i == 1) og->glue_amt = (uint8_t)clamp((int)og->glue_amt + d * 4, 0, 100);
                else if (i == 2) og->air_amt = (uint8_t)clamp((int)og->air_amt + d, 0, 10);
            } else if (stage_para_sub == 3u) {
                if (i == 0) og->rot_width = (uint8_t)clamp((int)og->rot_width + d * 4, 0, 100);
                else if (i == 1) og->cv_mode = (uint8_t)clamp((int)og->cv_mode + d, 0, 6);
                /* i == 2 (K7): intentionally spare */
            } else {
                if (i == 0) og->od_bass = (uint8_t)clamp((int)og->od_bass + d, 0, 10);
                else if (i == 1) og->od_mid = (uint8_t)clamp((int)og->od_mid + d, 0, 10);
                else if (i == 2) og->od_treb = (uint8_t)clamp((int)og->od_treb + d, 0, 10);
            }
            ui.active = 4 + i;
            ui.full = 1;
            continue;
        }
        /* Option 3: On VA Synth PARA screens, K6/K7/K8 directly edit bottom-row parameters (K5 = MASTER) */
        if (ui.page == PG_PARA && stage_pad_mode != 1u && stage_mix.slot[0].eng == ENG_VA) {
            va_state_t *vs = &stage_mix.slot[0].u.va;
            va_params_t *p = &vs->p;
            int d = (int)e;
            if (stage_para_sub == 0u) {
                if (i == 0) p->filt_type = (uint8_t)clamp((int)p->filt_type + d, 0, 4);
                else if (i == 1) vs->key_track = (uint8_t)clamp((int)vs->key_track + d * 4, 0, 100);
                else if (i == 2) p->poly_mode = (uint8_t)clamp((int)p->poly_mode + d, 0, 2);
            } else if (stage_para_sub == 1u) {
                if (i == 0) vs->osc2.semi = (int8_t)clamp((int)vs->osc2.semi + d, -24, 24);
                else if (i == 1) vs->osc2.level = (uint8_t)clamp((int)vs->osc2.level + d * 4, 0, 100);
                else if (i == 2) p->sub_level = (uint8_t)clamp((int)p->sub_level + d * 4, 0, 100);
            } else if (stage_para_sub == 2u) {
                if (i == 0) p->flt_a = (uint8_t)clamp((int)p->flt_a + d * 3, 0, 100);
                else if (i == 1) p->flt_d = (uint8_t)clamp((int)p->flt_d + d * 3, 0, 100);
                else if (i == 2) p->flt_r = (uint8_t)clamp((int)p->flt_r + d * 3, 0, 100);
            } else {
                if (i == 0) vs->pitch_env_amt = (int8_t)clamp((int)vs->pitch_env_amt + d, -24, 24);
                else if (i == 1) vs->analog_drift = (uint8_t)clamp((int)vs->analog_drift + d * 4, 0, 100);
                else if (i == 2) p->glide = (uint8_t)clamp((int)p->glide + d * 3, 0, 100);
            }
            ui.active = 4 + i;
            ui.full = 1;
            continue;
        }
        /* Option 3: On FM 6-Op PARA screens (4 pages), K6/K7/K8 directly edit bottom-row parameters (K5 = MASTER) */
        if (ui.page == PG_PARA && stage_pad_mode != 1u && stage_mix.slot[0].eng == ENG_FM) {
            fm_state_t *fs = &stage_mix.slot[0].u.fm;
            fm_patch_t *p = &fs->patch;
            int d = (int)e;
            if (stage_para_sub == 0u) {
                if (i == 0) p->env_atk = (uint8_t)clamp((int)p->env_atk + d * 4, 0, 100);
                else if (i == 1) p->env_rel = (uint8_t)clamp((int)p->env_rel + d * 4, 0, 100);
                else if (i == 2) fs->detune_amt = (uint8_t)clamp((int)fs->detune_amt + d * 4, 0, 100);
            } else if (stage_para_sub == 1u) {
                if (i == 0) p->lfo_speed = (uint8_t)clamp((int)p->lfo_speed + d * 3, 0, 99);
                else if (i == 1) p->lfo_pmd = (uint8_t)clamp((int)p->lfo_pmd + d * 3, 0, 99);
                else if (i == 2) p->lfo_amd = (uint8_t)clamp((int)p->lfo_amd + d * 3, 0, 99);
            } else if (stage_para_sub == 2u) {
                if (i == 0) p->spread = (uint8_t)clamp((int)p->spread + d * 4, 0, 100);
                else if (i == 1) fs->analog_drift = (uint8_t)clamp((int)fs->analog_drift + d * 4, 0, 100);
                else if (i == 2) fs->dac_mode = d > 0 ? 1u : d < 0 ? 0u : fs->dac_mode;
            } else {
                if (i == 0) p->lfo_wave = (uint8_t)clamp((int)p->lfo_wave + d, 0, 5);
                else if (i == 1) p->key_sync = d > 0 ? 1u : d < 0 ? 0u : p->key_sync;
                else if (i == 2) stage_mix.slot[0].transpose = (int8_t)clamp((int)stage_mix.slot[0].transpose + d, -24, 24);
            }
            ui.active = 4 + i;
            ui.full = 1;
            continue;
        }
        /* Option 3: On Physical/Hybrid EP PARA screens (3 pages), K6/K7/K8 directly edit bottom-row parameters (K5 = MASTER) */
        if (ui.page == PG_PARA && stage_pad_mode != 1u && stage_mix.slot[0].eng == ENG_EP) {
            ep_state_t *ep = &stage_mix.slot[0].u.ep;
            int d = (int)e;
            if (stage_para_sub == 2u) {
                if (i == 0) ep->phys_lvl = (uint8_t)clamp((int)ep->phys_lvl + d * 4, 0, 100);
                else if (i == 1) ep->atk_dec = (uint8_t)clamp((int)ep->atk_dec + d * 4, 0, 100);
                else if (i == 2) ep->body_tone = (uint8_t)clamp((int)ep->body_tone + d * 4, 0, 100);
            } else if (stage_para_sub == 1u) {
                if (i == 0) ep->tine_tone = (uint8_t)clamp((int)ep->tine_tone + d * 4, 0, 100);
                else if (i == 1) ep->amp_drive = (uint8_t)clamp((int)ep->amp_drive + d * 4, 0, 100);
                else if (i == 2) stage_mix.slot[0].transpose = (int8_t)clamp((int)stage_mix.slot[0].transpose + d, -24, 24);
            } else {
                if (i == 0) ep->amp_type = (uint8_t)clamp((int)ep->amp_type + d, 0, 3);
                else if (i == 1) ep->tone = (uint8_t)clamp((int)ep->tone + d * 4, 0, 100);
                else if (i == 2) ep->p.decay = (uint8_t)clamp((int)ep->p.decay + d * 4, 0, 100);
            }
            ui.active = 4 + i;
            ui.full = 1;
            continue;
        }
        /* Option 3: On Multi-Sampler PARA screen 1/2, K6/K7/K8 directly edit Pad Level, Pad Bright, Vel Curve
         * (K5 = MASTER); on 2/2, K6/K7 are spare (the cutoff env's 3 controls already fit on K1-K3) */
        if (ui.page == PG_PARA && stage_pad_mode != 1u && stage_mix.slot[0].eng == ENG_SAMPLER) {
            int d = (int)e;
            if (stage_para_sub == 0u) {
                if (i == 0) set.layer = (uint8_t)clamp((int)set.layer + d * 5, 0, 100);
                else if (i == 1) set.lay_tone = (uint8_t)clamp((int)set.lay_tone + d * 4, 0, 100);
                else if (i == 2) set.curve = (uint8_t)clamp((int)set.curve + d, 0, 3);
                changed();
            }
            ui.active = 4 + i;
            ui.full = 1;
            continue;
        }
        if (stage_ctrl.knob_mode == KNOB_MODE_ENGINE) {
            /* Global muscle-memory knobs: K5 = BPM, K6 = Slot B Volume, K7 = Master Reverb (K8 = Master Vol) */
            char nb[12];
            if (i == 0) {
                int bpm = clamp((int)stage_arp.bpm + (int)e * 2, 40, 220);
                stage_arp.bpm = (uint8_t)bpm;
                set.bpm = (uint8_t)bpm;
                itoa_s(bpm, nb);
                app_say("BPM", nb);
            } else if (i == 1) {
                int vb = clamp((int)stage_mix.slot[1].volume + (int)e * 4, 0, 127);
                stage_mix_set_volume(&stage_mix, 1, (uint8_t)vb);
                itoa_s(vb, nb);
                app_say("SLOT B VOL", nb);
            } else {
                int rv = clamp((int)stage_fx.p.reverb_mix + (int)e * 4, 0, 100);
                stage_fx.p.reverb_mix = (uint8_t)rv;
                set.amount = (uint8_t)rv;
                itoa_s(rv, nb); cat_s(nb, "%");
                app_say("REVERB", nb);
            }
            ui.full = 1;
            continue;
        }
#endif
        {
            int v = clamp(cc.knob[i] + (int)e * 2, 0, 127);
            if (v != cc.knob[i]) {
                cc.knob[i] = v;
                midi_out(0xB0u, CC_KNOB[i], (uint32_t)v);
            }
        }
    }
    for (i = 0; i < 4; i++) {
        int v = plat_fader(i), d;
        if (v < 0)
            continue;
        if (cc.fad[i] < 0) {                  /* the first reading: where it rests (not sent) */
            cc.fad[i] = cc.cand[i] = v;
            continue;
        }
        if (v == cc.fad[i]) {
            cc.cand[i] = v;
            continue;
        }
        if (v != cc.cand[i]) {
            cc.cand[i] = v;
            cc.cand_at[i] = now;
        }
        d = v - cc.fad[i];
        if (d >= 2 || d <= -2 || v == 0 || v == 127 || now - cc.cand_at[i] >= 40u) {
            uint8_t picked = 0;
            cc.fad[i] = v;
            midi_out(0xB0u, CC_FADER[i], (uint32_t)v);
            if (stage_ctrl_fader_input(&stage_ctrl, i, v, &picked)) {
                if (stage_ctrl.fader_bank == FADER_BANK_MIXER && i < STAGE_NSLOTS) {
                    stage_mix_set_volume(&stage_mix, i, picked);
                } else if (stage_ctrl.fader_bank == FADER_BANK_FX) {
                    uint8_t pct = (uint8_t)((picked * 100u) / 127u);
                    if (i == 0) stage_fx.p.chorus_mix = pct;
                    else if (i == 1) stage_fx.p.delay_mix = pct;
#ifndef PLAT_HOST
                    else if (i == 2) { stage_fx.p.reverb_mix = pct; set.amount = pct; erk_set_room(set.room, (int)set.size * 327, 0); }
#else
                    else if (i == 2) { stage_fx.p.reverb_mix = pct; set.amount = pct; erk_set_room(set.room, (int)set.size * 327, (int)pct * 327); }
#endif
                    else if (i == 3) stage_fx.p.mod_depth = pct;
                } else if (stage_ctrl.fader_bank == FADER_BANK_DRAWBARS && stage_mix.slot[0].eng == ENG_ORGAN) {
                    organ_set_drawbar(&stage_mix.slot[0].u.organ, i, (int)(picked * 8 / 127));
                }
            }
        }
    }
}
#endif

static void input(void)
{
    uint32_t btn = plat_buttons(), down = btn & ~ui.btn, up = ui.btn & ~btn, now = plat_ms();
    int i;
    int32_t e;
    if (ui.state == ST_BOOT) {                /* any control ends the boot animation */
        uint32_t sb = 0;
#if BOARD_SMK37
        sb = plat_smk_buttons() | plat_pads_held();
#endif
        if (down || sb) {
            ui.state = ST_RUN;
            ui.full = 1;
        }
    }
#if !BOARD_SMK37
    keys_input();
#endif
    if (down & (1u << B_OCTDN) && set.octave > -2) {
        set.octave--;
        changed();
        ui.oct_q = -99;
    }
    if (down & (1u << B_OCTUP) && set.octave < 2) {
        set.octave++;
        changed();
        ui.oct_q = -99;
    }
#if SMK_NATIVE_STAGE
    if (down & (1u << B_HOME)) {
        if (ui.page == PG_STAGE && (stage_mix.mode == PERF_LAYER || stage_mix.mode == PERF_SPLIT)) {
            stage_edit_slot = (uint8_t)!stage_edit_slot;
            app_say("EDITING", stage_edit_slot ? "SLOT B" : "SLOT A");
            ui.full = 1;
        } else {
            page_set(PG_STAGE);
        }
        ui.home_at = now;
    }
    if (down & (1u << B_EDIT)) {
        if (ui.page == PG_PARA) {
            uint8_t nsub = (stage_pad_mode == 1u) ? 2u :
                           (stage_mix.slot[0].eng == ENG_ORGAN) ? 5u :
                           (stage_mix.slot[0].eng == ENG_FM) ? 4u :
                           (stage_mix.slot[0].eng == ENG_VA) ? 4u :
                           (stage_mix.slot[0].eng == ENG_EP) ? 3u :
                           (stage_mix.slot[0].eng == ENG_SAMPLER) ? 7u : 2u;
            stage_para_sub = (uint8_t)((stage_para_sub + 1u) % nsub);
            ui.full = 1;
        } else {
            stage_para_sub = 0u;
            page_set(PG_PARA);
        }
        stage_para_at = now;
        stage_para_saved = 0u;
    }
    if ((btn & (1u << B_EDIT)) && !stage_para_saved && stage_pad_mode == 1u && now - stage_para_at >= LONG_MS) {
        stage_save_fmdrum();
        app_say("SAVED", "FM DRUM KIT");
        stage_para_saved = 1u;
    }
    if (down & (1u << B_FX)) {
        if (ui.page == PG_FX) {
            stage_fx_sub = (uint8_t)((stage_fx_sub + 1u) % 7u);
            ui.full = 1;
        } else {
            stage_fx_sub = 0u;
            page_set(PG_FX);
        }
        ui.save_at = now; ui.save_done = 0;
    }
    if ((btn & (1u << B_FX)) && !ui.save_done && now - ui.save_at > 600u) {
        ev_put(EV_ALL_OFF, 0);
        app_say("PANIC", "ALL NOTES OFF");
        ui.save_done = 1;
    }
    if (down & (1u << B_GLO)) {
        if (ui.page == PG_SYSTEM) {
            stage_sys_sub = (uint8_t)((stage_sys_sub + 1u) % 3u);
            ui.full = 1;
        } else {
            stage_sys_sub = 0u;
            page_set(PG_SYSTEM);
        }
    }
    if (down & (1u << B_SEL)) { /* SCALE held + key = Split Learn; short tap = cycle Single/Layer/Split */
        stage_split_learn = 1u;
        stage_split_set = 0u;
    }
    if (up & (1u << B_SEL)) {
        stage_split_learn = 0u;
        if (!stage_split_set) {
            int nm = (stage_mix.mode + 1) % 3;
            stage_mix_set_mode(&stage_mix, (stage_perf_mode_t)nm, stage_mix.split_note);
            if ((nm == PERF_LAYER || nm == PERF_SPLIT) && stage_mix.slot[1].eng == ENG_NONE)
                stage_mix_set_slot(&stage_mix, 1, ENG_VA, 0, 1);
            if (nm == PERF_SINGLE) stage_edit_slot = 0u;
            app_say("MODE", stage_mode_name(stage_mix.mode));
            ui.full = 1;
        }
    }
    if (down & (1u << B_ENV)) { /* CHORD -> toggle Chord Pads */
        stage_chord_pads = (uint8_t)!stage_chord_pads;
        app_say("CHORD PADS", stage_chord_pads ? "ON (PADS 1-8)" : "OFF");
        ui.full = 1;
    }
    if (down & (1u << B_ARP)) { /* ARP -> toggle Arpeggiator */
        arp_set_enabled(&stage_arp, !stage_arp.enabled);
        app_say("ARPEGGIATOR", stage_arp.enabled ? "ON" : "OFF");
        ui.full = 1;
    }
    if (down & (1u << B_LFO)) { /* NOTE REPEAT -> cycle Arp mode */
        static const char *const AN[5] = {"UP", "DOWN", "UP/DN", "RAND", "CHORD"};
        stage_arp.mode = (arp_mode_t)((stage_arp.mode + 1) % 5);
        app_say("ARP MODE", AN[stage_arp.mode]);
    }
    if (down & (1u << B_SEQ)) { /* SEQ -> toggle 16 Pads mode: Setlist RGB / FM Drum Kit */
        static const char *const PM[2] = {"SETLIST RGB", "FM DRUM KIT"};
        stage_pad_mode = (uint8_t)((stage_pad_mode + 1u) % 2u);
        stage_chord_pads = 0u;
        app_say("PADS MODE", PM[stage_pad_mode]);
        ui.full = 1;
    }
    if (down & (1u << B_PLAY)) { /* SEQ PLAY -> Overdub MIDI Looper Play/Stop */
        seq_lite_play(&stage_seq, !stage_seq.playing);
        app_say("LOOPER", stage_seq.playing ? "PLAYING" : "STOPPED");
        ui.full = 1;
    }
    if (down & (1u << B_REC)) { /* SEQ REC -> Overdub Looper REC toggle (hold >0.8s = Undo / Clear) */
        if (stage_pad_mode == 2u) {
            ui.pd_latch[PD_SUS] = (uint8_t)!ui.pd_latch[PD_SUS];
            pedals_send();
            app_say("SUSTAIN", ui.pd_latch[PD_SUS] ? "ON" : "OFF");
        } else {
            char lb[12];
            seq_lite_record(&stage_seq, !stage_seq.recording);
            if (stage_seq.recording) {
                lb[0] = 'L'; itoa_s((int)stage_seq.cur_layer, lb + 1);
                app_say("OVERDUB REC", lb);
            } else {
                app_say("LOOPER", "OVERDUB OFF");
            }
        }
        ui.rec_at = now; ui.rec_undone = 0u;
        ui.full = 1;
    }
    if ((btn & (1u << B_REC)) && !ui.rec_undone && stage_pad_mode != 2u && now - ui.rec_at >= 800u) {
        if (stage_seq.cur_layer > 0u) {
            seq_lite_undo(&stage_seq);
            app_say("LOOPER", "UNDO LAYER");
        } else {
            seq_lite_clear(&stage_seq);
            app_say("LOOPER", "CLEARED");
        }
        ui.rec_undone = 1u;
        ui.full = 1;
    }
    if (down & (1u << B_SAVE)) { /* BT -> toggle Bluetooth MIDI On/Off & save */
        stage_setlist.ble_enabled = (uint8_t)!stage_setlist.ble_enabled;
#if FM1B_BLE
        plat_ble_enable(stage_setlist.ble_enabled);
#endif
        stage_save_setlist();
        app_say("BLE MIDI", stage_setlist.ble_enabled ? "ON" : "OFF");
        ui.full = 1;
    }
    ui.btn = btn;
    if (syx_ui_dirty) {
        uint8_t d = syx_ui_dirty;
        syx_ui_dirty = 0u;
        ui.head_q = -1;
        ui.full = 1;
        if (d == 2u) {
            static const char *const NN[12] = {"C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B"};
            char sb[12], ob[6];
            int sn = stage_mix.split_note;
            sb[0] = 0; cat_s(sb, NN[sn % 12]); itoa_s(sn / 12 - 1, ob); cat_s(sb, ob);
            app_say("SPLIT AT", sb);
        } else {
            app_say("STAGE", stage_eng_short((uint8_t)stage_mix.slot[0].eng));
        }
    }
    /* < >: instant Prev/Next Preset; FADER BANK: Soft Takeover bank; KNOB BANK: Knob Latch */
    {
        uint32_t sb = plat_smk_buttons(), sd = sb & ~ui.sbtn;
        if (sd & (1u << SB_LEFT))  knob_turn(PG_STAGE, 1, -1);
        if (sd & (1u << SB_RIGHT)) knob_turn(PG_STAGE, 1, +1);
        if (sd & (1u << SB_FADER_BANK)) {
            stage_ctrl_set_fader_bank(&stage_ctrl, (stage_fader_bank_t)((stage_ctrl.fader_bank + 1) % FADER_NBANKS));
            app_say("FADER BANK", stage_fbank_name(stage_ctrl.fader_bank));
            ui.full = 1;
        }
        if (sd & (1u << SB_KNOB_BANK)) {
            stage_knob_mode_t nm = stage_ctrl.knob_mode == KNOB_MODE_ENGINE ? KNOB_MODE_MIDI_CC : KNOB_MODE_ENGINE;
            stage_ctrl_set_knob_latch(&stage_ctrl, nm);
            app_say("KNOB LATCH", nm == KNOB_MODE_MIDI_CC ? "MIDI CC" : "ENGINE");
            ui.full = 1;
        }
        ui.sbtn = sb;
    }
#else
    if (down & (1u << B_HOME)) {
        page_set(PG_PLAY);
        ui.home_at = now;
    }
    if (btn & (1u << B_HOME)) {
        if (!ui.debug && now - ui.home_at > 800u) {   /* PATCH held: the audio load, the voices */
            ui.debug = 1;
            ui.head_q = -1;
        }
    } else if (ui.debug) {
        ui.debug = 0;
        ui.head_q = -1;
    }
    /* BT (the FM-1's SAVE): the settings saved now. The FM-1: held a second, the sound into the user preset that
     * PRESETS points at */
    if (down & (1u << B_SAVE)) {
        ui.save_at = now;
        ui.save_done = 0;
#if BOARD_SMK37
        settings_save();
        ui.save_done = 1;
#endif
    }
#if !BOARD_SMK37
    if ((btn & (1u << B_SAVE)) && !ui.save_done && now - ui.save_at >= LONG_MS) {
        slot_save(ui.slot_sel);
        ui.save_done = 1;
    }
    if ((up & (1u << B_SAVE)) && !ui.save_done)
        settings_save();
#endif
    pedal_buttons(down, up, now);             /* SCALE una corda, CHORD sostenuto, SEQ REC sustain */
    if (down & (1u << B_PLAY)) {              /* SEQ PLAY: the metronome (its tempo: the play screen's K4) */
        ui.metro = !ui.metro;
        ev_put(EV_METRO, (uint32_t)ui.metro);
    }
    if (down & (1u << B_FX))                  /* FX: every note let go */
        ev_put(EV_ALL_OFF, 0);
    ui.btn = btn;
#if BOARD_SMK37
    if (syx_ui_dirty) {
        uint8_t d = syx_ui_dirty;
        syx_ui_dirty = 0u;
        ui.head_q = -1;
        ui.full = 1;
        if (d == 2u) {
            static const char *const NN[12] = {"C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B"};
            char sb[12], ob[6];
            int sn = stage_mix.split_note;
            sb[0] = 0; cat_s(sb, NN[sn % 12]); itoa_s(sn / 12 - 1, ob); cat_s(sb, ob);
            app_say("SPLIT AT", sb);
        } else {
            app_say("STAGE", stage_eng_short((uint8_t)stage_mix.slot[0].eng));
        }
    }
    {                                         /* < >: pages; FADER BANK: Soft Takeover bank; KNOB BANK: Knob Latch */
        uint32_t sb = plat_smk_buttons(), sd = sb & ~ui.sbtn;
        if (sd & (1u << SB_LEFT))
            page_set(ui.page - 1);
        if (sd & (1u << SB_RIGHT))
            page_set(ui.page + 1);
        if (sd & (1u << SB_FADER_BANK)) {
            stage_ctrl_set_fader_bank(&stage_ctrl, (stage_fader_bank_t)((stage_ctrl.fader_bank + 1) % FADER_NBANKS));
            app_say("FADER BANK", stage_fbank_name(stage_ctrl.fader_bank));
        }
        if (sd & (1u << SB_KNOB_BANK)) {
            stage_knob_mode_t nm = stage_ctrl.knob_mode == KNOB_MODE_ENGINE ? KNOB_MODE_MIDI_CC : KNOB_MODE_ENGINE;
            stage_ctrl_set_knob_latch(&stage_ctrl, nm);
            app_say("KNOB LATCH", nm == KNOB_MODE_MIDI_CC ? "MIDI CC" : "ENGINE");
        }
        ui.sbtn = sb;
    }
#endif
#endif
    for (i = 0; i < 4; i++) {                 /* K1..K4 (the FM-1's KNOB 1..4): the page's four knobs */
        if ((e = plat_enc(EN_K1 + i)) != 0) {
#if BOARD_SMK37
            uint8_t ccn = 0, ccv = 0;
            if (stage_ctrl_knob_delta(&stage_ctrl, i, (int)e, &ccn, &ccv)) {
                midi_out(0xB0u, ccn, ccv);
                continue;
            }
#endif
            knob_turn(ui.page, i, e);
        }
    }
#if BOARD_SMK37
    cc_controls(now);                         /* K6..K8 and the faders: MIDI CC out */
#else
    if ((e = plat_enc(EN_SELECT)) != 0)       /* the FM-1: SELECT the page */
        page_set(ui.page + e);
    if ((e = plat_enc(EN_ALGO)) != 0) {       /* ALGORITHM: the voices */
        int v = set.pad >= 1 && set.pad <= 4 ? set.pad - 1 + e : e > 0 ? 0 : 3;
        voice_select(clamp(v, 0, 3));
    }
    if ((e = plat_enc(EN_PRESET)) != 0) {     /* PRESETS: the user presets, recalled as it lands on them */
        ui.slot_sel = clamp(ui.slot_sel + e, 0, NSLOT - 1);
        slot_recall(ui.slot_sel);
    }
#endif
    pads_input();
    if (ui.active >= 0 && now - ui.active_at > 1200u) {
        ui.active = -1;
        ui.strip_q = -1;
    }
    /* saved by itself once the piano is quiet, the room's tail too (a flash write stops the sound and USB for a
     * moment): no note for 1.5 s */
    if (erk_active() || erk_pad_active())
        ui.quiet_at = now;
    if (set_dirty && now - set_changed_at > 2000u && now - ui.quiet_at > 1500u) {
        if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0)
            set_dirty = 0;
    }
}

void app_input_only(void) { input(); }

/* ---------------------------------------------------------------- drawing the pages (banded RGB565) */
static void draw_header_band(void)
{
    restore(0, RULE_Y);
    if (ui.msg_until && plat_ms() < ui.msg_until) {
        header_text(ui.msg[0], ui.msg[1][0] ? ui.msg[1] : 0);
    } else if (ui.debug) {
        char t[32], n[12];
        t[0] = 0;
        cat_s(t, "CPU ");
        itoa_s((int)plat_cpu_pct(), n);
        cat_s(t, n);
        cat_s(t, "%  V ");
        itoa_s(erk_active(), n);
        cat_s(t, n);
        cat_s(t, "  X ");
        itoa_s((int)plat_xruns(), n);
        cat_s(t, n);
        header_text(t, 0);
    } else if (ui.page == PG_PLAY) {
#if BOARD_SMK37
        if (stage_mix.slot[0].eng != ENG_SAMPLER) {
            int e = (int)stage_mix.slot[0].eng;
            int pi = (int)stage_preset_idx[e >= 1 && e <= 5 ? e : 1];
            const char *pn = (e == ENG_ORGAN) ? organ_preset_name(pi) : (e == ENG_FM) ? fm_preset_name(pi) : (e == ENG_EP) ? ep_preset_name(pi) : va_preset_name(pi);
            header_text(stage_eng_short((uint8_t)e), pn);
        } else
#endif
        header_text(TONE_NAME[set.tone], ui.pd_latch[PD_SUS] ? "SUSTAIN ON" : ROOM_NAME[set.room]);
    } else {
#if BOARD_SMK37
        static const char *const TITLE[NPAGES] = {"", "TONE & TOUCH", "ROOM", "PAD LAYER", SETUP_TITLE, "ABOUT",
                                                  "MASTER STAGE", "PARAMETERS", "FX & EQ", "SYSTEM"};
        header_text(TITLE[ui.page], 0);
        if (ui.page <= PG_ABOUT)
            page_dots(5, ui.page - 1);
#else
        static const char *const TITLE[NPAGES] = {"", "TONE & TOUCH", "ROOM", "PAD LAYER", SETUP_TITLE, "ABOUT"};
        header_text(TITLE[ui.page], 0);
        page_dots(NPAGES - 1, ui.page - 1);
#endif
    }
}

static void draw_strip_band(void)
{
    knob_t k[4];
    restore(STRIP_Y + 1, SH);
    knobs_of(ui.page, k);
    knob_strip(k, ui.active);
}

static float lvl_of(int note)
{
    int k = note - ERK_KEY0;
    float g;
    if (k < 0 || k >= ERK_KEYS)
        return 0;
    g = erk_key_lvl[k] / 32768.0f;
    g = esqrt(g) * 1.6f;                      /* the eye hears it: a soft note still shows */
    return g > 1 ? 1 : g;
}

/* cached per-frame play state so banded callbacks don't recompute key levels 15 times */
static struct {
    float lvl[37], sus, sost, una;
    uint8_t held[37];
} play_b;

static void draw_play_strings_band(void)
{
    restore(RULE_Y, 151);                     /* (from the rule down: the treble strings' glow reaches row 26) */
    dampers(play_b.lvl, play_b.held, play_b.sus);
    lit_strings(play_b.lvl);
    keyboard(play_b.lvl, play_b.held);
}

static void draw_play_pedals_band(void)
{
    char r[24], t[4];
    restore(151, STRIP_Y - 1);
    pedals(play_b.sus, play_b.sost, play_b.una > 0.5f ? 1.0f : play_b.una);
    text(26, PEDAL_Y - 7, &F_DYN17, dynamic_mark(au.last_vel ? (int)au.last_vel : 64), GOLD, 0, 'l', 1.0f);
    r[0] = 'C';
    itoa_s(3 + set.octave, r + 1);
    cat_s(r, " \x80 C");
    itoa_s(6 + set.octave, t);
    cat_s(r, t);
    text(214, PEDAL_Y - 2, &F_TEXT11, r, IVORY_DIM, 0, 'r', 1.0f);
}

static void draw_play_full_band(void)
{
    restore(0, SH);
    draw_header_band();
    draw_play_strings_band();
    draw_play_pedals_band();
    draw_strip_band();
}

static void draw_subpage_full_band(void)
{
    restore(0, SH);
    if (ui.page == PG_TONE)
        tone_page(set.curve, au.last_vel ? (int)au.last_vel : 88);
    else if (ui.page == PG_ROOM)
        room_page(set.room, set.size / 100.0f, set.amount / 100.0f, set.width / 100.0f);
    else if (ui.page == PG_LAYER)
        layer_page();
    else if (ui.page == PG_SETUP)
        setup_page();
    else if (ui.page == PG_ABOUT)
        about_page();
#if BOARD_SMK37
    else if (ui.page == PG_STAGE) {
        if (stage_pad_mode == 1u)
            stage_page_fmdrum(&stage_fmdrum);
        else
            stage_page_main(&stage_mix, &stage_ctrl, (int)stage_arp.bpm, &stage_setlist);
    } else if (ui.page == PG_PARA)
        stage_page_params(&stage_mix, &stage_fmdrum, (int)stage_pad_mode, set.tone, set.brill, set.reso, set.layer);
    else if (ui.page == PG_FX)
        stage_page_fx(&stage_fx);
    else if (ui.page == PG_SYSTEM)
        stage_page_system(sd_spi_ready(), &stage_ctrl, &stage_setlist, &stage_fx, &stage_fmdrum);
#endif
    draw_header_band();
    draw_strip_band();
}

static void prep_play_state(int *strings_chg, int *pedals_chg, int force)
{
    uint64_t kb;
    int i, chg = force;
    play_b.sus = erk_sus_q15 / 32767.0f;
    play_b.sost = au.sost_now ? 1.0f : 0.0f;
    play_b.una = erk_soft_q15 / 32767.0f;
#if BOARD_SMK37
    kb = plat_keybed();
#else
    kb = (uint64_t)ui.fm_keys << 5;           /* F3 is the screen's sixth key */
#endif
    play_b.sus = play_b.sus < 0.25f ? 0 : play_b.sus > 0.9f ? 1 : play_b.sus;
    for (i = 0; i < 37; i++) {
        int note = ui_note(i), q, d;
        play_b.lvl[i] = lvl_of(note);
        play_b.held[i] = (uint8_t)(kb >> i & 1u);
        q = (int)(play_b.lvl[i] * 24);
        d = note_sost(note);
        if (q != ui.lv_q[i] || play_b.held[i] != ui.held_q[i] || d != ui.damp_q[i])
            chg = 1;
        ui.lv_q[i] = (uint8_t)q;
        ui.held_q[i] = play_b.held[i];
        ui.damp_q[i] = (uint8_t)d;
    }
    if ((int)(play_b.sus * 8) != ui.sus_q)
        chg = 1;
    *strings_chg = (chg && (force || plat_ms() - ui.strings_at >= 33u));
    if (*strings_chg)
        ui.strings_at = plat_ms();
    *pedals_chg = (force || (int)(play_b.sus * 8) != ui.sus_q || (int)play_b.sost != ui.sost_q ||
                   (int)(play_b.una * 8) != ui.soft_q || (int)au.last_vel != ui.vel_q || set.octave != ui.oct_q);
    if (*pedals_chg) {
        ui.sus_q = (int)(play_b.sus * 8);
        ui.sost_q = (int)play_b.sost;
        ui.soft_q = (int)(play_b.una * 8);
        ui.vel_q = (int)au.last_vel;
        ui.oct_q = set.octave;
    }
}

static void draw_page(void)
{
#if SMK_NATIVE_STAGE
    int force = ui.full || ui.drawn_page != ui.page || ui.head_q < 0 || ui.strip_q < 0 ||
                (ui.msg_until && plat_ms() >= ui.msg_until);
    if (!force)
        return;
    ui.drawn_page = ui.page;
    ui.head_q = ui.strip_q = 0;
    ui.full = 0;
    if (ui.msg_until && plat_ms() >= ui.msg_until)
        ui.msg_until = 0;
    {
        int es = (stage_edit_slot && (stage_mix.mode == PERF_LAYER || stage_mix.mode == PERF_SPLIT)) ? 1 : 0;
        int e = (int)stage_mix.slot[es].eng;
        int pi = (int)(es ? stage_preset_b_idx[e >= 1 && e <= 5 ? e : 1] : stage_preset_idx[e >= 1 && e <= 5 ? e : 1]);
        ms_ui.page = ui.page;
        ms_ui.active = ui.active;
        ms_ui.mix = &stage_mix;
        ms_ui.ctrl = &stage_ctrl;
        ms_ui.bpm = (int)stage_arp.bpm;
        ms_ui.sl = &stage_setlist;
        ms_ui.fx = &stage_fx;
        ms_ui.drum = &stage_fmdrum;
        ms_ui.sd_ok = sd_spi_ready();
        ms_ui.pad_mode = (int)stage_pad_mode;
        ms_ui.chord_pads = (int)stage_chord_pads;
        ms_ui.edit_slot = es;
        ms_ui.fx_sub = (int)stage_fx_sub;
        ms_ui.para_sub = (int)stage_para_sub;
        ms_ui.sys_sub = (int)stage_sys_sub;
        ms_ui.beat_pulse = (stage_seq.playing || stage_arp.enabled) ? ((plat_ms() / 250u) & 1u) : 0;
        ms_ui.octave = set.octave;
        ms_ui.voices = (stage_mix.slot[0].eng == ENG_SAMPLER) ? erk_active() : stage_mix_active_voices(&stage_mix);
        ms_ui.sustain_on = ui.pd_latch[PD_SUS] || au.sus_now >= 64;
        ms_ui.arp_on = stage_arp.enabled;
        ms_ui.preset_num = pi + 1;
        ms_ui.piano_tone = set.tone; ms_ui.piano_brill = set.brill;
        ms_ui.piano_reso = set.reso; ms_ui.piano_pad = set.layer;
        ms_ui.preset_name = (e == ENG_ORGAN) ? organ_preset_name(pi) :
                            (e == ENG_FM) ? fm_preset_name(pi) :
                            (e == ENG_VA) ? va_preset_name(pi) :
                            (e == ENG_EP) ? ep_preset_name(pi) :
                            (pi == 1 ? "Bright" : pi == 2 ? "M1 Piano" : pi == 3 ? "Felt" : "Concert");
        ms_ui.toast0 = (ui.msg_until && plat_ms() < ui.msg_until) ? ui.msg[0] : 0;
        ms_ui.toast1 = (ui.msg_until && plat_ms() < ui.msg_until) ? ui.msg[1] : 0;
        knobs_of(ui.page, ms_ui.k);
        ms_ui.has_k2 = 0;
        if (ui.page == PG_PARA && stage_pad_mode != 1u && stage_mix.slot[0].eng == ENG_ORGAN) {
            static const char *const DBB[3] = {"2 2/3", "2'", "1 3/5"};
            static const char *const CVN[7] = {"OFF", "V1", "V2", "V3", "C1", "C2", "C3"};
            const organ_state_t *og = &stage_mix.slot[0].u.organ;
            const organ_params_t *p = &og->p;
            knob_t *k2 = ms_ui.k2;
            int j, mpct = (int)((plat_master() * 100u + 2048u) / 4096u);
            if (mpct > 100) mpct = 100;
            for (j = 0; j < 4; j++) {
                k2[j].label = 0; k2[j].value[0] = 0; k2[j].amt = -1.0f; k2[j].n = 0; k2[j].cur = 0;
            }
            if (stage_para_sub == 0u) {
                for (j = 0; j < 3; j++) {
                    k2[j].label = DBB[j];
                    itoa_s((int)p->drawbar[4 + j], k2[j].value);
                    k2[j].amt = p->drawbar[4 + j] / 8.0f;
                }
            } else if (stage_para_sub == 1u) {
                k2[0].label = "p.dec";  cat_s(k2[0].value, p->perc_fast ? "FAST" : "SLOW"); k2[0].n = 2; k2[0].cur = p->perc_fast ? 1 : 0;
                k2[1].label = "p.soft"; cat_s(k2[1].value, p->perc_soft ? "SOFT" : "NORM"); k2[1].n = 2; k2[1].cur = p->perc_soft ? 1 : 0;
                k2[2].label = "p.vol";
                if (og->perc_vol == 0) cat_s(k2[2].value, "OFF"); else pct_text(k2[2].value, og->perc_vol);
                k2[2].amt = og->perc_vol / 100.0f;
            } else if (stage_para_sub == 2u) {
                k2[0].label = "leak";
                if (og->xt_leak == 0) cat_s(k2[0].value, "OFF"); else pct_text(k2[0].value, og->xt_leak);
                k2[0].amt = og->xt_leak / 100.0f;
                k2[1].label = "glue";
                if (og->glue_amt == 0) cat_s(k2[1].value, "OFF"); else pct_text(k2[1].value, og->glue_amt);
                k2[1].amt = og->glue_amt / 100.0f;
                { int ar = (int)og->air_amt - 5;
                  char nb[8];
                  k2[2].label = "air";
                  if (ar > 0) cat_s(k2[2].value, "+");
                  itoa_s(ar, nb); cat_s(k2[2].value, nb);
                  k2[2].amt = og->air_amt / 10.0f; }
            } else if (stage_para_sub == 3u) {
                int cvm = og->cv_mode > 6 ? 6 : (int)og->cv_mode;
                k2[0].label = "width";
                if (og->rot_width == 0) cat_s(k2[0].value, "MONO"); else pct_text(k2[0].value, og->rot_width);
                k2[0].amt = og->rot_width / 100.0f;
                k2[1].label = "c/v";    cat_s(k2[1].value, CVN[cvm]); k2[1].n = 7; k2[1].cur = cvm;
            } else {
                int ob = (int)og->od_bass - 5, om = (int)og->od_mid - 5, ot = (int)og->od_treb - 5;
                char nb[8];
                k2[0].label = "od bas";
                if (ob > 0) cat_s(k2[0].value, "+");
                itoa_s(ob, nb); cat_s(k2[0].value, nb);
                k2[0].amt = og->od_bass / 10.0f;
                k2[1].label = "od mid";
                if (om > 0) cat_s(k2[1].value, "+");
                itoa_s(om, nb); cat_s(k2[1].value, nb);
                k2[1].amt = og->od_mid / 10.0f;
                k2[2].label = "od trb";
                if (ot > 0) cat_s(k2[2].value, "+");
                itoa_s(ot, nb); cat_s(k2[2].value, nb);
                k2[2].amt = og->od_treb / 10.0f;
            }
            k2[3].label = "master";
            pct_text(k2[3].value, mpct);
            k2[3].amt = mpct / 100.0f;
            ms_ui.has_k2 = 1;
        } else if (ui.page == PG_PARA && stage_pad_mode != 1u && stage_mix.slot[0].eng == ENG_VA) {
            static const char *const FT[5] = {"LP 12", "BP 12", "HP 12", "Moog24", "PKG"};
            static const char *const VM[3] = {"Poly", "Mono", "Legato"};
            const va_state_t *vs = &stage_mix.slot[0].u.va;
            const va_params_t *p = &vs->p;
            knob_t *k2 = ms_ui.k2;
            int j, mpct = (int)((plat_master() * 100u + 2048u) / 4096u);
            if (mpct > 100) mpct = 100;
            for (j = 0; j < 4; j++) {
                k2[j].label = 0; k2[j].value[0] = 0; k2[j].amt = -1.0f; k2[j].n = 0; k2[j].cur = 0;
            }
            if (stage_para_sub == 0u) {
                k2[0].label = "filt";  cat_s(k2[0].value, FT[p->filt_type < 5u ? p->filt_type : 0u]); k2[0].n = 5; k2[0].cur = (int)p->filt_type;
                k2[1].label = "k.trk"; pct_text(k2[1].value, vs->key_track); k2[1].amt = vs->key_track / 100.0f;
                k2[2].label = "voice"; cat_s(k2[2].value, VM[p->poly_mode < 3u ? p->poly_mode : 0u]); k2[2].n = 3; k2[2].cur = (int)p->poly_mode;
            } else if (stage_para_sub == 1u) {
                int os2 = (int)vs->osc2.semi;
                k2[0].label = "o2.sem";
                if (os2 > 0) cat_s(k2[0].value, "+");
                { char nb[8]; itoa_s(os2, nb); cat_s(k2[0].value, nb); }
                k2[0].amt = (float)(os2 + 24) / 48.0f;
                k2[1].label = "o2.lvl"; pct_text(k2[1].value, vs->osc2.level); k2[1].amt = vs->osc2.level / 100.0f;
                k2[2].label = "sub";    pct_text(k2[2].value, p->sub_level);   k2[2].amt = p->sub_level / 100.0f;
            } else if (stage_para_sub == 2u) {
                k2[0].label = "f.atk"; itoa_s((int)p->flt_a, k2[0].value); k2[0].amt = p->flt_a / 100.0f;
                k2[1].label = "f.dec"; itoa_s((int)p->flt_d, k2[1].value); k2[1].amt = p->flt_d / 100.0f;
                k2[2].label = "f.rel"; itoa_s((int)p->flt_r, k2[2].value); k2[2].amt = p->flt_r / 100.0f;
            } else {
                int pe = (int)vs->pitch_env_amt;
                k2[0].label = "p.env";
                if (pe > 0) cat_s(k2[0].value, "+");
                { char nb[8]; itoa_s(pe, nb); cat_s(k2[0].value, nb); }
                k2[0].amt = (float)(pe + 24) / 48.0f;
                k2[1].label = "drift"; pct_text(k2[1].value, vs->analog_drift); k2[1].amt = vs->analog_drift / 100.0f;
                k2[2].label = "glide"; itoa_s((int)p->glide, k2[2].value);      k2[2].amt = p->glide / 100.0f;
            }
            k2[3].label = "master";
            pct_text(k2[3].value, mpct);
            k2[3].amt = mpct / 100.0f;
            ms_ui.has_k2 = 1;
        } else if (ui.page == PG_PARA && stage_pad_mode != 1u && stage_mix.slot[0].eng == ENG_FM) {
            static const char *const FMLW[6] = {"Tri", "SawD", "SawU", "Sqr", "Sin", "S&H"};
            const fm_state_t *fs = &stage_mix.slot[0].u.fm;
            const fm_patch_t *p = &fs->patch;
            knob_t *k2 = ms_ui.k2;
            int j, mpct = (int)((plat_master() * 100u + 2048u) / 4096u);
            if (mpct > 100) mpct = 100;
            for (j = 0; j < 4; j++) {
                k2[j].label = 0; k2[j].value[0] = 0; k2[j].amt = -1.0f; k2[j].n = 0; k2[j].cur = 0;
            }
            if (stage_para_sub == 0u) {
                k2[0].label = "atk";    pct_text(k2[0].value, p->env_atk);    k2[0].amt = p->env_atk / 100.0f;
                k2[1].label = "rel";    pct_text(k2[1].value, p->env_rel);    k2[1].amt = p->env_rel / 100.0f;
                k2[2].label = "detune"; pct_text(k2[2].value, fs->detune_amt); k2[2].amt = fs->detune_amt / 100.0f;
            } else if (stage_para_sub == 1u) {
                k2[0].label = "lfo sp"; itoa_s((int)p->lfo_speed, k2[0].value); k2[0].amt = p->lfo_speed / 99.0f;
                k2[1].label = "pmd";    itoa_s((int)p->lfo_pmd, k2[1].value);   k2[1].amt = p->lfo_pmd / 99.0f;
                k2[2].label = "amd";    itoa_s((int)p->lfo_amd, k2[2].value);   k2[2].amt = p->lfo_amd / 99.0f;
            } else if (stage_para_sub == 2u) {
                k2[0].label = "spread"; pct_text(k2[0].value, p->spread);        k2[0].amt = p->spread / 100.0f;
                k2[1].label = "drift";  pct_text(k2[1].value, fs->analog_drift); k2[1].amt = fs->analog_drift / 100.0f;
                k2[2].label = "dac 12"; cat_s(k2[2].value, fs->dac_mode ? "DX7 12" : "Clean");
                k2[2].n = 2; k2[2].cur = fs->dac_mode ? 1 : 0;
            } else {
                int trn = (int)stage_mix.slot[0].transpose;
                k2[0].label = "l.wave"; cat_s(k2[0].value, FMLW[p->lfo_wave < 6u ? p->lfo_wave : 4u]);
                k2[0].n = 6; k2[0].cur = (int)(p->lfo_wave < 6u ? p->lfo_wave : 4u);
                k2[1].label = "sync";   cat_s(k2[1].value, p->key_sync ? "ON" : "OFF"); k2[1].n = 2; k2[1].cur = p->key_sync ? 1 : 0;
                k2[2].label = "trans";
                if (trn > 0) { k2[2].value[0] = '+'; itoa_s(trn, k2[2].value + 1); } else itoa_s(trn, k2[2].value);
                k2[2].amt = (trn + 24) / 48.0f;
            }
            k2[3].label = "master";
            pct_text(k2[3].value, mpct);
            k2[3].amt = mpct / 100.0f;
            ms_ui.has_k2 = 1;
        } else if (ui.page == PG_PARA && stage_pad_mode != 1u && stage_mix.slot[0].eng == ENG_EP) {
            static const char *const EPAN[4] = {"Suitc", "Twin", "Wurli", "Direct"};
            const ep_state_t *ep = &stage_mix.slot[0].u.ep;
            knob_t *k2 = ms_ui.k2;
            int j, mpct = (int)((plat_master() * 100u + 2048u) / 4096u);
            if (mpct > 100) mpct = 100;
            for (j = 0; j < 4; j++) {
                k2[j].label = 0; k2[j].value[0] = 0; k2[j].amt = -1.0f; k2[j].n = 0; k2[j].cur = 0;
            }
            if (stage_para_sub == 2u) {
                k2[0].label = "phys";   pct_text(k2[0].value, ep->phys_lvl);  k2[0].amt = ep->phys_lvl / 100.0f;
                k2[1].label = "atk dc"; pct_text(k2[1].value, ep->atk_dec);   k2[1].amt = ep->atk_dec / 100.0f;
                k2[2].label = "b.tone"; pct_text(k2[2].value, ep->body_tone); k2[2].amt = ep->body_tone / 100.0f;
            } else if (stage_para_sub == 1u) {
                int trn = (int)stage_mix.slot[0].transpose;
                k2[0].label = "t.tone"; pct_text(k2[0].value, ep->tine_tone); k2[0].amt = ep->tine_tone / 100.0f;
                k2[1].label = "drive";  pct_text(k2[1].value, ep->amp_drive); k2[1].amt = ep->amp_drive / 100.0f;
                k2[2].label = "trans";
                if (trn > 0) { k2[2].value[0] = '+'; itoa_s(trn, k2[2].value + 1); } else itoa_s(trn, k2[2].value);
                k2[2].amt = (trn + 24) / 48.0f;
            } else {
                k2[0].label = "amp";   cat_s(k2[0].value, EPAN[ep->amp_type & 3u]); k2[0].n = 4; k2[0].cur = (int)(ep->amp_type & 3u);
                k2[1].label = "tone";  pct_text(k2[1].value, ep->tone);    k2[1].amt = ep->tone / 100.0f;
                k2[2].label = "decay"; pct_text(k2[2].value, ep->p.decay); k2[2].amt = ep->p.decay / 100.0f;
            }
            k2[3].label = "master";
            pct_text(k2[3].value, mpct);
            k2[3].amt = mpct / 100.0f;
            ms_ui.has_k2 = 1;
        } else if (ui.page == PG_PARA && stage_pad_mode != 1u && stage_mix.slot[0].eng == ENG_SAMPLER) {
            static const char *const CURV_N[4] = {"Soft", "Norm", "Hard", "Fix"};
            knob_t *k2 = ms_ui.k2;
            int j, mpct = (int)((plat_master() * 100u + 2048u) / 4096u);
            if (mpct > 100) mpct = 100;
            for (j = 0; j < 4; j++) {
                k2[j].label = 0; k2[j].value[0] = 0; k2[j].amt = -1.0f; k2[j].n = 0; k2[j].cur = 0;
            }
            if (stage_para_sub == 0u) {
                k2[0].label = "pad lv"; pct_text(k2[0].value, set.layer);    k2[0].amt = set.layer / 100.0f;
                k2[1].label = "pad br"; pct_text(k2[1].value, set.lay_tone); k2[1].amt = set.lay_tone / 100.0f;
                k2[2].label = "vel cr"; cat_s(k2[2].value, CURV_N[set.curve & 3u]); k2[2].n = 4; k2[2].cur = (int)(set.curve & 3u);
            }
            /* K7 (k2[2]) spare on 2/2: the cutoff env's 3 controls (cf.on/cf.at/cf.tm) already fit on K1-K3 */
            k2[3].label = "master";
            pct_text(k2[3].value, mpct);
            k2[3].amt = mpct / 100.0f;
            ms_ui.has_k2 = 1;
        }
        ms_render_screen(ms_page_cb);
    }
    return;
#else
    int force = ui.full || ui.drawn_page != ui.page;
    int do_head = ui.head_q < 0 || (ui.msg_until && plat_ms() >= ui.msg_until) ||
                  (ui.debug && plat_ms() - ui.debug_drawn > 500u);
    int do_strip = ui.strip_q < 0 || (ui.page == PG_ABOUT && plat_ms() - ui.debug_drawn > 500u);
    if (force) {
        art_load(ui.page == PG_PLAY ? &ART_PLAY : &ART_SET);
        ui.drawn_page = ui.page;
        ui.head_q = ui.strip_q = 0;
        ui.full = 0;
        if (ui.msg_until && plat_ms() >= ui.msg_until)
            ui.msg_until = 0;
        ui.debug_drawn = plat_ms();
        if (ui.page == PG_PLAY) {
            int sc, pc;
            prep_play_state(&sc, &pc, 1);
            draw_bands(0, SH, draw_play_full_band);
        } else {
            draw_bands(0, SH, draw_subpage_full_band);
        }
        return;
    }
    if (do_head) {
        if (ui.msg_until && plat_ms() >= ui.msg_until)
            ui.msg_until = 0;
        ui.debug_drawn = plat_ms();
        ui.head_q = 0;
        draw_bands(0, RULE_Y, draw_header_band);
    }
    if (do_strip) {
        ui.strip_q = 0;
        ui.debug_drawn = plat_ms();
        draw_bands(STRIP_Y + 1, SH, draw_strip_band);
    }
    if (ui.page == PG_PLAY) {
        int sc, pc;
        prep_play_state(&sc, &pc, 0);
        if (sc)
            draw_bands(RULE_Y, 151, draw_play_strings_band);
        if (pc)
            draw_bands(151, STRIP_Y - 1, draw_play_pedals_band);
    } else if (ui.page == PG_TONE && (int)au.last_vel != ui.vel_q) {
        ui.vel_q = (int)au.last_vel;
        ui.full = 1;                          /* the dot follows the last note: next frame */
    } else if (ui.page == PG_SETUP) {
        uint32_t q = setup_live();
        if (q != ui.setup_q) {                /* the pedals, the jack, the pads changed: next frame */
            ui.setup_q = q;
            ui.full = 1;
        }
    }
#endif
}

/* ---------------------------------------------------------------- boot */
static int cur_boot_f;
static void boot_band_cb(void) { boot_step(cur_boot_f); }

static int ui_ready;
static void ui_setup(void)
{
    if (ui_ready)
        return;
    ui_ready = 1;
    draw_init();
    boot_init();
}

void app_splash(void)
{
    ui_setup();
#if SMK_NATIVE_STAGE
    ms_draw_boot(0);
#else
    art_load(&ART_BOOT);
    cur_boot_f = 0;
    draw_bands(0, SH, boot_band_cb);
#endif
}

void app_ui_init(void)
{
    ui_setup();
#if BOARD_SMK37
    plat_smk_pads(SMK_PADS_OWN);
    plat_pad_lights(1);
#else
    touch_on(1);                              /* the FM-1's keys: velocity */
#endif
    ui.active = -1;
    ui.drawn_page = -1;
#if SMK_NATIVE_STAGE
    ui.page = PG_STAGE;                       /* SMK-37 boots straight into native Master Stage screen */
#endif
    ui.full = 1;
    if (set.pad > SLOT_PAD0)
        ui.slot_sel = set.pad - SLOT_PAD0 - 1;
    if (ui.state == ST_RUN)                   /* (after an update session: straight back) */
        return;
    ui.state = ST_BOOT;
    ui.boot_t0 = plat_ms();
    ui.boot_frame = -1;
    art_load(&ART_BOOT);
}

#define BOOT_MS 66u
void app_frame(void)
{
    input();
    if (ui.state == ST_BOOT) {
        uint32_t t = plat_ms() - ui.boot_t0;
        int f = (int)(t / BOOT_MS);
        if (f >= BOOT_FRAMES + 12) {          /* the last frame held ~0.8 s */
            ui.state = ST_RUN;
            ui.full = 1;
        } else {
            if (f >= BOOT_FRAMES)
                f = BOOT_FRAMES - 1;
            if (f != ui.boot_frame) {
                ui.boot_frame = f;
#if SMK_NATIVE_STAGE
                ms_draw_boot(f);
#else
                cur_boot_f = f;
                draw_bands(0, SH, boot_band_cb);
#endif
            }
            return;
        }
    }
    draw_page();
}

#ifdef PLAT_HOST
int app_expect(const char *what, int *got)
{
    if (!strcmp(what, "page"))
        *got = ui.page;
    else if (!strcmp(what, "boot"))
        *got = ui.state == ST_BOOT;
    else if (!strcmp(what, "tone"))
        *got = set.tone;
    else if (!strcmp(what, "room"))
        *got = set.room;
    else if (!strcmp(what, "size"))
        *got = set.size;
    else if (!strcmp(what, "amount"))
        *got = set.amount;
    else if (!strcmp(what, "width"))
        *got = set.width;
    else if (!strcmp(what, "una"))
        *got = set.una;
    else if (!strcmp(what, "octave"))
        *got = set.octave;
    else if (!strcmp(what, "curve"))
        *got = set.curve;
    else if (!strcmp(what, "brill"))
        *got = set.brill;
    else if (!strcmp(what, "reso_on"))
        *got = set.reso_on;
    else if (!strcmp(what, "chosen"))
        *got = set.pad;
    else if (!strncmp(what, "user", 4))           /* userN: preset N (1..12) is filled */
        *got = slots.s[clamp(atoi(what + 4) - 1, 0, NSLOT - 1)].used;
    else if (!strcmp(what, "voices"))
        *got = erk_active();
    else if (!strcmp(what, "sustain"))
        *got = au.sus_now;
    else if (!strcmp(what, "sost"))
        *got = au.sost_now;
    else if (!strcmp(what, "soft"))
        *got = au.soft_now;
    else if (!strcmp(what, "bend"))
        *got = au.bend;
    else if (!strcmp(what, "vel"))
        *got = (int)au.last_vel;
    else if (!strcmp(what, "notes"))
        *got = (int)au.notes;
    else if (!strcmp(what, "metro"))
        *got = au.metro_on;
    else if (!strcmp(what, "bpm"))
        *got = set.bpm;
    else if (!strcmp(what, "dirty"))
        *got = set_dirty;
    else if (!strcmp(what, "relnoise"))
        *got = set.relnoise;
    else if (!strcmp(what, "layer"))
        *got = set.layer;
    else if (!strcmp(what, "lay_att"))
        *got = set.lay_att;
    else if (!strcmp(what, "pad_voices"))
        *got = erk_pad_active();
    else if (!strcmp(what, "padlight"))
        *got = set.padlight;
    else if (!strcmp(what, "wheel_sus"))
        *got = (int)(set.flags & SF_WHEEL);
    else if (!strcmp(what, "jack_mode"))
        *got = (int)JACK_MODE();
    else if (!strcmp(what, "jack_learnt"))
        *got = au.jack_init;
    else if (!strcmp(what, "lit_rec"))            /* SEQ REC's light */
        *got = (int)(ui.lit >> B_REC & 1u);
    else
        return 0;
    return 1;
}
#endif
