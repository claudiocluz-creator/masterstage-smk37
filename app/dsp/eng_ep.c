/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Physical Tine/Reed Electric Piano Engine (Rhodes / Wurlitzer / Clavinet). */
#include <string.h>
#include "dsp_math.h"
#include "eng_ep.h"

static const char *const EP_NAMES[EP_NPRESETS] = {
    "SUITCASE 73", "STAGE 73", "DYNO RHODES", "WURLI 200A",
    "BARK WURLI",  "CLAVINET D6", "PIANET T",  "BELL EP"
};

const char *ep_preset_name(int preset_idx)
{
    int idx = (preset_idx < 0 || preset_idx >= EP_NPRESETS) ? 0 : preset_idx;
    return EP_NAMES[idx];
}

void ep_preset(ep_state_t *ep, int preset_idx)
{
    static const ep_params_t P[EP_NPRESETS] = {
        /* tine, bark, decay, trem_d, trem_r, stereo, ratio, thump */
        { 46, 38, 74, 48, 42, 1,  7, 30 }, /* 0: Suitcase 73 (warm Rhodes + stereo autopan) */
        { 42, 46, 72,  0, 40, 1,  7, 36 }, /* 1: Stage 73 (classic dry Rhodes Mark I) */
        { 78, 32, 78, 28, 38, 1, 14, 24 }, /* 2: Dyno Rhodes (crystalline 80s bell tine) */
        { 58, 56, 56, 36, 54, 0,  3, 42 }, /* 3: Wurli 200A (reed bite + mono vibrato) */
        { 64, 82, 54, 24, 58, 0,  3, 48 }, /* 4: Bark Wurli (gritty overdrive reed) */
        { 86, 76, 26,  0, 45, 0,  5, 65 }, /* 5: Clavinet D6 (funky percussive pluck) */
        { 32, 22, 62, 18, 36, 1,  5, 22 }, /* 6: Pianet T (mellow 60s reed) */
        { 88, 20, 82, 32, 30, 1, 11, 18 }, /* 7: Bell EP (ballad hybrid tine bell) */
    };
    int idx = (preset_idx < 0 || preset_idx >= EP_NPRESETS) ? 0 : preset_idx;
    ep->p = P[idx];
    ep->morph_val = 0u;
}

void ep_init(ep_state_t *ep)
{
    memset(ep, 0, sizeof(*ep));
    ep->max_voices = EP_MAX_VOICES;
    ep->bend_q16   = 65536u;
    ep->noise_rng  = 0x2468ACE1u;
    ep_preset(ep, 0);
}

void ep_bend(ep_state_t *ep, uint32_t ratio_q16)
{
    int i;
    ep->bend_q16 = ratio_q16 ? ratio_q16 : 65536u;
    for (i = 0; i < EP_MAX_VOICES; i++) {
        if (ep->v[i].active) {
            uint32_t b = dsp_bend_inc(dsp_midi_inc(ep->v[i].key), ep->bend_q16);
            ep->v[i].inc_body = b;
            ep->v[i].inc_tine = b * (uint32_t)ep->p.tine_ratio;
        }
    }
}

void ep_note_on(ep_state_t *ep, int key, int vel)
{
    int i, slot = -1, oldest = 0;
    int32_t min_e = 0x7FFFFFFF;
    int cap = ep->max_voices > EP_MAX_VOICES ? EP_MAX_VOICES : ep->max_voices;
    ep_voice_t *v;
    uint32_t inc;

    if (vel <= 0) {
        ep_note_off(ep, key);
        return;
    }
    for (i = 0; i < cap; i++) {
        if (ep->v[i].active && !ep->v[i].tail && ep->v[i].key == (uint8_t)key) {
            slot = i;
            break;
        }
        if (!ep->v[i].active && slot < 0)
            slot = i;
        if (ep->v[i].env_body < min_e) {
            min_e = ep->v[i].env_body;
            oldest = i;
        }
    }
    if (slot < 0)
        slot = oldest;

    v = &ep->v[slot];
    inc = dsp_bend_inc(dsp_midi_inc(key), ep->bend_q16);
    v->key       = (uint8_t)key;
    v->vel       = (uint8_t)vel;
    v->active    = 1;
    v->tail      = 0;
    v->ph_body   = 0u;
    v->ph_tine   = 0u;
    v->inc_body  = inc;
    v->inc_tine  = inc * (uint32_t)(ep->p.tine_ratio ? ep->p.tine_ratio : 7u);
    v->env_body  = 32767;
    v->env_tine  = 32767;
    v->env_thump = (int32_t)ep->p.thump * 280;
}

void ep_note_off(ep_state_t *ep, int key)
{
    int i;
    for (i = 0; i < EP_MAX_VOICES; i++) {
        if (ep->v[i].active == 1 && ep->v[i].key == (uint8_t)key)
            ep->v[i].active = ep->sustain ? 2u : 3u;
    }
}

void ep_sustain(ep_state_t *ep, int val_0_127)
{
    int on = val_0_127 >= 64;
    int i;
    ep->sustain = (uint8_t)on;
    if (!on) {
        for (i = 0; i < EP_MAX_VOICES; i++) {
            if (ep->v[i].active == 2)
                ep->v[i].active = 3;
        }
    }
}

void ep_enter_patch_remain(ep_state_t *ep)
{
    int i;
    for (i = 0; i < EP_MAX_VOICES; i++) {
        if (ep->v[i].active) {
            ep->v[i].tail = 1;
            if (ep->v[i].active == 1)
                ep->v[i].active = ep->sustain ? 2u : 3u;
        }
    }
}

void ep_shed(ep_state_t *ep)
{
    int i, pick = -1;
    int32_t min_e = 0x7FFFFFFF;
    for (i = 0; i < EP_MAX_VOICES; i++) {
        if ((ep->v[i].active == 3 || ep->v[i].tail) && ep->v[i].env_body < min_e) {
            min_e = ep->v[i].env_body;
            pick = i;
        }
    }
    if (pick >= 0) {
        ep->v[pick].active = 0;
        ep->v[pick].env_body = 0;
    }
}

void ep_panic(ep_state_t *ep)
{
    memset(ep->v, 0, sizeof(ep->v));
    ep->sustain = 0;
}

int ep_active(const ep_state_t *ep)
{
    int i, n = 0;
    for (i = 0; i < EP_MAX_VOICES; i++)
        if (ep->v[i].active)
            n++;
    return n;
}

void ep_render_block(ep_state_t *ep, int32_t *outL, int32_t *outR, int32_t gain_q15)
{
    int32_t mono[DSP_BLOCK];
    int i, s;
    int32_t dec_base, tine_lvl, bark_amt, trem_d, trem_lfo, gl, gr;

    if (gain_q15 <= 0)
        return;

    /* Block-rate decay factors (Q15 per 32-sample block at 1378 blk/s) */
    dec_base = 32550 + (((int32_t)ep->p.decay * 208) / 100); /* ~0.2s .. ~4.5s */
    tine_lvl = (int32_t)ep->p.tine;
    bark_amt = (int32_t)ep->p.bark + ((int32_t)ep->morph_val >> 2);
    if (bark_amt > 100) bark_amt = 100;

    memset(mono, 0, sizeof(mono));

    for (i = 0; i < EP_MAX_VOICES; i++) {
        ep_voice_t *v = &ep->v[i];
        int32_t vel_q8, k_dec, body_g, tine_g, bark_g;
        if (!v->active)
            continue;
        if (v->env_body < 24) {
            v->active = 0;
            continue;
        }
        /* Higher keys decay naturally faster like physical tines */
        k_dec = dec_base - (((int32_t)v->key - 48) > 0 ? ((int32_t)v->key - 48) * 2 : 0);
        if (k_dec < 31800) k_dec = 31800;
        if (v->active == 3) k_dec = 30400; /* crisp damper release (~20 ms) */

        vel_q8 = 48 + (((int32_t)v->vel * 208) >> 7); /* dynamic velocity curve */
        body_g = (v->env_body * vel_q8) >> 8;
        tine_g = (((v->env_tine * tine_lvl) >> 7) * ((int32_t)v->vel * (int32_t)v->vel >> 7)) >> 7;
        bark_g = ((bark_amt * (int32_t)v->vel) >> 7); /* bark blooms on harder velocity */

        for (s = 0; s < (int)DSP_BLOCK; s++) {
            int32_t b, t, x;
            v->ph_body += v->inc_body;
            v->ph_tine += v->inc_tine;
            /* Fundamental tonebar + warm 2nd harmonic body */
            b = dsp_sin_q15(v->ph_body);
            b += (dsp_sin_q15(v->ph_body << 1) * (16 + (bark_g >> 1))) >> 8;
            /* Bell / tine overtone */
            t = (dsp_sin_q15(v->ph_tine) * tine_g) >> 15;
            x = ((b * body_g) >> 15) + t;
            /* Velocity-driven asymmetric reed/tine bark */
            if (bark_g > 8) {
                int32_t drv = 256 + (bark_g * 5);
                int32_t sat = dsp_tanh_q15((x * drv) >> 8);
                x = x + (((sat - x) * bark_g) >> 7);
            }
            /* Short mechanical hammer thump */
            if (v->env_thump > 64) {
                ep->noise_rng = ep->noise_rng * 1664525u + 1013904223u;
                x += (((int32_t)(ep->noise_rng >> 18) - 8192) * v->env_thump) >> 16;
                v->env_thump = (v->env_thump * 26000) >> 15;
            }
            mono[s] += x >> 2;
        }
        v->env_body = (v->env_body * k_dec) >> 15;
        v->env_tine = (v->env_tine * 31400) >> 15; /* crisp ~80 ms bell ping */
    }

    /* Built-in Stereo Suitcase Autopan / Mono Wurli Tremolo */
    ep->trem_ph += 3000000u + (uint32_t)ep->p.trem_rate * 220000u; /* ~1..8 Hz */
    trem_lfo = dsp_sin_q15(ep->trem_ph);
    trem_d = (int32_t)ep->p.trem_depth + ((int32_t)ep->morph_val >> 1);
    if (trem_d > 100) trem_d = 100;
    if (trem_d > 0) {
        int32_t mod = (trem_lfo * trem_d) >> 8; /* +/- ~12800 */
        if (ep->p.stereo_pan) {
            gl = 28672 + (mod >> 1);
            gr = 28672 - (mod >> 1);
        } else {
            gl = 28672 - ((12800 - mod) >> 1);
            gr = gl;
        }
    } else {
        gl = gr = 32767;
    }

    for (s = 0; s < (int)DSP_BLOCK; s++) {
        int32_t x = dsp_sat16(mono[s]);
        int32_t l = (x * gl) >> 15;
        int32_t r = (x * gr) >> 15;
        outL[s] += (l * (gain_q15 >> 3)) >> 9;
        outR[s] += (r * (gain_q15 >> 3)) >> 9;
    }
}
