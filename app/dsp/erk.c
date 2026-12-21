/* SPDX-License-Identifier: MPL-2.0
 * Erik37: Copyright (C) 2026 M. Geisler (genkigenki/makkuro) */
/* The piano engine. A voice: one or two sample streams (velocity layers, crossfaded during the attack, then the
 * dominant one), each block ADPCM decoded and 4-point (cubic Hermite) interpolated; a one-pole brightness filter
 * (velocity, tone, una corda, darkening with time); a block-rate envelope (the key's two-slope decay, the
 * two-stage damper release, half pedal); constant-power pan by key and width. The bus: a tone EQ (two one-pole
 * shelves), sympathetic resonance (12 string-tuned combs, pedal down) and an 8-line FDN reverb (chamber, hall,
 * church), both at half rate (22.05 kHz), the metronome's tick. Release noise: one-shot voices from the bank. The
 * pad layer (off unless its level is up): two slightly detuned wave oscillators a note, a block-rate envelope, a low
 * pass on its bus, into the room.
 * The per-sample loops are 32-bit only; 64-bit products live in noinline helpers (felucca-bsp docs/CPU.md: a
 * 32x32->64 multiply beside a load can leave a register off on the AC79). */
#include <string.h>
#include "erk.h"
#include "erk_codec.h"
#include "erk_pad.h"

#define REL1 83                 /* damper first stage, blocks (~60 ms; tools/build_bank.py REL1_BLOCKS) */
#define DARK_FROM 345           /* filter darkening starts after ~0.25 s (the attack is in the data) */
#define ENV_MIN (1u << 16)      /* -84 dB: a held note ends */
#define ENV_MIN_LET (1u << 19)  /* -66 dB: a let-go one (the undamped treble's aftersound frees its slot) */
#define FADE_M 834000000u       /* -2.2 dB a block: ~25 ms to silence (re-struck / stolen) */
#define MIXSH 12                /* voice out: int16 * Q15 >> 12 -> mix scale 2^18 */
#define XF_AT 300               /* two layers: from ~0.22 s the voice hands over to the dominant one ... */
#define XF_LEN 128              /* ... over ~90 ms (two looped layers would interfere, and it halves the cost) */
#define XF_LEN_PIANO 620        /* piano's additive crystal layer fades out over ~450 ms instead (finishes
                                 * ~0.67 s in) -- the brief, sharp attack-only burst was dropping to the
                                 * bare body layer abruptly; a slower fade reads as a natural decay instead */
#define HY_A 250                /* hybrid: the sampled attack hands over to the partials from ~0.18 s ... */
#define HY_MID 345              /* ... (the partials were measured at 0.25 s: their decay runs from here) ... */
#define HY_B 415                /* ... to ~0.30 s (equal power) */
#define SUS_ON 11500            /* the pedal holds above this (Q15, ~0.35) ... */
#define SUS_OFF 8200            /* ... and lets go below (~0.25) */

enum { V_FREE, V_ON, V_SUST, V_REL, V_RING, V_FADE, V_NOISE };
#define F_NODAMP ERK_NODAMP
#define F_SOST 2

typedef struct {
    erk_dec d;
    const uint8_t *base;
    uint32_t pos, lend, loop, loop_len;
    int16_t h1, h2;
    int32_t xm1, x0, x1, x2;
    uint32_t frac;
    int32_t w, wt;              /* Q15 weight (layer crossfade x the sample's gain): now, the block's target */
    uint32_t inc;               /* per-stream step (supports mixed sample rates per velocity layer!) */
    int32_t lpy;                 /* Layer 2's own 1-pole lowpass state (erk_set_layer2); untouched, tracks
                                   * the signal exactly at the default coefficient -- no cost, no change */
    int done;
} stream;

typedef struct {
    stream st[2];
    int nst;
    uint32_t inc;
    int32_t y, a, a_floor;      /* filter state; coefficient Q22 (Q14 << 8) */
    int32_t y2, a2;             /* 2nd stage, in series: the user-controllable velocity cutoff (erk_set_cutoff_vel) */
    uint32_t dark;
    uint32_t env, m, m2, mr1, mr2;
    uint32_t blocks, rblocks, knee;
    int32_t amp;                /* Q15 */
    int32_t gl, gr;             /* Q30 */
    int32_t pl, pr;
    int32_t w0s, w1s, wend;     /* layer handover: start weights, the kept layer's final weight */
    uint32_t senv;              /* hybrid: the sampled attack's decay (the voice envelope is the damper only) */
    uint32_t att_env, att_step; /* Multi-Zone Sampler custom attack ramp (Q15: 0..32767) */
    uint8_t key, state, flags, rel, keep;
    uint8_t choke, ms_flags;    /* MSB1 choke group (1..15) and MS_KEY_* flags */
#if ERK_MODAL
    erkm_voice mv;
#endif
} voice;

static const erk_bank *bk;
static const ms_bank *mbk;
static int32_t smp_att_ms, smp_rel_ms;
static uint8_t cf_on;
static int32_t cf_floor_a, cf_top_a;   /* erk_set_cutoff_vel: floor_pct/top_pct converted to the a2 scale once */
static int32_t cf_body_floor_a, cf_body_top_a;   /* ... and the same two, through BODY's own cutoff curve --
                                                    * an experiment: the struck note's velocity also drives
                                                    * BODY's shared bus cutoff while cf_on is set */
static erk_cfg cfg;
static voice vc[ERK_NV];
static int sus, soft, sost;
static int32_t sus_lvl, soft_lvl;   /* Q15 */
static int32_t send, send_t;        /* resonance send, Q15 */
static uint32_t m_half;             /* half pedal: extra decay a block of the notes it holds */
static int32_t layer2_cut_a = 32768;   /* erk_set_layer2: Layer 1's own lowpass, Q15 (32768 = open, exact bypass) */
static int32_t layer2_rel_blocks = 0;  /* erk_set_layer2: 0 = bank native (XF_LEN_PIANO / XF_LEN) */
erk_stats erk_st;
volatile uint16_t erk_key_lvl[ERK_KEYS];
volatile uint32_t erk_sost_keys[3];
volatile int32_t erk_sus_q15, erk_soft_q15;

/* the settings (the main loop writes, the render reads; a reverb change is applied at a block's start) */
static struct {
    int32_t bscale;             /* brightness: the velocity filter's coefficient x this, Q12 */
    int32_t g_lo, g_hi;         /* shelf gains - 1, Q12 */
    int32_t res_scale;          /* Q15 */
    int32_t detune;             /* cents x 10, spread over the keys */
    int32_t una;                /* Q15 una corda depth */
    int32_t width;              /* Q15 */
    int32_t rev_type, rev_size, rev_mix;
    volatile int32_t rev_dirty;
    int32_t res_level, rel_level, master;
} st = {4096, 0, 0, 32767, 0, 16384, 26000, ERK_REV_HALL, 16384, 9000, 1, 1300, 9000, 16000};

static const uint8_t silent_blk[ERK_BLKB] = {0, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88,
                                             0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88};

static inline int32_t sat16(int32_t v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }
static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
/* p >> 15 and p >> 14 rounded toward zero: in the feedback loops (the strings, the room) a decaying state then
 * reaches 0 (rounded down, it settled on a negative value and stayed: a constant offset at the output) */
static inline int32_t tz15(int32_t p) { return (p + ((p >> 31) & 32767)) >> 15; }
static inline int32_t tz14(int32_t p) { return (p + ((p >> 31) & 16383)) >> 14; }
/* the 64-bit products, out of line */
static __attribute__((noinline)) uint32_t mulq30(uint32_t a, uint32_t b) { return (uint32_t)(((uint64_t)a * b) >> 30); }
static __attribute__((noinline)) int32_t muls(int32_t a, int32_t b, int sh) { return (int32_t)(((int64_t)a * b) >> sh); }

/* 2^x for the setters (control rate, the single-precision FPU): x in -30..30 */
static float exp2_f(float x)
{
    int i = (int)(x < 0 ? x - 1.0f : x);
    float f = x - (float)i, r = 1.0f;
    float p = 1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013334f))));
    if (i > 0)
        while (i--)
            r *= 2.0f;
    else
        while (i++)
            r *= 0.5f;
    return p * r;
}

/* sin(pi/2 x) for x 0..1 in Q15, a 17-point table interpolated */
static int32_t sinq(int32_t x_q15)
{
    static const int16_t T[17] = {0, 3212, 6393, 9512, 12540, 15447, 18205, 20788, 23170, 25330, 27246,
                                  28899, 30274, 31357, 32138, 32610, 32767};
    int32_t x = clampi(x_q15, 0, 32767) * 16, i = x >> 15;
    if (i >= 16)
        return T[16];
    return T[i] + (((T[i + 1] - T[i]) * (x & 32767)) >> 15);
}

/* ---------------------------------------------------------------- streams */

static inline __attribute__((always_inline)) int dec_one(stream *s)
{
    int v = erk_dec_next(&s->d);
    if (++s->pos == s->lend) {
        if (s->loop_len) {
            erk_dec_start(&s->d, s->base + (s->loop / ERK_BLK) * ERK_BLKB, s->h1, s->h2);
            s->pos = s->loop;
        } else {
            erk_dec_start(&s->d, silent_blk, 0, 0);    /* the rest of the block decodes to 0 */
            s->lend = 0xffffffffu;
            s->done = 1;
        }
    }
    return v;
}

static void stream_start(stream *s, const erk_smp *m, int32_t w)
{
    const uint8_t *dbase = mbk ? mbk->data : bk->data;
    s->base = dbase + m->off;
    s->loop = m->loop;
    s->loop_len = m->loop_len;
    s->lend = m->loop_len ? m->loop + m->loop_len : m->len;
    s->h1 = m->h1;
    s->h2 = m->h2;
    s->pos = 0;
    s->done = 0;
    erk_dec_start(&s->d, s->base, 0, 0);
    s->xm1 = 0;
    s->x0 = dec_one(s);
    s->x1 = dec_one(s);
    s->x2 = dec_one(s);
    s->frac = 0;
    s->w = s->wt = w;
    s->lpy = 0;
}

/* one ADPCM sample: the prediction, the nibble q (-8..7) at the block's shift, clamped */
#define DEC1(q)                                                                                          do {                                                                                                     int32_t v_ = ((c1 * s1 + c2 * s2 + 32) >> 6) + (q) * (1 << sh);                                      v_ = v_ < -32768 ? -32768 : v_ > 32767 ? 32767 : v_;                                                 s2 = s1;                                                                                             s1 = v_;                                                                                             *out++ = v_;                                                                                     } while (0)

/* a block's source samples: n decoded into out (the decoder's state in registers; erk_codec.h by hand). In runs: up
 * to the ADPCM block's end, the loop's end or n, whichever comes first, so that the per-sample loop has no checks
 * (the block header and the loop's end are taken between the runs: about two runs a call); within a run a byte at a
 * time, its two nibbles (low first), an odd sample at either end alone. Bit for bit 1.1's decoder */
static __attribute__((noinline)) void stream_decode(stream *s, int32_t *out, int n)
{
    const uint8_t *cur = s->d.cur, *next = s->d.next;
    int32_t nib = s->d.nib, sh = s->d.sh, c1 = s->d.c1, c2 = s->d.c2, s1 = s->d.s1, s2 = s->d.s2;
    uint32_t pos = s->pos, lend = s->lend;
    while (n > 0) {
        int32_t m, e;
        if (nib == ERK_BLK) {                         /* the next block's header */
            int h = next[0];
            sh = h & 15;
            c1 = erk_filt[h >> 4][0];
            c2 = erk_filt[h >> 4][1];
            cur = next + 1;
            next += ERK_BLKB;
            nib = 0;
        }
        m = ERK_BLK - nib;
        m = m < n ? m : n;
        m = (uint32_t)m < lend - pos ? m : (int32_t)(lend - pos);   /* (pos < lend here) */
        n -= m;
        pos += (uint32_t)m;
        e = nib + m;
        {
            const uint8_t *bp = cur + (nib >> 1);
            if (nib & 1) {
                DEC1(((*bp++ >> 4) ^ 8) - 8);
                nib++;
            }
            for (; nib + 1 < e; nib += 2) {           /* two samples an iteration */
                int32_t b = *bp++;
                DEC1(((b & 15) ^ 8) - 8);
                DEC1(((b >> 4) ^ 8) - 8);
            }
            if (nib < e) {
                DEC1(((*bp & 15) ^ 8) - 8);
                nib++;
            }
        }
        if (pos == lend) {                            /* the loop's end (or the sample's) */
            if (s->loop_len) {
                next = s->base + (s->loop / ERK_BLK) * ERK_BLKB;
                s1 = s->h1;
                s2 = s->h2;
                pos = s->loop;
            } else {
                next = silent_blk;                    /* the rest decodes to 0 */
                s1 = s2 = 0;
                lend = 0xffffffffu;
                s->done = 1;
            }
            nib = ERK_BLK;
        }
    }
    s->d.cur = cur;
    s->d.next = next;
    s->d.nib = nib;
    s->d.sh = sh;
    s->d.c1 = c1;
    s->d.c2 = c2;
    s->d.s1 = s1;
    s->d.s2 = s2;
    s->pos = pos;
    s->lend = lend;
}

/* one block of a stream into buf: set (add = 0) or accumulate, weighted. inc < 1: at most one source sample an
 * output sample, so a block needs at most 32: decoded first, then interpolated (4-point cubic Hermite) */
static __attribute__((noinline)) void stream_run(stream *s, uint32_t inc, int32_t *buf, int add, int32_t lp_a)
{
    int32_t a[4 + ERK_BLOCK];
    uint32_t f0 = s->frac, f;
    int i, n = (int)((f0 + inc * ERK_BLOCK) >> 16);
    int32_t w = s->w << 8, dw = ((s->wt - s->w) << 8) / ERK_BLOCK;
    a[0] = s->xm1;
    a[1] = s->x0;
    a[2] = s->x1;
    a[3] = s->x2;
    stream_decode(s, a + 4, n);
    f = f0;
    for (i = 0; i < ERK_BLOCK; i++) {
        const int32_t *x;
        int32_t t, c1, c2, c3, y;
        f += inc;
        x = a + (f >> 16);
        t = (int32_t)((f & 0xFFFFu) >> 4);            /* Q12 */
        c1 = (x[2] - x[0]) >> 1;
        c2 = x[0] - ((5 * x[1]) >> 1) + 2 * x[2] - (x[3] >> 1);
        c3 = ((x[3] - x[0]) >> 1) + ((3 * (x[1] - x[2])) >> 1);
        y = ((((((c3 * t) >> 12) + c2) * t >> 12) + c1) * t >> 12) + x[1];
        s->lpy += (lp_a * (y - s->lpy)) >> 15;   /* lp_a = 32768: exact bypass, tracks y, no change */
        y = (s->lpy * (w >> 8)) >> 15;
        w += dw;
        buf[i] = add ? buf[i] + y : y;
    }
    s->xm1 = a[n];
    s->x0 = a[n + 1];
    s->x1 = a[n + 2];
    s->x2 = a[n + 3];
    s->frac = f & 0xFFFFu;
    s->w = s->wt;
}

/* filter, gain ramp, pan, accumulate */
static __attribute__((noinline)) void voice_out(voice *v, const int32_t *buf, int32_t *L, int32_t *R,
                                               int32_t dgl, int32_t dgr)
{
    int i;
    int32_t y = v->y, a = v->a >> 8, gl = v->gl, gr = v->gr;
    int32_t y2 = v->y2, a2 = v->a2 >> 8;
    for (i = 0; i < ERK_BLOCK; i++) {
        int32_t x = sat16(buf[i]);
        y += (a * (x - y)) >> 14;
        y2 += (a2 * (y - y2)) >> 14;      /* 2nd stage, in series: off (a2=16384) tracks y exactly, no cost */
        gl += dgl;
        gr += dgr;
        L[i] += (y2 * (gl >> 15)) >> MIXSH;
        R[i] += (y2 * (gr >> 15)) >> MIXSH;
    }
    v->y = y;
    v->y2 = y2;
    v->gl = gl;
    v->gr = gr;
}

/* ---------------------------------------------------------------- voices */

static uint32_t isqrt(uint32_t x)
{
    uint32_t r = 0, b = 1u << 30;
    while (b > x)
        b >>= 2;
    while (b) {
        if (x >= r + b) {
            x -= r + b;
            r = (r >> 1) + b;
        } else
            r >>= 1;
        b >>= 2;
    }
    return r;
}

static int32_t gain_of(const voice *v) { return (int32_t)(((v->env >> 15) * (uint32_t)v->amp) >> 15); }   /* Q15 */

static voice *alloc(int lo, int hi)
{
    int i;
    for (i = lo; i < hi; i++)
        if (vc[i].state == V_FREE)
            return &vc[i];
    return 0;
}

/* constant-power pan of key k (0..87) at the width */
static void pan_of(int k, int32_t *pl, int32_t *pr)
{
    int32_t p = 16384 + (((st.width * 13107) >> 15) * (k * 2 - 87)) / 87;   /* 0.5 +- 0.4 x width */
    *pr = sinq(p);
    *pl = sinq(32767 - p);
}

static void noise(int key, uint32_t lvl)
{
    const erk_smp *m;
    voice *v = alloc(ERK_VOICES + ERK_DYING, ERK_NV);
    if (!bk || !bk->hdr->nrel || lvl < 64 || !v)      /* all busy or MSB1 bank: drop it */
        return;
    m = &bk->rel[bk->key[key].rel < bk->hdr->nrel ? bk->key[key].rel : 0];
    memset(v, 0, sizeof *v);
    v->state = V_NOISE;
    v->key = (uint8_t)key;
    v->inc = (uint32_t)(((uint32_t)m->rate << 15) / ERK_FS * 2u);
    v->nst = 1;
    stream_start(&v->st[0], m, clampi((32767 * (int32_t)m->gain) >> 12, 0, 32767));
    v->env = 1u << 30;
    v->m = v->m2 = 1u << 30;
    v->knee = 0xffffffffu;
    v->amp = (int32_t)lvl;
    v->a = v->a_floor = v->a2 = 16384 << 8;
    v->dark = 65535;
    pan_of(key, &v->pl, &v->pr);
    v->gl = gain_of(v) * v->pl;
    v->gr = gain_of(v) * v->pr;
}

static void release(voice *v)
{
    uint32_t g;
    /* Master Stage: all keys (including top treble) damp normally on note-off */
    (void)F_NODAMP;
    v->state = V_REL;
    v->m = v->mr1;
    v->rblocks = 0;
    /* damper noise: louder for loud, still-ringing notes */
#ifndef PLAT_HOST
    (void)g;
#else
    g = (uint32_t)gain_of(v);                         /* Q15 */
    g = ((uint32_t)st.rel_level * (9830u + ((22937u * isqrt(g << 15)) >> 15))) >> 15;
    g = (g * isqrt((uint32_t)v->amp << 15)) >> 15;
    noise(v->key, g);
#endif
}

static int key_sost(int k) { return (int)(erk_sost_keys[k >> 5] >> (k & 31) & 1u); }
static void pad_on(int key, int vel);
static void pad_off(int key, int hold);
static void pad_let_go(int all);
static void pad_reset(void);
static void wood_excite(int key, int vel);
static void wood_reset(void);
static void body2_on(int key, int vel);
static void body2_off(int key, int hold);
static void body2_let_go(int all);
static void body2_reset(void);
static void body2_panic(void);
static void comp_reset(void);

void erk_note_on(int key, int vel)
{
    const erk_key *k;
    const erk_vel *e;
    const erk_smp *s0, *s1;
    voice *v;
    int i, n = 0, nl;
    int32_t g, a;
    int raw_midi = key;
    uint8_t choke = 0u, mflags = 0u;
    if (vel <= 0 || (!mbk && !bk))
        return;
    if (vel > 127)
        vel = 127;
    if (mbk) {
        k = ms_bank_key(mbk, raw_midi, &choke, &mflags);
        if (!k)
            return;
        if (mbk->kind == MS_KIND_PIANO && raw_midi >= ERK_KEY0 && raw_midi < ERK_KEY0 + ERK_KEYS) {
            pad_on(raw_midi - ERK_KEY0, vel);
            wood_excite(raw_midi - ERK_KEY0, vel);
            body2_on(raw_midi - ERK_KEY0, vel);
        }
        e = &mbk->vel[vel];
        nl = (int)mbk->nlayers;
        key = raw_midi;
    } else {
        key -= ERK_KEY0;
        if (key < 0 || key >= ERK_KEYS)
            return;
        pad_on(key, vel);
        wood_excite(key, vel);
        body2_on(key, vel);
        if (soft)                                         /* una corda: the hammer meets fewer strings */
            vel = 1 + (vel * (32767 - ((st.una * 6553) >> 15))) / 32768;
        k = &bk->key[key];
        e = &bk->vel[vel];
        nl = bk->hdr->nlayers;
    }
    for (i = 0; i < ERK_VOICES + ERK_DYING; i++) {
        voice *o = &vc[i];
        if (o->state == V_FREE)
            continue;
        if ((o->key == key || (choke && o->choke == choke)) && o->state != V_FADE) {
            o->state = V_FADE;
            o->m = FADE_M;
        }
        if (o->state != V_FADE)
            n++;
    }
    if (n >= ERK_VOICES) {                            /* steal: the quietest, released ones first */
        voice *q = 0;
        int32_t qg = 0x7fffffff;
        for (i = 0; i < ERK_VOICES + ERK_DYING; i++) {
            voice *o = &vc[i];
            int32_t gg;
            if (o->state == V_FREE || o->state == V_FADE)
                continue;
            gg = gain_of(o) >> (o->state == V_ON ? 0 : 2);
            if (gg < qg) {
                qg = gg;
                q = o;
            }
        }
        if (q) {
            q->state = V_FADE;
            q->m = FADE_M;
        }
    }
    v = alloc(0, ERK_VOICES + ERK_DYING);
    if (!v) {                                         /* every slot fading: cut the quietest */
        v = &vc[0];
        for (i = 1; i < ERK_VOICES + ERK_DYING; i++)
            if (gain_of(&vc[i]) < gain_of(v))
                v = &vc[i];
    }
    memset(v, 0, sizeof *v);
    v->key = (uint8_t)key;
    v->flags = (uint8_t)(k->flags | ((!mbk && key_sost(key)) ? F_SOST : 0));
    v->choke = choke;
    v->ms_flags = mflags;
    v->rel = k->rel;
    v->inc = k->inc;
    if (st.detune && !(mflags & MS_KEY_FIXED_PITCH)) { /* vintage: the unisons a little apart, by key */
        int32_t c = (int32_t)(((uint32_t)key * 2654435761u) >> 24) - 128;   /* -128..127 */
        v->inc = (uint32_t)((int32_t)v->inc + ((((int32_t)v->inc >> 4) * c * st.detune) >> 17));   /* +-detune/10 cents */
    }
    s0 = mbk ? &mbk->smp[k->zone * nl + e->l0] : &bk->smp[k->zone * nl + e->l0];
    s1 = mbk ? &mbk->smp[k->zone * nl + e->l1] : &bk->smp[k->zone * nl + e->l1];
    {   /* the CPU: at most ERK_XF_MAX notes crossfade two layers at once; the next ones take the nearer layer */
        int x = 0;
        for (i = 0; i < ERK_VOICES + ERK_DYING; i++)
            x += vc[i].state != V_FREE && vc[i].nst == 2;
        if (e->w && e->l1 != e->l0 && x >= ERK_XF_MAX) {
            if (e->w >= 16384)
                s0 = s1;
            s1 = s0;
        }
    }
    {
        const erk_smp *sbase = mbk ? &mbk->smp[k->zone * nl] : &bk->smp[k->zone * nl];
        uint32_t inc0 = (s0->rate && sbase->rate && s0->rate != sbase->rate)
            ? (uint32_t)(((float)v->inc * (float)s0->rate) / (float)sbase->rate) : v->inc;
        if (inc0 > 0xFFFFu) inc0 = 0xFFFFu;
        if (e->w && e->l1 != e->l0 && s0 != s1) {
            uint32_t inc1 = (s1->rate && sbase->rate && s1->rate != sbase->rate)
                ? (uint32_t)(((float)v->inc * (float)s1->rate) / (float)sbase->rate) : v->inc;
            if (inc1 > 0xFFFFu) inc1 = 0xFFFFu;
            v->nst = 2;
            if (mbk && mbk->kind == MS_KIND_PIANO) {
                /* Master Stage: additive hybrid layering, piano only -- Layer 0 (cheap low-rate
                 * body) always plays at full weight; Layer 1 (crisp high-rate) sums on top, scaled
                 * only by velocity (e->w), instead of crossfading weight away from Layer 0. The
                 * loop-entry handover below always settles back onto Layer 0 alone (v->keep = 0),
                 * so only one sample ever loops -- Layer 1 is an attack-only addition. */
                stream_start(&v->st[0], s0, (int32_t)s0->gain << 3);
                stream_start(&v->st[1], s1, (e->w * (int32_t)s1->gain) >> 12);
                v->keep = 0;
                v->wend = clampi((int32_t)s0->gain << 3, 0, 32767);
            } else {
                stream_start(&v->st[0], s0, ((32767 - e->w) * (int32_t)s0->gain) >> 12);
                stream_start(&v->st[1], s1, (e->w * (int32_t)s1->gain) >> 12);
                v->keep = e->w >= 16384;
                v->wend = clampi((int32_t)(v->keep ? s1->gain : s0->gain) << 3, 0, 32767);
            }
            v->st[0].inc = inc0;
            v->st[1].inc = inc1;
        } else {
            v->nst = 1;
            stream_start(&v->st[0], s0, (int32_t)s0->gain << 3);    /* Q12 -> Q15 */
            v->st[0].inc = inc0;
        }
    }
    for (i = 0; i < v->nst; i++)
        v->st[i].w = v->st[i].wt = clampi(v->st[i].w, 0, 32767);
    v->w0s = v->st[0].w;
    v->w1s = v->st[1].w;
    g = e->amp;
    if (soft)
        g = (g * (32767 - ((st.una * 9000) >> 15))) >> 15;
    v->amp = g;
    v->env = 1u << 30;
    v->m = k->m1;
    v->m2 = k->m2;
    v->mr1 = k->mr1;
    v->mr2 = k->mr2;
    if (smp_att_ms > 2) {
        int32_t blks = (smp_att_ms * (ERK_FS / ERK_BLOCK)) / 1000;
        if (blks < 1) blks = 1;
        v->att_env = 0u;
        v->att_step = (uint32_t)(32767 / blks);
        if (v->att_step < 1u) v->att_step = 1u;
    } else {
        v->att_env = 32767u;
        v->att_step = 0u;
    }
    if (smp_rel_ms > 5) {
        float blks = (float)smp_rel_ms * ((float)ERK_FS / (float)ERK_BLOCK) * 0.001f;
        uint32_t mrel = (uint32_t)(exp2_f(-9.965784f / blks) * 1073741824.0f); /* -60 dB in smp_rel_ms */
        if (mrel > (1u << 30) - 1024u) mrel = (1u << 30) - 1024u;
        v->mr1 = v->mr2 = mrel;
    }
    v->knee = k->knee;
    a = clampi((e->a * st.bscale) >> 12, 200, 16384);
    if (soft)
        a = (a * (32767 - ((st.una * 12000) >> 15))) >> 15;
    a = a > k->a_floor ? a : k->a_floor;
    v->a = a << 8;
    v->a_floor = (k->a_floor < a ? k->a_floor : a) << 8;
    v->a2 = (mbk && mbk->kind == MS_KIND_PIANO && cf_on)                /* squared, not linear: a felt-soft or
         * medium hit (most of a real keybed's low end) should still read as closed -- only a genuinely hard
         * strike earns the top */
        ? (cf_floor_a + (((cf_top_a - cf_floor_a) * (vel * vel)) / (127 * 127))) << 8
        : 16384 << 8;
    v->dark = k->dark;
    if (mbk) {
        int pk = clampi(raw_midi - ERK_KEY0, 0, ERK_KEYS - 1);
        pan_of(pk, &v->pl, &v->pr);
    } else {
        pan_of(key, &v->pl, &v->pr);
    }
#if ERK_MODAL
    if (cfg.mode != ERK_SAMPLED && cfg.modal) {       /* the partials carry the decay */
        erkm_start(&v->mv, cfg.modal, key, e->l0, e->l1, e->w, vel, soft);
        v->senv = 1u << 30;
        v->m = v->m2 = 1u << 30;
        v->dark = 65535;
        if (cfg.mode == ERK_MODELLED) {
            v->nst = 0;
            v->a = v->a_floor = 16384 << 8;
        }
    }
#endif
    v->gl = gain_of(v) * v->pl;                       /* start at the target: keep the hammer transient */
    v->gr = gain_of(v) * v->pr;
    v->state = V_ON;
}

void erk_note_off(int key)
{
    int i;
    int match_key = mbk ? key : (key - ERK_KEY0);
    if (key >= ERK_KEY0 && key < ERK_KEY0 + ERK_KEYS) {
        pad_off(key - ERK_KEY0, sus || key_sost(key - ERK_KEY0));
        body2_off(key - ERK_KEY0, sus || key_sost(key - ERK_KEY0));
    }
    for (i = 0; i < ERK_VOICES + ERK_DYING; i++) {
        voice *v = &vc[i];
        if (v->key == match_key && v->state == V_ON) {
            if (v->ms_flags & MS_KEY_ONESHOT)
                continue;                             /* one-shot drum/SFX: play to sample end */
            if (sus || (v->flags & F_SOST))
                v->state = V_SUST;                    /* the pedal (or the sostenuto) holds its damper up */
            else
                release(v);
        }
    }
}

void erk_sustain(int val)
{
    int i, on;
    sus_lvl = clampi(val, 0, 127) * 258;
    on = sus ? sus_lvl > SUS_OFF : sus_lvl > SUS_ON;
    send_t = sus_lvl;
    /* half pedal: between half and full the held notes lose more the less the pedal is down */
    {
        int32_t f = clampi((sus_lvl - SUS_ON) * 32767 / (32767 - SUS_ON), 0, 32767);   /* 0 at the bite, 1 full */
        m_half = mulq30(1u << 30, 1u << 30) - (uint32_t)muls((int32_t)((1u << 30) - (bk ? bk->key[40].mr2 : (1u << 30))),
                                                             32767 - f, 15) / 3u;
    }
    if (sus && !on) {
        for (i = 0; i < ERK_VOICES + ERK_DYING; i++)
            if (vc[i].state == V_SUST && !(vc[i].flags & F_SOST))
                release(&vc[i]);
        pad_let_go(0);
        body2_let_go(0);
    }
    sus = on;
    erk_sus_q15 = sus_lvl;
}

void erk_sostenuto(int on)
{
    int i;
    on = !!on;
    if (on && !sost) {                                /* the dampers of the notes sounding now stay up */
        uint32_t m[3] = {0, 0, 0};
        for (i = 0; i < ERK_VOICES + ERK_DYING; i++)
            if (vc[i].state == V_ON || (vc[i].state == V_SUST && sus)) {
                vc[i].flags |= F_SOST;
                m[vc[i].key >> 5] |= 1u << (vc[i].key & 31);
            }
        erk_sost_keys[0] = m[0];
        erk_sost_keys[1] = m[1];
        erk_sost_keys[2] = m[2];
    } else if (!on && sost) {
        erk_sost_keys[0] = erk_sost_keys[1] = erk_sost_keys[2] = 0;
        for (i = 0; i < ERK_VOICES + ERK_DYING; i++)
            if (vc[i].flags & F_SOST) {
                vc[i].flags &= (uint8_t)~F_SOST;
                if (vc[i].state == V_SUST && !sus)
                    release(&vc[i]);
            }
        if (!sus) {
            pad_let_go(0);
            body2_let_go(0);
        }
    }
    sost = on;
}

void erk_soft(int val)
{
    soft_lvl = clampi(val, 0, 127) * 258;
    soft = soft_lvl >= 16384;
    erk_soft_q15 = soft_lvl;
}

void erk_all_off(void)
{
    int i;
    for (i = 0; i < ERK_VOICES + ERK_DYING; i++)
        if (vc[i].state == V_ON || vc[i].state == V_SUST)
            release(&vc[i]);
    pad_let_go(1);
    body2_let_go(1);
}

static void pad_panic(void);
void erk_panic(void)
{
    int i;
    for (i = 0; i < ERK_NV; i++)
        if (vc[i].state != V_FREE) {
            vc[i].state = V_FADE;
            vc[i].m = FADE_M;
        }
    pad_panic();
    wood_reset();
    body2_panic();
}

void erk_shed(void)
{
    int i, n = 0;
    voice *q = 0;
    for (i = 0; i < ERK_VOICES + ERK_DYING && n < 2; i++)
        if (vc[i].state == V_REL || vc[i].state == V_RING || (vc[i].state == V_SUST && gain_of(&vc[i]) < 600)) {
            vc[i].state = V_FADE;
            vc[i].m = FADE_M;
            n++;
        }
    if (n)
        return;
    for (i = 0; i < ERK_VOICES + ERK_DYING; i++)  /* none let go (every note held): the quietest held one, if faint */
        if ((vc[i].state == V_ON || vc[i].state == V_SUST) && gain_of(&vc[i]) < 2000 &&
            (!q || gain_of(&vc[i]) < gain_of(q)))
            q = &vc[i];
    if (q) {
        q->state = V_FADE;
        q->m = FADE_M;
    }
}

int erk_active(void)
{
    int i, n = 0;
    for (i = 0; i < ERK_NV; i++)
        n += vc[i].state != V_FREE;
    return n;
}

#if defined(BOARD_SMK37) && !defined(PLAT_HOST)
#define ERK_NO_INTERNAL_FX 1
#else
#define ERK_NO_INTERNAL_FX 0
#endif

#if !ERK_NO_INTERNAL_FX
/* ---------------------------------------------------------------- resonance: 12 combs at 11.025 kHz */

#define NRES 12
/* the strings C1..B1 at a quarter of the rate (their loss filter keeps them below ~2 kHz) */
static const uint16_t res_len[NRES] = {337, 318, 300, 283, 268, 253, 238, 225, 212, 200, 189, 179};
typedef struct {
    int16_t *ln;
    int32_t pos, len, lp, g;
} comb;
#if !defined(PLAT_HOST) && defined(__clang__)
#define ERK_POOL __attribute__((section(".pool")))
#else
#define ERK_POOL
#endif
static int16_t res_buf[337 + 318 + 300 + 283 + 268 + 253 + 238 + 225 + 212 + 200 + 189 + 179] ERK_POOL;
static comb res_c[NRES];
static int32_t res_prev_l, res_prev_r;
static int32_t ped;            /* Q15 smoothed pedal: the strings' feedback follows it */
/* feedback a pass for RT60 3.5 s (pedal down) and 0.12 s (dampers on the strings), Q15 */
static const uint16_t res_gdn[NRES] = {30850, 30955, 31055, 31146, 31236, 31320, 31401, 31474, 31548, 31613, 31678, 31737};
static const uint16_t res_gup[NRES] = {5640, 6228, 6842, 7457, 8107, 8768, 9457, 10122, 10832, 11503, 12215, 12903};

static __attribute__((noinline)) void res_block(const int32_t *L, const int32_t *R, int32_t *oL, int32_t *oR)
{
    int j, c, i;
    int32_t sd = send;
    for (j = 0; j < ERK_BLOCK / 4; j++) {
        const int32_t *l4 = L + 4 * j, *r4 = R + 4 * j;
        int32_t in = (l4[0] + l4[1] + l4[2] + l4[3] + r4[0] + r4[1] + r4[2] + r4[3]) >> 8;   /* 2^18 -> 2^13 */
        int32_t a = 0, b = 0, l, r, dl, dr;
        in = (in * sd) >> 15;
        for (c = 0; c < NRES; c++) {
            comb *k = &res_c[c];
            int32_t p = k->pos, o = k->ln[p];
            k->lp = o + tz15((k->lp - o) * (32768 - 9000));                    /* string loss: highs die first */
            o = tz15(k->lp * k->g);
            k->ln[p] = (int16_t)sat16(in + o);
            k->pos = p + 1 == k->len ? 0 : p + 1;
            if (c & 1)
                b += o;
            else
                a += o;
        }
        l = a + (b >> 1);
        r = b + (a >> 1);
        dl = (l - res_prev_l) >> 2;                   /* back to 44.1 kHz: linear */
        dr = (r - res_prev_r) >> 2;
        for (i = 0; i < 4; i++) {
            res_prev_l += dl;
            res_prev_r += dr;
            oL[4 * j + i] = res_prev_l;
            oR[4 * j + i] = res_prev_r;
        }
        res_prev_l = l;
        res_prev_r = r;
    }
}

/* ---------------------------------------------------------------- reverb: 8-line FDN at 22.05 kHz */

#define NFDN 8
static const uint16_t fdn_hall[NFDN] = {701, 811, 919, 1031, 1153, 1279, 1409, 1543};
static const uint16_t fdn_cham[NFDN] = {433, 503, 571, 641, 709, 787, 877, 953};
static const uint16_t ap_len[4] = {113, 167, 229, 317};
#define PRE_MAX 662             /* 30 ms at 22.05 kHz */
static int16_t fdn_buf[701 + 811 + 919 + 1031 + 1153 + 1279 + 1409 + 1543] ERK_POOL;
static int16_t ap_buf[113 + 167 + 229 + 317] ERK_POOL, pre_buf[PRE_MAX] ERK_POOL;
static int16_t *fdn_line[NFDN], *ap_line[4];
static uint16_t fdn_n[NFDN], fdn_pos[NFDN], ap_pos[4], pre_pos, pre_n;
static int32_t fdn_lp[NFDN], fdn_g[NFDN], fdn_keep, rev_prev_l, rev_prev_r, rev_on, rev_mix, rev_w;

static __attribute__((noinline)) void rev_block(const int32_t *L, const int32_t *R, int32_t *oL, int32_t *oR)
{
    int j, i;
    for (j = 0; j < ERK_BLOCK / 2; j++) {
        int32_t in = (L[2 * j] + R[2 * j] + L[2 * j + 1] + R[2 * j + 1]) >> 8;   /* -> 2^12 scale */
        int32_t o[NFDN], h[NFDN], l, r, m, s;
        int32_t x = pre_buf[pre_pos];
        pre_buf[pre_pos] = (int16_t)sat16(in);
        pre_pos = (uint16_t)(pre_pos + 1 >= pre_n ? 0 : pre_pos + 1);
        for (i = 0; i < 4; i++) {                    /* input diffusion: Schroeder all-passes, g = 0.6 */
            int16_t *ln = ap_line[i];
            int p = ap_pos[i];
            int32_t d = ln[p], v = x - ((d * 19661) >> 15);
            ln[p] = (int16_t)sat16(v);
            x = d + ((v * 19661) >> 15);
            ap_pos[i] = (uint16_t)(p + 1 == ap_len[i] ? 0 : p + 1);
        }
        for (i = 0; i < NFDN; i++) {
            int32_t d = fdn_line[i][fdn_pos[i]];
            fdn_lp[i] = d + tz15((fdn_lp[i] - d) * fdn_keep);
            o[i] = d;
            h[i] = fdn_lp[i];
        }
        /* fast Walsh-Hadamard (x 1/sqrt 8 folded into fdn_g, Q14: |h| < 2^18) */
        for (i = 0; i < 8; i += 2) { int32_t p = h[i], q = h[i + 1]; h[i] = p + q; h[i + 1] = p - q; }
        for (i = 0; i < 8; i += 4) {
            int32_t p0 = h[i], p1 = h[i + 1], q0 = h[i + 2], q1 = h[i + 3];
            h[i] = p0 + q0; h[i + 1] = p1 + q1; h[i + 2] = p0 - q0; h[i + 3] = p1 - q1;
        }
        for (i = 0; i < 4; i++) { int32_t p = h[i], q = h[i + 4]; h[i] = p + q; h[i + 4] = p - q; }
        for (i = 0; i < NFDN; i++) {
            int p = fdn_pos[i];
            fdn_line[i][p] = (int16_t)sat16(tz14(h[i] * fdn_g[i]) + ((i & 1) ? -x : x));
            fdn_pos[i] = (uint16_t)(p + 1 >= fdn_n[i] ? 0 : p + 1);
        }
        l = o[0] - o[2] + o[4] - o[6];
        r = o[1] - o[3] + o[5] - o[7];
        m = (l + r) >> 1;                             /* the width: the side scaled */
        s = (((l - r) >> 1) * rev_w) >> 15;
        l = m + s;
        r = m - s;
        oL[2 * j] = (l + rev_prev_l) >> 1;
        oR[2 * j] = (r + rev_prev_r) >> 1;
        oL[2 * j + 1] = l;
        oR[2 * j + 1] = r;
        rev_prev_l = l;
        rev_prev_r = r;
    }
}

static const float ROOM_RT[4] = {0.0f, 1.1f, 2.2f, 3.8f};   /* dry, chamber, hall, church (size 0.5) */

float erk_room_seconds(int type, int size_q15)
{
    if (type <= ERK_REV_OFF || type > ERK_REV_CHURCH)
        return 0.0f;
    return ROOM_RT[type] * (0.5f + (float)size_q15 / 32768.0f);
}

static void rev_apply(void)                           /* the render, at a block's start */
{
    int i, type = st.rev_type;
    int16_t *p = fdn_buf;
    float rt = erk_room_seconds(type, st.rev_size);
    rev_on = type != ERK_REV_OFF;
    for (i = 0; i < NFDN; i++) {
        fdn_n[i] = type == ERK_REV_CHAMBER ? fdn_cham[i] : fdn_hall[i];
        fdn_line[i] = p;
        p += fdn_hall[i];
        fdn_pos[i] = 0;
        fdn_lp[i] = 0;
        /* 10^(-3 n / (fs rt)) / sqrt 8, Q14 */
        fdn_g[i] = rev_on ? (int32_t)(exp2_f(-3.0f * 3.3219281f * (float)fdn_n[i] / (22050.0f * rt)) * 5792.6f) : 0;
    }
    fdn_keep = 32768 - (type == ERK_REV_CHURCH ? 12500 : type == ERK_REV_HALL ? 15000 : 19000);   /* the damping */
    pre_n = type == ERK_REV_CHURCH ? PRE_MAX : type == ERK_REV_HALL ? 330 : 150;
    pre_pos = 0;
    memset(fdn_buf, 0, sizeof fdn_buf);
    memset(ap_buf, 0, sizeof ap_buf);
    memset(pre_buf, 0, sizeof pre_buf);
    p = ap_buf;
    for (i = 0; i < 4; i++) {
        ap_line[i] = p;
        p += ap_len[i];
        ap_pos[i] = 0;
    }
    rev_prev_l = rev_prev_r = 0;
}
#else
static int32_t ped;
static void rev_apply(void) {}
float erk_room_seconds(int type, int size_q15)
{
    static const float ROOM_RT[4] = {0.0f, 1.1f, 2.2f, 3.8f};
    if (type <= ERK_REV_OFF || type > ERK_REV_CHURCH) return 0.0f;
    return ROOM_RT[type] * (0.5f + (float)size_q15 / 32768.0f);
}
#endif /* !ERK_NO_INTERNAL_FX */

/* ---------------------------------------------------------------- the settings */

void erk_set_room(int type, int size_q15, int amount_q15)
{
    type = clampi(type, ERK_REV_OFF, ERK_REV_CHURCH);
    size_q15 = clampi(size_q15, 0, 32767);
    if (type != st.rev_type || size_q15 != st.rev_size) {
        st.rev_type = type;
        st.rev_size = size_q15;
        st.rev_dirty = 1;
    }
    st.rev_mix = clampi(amount_q15, 0, 32767);
}

/* the pitch wheel: every string's rate times the ratio (Q16, 2^(semitones / 12)), the release noises left alone */
static volatile int32_t bend_q16 = 65536;
void erk_bend(int ratio_q16) { bend_q16 = clampi(ratio_q16, 49152, 87381); }   /* (a fourth either way at most) */
void erk_set_width(int width_q15) { st.width = clampi(width_q15, 0, 32767); }
void erk_set_resonance(int level_q15) { st.res_level = clampi(level_q15, 0, 32767); }
void erk_set_rel_level(int level_q15) { st.rel_level = clampi(level_q15, 0, 32767); }
void erk_set_master(int q15) { st.master = clampi(q15, 0, 32767); }

static int32_t smp_out_level = 32767;    /* Q15: the raw sampled voices only, independent of WOOD/BODY */
void erk_set_sample_level(int level_q15) { smp_out_level = clampi(level_q15, 0, 32767); }

/* the tones: the velocity filter's brightness, a low and a high shelf (dB), string resonance, unison detune */
static const struct { float bright, lo_db, hi_db, res; int16_t detune; } TONE[ERK_NTONES] = {
    {1.00f, 0.0f, 0.0f, 1.00f, 0},          /* CONCERT: the recording as it is */
    {1.15f, -1.0f, 2.5f, 0.70f, 0},         /* STUDIO: closer, brighter, tighter */
    {0.80f, 1.5f, -3.5f, 1.25f, 22},        /* VINTAGE: darker, warmer, the unisons a little apart */
    {0.88f, 2.5f, -1.5f, 0.90f, 6},         /* JAZZ: round, warm low mids, softer top */
};

void erk_set_tone(int tone, int brilliance_q15, int una_q15)
{
    float b = ((float)clampi(brilliance_q15, 0, 32767) / 32768.0f - 0.5f) * 2.0f;   /* -1 .. +1 */
    tone = clampi(tone, 0, ERK_NTONES - 1);
    st.bscale = (int32_t)(4096.0f * TONE[tone].bright * exp2_f(0.7f * b));
    st.g_lo = (int32_t)(4096.0f * (exp2_f(TONE[tone].lo_db * 0.1660964f) - 1.0f));    /* dB / 20 log2 10 */
    st.g_hi = (int32_t)(4096.0f * (exp2_f((TONE[tone].hi_db + 6.0f * b) * 0.1660964f) - 1.0f));
    st.res_scale = (int32_t)(32767.0f * TONE[tone].res);
    st.detune = TONE[tone].detune;
    st.una = clampi(una_q15, 0, 32767);
}

/* ---------------------------------------------------------------- render */

void erk_set_sampler_env(int att_ms, int rel_ms)
{
    smp_att_ms = clampi(att_ms, 0, 2000);
    smp_rel_ms = clampi(rel_ms, 0, 4000);
}

void erk_set_cutoff_vel(int on, int floor_pct, int top_pct)
{
    float fhz, thz;
    cf_on = (uint8_t)(on ? 1 : 0);
    cf_floor_a = (clampi(floor_pct, 0, 100) * 16384) / 100;
    cf_top_a   = (clampi(top_pct, 0, 100) * 16384) / 100;
    /* the same floor/top, through BODY's own 200..10000 Hz cutoff curve (body_cutoff_hz in app.c) -- an
     * experiment: while cf_on, the struck note's velocity also sets BODY's shared bus cutoff, same squared
     * curve as the sampler's (body2_on) */
    fhz = 200.0f * exp2_f((float)clampi(floor_pct, 0, 100) * 0.01f * 5.643856f);
    thz = 200.0f * exp2_f((float)clampi(top_pct, 0, 100) * 0.01f * 5.643856f);
    cf_body_floor_a = (int32_t)(32768.0f * exp2_f(-6.2831853f * fhz * 1.4426950f / (float)ERK_FS));
    cf_body_top_a   = (int32_t)(32768.0f * exp2_f(-6.2831853f * thz * 1.4426950f / (float)ERK_FS));
}

void erk_set_layer2(int cutoff_0_100, int release_ms)
{
    int32_t c = clampi(cutoff_0_100, 0, 100);
    layer2_cut_a = (c >= 100) ? 32768 : 600 + (c * c * 322) / 10;   /* 100 = open, exact bypass */
    layer2_rel_blocks = (release_ms > 0)
        ? (int32_t)((float)clampi(release_ms, 0, 4000) * ((float)ERK_FS / (float)ERK_BLOCK) * 0.001f)
        : 0;                                                       /* 0 = bank native (XF_LEN_PIANO / XF_LEN) */
}

void erk_init_ms(const ms_bank *mb, const erk_cfg *c)
{
    erk_init(mb && !mb->is_msb1 ? &mb->legacy : 0, c);
    if (mb && mb->is_msb1) {
        mbk = mb;
        bk = 0;
        if (mb->kind != MS_KIND_PIANO) {
            st.res_level = 0; /* no piano sympathetic string resonance on Brass/Strings/Drums */
        }
    }
}

void erk_init(const erk_bank *b, const erk_cfg *c)
{
#if !ERK_NO_INTERNAL_FX
    int i;
    int16_t *p = res_buf;
#endif
    bk = b;
    mbk = 0;
    smp_att_ms = 0;
    smp_rel_ms = 0;
    cfg = *c;
    memset(vc, 0, sizeof vc);
    pad_reset();
    wood_reset();
    body2_reset();
    comp_reset();
    bend_q16 = 65536;
#if !ERK_NO_INTERNAL_FX
    memset(res_buf, 0, sizeof res_buf);
    for (i = 0; i < NRES; i++) {
        res_c[i].ln = p;
        res_c[i].len = res_len[i];
        res_c[i].pos = 0;
        res_c[i].lp = 0;
        res_c[i].g = 0;
        p += res_len[i];
    }
#endif
    st.rev_type = cfg.reverb;
    st.rev_mix = cfg.rev_mix;
    st.res_level = cfg.res_level;
    st.rel_level = cfg.rel_level;
    st.master = cfg.master;
    rev_apply();
    st.rev_dirty = 0;
#if ERK_MODAL
    erkm_init();
#endif
    sus = soft = sost = 0;
    sus_lvl = soft_lvl = 0;
    send = send_t = 0;
    ped = 0;
    m_half = 1u << 30;
    erk_sost_keys[0] = erk_sost_keys[1] = erk_sost_keys[2] = 0;
}

#if ERK_MODAL
/* the hybrid's equal-power fade at block k of the handover, interpolated in a 17-point quarter wave */
static int32_t fade(int dir, int32_t k)
{
    int32_t n = HY_B - HY_A;
    int32_t x = k <= 0 ? 0 : k >= n ? 32767 : k * 32767 / n;
    return sinq(dir ? x : 32767 - x);
}
#endif

static uint16_t lvl_acc[ERK_KEYS];

static void voice_block(voice *v, int32_t *L, int32_t *R)
{
    int32_t buf[ERK_BLOCK], g, tl, tr;
    uint32_t env, inc;
    int i;
    /* the envelope at the block's end */
    env = mulq30(v->env, v->m);
    if (v->state == V_SUST && !(v->flags & F_SOST) && m_half < (1u << 30))
        env = mulq30(env, m_half);                    /* half pedal */
    v->blocks++;
    if (v->blocks == v->knee && (v->state == V_ON || v->state == V_SUST || v->state == V_RING))
        v->m = v->m2;
    if (v->state == V_REL && ++v->rblocks == REL1)
        v->m = v->mr2;
    if (v->blocks > DARK_FROM)
        v->a = v->a_floor + muls(v->a - v->a_floor, (int32_t)v->dark, 16);
    /* piano: v->a2 was fixed once by the strike's velocity at note-on (erk_set_cutoff_vel) and never moves
     * again -- a struck string doesn't open or close on its own while it rings. Reserved here for a future
     * non-piano Multi-Sampler kind (brass, say), where a filter that closes over time instead of by velocity
     * reads as natural (a sustained tone can be eased open or shut while it's still sounding). */
    v->env = env;
    if (cfg.mode == ERK_SAMPLED && v->nst == 2 && v->blocks >= XF_AT) {   /* layer handover */
        int32_t xf_len = layer2_rel_blocks > 0 ? layer2_rel_blocks
                       : (mbk && mbk->kind == MS_KIND_PIANO) ? XF_LEN_PIANO : XF_LEN;
        int32_t k = (int32_t)(v->blocks - XF_AT);
        if (k >= xf_len) {
            if (v->keep)
                v->st[0] = v->st[1];
            v->st[0].w = v->st[0].wt = v->wend;
            v->nst = 1;
        } else {
            int32_t e0 = v->keep ? 0 : v->wend, e1 = v->keep ? v->wend : 0;
            v->st[0].wt = v->w0s + (e0 - v->w0s) * (k + 1) / xf_len;
            v->st[1].wt = v->w1s + (e1 - v->w1s) * (k + 1) / xf_len;
        }
    }
    g = gain_of(v);
    if (v->att_step > 0u && v->att_env < 32767u) {
        v->att_env += v->att_step;
        if (v->att_env > 32767u) v->att_env = 32767u;
        g = (g * (int32_t)v->att_env) >> 15;
    }
#ifndef PLAT_HOST
    /* Master Stage: lower post-attack looped sustain by 30% (0.70x) on Piano banks only */
    if ((!mbk || mbk->kind == MS_KIND_PIANO) &&
        v->nst > 0 && v->state != V_NOISE && v->st[0].loop_len > 0 && v->st[0].loop > 0) {
        uint32_t pos = v->st[0].pos;
        uint32_t lp = v->st[0].loop;
        uint32_t ramp = 1024u;
        if (pos >= lp) {
            g = (g * 22938) >> 15;                    /* 70% (-30%) */
        } else if (lp > ramp && pos > lp - ramp) {
            uint32_t frac = pos - (lp - ramp);        /* 0..1024 */
            int32_t mul = 32768 - (int32_t)((frac * 9830u) >> 10);
            g = (g * mul) >> 15;
        }
    }
#endif
    tl = g * v->pl;
    tr = g * v->pr;
    if (v->state != V_NOISE && g > 0) {
        int lk = mbk ? ((int)v->key - ERK_KEY0) : (int)v->key;
        if (lk >= 0 && lk < ERK_KEYS && g > lvl_acc[lk])
            lvl_acc[lk] = (uint16_t)g;
    }
#if ERK_MODAL
    if (cfg.mode == ERK_HYBRID && v->nst && v->state != V_NOISE) {
        int32_t k = (int32_t)v->blocks + 1 - HY_A, gs;
        v->senv = mulq30(v->senv, bk->key[v->key].m1);
        if (k > HY_B - HY_A + 1)
            v->nst = 0;                               /* faded to 0 over the last block */
        gs = fade(0, k);
        v->st[0].wt = muls(muls(v->w0s, (int32_t)(v->senv >> 15), 15), gs, 15);
        v->st[1].wt = muls(muls(v->w1s, (int32_t)(v->senv >> 15), 15), gs, 15);
    }
#endif
    if (v->nst) {
        inc = v->st[0].inc ? v->st[0].inc : v->inc;
        if (bend_q16 != 65536 && v->state != V_NOISE && !(v->ms_flags & MS_KEY_FIXED_PITCH)) {
            inc = (inc * (uint32_t)(bend_q16 >> 2)) >> 14;
            if (inc > 0xFFFFu) inc = 0xFFFFu;
        }
        stream_run(&v->st[0], inc, buf, 0, 32768);
        erk_st.stream_blocks++;
    } else
        memset(buf, 0, sizeof buf);
    for (i = 1; i < v->nst; i++) {
        uint32_t inci = v->st[i].inc ? v->st[i].inc : v->inc;
        if (bend_q16 != 65536 && v->state != V_NOISE && !(v->ms_flags & MS_KEY_FIXED_PITCH)) {
            inci = (inci * (uint32_t)(bend_q16 >> 2)) >> 14;
            if (inci > 0xFFFFu) inci = 0xFFFFu;
        }
        stream_run(&v->st[i], inci, buf, 1, layer2_cut_a);
        erk_st.stream_blocks++;
    }
#if ERK_MODAL
    if (cfg.mode != ERK_SAMPLED && cfg.modal && v->state != V_NOISE) {
        int32_t gm = 32767, lvl;
        if (cfg.mode == ERK_HYBRID)                   /* the partials fade in as the attack fades out */
            gm = fade(1, (int32_t)v->blocks + 1 - HY_A);
#ifndef PLAT_HOST
        /* Sync algorithmic tail fadeout to the piano note's own envelope and attenuate by 30% */
        gm = (gm * (int32_t)(v->env >> 15)) >> 15;
        gm = (gm * 22938) >> 15;
        if (!v->nst && (int32_t)v->blocks > HY_B && (v->env >> 15) < 600)
            gm = 0;
#endif
        lvl = erkm_block(&v->mv, buf, gm, cfg.mode == ERK_MODELLED || v->blocks >= HY_MID);
        erk_st.partial_blocks += (uint64_t)v->mv.np;
        if (!v->nst && (int32_t)v->blocks > HY_B && (lvl < 2 || gm == 0))
            env = 0;                                  /* every partial has died away */
    }
#endif
    voice_out(v, buf, L, R, (tl - v->gl) / ERK_BLOCK, (tr - v->gr) / ERK_BLOCK);
    erk_st.voice_blocks++;
    if (env < (v->state == V_ON ? ENV_MIN : ENV_MIN_LET) || (v->state != V_ON && v->state != V_NOISE && g < 24) ||
        (v->nst && v->st[0].done))
        v->state = V_FREE;                            /* (let go and below -63 dB of a full note: its slot is free) */
}

/* the metronome's tick: a short sine burst (1.6 kHz, the downbeat 2.1 kHz), ~25 ms */
static int32_t clk_c, clk_s, clk_rc, clk_rs, clk_amp, clk_n;

void erk_click(int accent)
{
    clk_c = 0;
    clk_s = 1 << 14;
    clk_rc = accent ? 15657 : 15960;                  /* cos / sin (Q14) of 2 pi f / 44100 */
    clk_rs = accent ? 4830 : 3703;
    clk_amp = accent ? 9000 : 6000;
    clk_n = 1100;
}

static __attribute__((noinline)) void click_block(int32_t *L, int32_t *R)
{
    int i;
    for (i = 0; i < ERK_BLOCK && clk_n > 0; i++, clk_n--) {
        int32_t c = clk_c, s = clk_s, o;
        clk_c = (c * clk_rc - s * clk_rs) >> 14;
        clk_s = (s * clk_rc + c * clk_rs) >> 14;
        o = (((clk_s * clk_amp) >> 14) * ((clk_n * 30) >> 10)) >> 6;   /* ~-35 dB of a full note */
        L[i] += o;
        R[i] += o;
    }
}

/* ---------------------------------------------------------------- the pad layer (erik37#6) */

enum { P_FREE, P_ON, P_SUST, P_REL };
typedef struct {
    const int16_t *w;           /* the wave (by the note's pitch: no harmonic past ~11 kHz) */
    uint32_t ph0, ph1, inc0, inc1;   /* the two oscillators (a few cents apart: one left, one right) */
    uint32_t env;               /* Q30 */
    int32_t g;                  /* the gain as last applied, Q30 */
    int32_t amp;                /* Q15, by velocity */
    uint8_t key, state, fast;
} padv;
static padv pv[ERK_PADV];
static struct {
    volatile int32_t level;     /* Q15: 0 off */
    volatile uint32_t att, rel; /* Q30: the attack's step a block, the release's factor a block */
    volatile int32_t lp;        /* the bus's low pass, Q15 */
} pad = {0, 1u << 26, 1063000000u, 4000};
static int32_t pad_yl, pad_yr;

void erk_set_pad(int level_q15, int attack_ms, int release_ms, int tone_hz)
{
    float a = (float)clampi(attack_ms, 5, 5000), r = (float)clampi(release_ms, 20, 10000);
    float fc = (float)clampi(tone_hz, 100, 12000);
    pad.att = (uint32_t)(1073741824.0f * (float)ERK_BLOCK * 1000.0f / (a * (float)ERK_FS));
    pad.rel = (uint32_t)(1073741824.0f * exp2_f(-3.0f * 3.3219281f * (float)ERK_BLOCK * 1000.0f / (r * (float)ERK_FS)));
    pad.lp = (int32_t)(32767.0f * (1.0f - exp2_f(-6.2831853f * 1.4426950f * fc / (float)ERK_FS)));
    pad.level = clampi(level_q15, 0, 32767);
}

static void pad_reset(void)
{
    memset(pv, 0, sizeof pv);
    pad_yl = pad_yr = 0;
}

int erk_pad_active(void)
{
    int i, n = 0;
    for (i = 0; i < ERK_PADV; i++)
        n += pv[i].state != P_FREE;
    return n;
}

static void pad_on(int key, int vel)                  /* key 0..87 */
{
    padv *p = 0;
    int i;
    float f0;
    if (!pad.level)
        return;
    for (i = 0; i < ERK_PADV && !p; i++)              /* the same key again: it goes on (no restart) */
        if (pv[i].state != P_FREE && pv[i].key == key)
            p = &pv[i];
    for (i = 0; i < ERK_PADV && !p; i++)
        if (pv[i].state == P_FREE) {
            p = &pv[i];
            memset(p, 0, sizeof *p);
            p->ph1 = 0x80000000u;                     /* the two start apart */
        }
    if (!p) {                                         /* all busy: the faintest, let-go ones first */
        for (i = 0; i < ERK_PADV; i++) {
            uint32_t e = pv[i].env >> (pv[i].state == P_REL ? 2 : 0);
            if (!p || e < (p->env >> (p->state == P_REL ? 2 : 0)))
                p = &pv[i];
        }
    }
    f0 = 440.0f * exp2_f((float)(key + ERK_KEY0 - 69) / 12.0f);
    p->w = f0 < 700.0f ? erk_pad_w16 : f0 < 1400.0f ? erk_pad_w8 : erk_pad_w4;
    p->inc0 = (uint32_t)(f0 * (4294967296.0f / (float)ERK_FS) * 0.99769f);   /* -4 cents */
    p->inc1 = (uint32_t)(f0 * (4294967296.0f / (float)ERK_FS) * 1.00231f);   /* +4 cents */
    p->amp = 16384 + vel * 129;                       /* a soft pad: velocity counts a little (0.5 .. 1) */
    p->key = (uint8_t)key;
    p->fast = 0;
    p->state = P_ON;
}

static void pad_off(int key, int hold)
{
    int i;
    for (i = 0; i < ERK_PADV; i++)
        if (pv[i].state == P_ON && pv[i].key == key)
            pv[i].state = (uint8_t)(hold ? P_SUST : P_REL);
}

static void pad_let_go(int all)                       /* the pedal up (all: every note) */
{
    int i;
    for (i = 0; i < ERK_PADV; i++)
        if ((pv[i].state == P_SUST && (all || !key_sost(pv[i].key))) || (all && pv[i].state == P_ON))
            pv[i].state = P_REL;
}

static void pad_panic(void)
{
    int i;
    for (i = 0; i < ERK_PADV; i++)
        if (pv[i].state != P_FREE) {
            pv[i].state = P_REL;
            pv[i].fast = 1;
        }
}

/* one pad note's block into the pad bus: two oscillators (linear interpolation in the 256-point wave), the gain
 * ramped to the block's target */
static __attribute__((noinline)) void pad_run(padv *p, int32_t *L, int32_t *R, int32_t dg, uint32_t i0, uint32_t i1)
{
    const int16_t *w = p->w;
    uint32_t a = p->ph0, b = p->ph1;
    int32_t g = p->g;
    int i;
    for (i = 0; i < ERK_BLOCK; i++) {
        int32_t ia = (int32_t)(a >> 24), ib = (int32_t)(b >> 24);
        int32_t xa = w[ia] + (((w[ia + 1] - w[ia]) * (int32_t)((a >> 9) & 32767u)) >> 15);
        int32_t xb = w[ib] + (((w[ib + 1] - w[ib]) * (int32_t)((b >> 9) & 32767u)) >> 15);
        a += i0;
        b += i1;
        g += dg;
        L[i] += (xa * (g >> 15)) >> MIXSH;
        R[i] += (xb * (g >> 15)) >> MIXSH;
    }
    p->ph0 = a;
    p->ph1 = b;
    p->g = g;
}

/* the pad bus's low pass (the tone), added to the mix: (x - y) >> 5 keeps the product within 32 bits */
static __attribute__((noinline)) void pad_mix(const int32_t *pl, const int32_t *pr, int32_t *L, int32_t *R, int32_t a)
{
    int i;
    int32_t yl = pad_yl, yr = pad_yr;
    for (i = 0; i < ERK_BLOCK; i++) {
        yl += (((pl[i] - yl) >> 5) * a) >> 10;
        yr += (((pr[i] - yr) >> 5) * a) >> 10;
        L[i] += yl;
        R[i] += yr;
    }
    pad_yl = yl;
    pad_yr = yr;
}

/* the pad notes, a block: the envelope (up to full at the attack's rate, held while the key or the pedal holds, then
 * the release), the pitch wheel, into the bus. At level 1.0 a pad note is a quarter of a full piano note */
static void pad_block(int32_t *L, int32_t *R)
{
    int32_t pl[ERK_BLOCK], pr[ERK_BLOCK];
    int i, any = 0;
    for (i = 0; i < ERK_PADV; i++) {
        padv *p = &pv[i];
        uint32_t i0 = p->inc0, i1 = p->inc1;
        int32_t tg;
        if (p->state == P_FREE)
            continue;
        if (p->state == P_REL) {
            p->env = mulq30(p->env, p->fast ? FADE_M : pad.rel);
        } else {
            p->env += pad.att;
            if (p->env > (1u << 30))
                p->env = 1u << 30;
        }
        tg = (int32_t)(((((((p->env >> 15) * (uint32_t)p->amp) >> 15) * (uint32_t)pad.level) >> 15) * 8192u) >> 15);
        if (!any) {
            memset(pl, 0, sizeof pl);
            memset(pr, 0, sizeof pr);
            any = 1;
        }
        if (bend_q16 != 65536) {
            i0 = mulq30(i0, (uint32_t)bend_q16 << 14);
            i1 = mulq30(i1, (uint32_t)bend_q16 << 14);
        }
        pad_run(p, pl, pr, ((tg << 15) - p->g) / ERK_BLOCK, i0, i1);
        erk_st.pad_blocks++;
        if (p->state == P_REL && p->env < (1u << 16))
            p->state = P_FREE;
    }
    if (!any && pad_yl > -64 && pad_yl < 64 && pad_yr > -64 && pad_yr < 64)
        pad_yl = pad_yr = 0;                          /* (the tail's last steps: done) */
    if (any || pad_yl || pad_yr) {
        if (!any) {
            memset(pl, 0, sizeof pl);
            memset(pr, 0, sizeof pr);
        }
        pad_mix(pl, pr, L, R, pad.lp);
    }
}

/* ---------------------------------------------------------------- WOOD: a calculated soundboard (piano-kind
 * banks only -- erk_note_on gates wood_excite() exactly where it gates pad_on()). A handful of fixed two-pole
 * resonant modes, impulse-excited once a note-on (scaled by velocity and by register, bass notes much more than
 * treble), decaying on their own into the bus: the Salamander-style "computed body" idea -- a few resonant
 * filters standing in for the soundboard, instead of measuring or convolving a real one. Always at the SAME
 * pitches regardless of the key struck (that's what tells it apart from BODY, below): one shared bank for every
 * note (a real soundboard is one object, struck by many strings), dirt cheap, WOOD_NMODES filters a block,
 * regardless of how many voices are sounding. Prototyped in Python against real Nord Grand 1 samples before
 * landing here; level is live (erk_set_wood), not saved in the patch, same as erk_set_layer2. */
#define WOOD_NMODES 4
typedef struct {
    int32_t a1, a2;              /* Q30 feedback coefficients */
    int32_t b0;                  /* Q15, normalizes the resonant peak's gain */
    int32_t gain;                /* Q15, this mode's share of the body */
    int32_t y1, y2;               /* filter state */
    int32_t pending;              /* this block's not-yet-applied excitation */
} woodmode;
static woodmode wud[WOOD_NMODES];
static int32_t wood_level;        /* Q15: 0 = off, no cost at all (erk_set_wood) */
static int wood_ready;
/* the compressor's own makeup gain (Q15, unity when off/at thresh 100%), mirrored here so WOOD/BODY can have the
 * same *overall* loudness they always did -- a plain static multiply, not its dynamic gain-reduction, which is
 * exactly what they're meant to stay out of (comp_block runs after them; see erk_set_compressor) */
static int32_t comp_makeup_q15 = 32767;

static void wood_init_modes(void)
{
    static const float F0[WOOD_NMODES]   = {92.0f, 165.0f, 230.0f, 310.0f};   /* Hz: typical low soundboard modes */
    static const float T60[WOOD_NMODES]  = {0.45f, 0.30f, 0.22f, 0.15f};      /* s */
    static const float GAIN[WOOD_NMODES] = {1.00f, 0.80f, 0.55f, 0.35f};
    int i;
    for (i = 0; i < WOOD_NMODES; i++) {
        float theta = 6.2831853f * F0[i] / (float)ERK_FS;
        float r = exp2_f(-3.0f * 3.3219281f / (T60[i] * (float)ERK_FS));
        int32_t q = (int32_t)(theta * (2.0f / 3.14159265f) * 32767.0f);       /* theta's quarter-wave fraction */
        int32_t s = sinq(q), c = sinq(32767 - q);                             /* sin/cos(theta): theta is tiny */
        wud[i].a1 = (int32_t)(2.0f * r * ((float)c / 32767.0f) * 1073741824.0f);
        wud[i].a2 = (int32_t)(-(r * r) * 1073741824.0f);
        wud[i].b0 = s;                                                       /* sin(theta): else the peak scales ~1/it */
        wud[i].gain = (int32_t)(GAIN[i] * 32767.0f);
        wud[i].y1 = wud[i].y2 = wud[i].pending = 0;
    }
    wood_ready = 1;
}

void erk_set_wood(int level_q15)
{
    wood_level = (clampi(level_q15, 0, 32767) * 7) / 10;    /* the whole knob 30% quieter, top to bottom */
    if (wood_level && !wood_ready)
        wood_init_modes();
}

static void wood_reset(void)
{
    int i;
    for (i = 0; i < WOOD_NMODES; i++)
        wud[i].y1 = wud[i].y2 = wud[i].pending = 0;
}

/* one note's impulse into the wood (the same f0/register weighting as the Python study this came from): bass
 * notes excite it hard, the top octaves barely at all. key: 0-based (ERK_KEY0 already subtracted) */
static void wood_excite(int key, int vel)
{
    float f0, reg, amp;
    int32_t amp_q15;
    int i;
    if (!wood_level)
        return;
    f0 = 440.0f * exp2_f((float)(key + ERK_KEY0 - 69) / 12.0f);
    reg = 1.0f - (f0 - 70.0f) / 500.0f;
    if (reg < 0.08f) reg = 0.08f;
    if (reg > 1.0f) reg = 1.0f;
    amp = ((float)vel / 127.0f) * reg * 2.0f;
    amp_q15 = (int32_t)(amp * 32767.0f);
    for (i = 0; i < WOOD_NMODES; i++)
        wud[i].pending += muls(amp_q15, muls(wud[i].gain, wud[i].b0, 15), 15);
}

/* the wood bus, a block: WOOD_NMODES two-pole filters, summed mono into both channels */
static void wood_block(int32_t *L, int32_t *R)
{
    int i, m;
    if (!wood_level)
        return;
    for (i = 0; i < ERK_BLOCK; i++) {
        int32_t y = 0;
        for (m = 0; m < WOOD_NMODES; m++) {
            woodmode *b = &wud[m];
            int32_t yy = muls(b->a1, b->y1, 30) + muls(b->a2, b->y2, 30) + b->pending;
            b->pending = 0;
            b->y2 = b->y1;
            b->y1 = yy;
            y += yy;
        }
        y = muls(y, wood_level, 14);          /* wood_level Q15; >>14 (not >>12, MIXSH): a high-Q mode rings up
                                                * well past its exciting impulse -- calibrated against a bit-exact
                                                * host simulation so a hard low chord lands under 2^18 a voice */
        y = muls(y, comp_makeup_q15, 15);     /* the compressor's makeup, mirrored (see body2_mix): WOOD stays as
                                                * loud overall as it always was, even though it's now out of the
                                                * compressor's reach -- out24() saturates cleanly if this and a
                                                * hard low chord ever coincide at their own worst case together */
        L[i] += y;
        R[i] += y;
    }
    for (m = 0; m < WOOD_NMODES; m++) {          /* a two-pole resonator this high-Q can settle into a fixed-point
                                                   * limit cycle well short of true zero and ring there forever --
                                                   * inaudible alone (the threshold's tiny) but it never stops on
                                                   * its own, which reads as a constant low hum under everything */
        woodmode *b = &wud[m];
        if (b->y1 > -64 && b->y1 < 64 && b->y2 > -64 && b->y2 < 64)
            b->y1 = b->y2 = 0;
    }
}

/* ---------------------------------------------------------------- BODY: a tuned body, one oscillator a note
 * (piano-kind banks only, same gating as WOOD/pad). Unlike WOOD, this one tracks the struck key's own pitch and
 * dies with the note -- the Rhodes engine's trick (eng_ep.c's EP_BODY_LUT body-loop layer), reused here: a tiny
 * 64-point harmonic wavetable (borrowed from EP's "Mark I, woody 1st+2nd+5th" preset) played at the note's own
 * frequency, enveloped exactly like the pad layer (attack/release/tone), rolled off toward the treble by the same
 * register weighting as WOOD so it stays the "grave amadeirada" rather than a thin high buzz. */
static const int8_t BODY_WOOD_TBL[64] = {
      0, 24, 46, 65, 80, 90, 96, 98, 97, 94, 90, 86, 82, 78, 72, 65,
     56, 45, 34, 24, 15,  8,  3, -1, -4, -7,-11,-17,-24,-33,-43,-53,
    -62,-70,-77,-82,-86,-89,-91,-93,-94,-94,-93,-90,-85,-78,-69,-59,
    -48,-38,-29,-22,-17,-14,-13,-13,-14,-15,-16,-16,-14,-11, -7, -3
};
enum { BV_FREE, BV_ON, BV_SUST, BV_REL };
typedef struct {
    uint32_t ph, inc;
    uint32_t env;               /* Q30 */
    int32_t g;                  /* the gain as last applied, Q30 */
    int32_t amp;                /* Q15: velocity x register */
    uint8_t key, state, fast;
    uint8_t peaked;             /* attack has reached the top once: decay-to-sustain from here, not "< 1<<30" --
                                  * BV_SUST is a different thing (the sustain *pedal*), so env alone can't tell
                                  * attack-in-progress from decayed-below-the-peak-afterwards */
} bodyv;
static bodyv bv[ERK_BODYV];
static struct {
    volatile int32_t level;     /* Q15: 0 off */
    volatile uint32_t att, rel; /* Q30: the attack's step a block, the release's factor a block */
    volatile uint32_t dec;      /* Q30: the exponential decay's one-pole approach-to-zero factor a block */
    volatile int32_t dec_lin;   /* Q30: the linear decay's constant step a block (same overall duration as dec) */
    volatile int32_t shape;     /* Q15: 0 pure exponential (trails off, slows near the end) .. 32767 pure linear
                                  * (constant rate, a harder stop); blends dec and dec_lin */
    volatile int32_t b0, b1, b2; /* the bus's peaking EQ, feedforward, Q15 */
    volatile int32_t a1, a2;     /* ... and its feedback, Q28 (erk_set_body) */
    volatile int32_t lp_a;       /* the cutoff after that: a plain one-pole lowpass's pole, Q15 */
} body2 = {0, 1u << 28, 1040000000u, 1u << 28, 0, 0, 32768, 0, 0, 0, 0, 0};
static int32_t body2_fx1, body2_fx2, body2_fy1, body2_fy2;   /* the EQ's own state (mono: L and R stay identical) */
static int32_t body2_lpz;                                    /* the cutoff's own one-pole state */
static int32_t body2_base_lp_a;   /* the b.cut knob's own setting (erk_set_body); body2.lp_a tracks this except
                                    * while cf_on's velocity experiment is live, note to note (body2_on) */

/* a peaking/bell EQ (RBJ cookbook) standing in for "tone": freq_hz (60..6000, the center it bumps), gain_db
 * (-15..+15, how much; 0 = flat/no-op), q_x10 (Q*10, 3..50 i.e. 0.3..5.0, how wide the bump is) -- "destacar uma
 * frequencia e as proximas dela" rather than a plain open/closed lowpass. sin/cos of w0 come from the same
 * quarter-wave sinq() trick WOOD's modes use (w0 here is always well under pi/2, same as WOOD's tiny thetas).
 *
 * a full ADSR, not just attack/release -- except there's no sustain *plateau*: a struck body never really holds
 * at one level no matter how long the key stays down, it thumps and keeps settling, same as a real piano string
 * does. decay_ms sets how long that settling takes; shape_pct sets its curve, 0 pure exponential (natural,
 * trails off slower near the end, same shape release/attack already use) to 100 pure linear (constant rate the
 * whole way, a harder stop near the end) -- blended, not switched, so the knob moves smoothly between them. */
void erk_set_body(int level_q15, int attack_ms, int decay_ms, int shape_pct, int release_ms,
                  int freq_hz, int gain_db, int q_x10, int cutoff_hz)
{
    /* release goes up to 20s: long enough that an unusually long release setting can still be heard out fully
     * even on a note held a good while before it's released; see body2_block's own BV_REL decay. */
    float a = (float)clampi(attack_ms, 2, 2000), d = (float)clampi(decay_ms, 10, 8000);
    float r = (float)clampi(release_ms, 20, 20000);
    float fc = (float)clampi(freq_hz, 60, 6000);
    float co = (float)clampi(cutoff_hz, 200, 10000);          /* the EQ's own center, vs. the cutoff after it */
    float Q = (float)clampi(q_x10, 3, 50) * 0.1f;
    float gdb = (float)clampi(gain_db, -15, 15);
    float A = exp2_f(gdb * 3.3219281f / 40.0f);              /* 10^(gain/40): log2(10) == 3.3219281 */
    float w0 = 6.2831853f * fc / (float)ERK_FS;
    int32_t q15 = (int32_t)(w0 * (2.0f / 3.14159265f) * 32767.0f);
    float sw = (float)sinq(q15) / 32767.0f, cw = (float)sinq(32767 - q15) / 32767.0f;   /* sin/cos(w0) */
    float alpha = sw / (2.0f * Q);
    float b0 = 1.0f + alpha * A, b1 = -2.0f * cw, b2 = 1.0f - alpha * A;
    float a0 = 1.0f + alpha / A, a1 = -2.0f * cw, a2 = 1.0f - alpha / A;
    body2.att = (uint32_t)(1073741824.0f * (float)ERK_BLOCK * 1000.0f / (a * (float)ERK_FS));
    body2.dec = (uint32_t)(1073741824.0f * (1.0f - exp2_f(-1.4426950f * (float)ERK_BLOCK * 1000.0f / (d * (float)ERK_FS))));
    body2.dec_lin = (int32_t)(1073741824.0f * (float)ERK_BLOCK * 1000.0f / (5.0f * d * (float)ERK_FS));
    body2.shape = (int32_t)((float)clampi(shape_pct, 0, 100) * 0.01f * 32767.0f);
    body2.rel = (uint32_t)(1073741824.0f * exp2_f(-3.0f * 3.3219281f * (float)ERK_BLOCK * 1000.0f / (r * (float)ERK_FS)));
    body2.b0 = (int32_t)(32768.0f * b0 / a0);
    body2.b1 = (int32_t)(32768.0f * b1 / a0);
    body2.b2 = (int32_t)(32768.0f * b2 / a0);
    body2.a1 = (int32_t)(268435456.0f * a1 / a0);            /* Q28: a1/a2 can near +-2, Q30 would risk overflow */
    body2.a2 = (int32_t)(268435456.0f * a2 / a0);
    body2_base_lp_a = (int32_t)(32768.0f * exp2_f(-6.2831853f * co * 1.4426950f / (float)ERK_FS));
    body2.lp_a = body2_base_lp_a;
    body2.level = clampi(level_q15, 0, 32767);
}

static void body2_reset(void)
{
    memset(bv, 0, sizeof bv);
    body2_fx1 = body2_fx2 = body2_fy1 = body2_fy2 = body2_lpz = 0;
}

static void body2_on(int key, int vel)
{
    bodyv *p = 0;
    int i;
    float f0, reg;
    if (!body2.level)
        return;
    /* experiment: while cf_on, the struck note's velocity sets the whole BODY bus's cutoff (squared, same as
     * the sampler's own) -- this is bus-wide, not per-voice, so it also reshapes any note already ringing;
     * off, it just tracks the b.cut knob (erk_set_body) as always */
    body2.lp_a = cf_on
        ? (cf_body_floor_a + (((cf_body_top_a - cf_body_floor_a) * (vel * vel)) / (127 * 127)))
        : body2_base_lp_a;
    for (i = 0; i < ERK_BODYV && !p; i++)                 /* the same key again: it goes on (no restart) */
        if (bv[i].state != BV_FREE && bv[i].key == key)
            p = &bv[i];
    for (i = 0; i < ERK_BODYV && !p; i++)
        if (bv[i].state == BV_FREE) {
            p = &bv[i];
            memset(p, 0, sizeof *p);
        }
    if (!p) {                                             /* all busy: a released voice first, however loud it
                                                             * still is, before ever touching one whose key's
                                                             * still down -- BODY's decay has no sustain plateau
                                                             * any more, so a long-held note can read quieter
                                                             * than a freshly struck one and still have a finger
                                                             * on it; only the faintest within the same group
                                                             * breaks a tie */
        for (i = 0; i < ERK_BODYV; i++) {
            int rel = bv[i].state == BV_REL, prel = p && p->state == BV_REL;
            if (!p || (rel && !prel) || (rel == prel && bv[i].env < p->env))
                p = &bv[i];
        }
        p->peaked = 0;                                    /* stolen from another note: attack from the start */
    }
    f0 = 440.0f * exp2_f((float)(key + ERK_KEY0 - 69) / 12.0f);
    reg = 1.0f - (f0 - 70.0f) / 500.0f;
    if (reg < 0.04f) reg = 0.04f;
    if (reg > 1.0f) reg = 1.0f;
    p->inc = (uint32_t)(f0 * (4294967296.0f / (float)ERK_FS));
    p->amp = (int32_t)(((16384 + vel * 129) * reg));      /* velocity (0.5..1) x register (bass-weighted) */
    p->key = (uint8_t)key;
    p->fast = 0;
    p->state = BV_ON;
}

static void body2_off(int key, int hold)
{
    int i;
    for (i = 0; i < ERK_BODYV; i++)
        if (bv[i].state == BV_ON && bv[i].key == key)
            bv[i].state = (uint8_t)(hold ? BV_SUST : BV_REL);
}

static void body2_let_go(int all)
{
    int i;
    for (i = 0; i < ERK_BODYV; i++)
        if ((bv[i].state == BV_SUST && (all || !key_sost(bv[i].key))) || (all && bv[i].state == BV_ON))
            bv[i].state = BV_REL;
}

static void body2_panic(void)
{
    int i;
    for (i = 0; i < ERK_BODYV; i++)
        if (bv[i].state != BV_FREE) {
            bv[i].state = BV_REL;
            bv[i].fast = 1;
        }
}

/* one BODY note's block: a single 64-point wavetable oscillator, linearly interpolated, ramped to its target
 * gain over the block (same shape as pad_run, one oscillator instead of two) */
static __attribute__((noinline)) void body2_run(bodyv *p, int32_t *out, int32_t dg, uint32_t inc)
{
    uint32_t a = p->ph;
    int32_t g = p->g;
    int i;
    for (i = 0; i < ERK_BLOCK; i++) {
        int32_t ia = (int32_t)(a >> 26);
        int32_t x0 = (int32_t)BODY_WOOD_TBL[ia] << 8, x1 = (int32_t)BODY_WOOD_TBL[(ia + 1) & 63] << 8;
        int32_t x = x0 + (((x1 - x0) * (int32_t)((a >> 18) & 255u)) >> 8);   /* int8 table -> int16-ish scale */
        a += inc;
        g += dg;
        out[i] += (x * (g >> 15)) >> MIXSH;
    }
    p->ph = a;
    p->g = g;
}

/* pl/pr out of body2_run are always identical (every voice writes the same mono value to both), so the EQ only
 * needs to run once a block, mono, same as WOOD's single shared bank -- then the one result goes to both channels */
static __attribute__((noinline)) void body2_mix(const int32_t *pl, int32_t *L, int32_t *R)
{
    int32_t x1 = body2_fx1, x2 = body2_fx2, y1 = body2_fy1, y2 = body2_fy2, lpz = body2_lpz;
    int i;
    for (i = 0; i < ERK_BLOCK; i++) {
        int32_t x0 = pl[i];
        int32_t y = muls(body2.b0, x0, 15) + muls(body2.b1, x1, 15) + muls(body2.b2, x2, 15)
                  - muls(body2.a1, y1, 28) - muls(body2.a2, y2, 28);
        x2 = x1; x1 = x0;
        y2 = y1; y1 = y;
        lpz += muls(y - lpz, 32768 - body2.lp_a, 15);        /* the cutoff: a plain one-pole lowpass, after the EQ */
        y = muls(lpz, comp_makeup_q15, 15);      /* the compressor's makeup, mirrored (not its gain reduction) --
                                                    * BODY stays out of its dynamics but not out of its overall
                                                    * loudness, or turning threshold down would make BODY quieter
                                                    * by comparison, same as it would've before this bus split */
        L[i] += y;
        R[i] += y;
    }
    body2_fx1 = x1; body2_fx2 = x2; body2_fy1 = y1; body2_fy2 = y2; body2_lpz = lpz;
}

static void body2_block(int32_t *L, int32_t *R)
{
    int32_t pm[ERK_BLOCK];        /* mono: every voice writes the same value, see body2_mix */
    int i, any = 0;
    for (i = 0; i < ERK_BODYV; i++) {
        bodyv *p = &bv[i];
        int32_t tg;
        if (p->state == BV_FREE)
            continue;
        if (p->state == BV_REL)
            p->env = mulq30(p->env, p->fast ? FADE_M : body2.rel);
        else if (!p->peaked) {                        /* attack: ramping up to the peak */
            p->env += body2.att;
            if (p->env >= (1u << 30)) {
                p->env = 1u << 30;
                p->peaked = 1;
            }
        } else {                                       /* decay: keeps falling for as long as the key's down, no
                                                         * plateau -- SHAPE blends the exponential step (natural)
                                                         * and the linear one (constant rate) that set its curve */
            int32_t exp_amt = muls((int32_t)p->env, (int32_t)body2.dec, 30);
            int32_t amt = exp_amt + muls(body2.dec_lin - exp_amt, body2.shape, 15);
            p->env = (uint32_t)(amt >= (int32_t)p->env ? 0 : (int32_t)p->env - amt);
        }
        tg = (int32_t)(((((((p->env >> 15) * (uint32_t)p->amp) >> 15) * (uint32_t)body2.level) >> 15) * 8192u) >> 15);
        if (!any) {
            memset(pm, 0, sizeof pm);
            any = 1;
        }
        body2_run(p, pm, ((tg << 15) - p->g) / ERK_BLOCK, p->inc);
        if (p->state == BV_REL && p->env < (1u << 16))
            p->state = BV_FREE;
    }
    if (!any) {                    /* no voice sounding: anything left in the filter chain is a fixed-point limit
                                     * cycle, not a real decay (its own natural tail is under ~1ms either way,
                                     * since a voice only frees once its own envelope is already this quiet) --
                                     * kill it outright rather than wait for it to look small enough to be "done",
                                     * which a stuck limit cycle never does on its own */
        body2_fx1 = body2_fx2 = body2_fy1 = body2_fy2 = body2_lpz = 0;
    } else {
        body2_mix(pm, L, R);
    }
}

/* ---------------------------------------------------------------- COMPRESSOR: the sampled sound's own bus
 * (sample + resonance + pad + click + reverb) -- not WOOD or BODY, which join after this and are never pulled
 * down or lifted by it (a calculated body is meant to settle on its own, not get leveled back up like a short
 * recording's tail) -- one shared feed-forward gain reduction a block (32 samples, ~0.7 ms at
 * 44.1 kHz -- plenty fine for a compressor's attack/release). thresh is 0-100% of a single full-velocity voice's
 * own reference scale (the "mix scale 2^18" other buses here share); ratio 1 (transparent, no cost at all,
 * the default) .. 20 (:1); attack/release ms become one-pole coefficients at control rate (erk_set_compressor),
 * same recipe as the pad layer's envelopes. Gain is linearly ramped across the block (like
 * body2_run's dg) so a block boundary never clicks.
 *
 * Auto makeup gain, tied to thresh: a short piano sample's tail gets quiet fast (less flash for more notes),
 * and raising thresh/ratio alone only shaves the attack down to meet that quiet tail -- it doesn't lift the tail
 * itself, so the note still sounds like it ends early. makeup (32767 at thresh 100%, up on its own as thresh
 * comes down, capped at 3x/+9.5 dB) restores the overall level at the threshold point back toward unity, so a
 * LOW thresh with a real ratio both tames the attack AND pulls the whole quiet tail back up after it -- the
 * classic leveling-amp trick (think dbx/LA-2A) for making a short decay read as a longer, more sustained note. */
typedef struct {
    volatile int32_t on;          /* ratio > 1 */
    volatile int32_t thresh;      /* the bus's own scale, 2^18 ref */
    volatile int32_t ratio;       /* 1..20 */
    volatile int32_t makeup;      /* Q15, unity at thresh 100%, more as thresh comes down (capped 3x) */
    volatile int32_t att_q15, rel_q15;
} compv_t;
static compv_t comp = {1, (1 << 18) * 35 / 100, 4, 93620, 0, 0};
static int32_t comp_env, comp_gain = 32767;

void erk_set_compressor(int thresh_pct, int ratio, int attack_ms, int release_ms)
{
    float a = (float)clampi(attack_ms, 1, 500) * 0.001f, r = (float)clampi(release_ms, 10, 4000) * 0.001f;
    int32_t safe_pct = clampi(thresh_pct, 1, 100);                  /* both fit int32 outright: no 64-bit divide */
    comp.thresh = clampi(thresh_pct, 0, 100) * (1 << 18) / 100;
    comp.ratio = clampi(ratio, 1, 20);
    comp.on = comp.ratio > 1;
    comp.makeup = clampi(3276700 / safe_pct, 32767, 98301);         /* 3276700 == 32767 * 100, folded at compile time */
    comp_makeup_q15 = comp.on ? comp.makeup : 32767;                 /* mirrored for WOOD/BODY, see wood_block;
                                                                       * unity (not comp.makeup) at ratio 1:1, same
                                                                       * as the sample itself gets when bypassed */
    comp.att_q15 = (int32_t)(32767.0f * (1.0f - exp2_f(-1.4426950f * (float)ERK_BLOCK / (a * (float)ERK_FS))));
    comp.rel_q15 = (int32_t)(32767.0f * (1.0f - exp2_f(-1.4426950f * (float)ERK_BLOCK / (r * (float)ERK_FS))));
}

static void comp_reset(void) { comp_env = 0; comp_gain = 32767; }

static void comp_block(int32_t *L, int32_t *R)
{
    int32_t pk = 0, tgt_g, g, dg;
    int i;
    if (!comp.on)
        return;
    for (i = 0; i < ERK_BLOCK; i++) {
        int32_t al = L[i] < 0 ? -L[i] : L[i];
        int32_t ar = R[i] < 0 ? -R[i] : R[i];
        int32_t m = al > ar ? al : ar;
        if (m > pk)
            pk = m;
    }
    if (pk > comp_env)
        comp_env += muls(pk - comp_env, comp.att_q15, 15);
    else
        comp_env += muls(pk - comp_env, comp.rel_q15, 15);
    tgt_g = 32767;
    if (comp_env > comp.thresh && comp_env > 0) {
        int32_t over = comp_env - comp.thresh;
        int32_t reduced = comp.thresh + over / comp.ratio;
        tgt_g = clampi((int32_t)(((int64_t)reduced << 15) / comp_env), 0, 32767);
    }
    tgt_g = (int32_t)(((int64_t)tgt_g * comp.makeup) >> 15);   /* can run over 32767: a real boost, not just <=unity */
    g = comp_gain;
    dg = (tgt_g - g) / ERK_BLOCK;
    comp_gain = tgt_g;
    if (g != 32767 || tgt_g != 32767)
        for (i = 0; i < ERK_BLOCK; i++) {
            L[i] = muls(L[i], g, 15);
            R[i] = muls(R[i], g, 15);
            g += dg;
        }
}

/* the tone EQ, on the piano before the room: a low shelf (one-pole at 250 Hz) and a high shelf (at 3 kHz) */
static int32_t eq_l[4], eq_r[4];

static __attribute__((noinline)) void eq_block(int32_t *x, int32_t *s, int32_t glo, int32_t ghi)
{
    int i;
    int32_t lo = s[0], hi = s[1];
    for (i = 0; i < ERK_BLOCK; i++) {
        int32_t v = x[i];
        lo += ((v - lo) >> 3) * 143 >> 9;             /* a = 0.0350 (Q12 143); >> 3: < 2^31 to |x| 2^22 */
        v += ((lo >> 3) * glo) >> 9;
        hi += ((v - hi) >> 3) * 1425 >> 9;            /* a = 0.348 */
        v += (((v - hi) >> 3) * ghi) >> 9;
        x[i] = v;
    }
    s[0] = lo;
    s[1] = hi;
}

static inline int32_t sat24(int32_t v) { return v < -8388608 ? -8388608 : v > 8388607 ? 8388607 : v; }
/* the mix (2^18 scale) x mq (Q12) / 128, rounded, in 32-bit products: x split at 2^8 (|x >> 8| * mq < 2^28), so
 * every bit of the mix reaches the 24-bit word (shifting x down before the product dropped 5 of them) */
static inline int32_t out24(int32_t x, int32_t mq)
{
    x = clampi(x, -8388607, 8388607);
    return sat24((x >> 8) * mq * 2 + (((x & 255) * mq + 64) >> 7));
}

void erk_render_gain(int32_t *lr, int frames, int32_t master_q12)
{
    int f, i;
    for (f = 0; f < frames; f += ERK_BLOCK) {
        int32_t L[ERK_BLOCK], R[ERK_BLOCK];
#if !ERK_NO_INTERNAL_FX
        int32_t rl[ERK_BLOCK], rr[ERK_BLOCK], wl[ERK_BLOCK], wr[ERK_BLOCK];
        int32_t gt, rlev;
#endif
        int32_t mq;
        if (st.rev_dirty) {
            st.rev_dirty = 0;
            rev_apply();
        }
        memset(L, 0, sizeof L);
        memset(R, 0, sizeof R);
        memset(lvl_acc, 0, sizeof lvl_acc);
        for (i = 0; i < ERK_NV; i++)
            if (vc[i].state != V_FREE)
                voice_block(&vc[i], L, R);
        for (i = 0; i < ERK_KEYS; i++)
            erk_key_lvl[i] = lvl_acc[i];
        if (st.g_lo || st.g_hi) {
            eq_block(L, eq_l, st.g_lo, st.g_hi);
            eq_block(R, eq_r, st.g_lo, st.g_hi);
        }
        if (smp_out_level != 32767)                   /* the raw sample's own level (erk_set_sample_level) --
                                                        * ahead of resonance, so the sympathetic strings scale
                                                        * with it too, and of WOOD/BODY, their own separate buses */
            for (i = 0; i < ERK_BLOCK; i++) {
                L[i] = muls(L[i], smp_out_level, 15);
                R[i] = muls(R[i], smp_out_level, 15);
            }
#if !ERK_NO_INTERNAL_FX
        /* resonance: the pedal sets the send and how long the strings ring (RT ~3.5 s down, ~0.1 s up) */
        send += (send_t - send) >> 3;
        gt = sus ? 32767 : 0;
        ped += (gt - ped) >> 3;
        for (i = 0; i < NRES; i++)
            res_c[i].g = res_gup[i] + (((res_gdn[i] - res_gup[i]) * ped) >> 15);
        rlev = (st.res_level * (st.res_scale >> 4)) >> 11;
        if (rlev || ped > 64) {
            res_block(L, R, rl, rr);
            for (i = 0; i < ERK_BLOCK; i++) {
                L[i] += (rl[i] * rlev) >> 10;         /* 2^13 scale -> 2^18 */
                R[i] += (rr[i] * rlev) >> 10;
            }
        }
#endif
        pad_block(L, R);                              /* (nothing while no pad note sounds) */
        if (clk_n > 0)
            click_block(L, R);
#if !ERK_NO_INTERNAL_FX
        rev_mix += (st.rev_mix - rev_mix) >> 4;
        rev_w = (st.width >> 1) + 16384;
        if (rev_on) {
            rev_block(L, R, wl, wr);
            for (i = 0; i < ERK_BLOCK; i++) {
                L[i] += (wl[i] * rev_mix) >> 9;       /* 2^12 scale -> 2^18 */
                R[i] += (wr[i] * rev_mix) >> 9;
            }
        }
#endif
        comp_block(L, R);                             /* (nothing while ratio 1:1: erk_set_compressor) -- the
                                                        * sampled sound's own bus only: WOOD/BODY join after this,
                                                        * so the leveling amp's makeup gain can't pull their own
                                                        * envelopes/decays back up and mask them */
        wood_block(L, R);                             /* (nothing while off: erk_set_wood) */
        body2_block(L, R);                            /* (nothing while off: erk_set_body) */
        mq = (st.master * clampi(master_q12, 0, 4096)) >> 15;   /* Q12 */
        for (i = 0; i < ERK_BLOCK; i++) {             /* 2^18 x Q12 -> 24 bit */
            lr[2 * (f + i)] = out24(L[i], mq);
            lr[2 * (f + i) + 1] = out24(R[i], mq);
        }
        erk_st.blocks++;
    }
}

void erk_render(int32_t *lr, int frames) { erk_render_gain(lr, frames, 4096); }

/* static RAM of the engine (bytes): voices (with / without the modal state), resonance, reverb */
void erk_ram(int *voices, int *modal_part, int *res, int *rev)
{
    *voices = (int)sizeof vc;
#if ERK_MODAL
    *modal_part = (int)(sizeof(erkm_voice) * ERK_NV);
#else
    *modal_part = 0;
#endif
#if !ERK_NO_INTERNAL_FX
    *res = (int)(sizeof res_buf + sizeof res_c);
    *rev = (int)(sizeof fdn_buf + sizeof ap_buf + sizeof pre_buf + sizeof fdn_lp);
#else
    *res = 0;
    *rev = 0;
#endif
}
