/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Virtual Analog / Supersaw Engine (Phase 3). */
#include <string.h>
#include "dsp_math.h"
#include "eng_va.h"

/* Symmetric detune offsets for 5-osc Supersaw (in parts per 1024 per detune unit) */
static const int8_t SSAW_DET[VA_SSAW_N] = {0, -7, 7, -15, 15};

/* 16 compact 32-sample single-cycle DWGS additive waveforms (microKORG MK1 style: 512 bytes Flash!)
 * 0:Organ, 1:Bell, 2:VoxFormant, 3:Brass, 4:EPiano, 5:Reed, 6:HarmBass, 7:AirChime,
 * 8:Clav, 9:Metal, 10:Digi, 11:Choir, 12:Acid, 13:Pluck, 14:Lead, 15:Glass */
static const int8_t DWGS_LUT[VA_NDWGS][32] = {
    {  0, 56, 98,118,116,101, 83, 72, 68, 66, 56, 33, -1,-34,-54,-54,-35, -3, 29, 49, 52, 39, 17, -6,-26,-43,-60,-76,-88,-88,-70,-38 },
    {  0, 62,106,118, 92, 42,-12,-48,-54,-34,  0, 28, 36, 22, -4,-28,-38,-28,  0, 32, 54, 52, 24,-18,-58,-80,-76,-48,-12, 18, 30, 18 },
    {  0, 48, 92,122,120, 82, 22,-38,-78,-88,-68,-26, 20, 52, 58, 38,  4,-28,-46,-44,-22,  8, 34, 42, 30,  2,-32,-62,-78,-74,-50,-20 },
    {  0, 38, 72, 98,114,122,120,110, 94, 74, 54, 34, 16,  0,-14,-28,-42,-56,-70,-82,-92,-100,-104,-102,-96,-86,-72,-56,-40,-24,-10, 0 },
    {  0, 42, 78,104,116,112, 96, 72, 46, 22,  4, -8,-14,-16,-16,-14,-12,-10,-10,-12,-18,-26,-36,-48,-60,-72,-82,-88,-88,-78,-58,-30 },
    {  0, 52, 94,118,120,104, 74, 38,  4,-24,-42,-48,-44,-32,-16,  0, 14, 24, 28, 24, 12, -4,-24,-44,-62,-76,-84,-84,-74,-56,-34,-12 },
    {  0, 64,110,124,104, 60,  8,-36,-62,-66,-52,-26,  2, 24, 36, 36, 24,  6,-14,-30,-40,-42,-36,-24, -8,  8, 22, 30, 30, 22,  8,-10 },
    {  0, 30, 64, 96,118,124,110, 80, 38, -8,-48,-76,-86,-78,-54,-22, 12, 40, 56, 58, 46, 22, -6,-34,-56,-68,-68,-56,-36,-14,  4, 16 },
    {  0, 90,122, 60,-30,-96,-80, -8, 62, 92, 54,-18,-72,-66,-10, 48, 72, 42,-16,-60,-52, -4, 44, 58, 24,-28,-54,-38, 10, 46, 36,-12 },
    {  0, 84,112, 22,-92,-98, 12,102, 72,-48,-112,-36, 80,104,  8,-88,-86, 24, 96, 56,-54,-98,-18, 76, 84,-10,-82,-64, 34, 86, 30,-48 },
    {  0, 44, 88,120,100, 30,-40,-60,-20, 40, 76, 56,  0,-56,-76,-40, 20, 60, 40,-30,-100,-120,-88,-44,  0, 32, 48, 32,  0,-32,-48,-32 },
    {  0, 36, 70, 98,116,120,108, 86, 62, 42, 30, 24, 20, 14,  4,-10,-26,-42,-58,-72,-84,-92,-96,-94,-86,-74,-60,-46,-34,-22,-12, -4 },
    {  0,118,124,112, 94, 74, 52, 32, 14, -2,-16,-28,-38,-46,-52,-56,-58,-58,-56,-52,-46,-38,-28,-16, -2, 14, 32, 52, 72, 92,108, 60 },
    {  0, 78,122,108, 56, -4,-52,-76,-72,-48,-14, 18, 40, 46, 36, 16, -8,-28,-40,-42,-34,-20, -4, 10, 18, 18, 10, -4,-20,-34,-40,-24 },
    {  0, 68,116,124, 96, 48,  0,-36,-56,-58,-44,-20,  6, 28, 42, 44, 36, 20,  0,-22,-42,-58,-68,-70,-64,-52,-36,-20, -6,  4,  8,  4 },
    {  0, 50, 96,124,112, 64, -2,-66,-102,-96,-54, 10, 68, 96, 82, 36,-22,-70,-88,-72,-32, 20, 62, 76, 58, 20,-24,-58,-68,-52,-20, 16 },
};

static int32_t va_step_q15(uint8_t param0_100)
{
    int32_t x = 100 - (int32_t)param0_100;
    if (x <= 1) return 18;
    if (x >= 98) return 16384;
    return 18 + (x * x * 12) / 10;
}

static void va_adsr_step(int32_t *env, uint8_t *st, uint8_t a, uint8_t d, uint8_t s, uint8_t r)
{
    int32_t sus = (int32_t)s * 327;
    switch (*st) {
    case 0: { /* Exponential analog Attack (targets 36864 so it snaps cleanly to 32767) */
        int32_t coeff = va_step_q15(a) >> 2; /* ~4 .. 4096 */
        int32_t step = ((36864 - *env) * coeff) >> 13;
        if (step < 1) step = 1;
        *env += step;
        if (*env >= 32767) {
            *env = 32767;
            *st = 1;
        }
        break;
    }
    case 1: { /* Exponential Decay toward Sustain */
        int32_t coeff = va_step_q15(d) >> 2;
        int32_t step = ((*env - sus) * coeff) >> 13;
        if (step < 1) step = 1;
        *env -= step;
        if (*env <= sus) {
            *env = sus;
            *st = 2;
        }
        break;
    }
    case 2: /* Sustain */
        *env = sus;
        break;
    case 3: { /* Exponential Release toward 0 */
        int32_t coeff = va_step_q15(r) >> 2;
        int32_t step = (*env * coeff) >> 13;
        if (step < 1) step = 1;
        *env -= step;
        if (*env <= 0) {
            *env = 0;
            *st = 4;
        }
        break;
    }
    default:
        *env = 0;
        break;
    }
}

static const char *const VA_NAMES[VA_NPRESETS] = {
    "JUNO PAD", "JUPITER BRS", "80S POLY", "SUPERSAW",
    "MINI LEAD", "SYNC LEAD", "MOOG BASS", "80S BASS",
    "ANA STRINGS", "PWM PLUCK", "SWEEP PAD", "OCTAVE LEAD",
    "JUMP BRASS", "BETTE VOX", "AIR PAD", "TAKE ON LD",
    "RELAX BASS", "SAVE PRAYER", "PRAYER LEAD", "SHINE SOLINA"
};

const char *va_preset_name(int preset_idx)
{
    int idx = preset_idx < 0 ? 0 : preset_idx >= VA_NPRESETS ? 0 : preset_idx;
    return VA_NAMES[idx];
}

void va_preset(va_state_t *va, int preset_idx)
{
    /* Compact table of 12 stage VA presets:
     * {wave, det, pw, sub, ftype, cut, res, fenv, aa,ad,as,ar, fa,fd,fs,fr, glide, poly_mode} */
    static const va_params_t P[VA_NPRESETS] = {
        {VA_WAVE_SUPERSAW,  5, 50, 20, VA_FILT_LP,     50, 18, 30, 52,40,88,58, 56,50,65,55,  0, VA_POLY},   /* 0: Juno Warm Pad */
        {VA_WAVE_SUPERSAW,  5, 50, 30, VA_FILT_LP,     42, 26, 58, 16,35,85,26, 22,45,52,30,  0, VA_POLY},   /* 1: Jupiter Brass */
        {VA_WAVE_SAW,       5, 50, 25, VA_FILT_LP,     56, 24, 48,  6,38,76,34,  8,42,45,34,  0, VA_POLY},   /* 2: 80s Polysynth */
        {VA_WAVE_SUPERSAW,  5, 50, 35, VA_FILT_LP,     78, 16, 28,  8,30,92,42, 10,35,80,40,  0, VA_POLY},   /* 3: Supersaw Anthem */
        {VA_WAVE_SAW,       5, 50, 35, VA_FILT_LADDER, 64, 46, 42,  3,25,90,20,  5,32,65,22, 36, VA_LEGATO}, /* 4: Mini Lead (24dB Ladder!) */
        {VA_WAVE_PULSE,     5, 28, 20, VA_FILT_BP,     74, 58, 48,  2,22,88,18,  4,30,55,20, 28, VA_LEGATO}, /* 5: Sync Lead */
        {VA_WAVE_PULSE,     5, 36, 75, VA_FILT_LADDER, 26, 42, 65,  2,35,70,18,  2,38,24,18, 16, VA_MONO},   /* 6: Sub/Moog Bass (24dB Ladder!) */
        {VA_WAVE_SAW,       5, 50, 60, VA_FILT_LADDER, 32, 46, 70,  2,32,62,16,  2,34,20,16,  8, VA_MONO},   /* 7: Synth Bass 80s (24dB Ladder!) */
        {VA_WAVE_SUPERSAW,  5, 50, 15, VA_FILT_LP,     62, 12, 22, 64,45,92,62, 68,50,75,60,  0, VA_POLY},   /* 8: Analog Strings */
        {VA_WAVE_PULSE,     5, 25, 20, VA_FILT_LP,     32, 32, 64,  2,26,15,24,  2,24,10,22,  0, VA_POLY},   /* 9: PWM Pluck */
        {VA_WAVE_SUPERSAW,  5, 50, 25, VA_FILT_LADDER, 26, 52, 72, 72,50,86,66, 82,65,70,64,  0, VA_POLY},   /* 10: Sweep Pad (24dB Ladder!) */
        {VA_WAVE_SAW,       5, 50, 70, VA_FILT_LADDER, 74, 38, 36,  4,24,92,22,  6,30,72,24, 24, VA_LEGATO}, /* 11: Octave Lead (24dB Ladder!) */
        /* 8 Consolidated 80s Synthpop / Retrowave Icons (12..19) */
        {VA_WAVE_SUPERSAW,  5, 50, 20, VA_FILT_LP,     62, 16, 45,  5,34,88,28,  8,38,62,30,  0, VA_POLY},   /* 12: Jump Brass */
        {VA_WAVE_DWGS,      5, 50, 15, VA_FILT_LP,     56, 22, 34, 32,45,86,52, 28,48,60,48,  0, VA_POLY},   /* 13: Bette Vox */
        {VA_WAVE_SAW,       5, 50, 30, VA_FILT_LADDER, 24, 38, 52, 58,52,88,68, 64,58,58,64,  0, VA_POLY},   /* 14: Air Pad */
        {VA_WAVE_PULSE,     5, 35, 25, VA_FILT_LP,     72, 30, 55,  2,28,74,20,  2,26,48,20,  0, VA_POLY},   /* 15: Take On Lead */
        {VA_WAVE_PULSE,     5, 38, 75, VA_FILT_LADDER, 26, 44, 72,  2,30,58,16,  2,28,22,16,  8, VA_MONO},   /* 16: Relax Bass */
        {VA_WAVE_SAW,       5, 50, 20, VA_FILT_LP,     58, 24, 48,  4,34,62,36,  4,32,44,34,  0, VA_POLY},   /* 17: Save Prayer */
        {VA_WAVE_SAW,       5, 50, 35, VA_FILT_LADDER, 68, 36, 40,  4,26,90,24,  5,30,66,24, 22, VA_LEGATO}, /* 18: Prayer Lead */
        {VA_WAVE_SUPERSAW,  5, 50, 15, VA_FILT_LP,     54, 14, 24, 68,48,92,70, 72,52,74,66,  0, VA_POLY},   /* 19: Shine Solina */
    };
    int idx = preset_idx < 0 ? 0 : preset_idx >= VA_NPRESETS ? VA_NPRESETS - 1 : preset_idx;
    va->p = P[idx];
    /* OberVave / Guru-600 expressive defaults per preset */
    va->lfo_rate      = (idx == 0 || idx == 8 || idx == 10 || idx == 14) ? 34u :
                        (idx == 4 || idx == 5 || idx == 11 || idx == 18 || idx == 19) ? 52u : 42u;
    va->lfo_depth     = (idx == 0 || idx == 8 || idx == 10 || idx == 13 || idx == 19) ? 26u : (idx == 9) ? 35u : 14u;
    va->poly_mod      = (idx == 5) ? 40u : (idx == 1 || idx == 2 || idx == 12) ? 18u : 0u;
    va->stereo_spread = (idx == 0 || idx == 3 || idx == 8 || idx == 10 || idx >= 12) ? 80u :
                        (idx == 1 || idx == 2 || idx == 9) ? 50u : 15u;
    va->morph_val     = 0u;
    /* GAIA + microKORG timbre defaults per preset */
    va->filt_drive    = (idx == 4 || idx == 5 || idx == 6 || idx == 7 || idx == 16) ? 28u : 0u;
    va->key_track     = 50u;
    va->filt_env_bip  = (int8_t)va->p.filt_env_amt;
    va->lfo_fade_time = (idx == 0 || idx == 8 || idx == 10 || idx == 14 || idx == 19) ? 45u : 0u;
    va->lfo2_rate     = 58u; /* ~5.5 Hz expressive Mod Wheel vibrato */
    va->pitch_env_amt = (idx == 1 || idx == 12) ? 2 : 0; /* subtle brass attack punch */
    va->analog_drift  = 25u;
    /* Expressive 3-oscillator defaults (OSC 2 & OSC 3) per preset */
    {
        static const va_osc_t O2[VA_NPRESETS] = {
            {0,   0, 10, 55}, /* 0: Juno Warm Pad (detune 5->10->15) */
            {0,   0, 10, 70}, /* 1: Jupiter Brass */
            {1,   0, 10, 65}, /* 2: 80s Polysynth */
            {0,  12, 10, 45}, /* 3: Supersaw Anthem */
            {0, -12, 10, 75}, /* 4: Mini Lead */
            {0,   7, 10, 70}, /* 5: Sync Lead */
            {0, -12, 10, 80}, /* 6: Sub/Moog Bass */
            {1,   0, 10, 70}, /* 7: Synth Bass 80s */
            {0,   0, 10, 65}, /* 8: Analog Strings */
            {2,  12, 10, 45}, /* 9: PWM Pluck */
            {0,   7, 10, 50}, /* 10: Sweep Pad */
            {0,  12, 10, 80}, /* 11: Octave Lead */
            {0,   0, 10, 75}, /* 12: Jump Brass */
            {0,   0, 10, 55}, /* 13: Bette Vox */
            {0, -12, 10, 65}, /* 14: Air Pad */
            {0,   0, 10, 75}, /* 15: Take On Lead */
            {0, -12, 10, 80}, /* 16: Relax Bass */
            {1,  12, 10, 55}, /* 17: Save Prayer */
            {0,   0, 10, 70}, /* 18: Prayer Lead */
            {0,  12, 10, 60}, /* 19: Shine Solina */
        };
        static const va_osc_t O3[VA_NPRESETS] = {
            {2,  12, 15, 30}, /* 0: Juno Warm Pad */
            {3,   0, 15, 12}, /* 1: Jupiter Brass */
            {0,  12, 15, 35}, /* 2: 80s Polysynth */
            {1,   0, 15, 40}, /* 3: Supersaw Anthem */
            {0,   0, 15, 65}, /* 4: Mini Lead */
            {1,  19, 15, 40}, /* 5: Sync Lead */
            {2, -12, 15, 45}, /* 6: Sub/Moog Bass */
            {0, -12, 15, 50}, /* 7: Synth Bass 80s */
            {0,  12, 15, 40}, /* 8: Analog Strings */
            {3,   0, 15, 10}, /* 9: PWM Pluck */
            {0, -12, 15, 45}, /* 10: Sweep Pad */
            {0, -12, 15, 70}, /* 11: Octave Lead */
            {0, -12, 15, 45}, /* 12: Jump Brass */
            {2,  12, 15, 45}, /* 13: Bette Vox */
            {0,   7, 15, 40}, /* 14: Air Pad */
            {0,  12, 15, 40}, /* 15: Take On Lead */
            {0,   0, 15, 50}, /* 16: Relax Bass */
            {2,   0, 15, 40}, /* 17: Save Prayer */
            {2, -12, 15, 45}, /* 18: Prayer Lead */
            {0, -12, 15, 40}, /* 19: Shine Solina */
        };
        va->osc2 = O2[idx];
        va->osc3 = O3[idx];
        va->osc1_level = 100u;
    }
    va->osc_xmod = (idx == 5) ? VA_XMOD_SYNC : VA_XMOD_OFF; /* Sync Lead uses real Hard Sync! */
    va->dwgs_idx = (idx == 13) ? 2u : (uint8_t)(idx & 7);  /* Bette Vox -> DWGS Vox (2)! */
    va->lfo_wave = (idx == 9) ? VA_LFO_SH : VA_LFO_SINE;
    va->vpatch[0] = (va_vpatch_t){1, 0, 12}; /* LFO -> Cutoff */
    va->vpatch[1] = (va_vpatch_t){2, 0,  0}; /* FiltEnv -> Cutoff (add) */
    va->vpatch[2] = (va_vpatch_t){3, 0, 24}; /* Velocity -> Cutoff (expressive!) */
    va->vpatch[3] = (va_vpatch_t){4, 2,  0}; /* ModWheel -> OSC2 Semi */
}

/* Exact 12-TET semitone ratio in Q12 for OSC 2 / OSC 3 tuning (-24..+24) with symmetric fine detune (~0.21 ct/unit) */
static uint32_t va_osc_inc(uint32_t base_inc, int8_t semi, uint8_t detune, int sign)
{
    static const uint16_t SEMI_Q12[12] = {
        4096, 4340, 4598, 4871, 5161, 5468, 5793, 6137, 6502, 6889, 7298, 7732
    };
    int s = (int)semi;
    int oct = 0;
    uint32_t inc, m;
    if (s < -24) s = -24;
    if (s > 24)  s = 24;
    while (s < 0)  { s += 12; oct--; }
    while (s >= 12){ s -= 12; oct++; }
    /* 32-bit overflow-free Q12 multiply: exact up to Nyquist (24 kHz) */
    m = (uint32_t)SEMI_Q12[s];
    inc = (base_inc >> 12) * m + (((base_inc & 4095u) * m) >> 12);
    if (oct > 0) inc = (inc > (0x7FFFFFFFu >> oct)) ? 0x7FFFFFFFu : (inc << oct);
    else if (oct < 0) inc >>= (-oct);
    if (detune > 0) {
        int32_t d = ((int32_t)(inc >> 13)) * (int32_t)detune;
        inc = (uint32_t)((int32_t)inc + (sign < 0 ? -d : d));
    }
    return inc;
}

/* Lightweight integer PolyBLEP residual for Saw/Pulse anti-aliasing (zero 64-bit mul) */
static inline int32_t va_blep(uint32_t ph, uint32_t inc)
{
    if (inc < 0x00100000u) return 0;
    if (ph < inc) {
        uint32_t t = (ph >> 8) / ((inc >> 16) + 1u); /* 0..256 */
        if (t > 256u) t = 256u;
        return (int32_t)((t * t) >> 1) - (int32_t)(t << 8) + 32768;
    }
    if (ph > 0u - inc) {
        uint32_t t = ((0u - ph) >> 8) / ((inc >> 16) + 1u);
        if (t > 256u) t = 256u;
        return -((int32_t)((t * t) >> 1) - (int32_t)(t << 8) + 32768);
    }
    return 0;
}

static inline int32_t va_eval_wave(uint32_t ph, uint32_t inc, uint8_t wave, uint32_t pw_thr, uint32_t *rng)
{
    if (wave == 0u) { /* PolyBLEP Saw (upward ramp: add blep at wrap) */
        int32_t s = (int32_t)(ph >> 17) - 16384;
        return s + (va_blep(ph, inc) >> 1);
    }
    if (wave == 1u) { /* PolyBLEP Pulse */
        int32_t s = (ph < pw_thr) ? 14000 : -14000;
        return s - ((va_blep(ph, inc) - va_blep(ph - pw_thr, inc)) >> 1);
    }
    if (wave == 2u) { /* Triangle */
        int32_t t = (int32_t)(ph >> 16);
        return (t < 32768 ? t : 65535 - t) - 16384;
    }
    /* Noise */
    *rng = *rng * 1664525u + 1013904223u;
    return (int32_t)(*rng >> 17) - 16384;
}

void va_init(va_state_t *va)
{
    memset(va, 0, sizeof(*va));
    va->max_voices = VA_MAX_VOICES;
    va->bend_q16   = 65536u;
    va->noise_rng  = 0x76543211u;
    va_preset(va, 0);
}

void va_bend(va_state_t *va, uint32_t ratio_q16)
{
    int i;
    va->bend_q16 = ratio_q16 ? ratio_q16 : 65536u;
    for (i = 0; i < VA_MAX_VOICES; i++) {
        if (va->v[i].active)
            va->v[i].tgt_inc = dsp_bend_inc(dsp_midi_inc(va->v[i].key), va->bend_q16);
    }
}

void va_note_on(va_state_t *va, int key, int vel)
{
    int i, slot = -1, steal = 0;
    int32_t min_e = 0x7FFFFFFF;
    va_voice_t *v;
    int cap = va->max_voices > VA_MAX_VOICES ? VA_MAX_VOICES : va->max_voices;
    uint32_t inc = dsp_bend_inc(dsp_midi_inc(key), va->bend_q16);

    if (vel <= 0) {
        va_note_off(va, key);
        return;
    }

    /* VA_MONO / VA_LEGATO: single voice v[0] with last-note priority stack */
    if (va->p.poly_mode == VA_MONO || va->p.poly_mode == VA_LEGATO) {
        int was_held = (va->mono_n > 0 && va->v[0].active == 1);
        /* Push key to top of last-note priority stack (removing any duplicate) */
        for (i = 0; i < (int)va->mono_n; i++) {
            if (va->mono_stack[i] == (uint8_t)key) {
                int j;
                for (j = i; j + 1 < (int)va->mono_n; j++)
                    va->mono_stack[j] = va->mono_stack[j + 1];
                va->mono_n--;
                break;
            }
        }
        if (va->mono_n >= 8) {
            for (i = 0; i < 7; i++) va->mono_stack[i] = va->mono_stack[i + 1];
            va->mono_n = 7;
        }
        va->mono_stack[va->mono_n++] = (uint8_t)key;

        v = &va->v[0];
        if (va->p.poly_mode == VA_LEGATO && was_held) {
            /* Legato: glide smoothly to new note WITHOUT retriggering envelopes or resetting phase */
            v->key     = (uint8_t)key;
            v->tgt_inc = inc;
            if (va->p.glide == 0) v->cur_inc = inc;
            va->last_inc = inc;
            return;
        }
        /* Mono retrigger (or first legato note): start v[0] cleanly, silence any spare poly voices */
        for (i = 1; i < VA_MAX_VOICES; i++)
            va->v[i].active = 0;
        memset(v, 0, sizeof(*v));
        v->key     = (uint8_t)key;
        v->vel     = (uint8_t)vel;
        v->active  = 1;
        v->tgt_inc = inc;
        v->cur_inc = (va->p.glide > 0 && va->last_inc > 0) ? va->last_inc : inc;
        v->pitch_env = 32767;
        v->lfo_fade  = (va->lfo_fade_time > 0u) ? 0 : 32767;
        va->last_inc = inc;
        for (i = 0; i < VA_SSAW_N; i++)
            v->ph[i] = (uint32_t)i * 0x33333333u;
        return;
    }

    for (i = 0; i < cap; i++) {
        if (!va->v[i].active && slot < 0)
            slot = i;
        if ((va->v[i].active == 3 || va->v[i].tail) && va->v[i].amp_env < min_e) {
            min_e = va->v[i].amp_env;
            steal = i;
        }
    }
    if (slot < 0)
        slot = steal;
    v = &va->v[slot];
    memset(v, 0, sizeof(*v));
    v->key     = (uint8_t)key;
    v->vel     = (uint8_t)vel;
    v->active  = 1;
    v->tgt_inc = inc;
    v->cur_inc = (va->p.glide > 0 && va->last_inc > 0) ? va->last_inc : inc;
    v->pitch_env = 32767;
    v->lfo_fade  = (va->lfo_fade_time > 0u) ? 0 : 32767;
    va->last_inc = inc;
    for (i = 0; i < VA_SSAW_N; i++)
        v->ph[i] = (uint32_t)i * 0x33333333u; /* phase spread prevents initial spike */
}

void va_note_off(va_state_t *va, int key)
{
    int i;
    if (va->p.poly_mode == VA_MONO || va->p.poly_mode == VA_LEGATO) {
        /* Remove key from last-note stack */
        for (i = 0; i < (int)va->mono_n; i++) {
            if (va->mono_stack[i] == (uint8_t)key) {
                int j;
                for (j = i; j + 1 < (int)va->mono_n; j++)
                    va->mono_stack[j] = va->mono_stack[j + 1];
                va->mono_n--;
                break;
            }
        }
        if (va->mono_n > 0) {
            /* Return smoothly to previous held note on stack (last-note priority) */
            uint8_t prev_k = va->mono_stack[va->mono_n - 1];
            uint32_t inc = dsp_bend_inc(dsp_midi_inc(prev_k), va->bend_q16);
            va->v[0].key     = prev_k;
            va->v[0].tgt_inc = inc;
            if (va->p.glide == 0) va->v[0].cur_inc = inc;
            if (va->p.poly_mode == VA_MONO) {
                va->v[0].amp_st = 0;
                va->v[0].flt_st = 0;
            }
            va->last_inc = inc;
            return;
        }
        /* Stack empty: sustain or release v[0] */
        if (va->v[0].active == 1) {
            if (va->sustain) {
                va->v[0].active = 2;
            } else {
                va->v[0].active = 3;
                va->v[0].amp_st = 3;
                va->v[0].flt_st = 3;
            }
        }
        return;
    }

    for (i = 0; i < VA_MAX_VOICES; i++) {
        if (va->v[i].active == 1 && va->v[i].key == (uint8_t)key) {
            if (va->sustain) {
                va->v[i].active = 2;
            } else {
                va->v[i].active = 3;
                va->v[i].amp_st = 3;
                va->v[i].flt_st = 3;
            }
        }
    }
}

void va_sustain(va_state_t *va, int val_0_127)
{
    int on = val_0_127 >= 64;
    int i;
    va->sustain = (uint8_t)on;
    if (!on) {
        for (i = 0; i < VA_MAX_VOICES; i++) {
            if (va->v[i].active == 2) {
                va->v[i].active = 3;
                va->v[i].amp_st = 3;
                va->v[i].flt_st = 3;
            }
        }
    }
}

void va_enter_patch_remain(va_state_t *va)
{
    int i;
    for (i = 0; i < VA_MAX_VOICES; i++) {
        if (va->v[i].active) {
            va->v[i].tail = 1;
            if (va->v[i].active == 1) {
                va->v[i].active = va->sustain ? 2u : 3u;
                if (va->v[i].active == 3) {
                    va->v[i].amp_st = 3;
                    va->v[i].flt_st = 3;
                }
            }
        }
    }
}

void va_shed(va_state_t *va)
{
    int i, pick = -1;
    int32_t min_e = 0x7FFFFFFF;
    for (i = 0; i < VA_MAX_VOICES; i++) {
        if ((va->v[i].active == 3 || va->v[i].tail) && va->v[i].amp_env < min_e) {
            min_e = va->v[i].amp_env;
            pick = i;
        }
    }
    if (pick >= 0)
        va->v[pick].active = 0;
}

void va_panic(va_state_t *va)
{
    memset(va->v, 0, sizeof(va->v));
    va->sustain = 0;
    va->mono_n = 0;
}

int va_active(const va_state_t *va)
{
    int i, n = 0;
    for (i = 0; i < VA_MAX_VOICES; i++)
        if (va->v[i].active)
            n++;
    return n;
}

void va_render_block(va_state_t *va, int32_t *outL, int32_t *outR, int32_t gain_q15)
{
    const va_params_t *p = &va->p;
    int i, s, o;
    int glide_sh = p->glide ? (2 + (p->glide >> 4)) : 0;
    int32_t lfo_val, lfo2_val, eff_lfo_d, morph_cut;
    int32_t drift_sc  = (int32_t)va->analog_drift;
    int32_t drv_amt   = (int32_t)(va->filt_drive > 100u ? 100u : va->filt_drive);
    int32_t ktrk_sc   = (int32_t)(va->key_track > 100u ? 100u : va->key_track);
    int32_t fenv_b    = (int32_t)va->filt_env_bip;
    int32_t penv_a    = (int32_t)va->pitch_env_amt;
    int32_t fade_step = (va->lfo_fade_time == 0u) ? 32767 : (12 + ((100 - (int32_t)va->lfo_fade_time) * 8));
    uint32_t pw_thr;

    if (gain_q15 <= 0)
        return;

    /* Block-rate LFO 1 (Sine / Triangle / S&H) & Independent LFO 2 (microKORG style) */
    {
        uint32_t prev_ph = va->lfo_ph;
        va->lfo_ph  += 600000u + (uint32_t)va->lfo_rate * 300000u;
        va->lfo2_ph += 1200000u + (uint32_t)va->lfo2_rate * 420000u;
        lfo2_val = dsp_sin_q15(va->lfo2_ph);
        if (va->lfo_wave == VA_LFO_SH) {
            if (va->lfo_ph < prev_ph || ((va->lfo_ph ^ prev_ph) & 0x80000000u)) {
                va->noise_rng = va->noise_rng * 1664525u + 1013904223u;
                va->lfo_sh_val = (int16_t)(((int32_t)(va->noise_rng >> 16)) - 32768);
            }
            lfo_val = (int32_t)va->lfo_sh_val;
        } else if (va->lfo_wave == VA_LFO_TRI) {
            int32_t t = (int32_t)(va->lfo_ph >> 16);
            lfo_val = ((t < 32768 ? t : 65535 - t) - 16384) * 2;
        } else {
            lfo_val = dsp_sin_q15(va->lfo_ph); /* -32768..+32767 */
        }
    }
    eff_lfo_d  = (int32_t)va->lfo_depth;
    if (eff_lfo_d > 100) eff_lfo_d = 100;
    morph_cut  = ((int32_t)va->morph_val * 35) >> 7; /* Mod Wheel opens filter smoothly up to +35 */
    {
        int32_t pw_mod = (int32_t)p->pw + (((lfo_val >> 9) * eff_lfo_d) >> 8);
        pw_thr = (uint32_t)dsp_clamp(pw_mod, 10, 90) * 42949672u;
    }
    /* Cap polyphony to 8 when Supersaw 5x + OSC 2 + OSC 3 are all running simultaneously */
    {
        int osc2_on = va->osc2.level > 0u;
        int osc3_on = va->osc3.level > 0u;
        int active_cap = (p->wave == VA_WAVE_SUPERSAW && osc2_on && osc3_on && VA_MAX_VOICES > 8) ? 8 : VA_MAX_VOICES;
        int32_t osc1_g = ((int32_t)(va->osc1_level > 100u ? 100u : va->osc1_level) * 128) / 100;
        int32_t osc2_g = ((int32_t)va->osc2.level * 128) / 100;
        int32_t osc3_g = ((int32_t)va->osc3.level * 128) / 100;

    for (i = 0; i < active_cap; i++) {
        va_voice_t *v = &va->v[i];
        int32_t cut, f_q14, vgain;
        uint32_t inc_arr[VA_SSAW_N];

        if (!v->active)
            continue;

        va_adsr_step(&v->amp_env, &v->amp_st, p->amp_a, p->amp_d, p->amp_s, p->amp_r);
        va_adsr_step(&v->flt_env, &v->flt_st, p->flt_a, p->flt_d, p->flt_s, p->flt_r);
        /* GAIA Pitch Envelope exponential decay (~90 ms punch) + LFO1 Fade-In ramp */
        if (v->pitch_env > 0) {
            int32_t pstep = (v->pitch_env >> 7) + 1;
            v->pitch_env = (v->pitch_env > pstep) ? (v->pitch_env - pstep) : 0;
        }
        if (v->lfo_fade < 32767) {
            v->lfo_fade += fade_step;
            if (v->lfo_fade > 32767) v->lfo_fade = 32767;
        }
        if (v->amp_st >= 4) {
            v->active = 0;
            continue;
        }

        /* Glide / Portamento */
        if (glide_sh && v->cur_inc != v->tgt_inc) {
            int32_t diff = (int32_t)(v->tgt_inc - v->cur_inc);
            int32_t step = diff >> glide_sh;
            if (step == 0) v->cur_inc = v->tgt_inc;
            else v->cur_inc = (uint32_t)((int32_t)v->cur_inc + step);
        } else {
            v->cur_inc = v->tgt_inc;
        }

        /* Evaluate 4-Slot Virtual Patch Matrix for this voice */
        int32_t vp_cut = 0, vp_pitch = 0, vp_o2semi = 0, vp_reso = 0, vp_pan = 0;
        {
            int vp;
            for (vp = 0; vp < VA_NVPATCH; vp++) {
                const va_vpatch_t *m = &va->vpatch[vp];
                int32_t sv = 0, mod;
                if (!m->src || !m->amt) continue;
                if (m->src == 1u) sv = lfo_val >> 7;                    /* -256..+255 */
                else if (m->src == 2u) sv = v->flt_env >> 7;            /* 0..255 */
                else if (m->src == 3u) sv = ((int32_t)v->vel - 64) << 1;/* -128..+126 */
                else if (m->src == 4u) sv = (int32_t)va->morph_val << 1;/* 0..254 */
                mod = (sv * (int32_t)m->amt) >> 8;
                if (m->dst == 0u) vp_cut += mod;
                else if (m->dst == 1u) vp_pitch += mod;
                else if (m->dst == 2u) vp_o2semi += (mod >> 2);
                else if (m->dst == 3u) vp_reso += mod;
                else if (m->dst == 5u) vp_pan += mod;
            }
        }
        /* Precompute detuned increments for JP-8000 Supersaw + OSC 2/3 + LFO1(Fade)/LFO2 + PitchEnv + Drift */
        uint32_t inc2 = 0, inc3 = 0;
        int32_t lfo_faded = (lfo_val * (v->lfo_fade >> 7)) >> 8;
        {
            uint32_t base_inc = v->cur_inc;
            int32_t pm_shift = ((((i * 5) & 7) - 4) * drift_sc * (int32_t)(base_inc >> 16)) >> 3;
            if (eff_lfo_d > 0)
                pm_shift += (((int32_t)(base_inc >> 12) * (lfo_faded >> 10)) * eff_lfo_d) >> 11;
            if (va->morph_val > 0u) /* Independent LFO 2 drives Mod Wheel vibrato! */
                pm_shift += (((int32_t)(base_inc >> 12) * (lfo2_val >> 10)) * (int32_t)va->morph_val) >> 11;
            if (va->poly_mod > 0)
                pm_shift += (((int32_t)(base_inc >> 11) * (v->flt_env >> 10)) * (int32_t)va->poly_mod) >> 10;
            if (penv_a != 0 && v->pitch_env > 0)
                pm_shift += (((int32_t)(base_inc >> 9) * (v->pitch_env >> 9)) * penv_a) >> 6;
            if (vp_pitch != 0)
                pm_shift += (int32_t)(base_inc >> 11) * vp_pitch;
            if ((int32_t)base_inc + pm_shift > 1000)
                base_inc = (uint32_t)((int32_t)base_inc + pm_shift);
            inc_arr[0] = base_inc;
            if (p->wave == VA_WAVE_SUPERSAW) {
                /* Enhanced JP-8000 / GAIA nonlinear Supersaw spread */
                int32_t d_eff = (int32_t)p->detune + (((int32_t)p->detune * (int32_t)p->detune) >> 6);
                int32_t base_shift = (int32_t)(base_inc >> 14);
                for (o = 1; o < VA_SSAW_N; o++) {
                    int32_t delta = base_shift * (int32_t)SSAW_DET[o] * d_eff;
                    inc_arr[o] = (uint32_t)((int32_t)base_inc + (delta >> 3));
                }
            }
            if (osc2_on) inc2 = va_osc_inc(base_inc, (int8_t)dsp_clamp((int)va->osc2.semi + vp_o2semi, -24, 24), va->osc2.detune, 1);
            if (osc3_on) inc3 = va_osc_inc(base_inc, va->osc3.semi, va->osc3.detune, -1);
        }

        /* Cutoff with Bipolar Filter Envelope + Editable Key Follow + LFO1(Fade) + Mod Wheel + Virtual Patch */
        {
            int32_t key_trk = (((int32_t)v->key - 60) * ktrk_sc) / 100;
            cut = (int32_t)p->cutoff + morph_cut + key_trk + vp_cut
                + ((fenv_b * (v->flt_env >> 8)) >> 7)
                + (((lfo_faded >> 10) * eff_lfo_d) >> 8);
        }
        cut = dsp_clamp(cut, 2, 100);
        f_q14 = 200 + (cut * cut * 13) / 10;
        if (f_q14 > 13500) f_q14 = 13500;
        /* Moog Ladder 4-pole gain g_q14 (capped <= 11200) & resonance feedback k_q10 (0..3850 -> self-osc!) */
        {
            int32_t res_eff = dsp_clamp((int)p->reso + vp_reso, 0, 100);
            int32_t lad_g = f_q14 > 11200 ? 11200 : f_q14;
            int32_t lad_k = res_eff * 39; /* 0..3900 in Q10 (3.81 max) */
            int32_t q_eff = 28000 - res_eff * 240;

        vgain = (((v->amp_env * (int32_t)v->vel) >> 7) * (gain_q15 >> 3)) >> 12;

        /* Oberheim-style per-voice stereo pan spread + Virtual Patch pan */
        {
            int32_t sp = ((int32_t)va->stereo_spread * 120) >> 8; /* 0..46 % pan offset */
            int32_t p_off = ((i & 1) ? -sp : sp) + (vp_pan >> 1);
            int32_t pan_l = dsp_clamp(128 + p_off, 24, 232);
            int32_t pan_r = dsp_clamp(128 - p_off, 24, 232);
            int32_t vg_l = (vgain * pan_l) >> 7;
            int32_t vg_r = (vgain * pan_r) >> 7;

            for (s = 0; s < (int)DSP_BLOCK; s++) {
                int32_t osc_l = 0, osc_r = 0, sub = 0, mono, hp, y;
                uint32_t prev_ph0 = v->ph[0];

                if (p->wave == VA_WAVE_SUPERSAW) {
                    for (o = 0; o < VA_SSAW_N; o++) {
                        int32_t saw;
                        v->ph[o] += inc_arr[o];
                        saw = (int32_t)(v->ph[o] >> 17) - 16384;
                        if (o == 0) {
                            osc_l += saw;
                            osc_r += saw;
                        } else if (o & 1) {
                            osc_l += (saw * 3) >> 2;
                            osc_r += saw >> 2;
                        } else {
                            osc_l += saw >> 2;
                            osc_r += (saw * 3) >> 2;
                        }
                    }
                    osc_l >>= 2;
                    osc_r >>= 2;
                } else {
                    v->ph[0] += inc_arr[0];
                    if (p->wave == VA_WAVE_DWGS) {
                        uint32_t idx = (v->ph[0] >> 27) & 31u;
                        uint32_t nxt = (idx + 1u) & 31u;
                        uint32_t frc = (v->ph[0] >> 19) & 255u;
                        const int8_t *wt = DWGS_LUT[va->dwgs_idx & 15u];
                        int32_t w0 = (int32_t)wt[idx] << 7;
                        int32_t w1 = (int32_t)wt[nxt] << 7;
                        osc_l = w0 + (((w1 - w0) * (int32_t)frc) >> 8);
                    } else if (p->wave == VA_WAVE_SINE) {
                        osc_l = dsp_sin_q15(v->ph[0]) >> 1;
                    } else if (p->wave == VA_WAVE_SAW) {
                        osc_l = (int32_t)(v->ph[0] >> 17) - 16384 + (va_blep(v->ph[0], inc_arr[0]) >> 1);
                    } else if (p->wave == VA_WAVE_PULSE) {
                        osc_l = ((v->ph[0] < pw_thr) ? 14000 : -14000) - ((va_blep(v->ph[0], inc_arr[0]) - va_blep(v->ph[0] - pw_thr, inc_arr[0])) >> 1);
                    } else if (p->wave == VA_WAVE_MORPH) {
                        /* Continuous Saw -> 50%-duty Pulse crossfade; `pw` doubles as the 0..100
                         * shape knob here (its own fixed 50% threshold, independent of pw_thr, so
                         * OSC2/OSC3's own Pulse width is unaffected by this OSC1-only control). */
                        int32_t saw_v = va_eval_wave(v->ph[0], inc_arr[0], 0u, 0u, &va->noise_rng);
                        int32_t pul_v = va_eval_wave(v->ph[0], inc_arr[0], 1u, 0x80000000u, &va->noise_rng);
                        osc_l = saw_v + (((pul_v - saw_v) * (int32_t)p->pw) / 100);
                    } else {
                        int32_t t = (int32_t)(v->ph[0] >> 16);
                        osc_l = (t < 32768 ? t : 65535 - t) - 16384;
                    }
                    osc_r = osc_l;
                }
                if (osc1_g != 128) {
                    osc_l = (osc_l * osc1_g) >> 7;
                    osc_r = (osc_r * osc1_g) >> 7;
                }

                if (p->sub_level > 0) {
                    v->ph_sub += inc_arr[0] >> 1;
                    sub = ((v->ph_sub & 0x80000000u) ? 12000 : -12000);
                    sub = (sub * (int32_t)p->sub_level) >> 7;
                    osc_l += sub;
                    osc_r += sub;
                }
                if (osc2_on) {
                    int32_t s2;
                    /* Hard Sync: master OSC 1 wrap resets slave OSC 2 phase */
                    if (va->osc_xmod == VA_XMOD_SYNC && v->ph[0] < prev_ph0)
                        v->ph2 = 0u;
                    else
                        v->ph2 += inc2;
                    s2 = (va_eval_wave(v->ph2, inc2, va->osc2.wave, pw_thr, &va->noise_rng) * osc2_g) >> 8;
                    if (va->osc_xmod == VA_XMOD_RING) {
                        /* Ring Modulation: OSC 1 * OSC 2 */
                        int32_t rm = (osc_l * s2) >> 13;
                        osc_l = (osc_l >> 1) + rm;
                        osc_r = (osc_r >> 1) + rm;
                    } else {
                        osc_l += s2;
                        osc_r += (s2 * 3) >> 2;
                    }
                }
                if (osc3_on) {
                    int32_t s3;
                    v->ph3 += inc3;
                    s3 = (va_eval_wave(v->ph3, inc3, va->osc3.wave, pw_thr, &va->noise_rng) * osc3_g) >> 8;
                    osc_l += (s3 * 3) >> 2;
                    osc_r += s3;
                }

                /* Pre-filter MS-20 / microKORG Analog Drive + Filter (Moog 24dB Ladder / SVF 12dB LP/BP/HP/PKG) */
                mono = (osc_l + osc_r) >> 2;
                if (drv_amt > 0) {
                    int32_t driven = (mono * (64 + drv_amt * 2)) >> 6;
                    mono = dsp_tanh_q15(driven);
                }
                if (p->filt_type == VA_FILT_LADDER) {
                    int32_t fb = dsp_tanh_q15((v->lad[3] * lad_k) >> 10);
                    int32_t x_in = dsp_sat16(mono - fb + (fb >> 2));
                    v->lad[0] += ((x_in      - v->lad[0]) * lad_g) >> 14;
                    v->lad[1] += ((v->lad[0] - v->lad[1]) * lad_g) >> 14;
                    v->lad[2] += ((v->lad[1] - v->lad[2]) * lad_g) >> 14;
                    v->lad[3] += ((v->lad[2] - v->lad[3]) * lad_g) >> 14;
                    y = dsp_sat16(v->lad[3] << 2);
                } else {
                    hp = mono - v->svf_lp - ((v->svf_bp * q_eff) >> 14);
                    v->svf_bp = dsp_sat16(v->svf_bp + ((hp * f_q14) >> 14));
                    v->svf_lp = dsp_sat16(v->svf_lp + ((v->svf_bp * f_q14) >> 14));
                    y = (p->filt_type == VA_FILT_LP)  ? dsp_sat16(v->svf_lp << 1) :
                        (p->filt_type == VA_FILT_BP)  ? dsp_sat16(v->svf_bp << 1) :
                        (p->filt_type == VA_FILT_PKG) ? dsp_sat16((mono << 1) + (v->svf_bp << 1)) :
                                                        dsp_sat16(hp << 1);
                }

                {
                    int32_t side = (osc_l - osc_r) >> 2;
                    int32_t yl = dsp_sat16(y + side);
                    int32_t yr = dsp_sat16(y - side);
                    outL[s] += (yl * vg_l) >> 12;
                    outR[s] += (yr * vg_r) >> 12;
                }
            }
        }
        }
    }
    }
}
