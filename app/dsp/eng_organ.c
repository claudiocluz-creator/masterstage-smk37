/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Authentic 91-Tonewheel Hammond B3 & 3D Leslie 122 Engine.
 * Clean-room single-precision FPU tonewheel + 3D multi-tap Leslie 122 (zero double, zero inline 64-bit multiplies). */
#include <string.h>
#include "dsp_math.h"
#include "eng_organ.h"
#include "organ_b3_tables.h"

/* Exact Hammond B3 drawbar semitone offsets relative to 8' (0 = C4):
 * 16' (-12), 5-1/3' (+7), 8' (0), 4' (+12), 2-2/3' (+19), 2' (+24), 1-3/5' (+28), 1-1/3' (+31), 1' (+36) */
static const int8_t DRAWBAR_SEMI[ORG_NDRAWBARS] = {-12, 7, 0, 12, 19, 24, 28, 31, 36};

/* Authentic Hammond B3 12 mechanical gear-ratio base phase increments for octave 0 (C1..B1, MIDI 24..35)
 * at 44,100 Hz (A4 = 440.000 Hz, 60 Hz synchronous motor, exact gear pairs 85/104 .. 54/35). */
static const uint32_t B3_BASE_INC[12] = {
    3184028u, 3373153u, 3575554u, 3787540u, 4012046u, 4249916u,
    4504462u, 4772297u, 5053953u, 5356660u, 5674255u, 6010592u
};

/* Authentic Hammond B3 per-octave key resistance tapering matrix (linear gain at C2, C3, C4, C5, C6, C7) */
static const float B3_TAPER_OCT[6][ORG_NDRAWBARS] = {
    /*        16'     5-1/3'  8'      4'      2-2/3'  2'      1-3/5'  1-1/3'  1'    */
    /* C2 */ {0.316f, 0.668f, 0.447f, 0.668f, 2.239f, 2.239f, 1.496f, 1.000f, 1.000f},
    /* C3 */ {0.447f, 0.668f, 0.447f, 0.668f, 2.239f, 1.496f, 1.496f, 1.000f, 1.000f},
    /* C4 */ {1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f},
    /* C5 */ {1.496f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f},
    /* C6 */ {2.239f, 1.496f, 1.496f, 0.668f, 0.668f, 0.668f, 0.668f, 0.447f, 0.447f},
    /* C7 */ {2.239f, 2.239f, 2.239f, 0.668f, 0.447f, 0.447f, 0.447f, 0.447f, 0.447f}
};

/* Pure quarter-wave float sine table (129 points = 512-step full-wave with linear interp -> THD < -92 dB) */
static const float ORG_QSIN129[129] = {
    0.0000000f, 0.0122715f, 0.0245412f, 0.0368072f, 0.0490677f, 0.0613207f, 0.0735646f, 0.0857973f,
    0.0980171f, 0.1102222f, 0.1224107f, 0.1345807f, 0.1467305f, 0.1588581f, 0.1709619f, 0.1830399f,
    0.1950903f, 0.2071114f, 0.2191012f, 0.2310581f, 0.2429802f, 0.2548657f, 0.2667128f, 0.2785197f,
    0.2902847f, 0.3020059f, 0.3136817f, 0.3253103f, 0.3368899f, 0.3484187f, 0.3598950f, 0.3713172f,
    0.3826834f, 0.3939920f, 0.4052413f, 0.4164296f, 0.4275551f, 0.4386162f, 0.4496113f, 0.4605387f,
    0.4713967f, 0.4821838f, 0.4928982f, 0.5035384f, 0.5141027f, 0.5245897f, 0.5349976f, 0.5453250f,
    0.5555702f, 0.5657318f, 0.5758082f, 0.5857979f, 0.5956993f, 0.6055110f, 0.6152316f, 0.6248595f,
    0.6343933f, 0.6438315f, 0.6531728f, 0.6624158f, 0.6715590f, 0.6806010f, 0.6895405f, 0.6983762f,
    0.7071068f, 0.7157308f, 0.7242471f, 0.7326543f, 0.7409511f, 0.7491364f, 0.7572088f, 0.7651673f,
    0.7730105f, 0.7807372f, 0.7883464f, 0.7958369f, 0.8032075f, 0.8104572f, 0.8175848f, 0.8245893f,
    0.8314696f, 0.8382247f, 0.8448536f, 0.8513552f, 0.8577286f, 0.8639729f, 0.8700870f, 0.8760701f,
    0.8819213f, 0.8876396f, 0.8932243f, 0.8986745f, 0.9039893f, 0.9091680f, 0.9142098f, 0.9191139f,
    0.9238795f, 0.9285061f, 0.9329928f, 0.9373390f, 0.9415441f, 0.9456073f, 0.9495282f, 0.9533060f,
    0.9569403f, 0.9604305f, 0.9637761f, 0.9669765f, 0.9700313f, 0.9729399f, 0.9757021f, 0.9783174f,
    0.9807853f, 0.9831055f, 0.9852776f, 0.9873014f, 0.9891765f, 0.9909026f, 0.9924795f, 0.9939070f,
    0.9951847f, 0.9963126f, 0.9972905f, 0.9981181f, 0.9987955f, 0.9993224f, 0.9996988f, 0.9999247f,
    1.0000000f
};

static inline float org_sin_f(uint32_t ph)
{
    uint32_t quad = ph >> 30;
    uint32_t idx  = (ph >> 23) & 127u;
    float frac = (float)((ph >> 7) & 65535u) * (1.0f / 65536.0f);
    float a, b, v;
    if (quad & 1u) {
        idx  = 127u - idx;
        frac = 1.0f - frac;
    }
    a = ORG_QSIN129[idx];
    b = ORG_QSIN129[idx + 1u];
    v = a + (b - a) * frac;
    return (quad & 2u) ? -v : v;
}

/* OrganVave-compatible 1955 Hammond B3 tonewheel profile lookup (8 profiles: complex tooth -> LC high) */
static inline float org_wheel_f(int w, uint32_t ph)
{
    int prof = w / 12;
    uint32_t idx = (ph >> 24) & 255u;
    float frac = (float)((ph >> 8) & 65535u) * (1.0f / 65536.0f);
    const int16_t *tbl;
    float a, b;
    if (prof > 7) prof = 7;
    tbl = B3_WHEEL_WAVE[prof];
    a = (float)tbl[idx];
    b = (float)tbl[(idx + 1u) & 255u];
    return (a + (b - a) * frac) * (1.0f / 32768.0f);
}

static inline float key_taper_f(int midi, int db_idx)
{
    int rel = midi - 36;
    int oct;
    float f;
    if (rel <= 0)  return B3_TAPER_OCT[0][db_idx];
    if (rel >= 60) return B3_TAPER_OCT[5][db_idx];
    oct = rel / 12;
    f   = (float)(rel - oct * 12) * (1.0f / 12.0f);
    return B3_TAPER_OCT[oct][db_idx] + (B3_TAPER_OCT[oct + 1][db_idx] - B3_TAPER_OCT[oct][db_idx]) * f;
}

static inline float org_abs_f(float v) { return v < 0.0f ? -v : v; }

/* 2x-oversampled Overdrive:
 *   od_type == 0: Leslie 122 Dual-Triode Tube (12AX7 + 6550)
 *   od_type == 1: Marshall JCM900 (Tight 120 Hz HPF + Silicon Diode/12AX7 + EL34 + 4x12 Cab)
 * Both feed the 3-band Bass/Mid/Treble Tone Stack. Operates in normalized float (1.0 ~= 8192). */
static inline float organ_overdrive_2x(organ_state_t *o, float x, float pre_g, float out_g,
                                       float g_bass, float g_mid, float g_treb, int is_jcm)
{
    float xn  = x * (1.0f / 8192.0f);
    float xm  = 0.5f * (o->od_prev_x + xn);
    float acc = 0.0f;
    float y, lo, hi, mid;
    int sub;
    o->od_prev_x = xn;
    for (sub = 0; sub < 2; sub++) {
        float s_in = (sub == 0 ? xm : xn);
        float u, y1, dc, u2, y2;
        if (is_jcm) {
            /* Marshall Major 200W ("The Pig", Jon Lord / Deep Purple): 100% all-tube ECC83 + 4x KT88!
             * Gentle 85 Hz input HPF keeps 16' bass massive yet tight without mud. */
            float hp = s_in - o->od_hp_x + 0.9940f * o->od_hp_y;
            o->od_hp_x = s_in;
            o->od_hp_y = hp;
            u = hp * (pre_g * 0.92f);
            /* Stage 1: Clean high-headroom ECC83 preamp triode (subtle warm H2 bias, NO harsh diodes!) */
            {
                float ub = u + 0.08f;
                y1 = ub / (1.0f + 0.62f * org_abs_f(ub));
            }
            /* Inter-stage AC coupling */
            dc = y1 - o->od_dc_x + 0.9987f * o->od_dc_y;
            o->od_dc_x = y1;
            o->od_dc_y = dc;
            /* Stage 2: 4x KT88 ultra-linear 200W power tubes -> muscular, singing symmetrical crunch */
            u2 = dc * 1.55f;
            y2 = u2 / (1.0f + 0.68f * org_abs_f(u2));
            /* 4x12 Celestion G12H-30 warm cabinet roll-off (~4.4 kHz @ 88.2 kHz -> zero fizz) */
            o->od_lp1 += (y2 - o->od_lp1) * 0.25f;
            o->od_lp2 += (o->od_lp1 - o->od_lp2) * 0.25f;
        } else {
            u = s_in * pre_g;
            /* Leslie 122 Triode 1 (12AX7): asymmetric soft-clip -> warm even (H2) + musical odd (H3) */
            {
                float u_bias = u + 0.14f;
                y1 = u_bias / (1.0f + 0.85f * org_abs_f(u_bias));
            }
            /* Inter-stage AC coupling capacitor (DC block ~18 Hz @ 88.2 kHz) */
            dc = y1 - o->od_dc_x + 0.9987f * o->od_dc_y;
            o->od_dc_x = y1;
            o->od_dc_y = dc;
            /* Leslie 122 Triode 2 (6550 power stage): smooth symmetrical warmth */
            u2 = dc * 1.45f;
            y2 = u2 / (1.0f + 0.70f * org_abs_f(u2));
            /* 2-pole anti-aliasing + Leslie tube transformer roll-off (~5.8 kHz @ 88.2 kHz) */
            o->od_lp1 += (y2 - o->od_lp1) * 0.34f;
            o->od_lp2 += (o->od_lp1 - o->od_lp2) * 0.34f;
        }
        acc += o->od_lp2;
    }
    y = acc * 0.5f;
    /* 3-Band Tone Stack (Bass ~220 Hz, Mid ~220..2800 Hz, Treble >2800 Hz) */
    o->od_ts_lo += (y - o->od_ts_lo) * 0.031f;
    o->od_ts_hi += (y - o->od_ts_hi) * 0.330f;
    lo  = o->od_ts_lo;
    hi  = y - o->od_ts_hi;
    mid = o->od_ts_hi - lo;
    if (is_jcm) mid *= 1.12f; /* Marshall Major 200W warm British mid punch */
    y   = lo * g_bass + mid * g_mid + hi * g_treb;
    return y * (8192.0f * (is_jcm ? (out_g * 1.06f) : out_g));
}

/* Shared boot-generated .pool tables (10.2 KB total, 0 KB Flash tables!):
 * - 8 x 128-sample HD palladium-contact bounce envelopes (4 KB)
 * - 256-angle physical Leslie 122 horn geometry (6 KB: Doppler delay, directional AM, HF directivity) */
#if defined(__pi32__) || defined(BOARD_SMK37) || defined(BOARD_FM1)
#define ORG_POOL_ATTR __attribute__((section(".pool")))
#else
#define ORG_POOL_ATTR
#endif
static float org_fir_l[256][5]  ORG_POOL_ATTR; /* 5-tap directional Jensen V21 horn FIR per angle L (5 KB) */
static float org_fir_r[256][5]  ORG_POOL_ATTR; /* 5-tap directional Jensen V21 horn FIR per angle R (5 KB) */
static int16_t org_er_buf[1024] ORG_POOL_ATTR; /* 23.2 ms stereo close-mic Early Reflections buffer (2 KB) */
static float org_rot_dl[256];
static float org_rot_dr[256];
static float org_rot_aml[256];
static float org_rot_amr[256];
static float org_rot_lpl[256];
static float org_rot_lpr[256];
static uint8_t org_tables_ready;

static inline float org_sqrt_f(float x)
{
    float g;
    int i;
    if (x <= 0.0f) return 0.0f;
    g = x * 0.5f + 0.5f;
    for (i = 0; i < 6; i++)
        g = 0.5f * (g + x / g);
    return g;
}

static void organ_tables_init(void)
{
    int i;
    if (org_tables_ready)
        return;
    /* Build 256-angle physical Leslie 122 horn geometry:
     *    Horn radius R = 0.18 m, stereo mics at 180 deg (+/-0.42 m), speed of sound c = 343 m/s.
     *    Delay = dist / 343 * 44100 samples (ranges ~30..77 samples with true geometric Doppler). */
    for (i = 0; i < 256; i++) {
        uint32_t ph = (uint32_t)i << 24;
        float ca = org_sin_f(ph + 0x40000000u);
        float sa = org_sin_f(ph);
        float hx = 0.18f * ca, hy = 0.18f * sa;
        /* Left mic at (+0.42, 0), Right mic at (-0.42, 0) -> 180 deg wide stereo */
        float dl_m = org_sqrt_f((0.42f - hx) * (0.42f - hx) + hy * hy);
        float dr_m = org_sqrt_f((-0.42f - hx) * (-0.42f - hx) + hy * hy);
        /* Directionality: cosine of angle between horn mouth vector (ca, sa) and mic vector */
        float dir_l = (ca * (0.42f - hx) - sa * hy) / dl_m;
        float dir_r = (ca * (-0.42f - hx) - sa * hy) / dr_m;
        org_rot_dl[i]  = dl_m * (44100.0f / 343.0f);
        org_rot_dr[i]  = dr_m * (44100.0f / 343.0f);
        /* Authentic Leslie 122 directional AM (10-12 dB living horn breathing) + open 5 kHz on-axis dispersion */
        org_rot_aml[i] = 0.76f + 0.28f * dir_l; /* b039: ~6 dB AM, never a -25 dB hole -> firm attack at any angle */
        org_rot_amr[i] = 0.76f + 0.28f * dir_r;
        org_rot_lpl[i] = 0.58f + 0.38f * dir_l; /* 0.20 rear wood shadow .. 0.96 wide-open airy horn */
        org_rot_lpr[i] = 0.58f + 0.38f * dir_r;
        /* 5-tap linear-phase acoustic diffraction FIR per angle (Jensen V21 horn mouth dispersion):
         * on-axis (dir=+1) -> crisp direct impulse; off-axis (dir=-1) -> warm cabinet diffraction LPF */
        {
            float off_l = 0.5f * (1.0f - dir_l); /* 0.0 on-axis .. 1.0 rear */
            float off_r = 0.5f * (1.0f - dir_r);
            float e0l = 0.13f * off_l, e1l = 0.24f * off_l;
            float e0r = 0.13f * off_r, e1r = 0.24f * off_r;
            org_fir_l[i][0] = e0l; org_fir_l[i][1] = e1l; org_fir_l[i][2] = 1.0f - 2.0f * (e0l + e1l);
            org_fir_l[i][3] = e1l; org_fir_l[i][4] = e0l;
            org_fir_r[i][0] = e0r; org_fir_r[i][1] = e1r; org_fir_r[i][2] = 1.0f - 2.0f * (e0r + e1r);
            org_fir_r[i][3] = e1r; org_fir_r[i][4] = e0r;
        }
    }
    org_tables_ready = 1u;
}

static inline float read_dly_fir5(const float *buf, uint16_t pos, uint16_t mask, float dly, const float fir[5])
{
    int di = (int)dly;
    float df = dly - (float)di;
    uint16_t i0 = (uint16_t)((pos - (uint16_t)di) & mask);
    float s0 = buf[i0] + (buf[(i0 - 1u) & mask] - buf[i0]) * df;
    float s1 = buf[(i0 - 1u) & mask] + (buf[(i0 - 2u) & mask] - buf[(i0 - 1u) & mask]) * df;
    float s2 = buf[(i0 - 2u) & mask] + (buf[(i0 - 3u) & mask] - buf[(i0 - 2u) & mask]) * df;
    float s3 = buf[(i0 - 3u) & mask] + (buf[(i0 - 4u) & mask] - buf[(i0 - 3u) & mask]) * df;
    float s4 = buf[(i0 - 4u) & mask] + (buf[(i0 - 5u) & mask] - buf[(i0 - 4u) & mask]) * df;
    return fir[0] * s0 + fir[1] * s1 + fir[2] * s2 + fir[3] * s3 + fir[4] * s4;
}

static inline float read_dly_f(const float *buf, uint16_t pos, uint16_t mask, float dly)
{
    int di = (int)dly;
    float df = dly - (float)di;
    uint16_t i0 = (uint16_t)((pos - (uint16_t)di) & mask);
    uint16_t i1 = (uint16_t)((i0 - 1u) & mask);
    return buf[i0] + (buf[i1] - buf[i0]) * df;
}

#define ORG_FOLDBACK_BOT 36
#define ORG_FOLDBACK_TOP 114

static inline uint32_t wheel_inc_of(int w)
{
    int oct = w / 12;
    int pc  = w - oct * 12;
    return B3_BASE_INC[pc] << oct;
}

static inline int note_to_wheel(int midi_note)
{
    int n = midi_note;
    while (n < ORG_FOLDBACK_BOT) n += 12;
    while (n > ORG_FOLDBACK_TOP) n -= 12;
    return n - ORG_WHEEL0;
}

static const char *const ORG_NAMES[ORG_NPRESETS] = {
    "JAZZ 888", "BLUES 8888", "CHURCH PAD", "WORSHIP",
    "CHURCH CMP", "GOSPL LEAD", "FULL SHOUT", "ROCK DRIVE"
};

const char *organ_preset_name(int preset_idx)
{
    int idx = preset_idx < 0 ? 0 : preset_idx >= ORG_NPRESETS ? 0 : preset_idx;
    return ORG_NAMES[idx];
}

void organ_preset(organ_state_t *o, int preset_idx)
{
    static const uint8_t P[ORG_NPRESETS][ORG_NDRAWBARS] = {
        {8, 8, 8, 0, 0, 0, 0, 0, 0}, /* 0: JAZZ 888   - Jimmy Smith / Brian Charette */
        {8, 8, 8, 0, 0, 0, 0, 0, 8}, /* 1: BLUES 8888 - Frank Montis Classic */
        {8, 0, 8, 0, 0, 0, 0, 0, 0}, /* 2: CHURCH PAD - Warm Talk Music */
        {0, 0, 8, 8, 4, 6, 0, 0, 3}, /* 3: WORSHIP    - Praise & Worship */
        {8, 0, 8, 8, 0, 8, 0, 0, 8}, /* 4: CHURCH CMP - Bright Church Comp */
        {0, 8, 8, 5, 5, 4, 3, 2, 0}, /* 5: GOSPL LEAD - Reedy Lead Solo */
        {8, 8, 8, 8, 8, 8, 8, 8, 8}, /* 6: FULL SHOUT - Full Pull Gospel / Emerson / Lord */
        {8, 8, 8, 8, 0, 0, 0, 0, 0}, /* 7: ROCK DRIVE - Classic Rock Crunch */
    };
    static const uint8_t CV_P[ORG_NPRESETS] = {6, 6, 4, 6, 6, 6, 6, 0};
    int idx = preset_idx < 0 ? 0 : preset_idx >= ORG_NPRESETS ? ORG_NPRESETS - 1 : preset_idx;
    int i;
    for (i = 0; i < ORG_NDRAWBARS; i++)
        o->p.drawbar[i] = P[idx][i];
    o->p.key_click   = (idx == 2) ? 35 : (idx == 7 ? 80 : 60);
    o->p.perc_on     = (idx == 0 || idx == 5 || idx == 7) ? 1 : 0;
    o->p.perc_3rd    = (idx == 0 || idx == 7) ? 1 : 0;
    o->p.perc_soft   = (idx == 0) ? 1 : 0;
    o->p.perc_fast   = 1;
    o->p.drive       = (idx == 7) ? 58 : 0;
    o->od_type       = (idx == 7) ? 1u : 0u; /* ROCK DRIVE uses Marshall Major 200W (Jon Lord)! */
    o->p.rotary_on   = 1;
    o->p.rotary_fast = (idx == 6) ? 1 : 0;
    o->rot_mod       = o->p.rotary_fast ? 127u : 0u;
    o->cv_mode       = CV_P[idx];
}

void organ_init(organ_state_t *o)
{
    int w;
    organ_tables_init();
    memset(o, 0, sizeof(*o));
    o->max_voices   = ORG_MAX_VOICES;
    o->bend_q16     = 65536u;
    o->key_comp     = 1.0f;
    o->out_lim      = 1.0f;
    o->click_rng    = 0x1955B377u;
    o->rot_slow_dhz = 7u;      /* Authentic Leslie 122 Chorale Slow = 0.7 Hz (~42 RPM) */
    o->rot_fast_dhz = 65u;     /* Authentic Leslie 122 Tremolo Fast = 6.5 Hz (390 RPM) */
    o->pre_glue     = 15u;     /* WOOD post-cabinet warmth, 250-850 Hz (0..100, 15 = tight/cutting default) */
    o->grit_amt     = 0u;      /* GRIT guitar-cab cone-breakup crunch, 1.5-4 kHz (0 = off by default) */
    o->cab_tone     = 62u;     /* Additive Woody Cab 750-5500 Hz projection */
    o->cab_body     = 45u;     /* 15-inch woody cabinet body (<285 Hz) */
    o->tape_warm    = 90u;     /* Post-Leslie Tape (0=closed ~2.6 kHz .. 100=wide open) */
    o->rot_width    = 70u;     /* Leslie stereo width: 70% = tighter, VB3-like image */
    o->horn_bal     = 6u;      /* Horn balance: 6 = 0 dB (-6..+6 dB) */
    o->xt_leak      = 50u;     /* B3 magnetic crosstalk leakage (50 = authentic -48 dB) */
    o->od_type      = 0u;      /* 0 = Leslie 122 Tube, 1 = Marshall Major 200W (Jon Lord) */
    o->od_bass      = 5u;      /* 3-Band Overdrive Tone Stack: 5 = flat (0..10) */
    o->od_mid       = 5u;
    o->od_treb      = 5u;
    o->perc_vol     = 100u;    /* Percussion trigger volume (100 = full, unchanged default) */
    o->glue_amt     = 100u;    /* 6550 Tube + Iron Transformer glue depth (100 = full, unchanged default) */
    o->lim_amt      = 100u;    /* Stage 6 peak limiter depth (100 = full, unchanged default) */
    o->leslie_depth = 100u;    /* Stage 3 Leslie crossover+formant+delay wet amount (100 = full, unchanged default) */
    o->air_amt      = 5u;      /* AIR upper-mid/air shelf @ ~5 kHz (5 = flat, unchanged default) */
    o->horn_spd     = 7 * 311653;
    o->bass_spd     = 7 * 267131;
    o->horn_dl      = org_rot_dl[0];
    o->horn_dr      = org_rot_dr[0];
    o->bass_dl      = 24.0f;
    o->bass_dr      = 48.0f;
    o->cv_dl        = 20.0f;
    for (w = 0; w < ORG_NWHEELS; w++)
        o->w_ph[w] = (uint32_t)w * 2654435761u;
    organ_preset(o, 0);
}

void organ_set_drawbar(organ_state_t *o, int idx, int val0_8)
{
    if (idx < 0 || idx >= ORG_NDRAWBARS)
        return;
    o->p.drawbar[idx] = (uint8_t)dsp_clamp(val0_8, 0, 8);
}

void organ_set_rotary_mod(organ_state_t *o, int mod_0_127)
{
    o->rot_mod = (uint8_t)dsp_clamp(mod_0_127, 0, 127);
    o->p.rotary_fast = (o->rot_mod >= 64u) ? 1u : 0u;
}

void organ_bend(organ_state_t *o, uint32_t ratio_q16)
{
    o->bend_q16 = ratio_q16 ? ratio_q16 : 65536u;
}

void organ_note_on(organ_state_t *o, int key, int vel)
{
    int k = key - ORG_WHEEL0;
    if (vel <= 0) {
        organ_note_off(o, key);
        return;
    }
    if (k < 0 || k >= ORG_NKEYS)
        return;
    if (o->key_state[k] != 1u) {
        if (o->p.perc_on && o->held_count == 0u) {
            float p_base = (o->p.perc_soft ? 6.50f : 11.50f) * (float)(o->perc_vol > 100u ? 100u : o->perc_vol) * 0.01f;
            /* Compensate 2nd harmonic (4') sitting near Leslie crossover valley so 2nd & 3rd pop equally! */
            o->perc_env = o->p.perc_3rd ? p_base : (p_base * 1.40f);
        }
        o->click_env = 1.0f; /* trigger 2.7 ms woody palladium busbar contact click */
        o->held_count++;
    }
    o->key_state[k] = 1u;
}

void organ_note_off(organ_state_t *o, int key)
{
    int k = key - ORG_WHEEL0;
    if (k < 0 || k >= ORG_NKEYS)
        return;
    if (o->key_state[k] == 1u) {
        if (o->held_count > 0u)
            o->held_count--;
        o->key_state[k] = o->sustain ? 2u : 0u;
        if (!o->sustain && o->click_env < 0.50f)
            o->click_env = 0.50f; /* b042: authentic key-release contact click (was 0.35, 35%) */
    }
}

void organ_sustain(organ_state_t *o, int val_0_127)
{
    int on = (val_0_127 >= 64);
    int k;
    o->sustain = (uint8_t)on;
    if (!on) {
        for (k = 0; k < ORG_NKEYS; k++) {
            if (o->key_state[k] == 2u)
                o->key_state[k] = 0u;
        }
    }
}

void organ_enter_patch_remain(organ_state_t *o)
{
    (void)o;
}

void organ_shed(organ_state_t *o)
{
    int k;
    /* NEVER kill a currently held key (key_state == 1)! Only shed sustained/tail keys. */
    for (k = 0; k < ORG_NKEYS; k++) {
        if (o->key_state[k] == 3u || o->key_state[k] == 2u) {
            o->key_state[k] = 0u;
            return;
        }
    }
}

void organ_panic(organ_state_t *o)
{
    memset(o->key_state, 0, sizeof(o->key_state));
    memset(o->w_gain, 0, sizeof(o->w_gain));
    memset(o->w_start, 0, sizeof(o->w_start));
    memset(o->w_bpos, 0, sizeof(o->w_bpos));
    o->held_count = 0u;
    o->sustain    = 0u;
    o->perc_env   = 0.0f;
    o->click_env  = 0.0f;
}

int organ_active(const organ_state_t *o)
{
    int k, w, n = 0;
    for (k = 0; k < ORG_NKEYS; k++) {
        if (o->key_state[k])
            n++;
    }
    if (n > 0)
        return n > ORG_MAX_VOICES ? ORG_MAX_VOICES : n;
    for (w = 0; w < ORG_NWHEELS; w++) {
        if (o->w_gain[w] > 0.0005f || o->w_bpos[w] > 0u)
            return 1;
    }
    if (o->perc_env > 0.001f)
        return 1;
    return 0;
}

void organ_render_block(organ_state_t *o, int32_t *outL, int32_t *outR, int32_t gain_q15)
{
    float mono_f[DSP_BLOCK];
    float perc_f[DSP_BLOCK];
    float target[ORG_NWHEELS];
    float p_tgt[ORG_NWHEELS];
    float db_lin[ORG_NDRAWBARS];
    int active_db[ORG_NDRAWBARS];
    int ndb = 0, nkeys_down = 0, d, k, w, s;
    int perc_active = (o->p.perc_on && o->perc_env > 0.001f);
    int perc_semi = o->p.perc_3rd ? 19 : 12;
    int perc_dbi  = o->p.perc_3rd ? 4 : 3;
    int full_xt   = (o->max_voices > 8u); /* Auto-light crosstalk in Layer/Split to save CPU! */
    float xt_sc   = (float)(o->xt_leak > 100u ? 100u : o->xt_leak) * 0.028f; /* b045: +40% LEAK impact (was 0.02f) */
    float click_amt = (float)o->p.key_click * 0.01f;
    float kc_tgt, kc_cur, kc_step;
    int32_t drv = (int32_t)o->p.drive;
    float drv_t   = (float)drv * 0.01f;
    float drv_t2  = drv_t * drv_t;
    float drv_t3  = drv_t2 * drv_t;
    /* Progressive slow-opening curve: gentle & controllable from 0..45, singing crunch 45..75, roar 75..100 */
    float drv_pre = 0.85f + drv_t * 0.45f + drv_t2 * 2.80f + drv_t3 * 11.50f;
    float drv_out = 1.42f + drv_t * 0.28f;
    float drv_wet = drv_t * (0.22f + 0.78f * drv_t);
    float ts_bass = 0.55f + (float)(o->od_bass > 10u ? 10u : o->od_bass) * 0.09f;
    float ts_mid  = 0.55f + (float)(o->od_mid  > 10u ? 10u : o->od_mid)  * 0.09f;
    float ts_treb = 0.55f + (float)(o->od_treb > 10u ? 10u : o->od_treb) * 0.09f;

    if (gain_q15 <= 0)
        return;

    /* 1. Linear Hammond B3 drawbar transformer taps (0..8 -> 0.0..1.0); 1' muted when Percussion ON */
    for (d = 0; d < ORG_NDRAWBARS; d++) {
        uint8_t lv = o->p.drawbar[d] > 8 ? 8 : o->p.drawbar[d];
        if (d == 8 && o->p.perc_on)
            lv = 0;
        if (lv > 0) {
            active_db[ndb++] = d;
            db_lin[d] = (float)lv * 0.125f;
        }
    }

    /* 2. Accumulate pressed keys onto the 91 physical shared tonewheels with per-key B3 tapering
     *    + 3-path pruned crosstalk (auto-light in Layer/Split) + polyphonic Percussion bus */
    for (w = 0; w < ORG_NWHEELS; w++) {
        target[w] = 0.0f;
        p_tgt[w]  = 0.0f;
    }

    for (k = 0; k < ORG_NKEYS; k++) {
        if (o->key_state[k] == 0u)
            continue;
        if (o->key_state[k] == 3u)
            o->key_state[k] = 0u;
        nkeys_down++;
        {
            int midi = ORG_WHEEL0 + k;
            if (perc_active) {
                int pwh = note_to_wheel(midi + perc_semi);
                p_tgt[pwh] += key_taper_f(midi, perc_dbi);
                /* b041: low-mid "thump" at the note's own fundamental under the percussion ping,
                 * same decay envelope -- adds the body the bare 4'/2-2/3' harmonic was missing. */
                p_tgt[note_to_wheel(midi)] += key_taper_f(midi, perc_dbi) * 0.42f;
            }
            for (d = 0; d < ndb; d++) {
                int idx = active_db[d];
                int wh = note_to_wheel(midi + DRAWBAR_SEMI[idx]);
                float contrib = db_lin[idx] * key_taper_f(midi, idx) * B3_WHEEL_TAPER[wh];
                /* b043: +1 dB woody low-mid bump (200-800 Hz) on drawbars 1-4 (16',5-1/3',8',4') only */
                if (idx < 4)
                    contrib *= B3_WOODY_BUMP[wh];
                target[wh] += contrib;
                /* Physical 1955 Hammond B3 compartment (+/-48 bin) + wiring harness crosstalk (OrganVave model) */
                if (xt_sc > 0.0f) {
                    int n_xt = full_xt ? 8 : 3;
                    int xi;
                    float xk = contrib * (xt_sc * (0.0055f / 255.0f)); /* 50% -> -45 dBc, 100% -> -39 dBc authentic B3 */
                    for (xi = 0; xi < n_xt; xi++) {
                        uint8_t dst = B3_XT_MAP[wh][xi].dst;
                        if (dst < ORG_NWHEELS)
                            target[dst] += xk * (float)B3_XT_MAP[wh][xi].gain;
                    }
                }
            }
        }
    }

    /* 3. Authentic B3 key-count compression curve + Normal Percussion impedance dip */
    kc_tgt = (nkeys_down > 1) ? (1.0f / (1.0f + 0.08f * (float)(nkeys_down - 1))) : 1.0f;
    if (o->p.perc_on && !o->p.perc_soft)
        kc_tgt *= 0.55f; /* Authentic B3 Normal percussion impedance dip (-5.2 dB) for huge percussion pop */
    kc_cur  = o->key_comp;
    kc_step = (kc_tgt - kc_cur) * 0.0078125f;
    o->key_comp = kc_cur + kc_step * (float)DSP_BLOCK;

    /* 4. Render active tonewheels in single-precision float (FPU) with contact-bounce Key Click */
    for (s = 0; s < (int)DSP_BLOCK; s++) {
        mono_f[s] = 0.0f;
        perc_f[s] = 0.0f;
    }

    for (w = 0; w < ORG_NWHEELS; w++) {
        uint32_t inc = wheel_inc_of(w);
        float tgt = target[w];
        float pt  = p_tgt[w];
        float g0  = o->w_gain[w];
        uint8_t bp = o->w_bpos[w];
        if (o->bend_q16 != 65536u)
            inc = (inc >> 8) * (o->bend_q16 >> 8);
        if (tgt <= 0.0f && g0 <= 0.0005f && bp == 0u && pt <= 0.0f) {
            o->w_gain[w] = 0.0f;
            o->w_ph[w] += inc << 5;
            continue;
        }
        if (bp >= 5u && tgt > 0.0f) {
            /* b039: key re-struck during release -> restart attack from the current level (no swallowed note) */
            o->w_start[w] = g0;
            bp = 1u;
        } else if (tgt > 0.0f && bp == 0u && (g0 <= 0.0005f || tgt > g0 + 0.04f)) {
            /* b039: fresh contact click even with crosstalk residue on the wheel */
            o->w_start[w] = g0 > 0.0005f ? g0 : 0.0f;
            bp = 1u;
        } else if (tgt <= 0.0f && g0 > 0.0005f && bp == 0u) {
            o->w_start[w] = g0;
            bp = 5u;
        }
        {
            uint32_t ph = o->w_ph[w];
            if (bp >= 1u && bp <= 4u) {
                const int16_t *sh = B3_CLICK_ENV[w % 9];
                int base = (int)(bp - 1u) * 32;
                float g_base = o->w_start[w];
                float dg = tgt - g_base;
                for (s = 0; s < (int)DSP_BLOCK; s++) {
                    float t_lin = (float)(base + s + 1) * (1.0f / 128.0f);
                    float b_val = (float)sh[base + s] * (1.0f / 16384.0f);
                    float env   = t_lin + (b_val - t_lin) * click_amt;
                    float sv;
                    ph += inc;
                    sv = org_wheel_f(w, ph);
                    mono_f[s] += sv * (g_base + dg * env);
                    if (pt > 0.0f) perc_f[s] += org_sin_f(ph) * pt;
                }
                if (bp == 4u) { o->w_gain[w] = tgt; o->w_bpos[w] = 0u; }
                else { o->w_gain[w] = g_base + dg * ((float)bp * 0.25f); o->w_bpos[w] = (uint8_t)(bp + 1u); }
            } else if (bp >= 5u && bp <= 8u) {
                const int16_t *sh = B3_CLICK_ENV[w % 9];
                int base = (int)(bp - 5u) * 32;
                float g_from = o->w_start[w];
                float r_click = click_amt * 0.55f;
                for (s = 0; s < (int)DSP_BLOCK; s++) {
                    float t_lin = 1.0f - (float)(base + s + 1) * (1.0f / 128.0f);
                    float b_val = 1.0f - (float)sh[base + s] * (1.0f / 16384.0f);
                    float env   = t_lin + (b_val - t_lin) * r_click;
                    float sv;
                    ph += inc;
                    sv = org_wheel_f(w, ph);
                    mono_f[s] += sv * (g_from * env);
                    if (pt > 0.0f) perc_f[s] += org_sin_f(ph) * pt;
                }
                if (bp == 8u) { o->w_gain[w] = 0.0f; o->w_bpos[w] = 0u; }
                else { o->w_gain[w] = g_from * (1.0f - (float)(bp - 4u) * 0.25f); o->w_bpos[w] = (uint8_t)(bp + 1u); }
            } else {
                float step = (tgt - g0) * (1.0f / 32.0f);
                float g = g0;
                for (s = 0; s < (int)DSP_BLOCK; s++) {
                    float sv;
                    ph += inc;
                    sv = org_wheel_f(w, ph);
                    mono_f[s] += sv * g;
                    if (pt > 0.0f) perc_f[s] += org_sin_f(ph) * pt;
                    g += step;
                }
                o->w_gain[w] = tgt;
            }
            o->w_ph[w] = ph;
        }
    }

    /* 5. Polyphonic B3 Percussion bus (direct tonewheel sine, single-trigger envelope, DRY outside C/V!) */
    if (perc_active) {
        float pe = o->perc_env;
        float dec = (nkeys_down > 0) ? (o->p.perc_fast ? 0.9885f : 0.9972f) : 0.85f; /* Authentic B3: ~145ms FAST / ~600ms SLOW */
        for (s = 0; s < (int)DSP_BLOCK; s++)
            perc_f[s] = perc_f[s] * pe;
        o->perc_env = pe * dec;
        if (o->perc_env <= 0.001f)
            o->perc_env = 0.0f;
    }

    /* 6. Asymmetric Leslie 122 mechanical inertia:
     *    Horn: ~1.5s ramp-up (>>11), ~3.0s coast-down (>>12).
     *    Bass drum: ~3.0s ramp-up (>>12), ~1.5s brake-down (>>11). */
    {
        int32_t slow_dhz = o->rot_slow_dhz ? (int32_t)o->rot_slow_dhz : 7;
        int32_t fast_dhz = o->rot_fast_dhz ? (int32_t)o->rot_fast_dhz : 65;
        int32_t mod_eff  = (int32_t)o->rot_mod;
        int32_t dhz_q8, target_h, target_b, dh, db, sh, sb;
        if (o->p.rotary_fast && mod_eff == 0)
            mod_eff = 127;
        dhz_q8   = (slow_dhz << 8) + (((fast_dhz - slow_dhz) * mod_eff * 256) / 127);
        target_h = (dhz_q8 >> 8) * 311653 + (((dhz_q8 & 255) * 311653) >> 8);
        target_b = (dhz_q8 >> 8) * 267131 + (((dhz_q8 & 255) * 267131) >> 8);
        dh = target_h - o->horn_spd;
        db = target_b - o->bass_spd;
        sh = (dh >= 0) ? (dh >> 11) : (dh >> 12);
        if (sh == 0 && dh != 0) sh = dh > 0 ? 1 : -1;
        sb = (db >= 0) ? (db >> 12) : (db >> 11);
        if (sb == 0 && db != 0) sb = db > 0 ? 1 : -1;
        o->horn_spd += sh;
        o->bass_spd += sb;
        o->horn_ph  += (uint32_t)o->horn_spd;
        o->bass_ph  += (uint32_t)o->bass_spd;
    }

    /* 7. Scanner C/V + Optional Drive + 3D Multi-Tap Float Leslie 122 + Jensen V21 Horn + Cabinet */
    {
        static const float CV_DEPTH_F[7] = {0.0f, 2.5f, 4.0f, 6.0f, 2.5f, 4.5f, 6.5f};
        int32_t cv_m = o->cv_mode > 6 ? 6 : (int32_t)o->cv_mode;
        uint32_t ai = (o->horn_ph >> 24) & 255u;
        uint32_t ai1 = (ai + 1u) & 255u;
        float af = (float)((o->horn_ph >> 16) & 255u) * (1.0f / 256.0f);
        float b_sin_l = org_sin_f(o->bass_ph);
        float b_cos_l = org_sin_f(o->bass_ph + 0x40000000u);
        float b_sin_r = org_sin_f(o->bass_ph + 0x20000000u); /* 45-deg gentle spatial offset, IN-PHASE bass! */
        float b_cos_r = org_sin_f(o->bass_ph + 0x60000000u);
        float body_g  = 2.90f + (float)o->cab_body * 0.0182f; /* b045: +40% BODY impact (was 0.0130f) */
        /* Physical 256-angle interpolated Leslie 122 horn geometry */
        float am_l  = org_rot_aml[ai] + (org_rot_aml[ai1] - org_rot_aml[ai]) * af;
        float am_r  = org_rot_amr[ai] + (org_rot_amr[ai1] - org_rot_amr[ai]) * af;
        float ram_l = 0.11f;
        float ram_r = 0.11f;
        float bam_l = 0.68f + 0.44f * b_sin_l; /* ~12 dB living 15" bass drum modulation */
        float bam_r = 0.68f + 0.44f * b_sin_r;
        float hf_l  = org_rot_lpl[ai] + (org_rot_lpl[ai1] - org_rot_lpl[ai]) * af;
        float hf_r  = org_rot_lpr[ai] + (org_rot_lpr[ai1] - org_rot_lpr[ai]) * af;
        float bf_l  = 0.46f + 0.14f * b_sin_l;
        float bf_r  = 0.46f + 0.14f * b_sin_r;
        float tgt_dl  = org_rot_dl[ai] + (org_rot_dl[ai1] - org_rot_dl[ai]) * af;
        float tgt_dr  = org_rot_dr[ai] + (org_rot_dr[ai1] - org_rot_dr[ai]) * af;
        float tgt_bdl = 22.0f + 4.0f * b_cos_l;
        float tgt_bdr = 34.0f + 4.0f * b_cos_r;
        float cur_dl  = o->horn_dl;
        float cur_dr  = o->horn_dr;
        float cur_bdl = o->bass_dl;
        float cur_bdr = o->bass_dr;
        float step_dl  = (tgt_dl  - cur_dl)  * (1.0f / 32.0f);
        float step_dr  = (tgt_dr  - cur_dr)  * (1.0f / 32.0f);
        float step_bdl = (tgt_bdl - cur_bdl) * (1.0f / 32.0f);
        float step_bdr = (tgt_bdr - cur_bdr) * (1.0f / 32.0f);
        /* Woody Leslie 122 cabinet resonance (260 Hz, Q=1.0): ADDITIVE (0=OFF, 1..100 adds up to +9.2 dB) */
        int32_t ct = (int32_t)o->cab_tone;
        float wood_g = (ct > 0) ? ((float)ct * 0.0161f) : 0.0f; /* b045: +40% CAB impact (was 0.0115f) */
        /* AO-28 Pre-Leslie Warmth (0..100), Post-Leslie Tape (0..100), Stereo Width (0..100), Horn Bal (-6..+6 dB).
         * b045: +40% HORN impact -- +/-8.4 dB span (1.4 dB/step) instead of +/-6 dB (1 dB/step). */
        static const float HORN_DB[13] = {
            0.3802f, 0.4467f, 0.5248f, 0.6166f, 0.7244f, 0.8511f, 1.0000f,
            1.1749f, 1.3804f, 1.6218f, 1.9055f, 2.2387f, 2.6303f
        };
        float ao_amt   = (float)(o->pre_glue > 100u ? 100u : o->pre_glue) * 0.01f;
        float grit_amt = (float)(o->grit_amt > 100u ? 100u : o->grit_amt) * 0.01f;
        float ao_comp  = 1.0f / (1.0f + 0.504f * ao_amt); /* tracks the WOOD stage's output gain below */
        /* Inverted TAPE: 100 = wide open (bypass), 0 = warm closed roll-off (~2.6 kHz) */
        float tape_amt = (float)(100u - (o->tape_warm > 100u ? 100u : o->tape_warm)) * 0.01f;
        /* b045: +40% TAPE impact, floor-clamped so the one-pole LP coefficient never goes <= 0 */
        float tape_a   = 1.0f - tape_amt * 1.008f;
        if (tape_a < 0.05f) tape_a = 0.05f;
        float tape_sat = 0.126f * tape_amt;       /* b045: +40% (was 0.09f) */
        float tape_mkp = 1.0f + 0.084f * tape_amt; /* b045: +40% (was 0.06f) */
        float perc_kc  = (nkeys_down > 1) ? (1.0f / (1.0f + 0.18f * (float)(nkeys_down - 1))) : 1.0f;
        /* b045: +40% WIDTH impact -- up to 1.4x the natural Leslie stereo image (was capped at 1.0x) */
        float width_g  = (float)(o->rot_width > 100u ? 100u : o->rot_width) * 0.014f;
        float horn_g   = 1.45f * HORN_DB[o->horn_bal > 12u ? 12u : o->horn_bal];
        float rot_comp = 1.0f / (1.0f + 0.00448f * (float)(o->cab_body > 100u ? 100u : o->cab_body)
                                      + 0.063f * (float)(o->horn_bal > 6u ? (o->horn_bal - 6u) : 0u));
        float cab_comp = (ct > 0) ? (1.0f / (1.0f + 0.20f * wood_g)) : 1.0f;
        float lim_g    = (o->out_lim > 0.01f && o->out_lim <= 1.0f) ? o->out_lim : 1.0f;
        /* Character screen: live-tunable depth of 3 formerly-fixed stages (100 = unchanged default) */
        float glue_scale = (float)(o->glue_amt > 100u ? 100u : o->glue_amt) * 0.01f;
        float lim_scale  = (float)(o->lim_amt  > 100u ? 100u : o->lim_amt)  * 0.01f;
        float lesl_scale = (float)(o->leslie_depth > 100u ? 100u : o->leslie_depth) * 0.01f;
        /* AIR shelf gain: 0 = -0.8x cut (closed), 5 = 1.0x flat (unchanged default), 10 = 1.8x boost (open) */
        float air_gain = 1.0f + ((float)(o->air_amt > 10u ? 10u : o->air_amt) - 5.0f) * 0.16f;
        int is_jcm     = (o->od_type != 0u);
        float cv_tgt, cv_cur, cv_step;

        o->cv_ph += 21474836u; /* 6.89 Hz B3 Scanner */
        cv_tgt  = 20.0f + org_sin_f(o->cv_ph) * CV_DEPTH_F[cv_m];
        cv_cur  = o->cv_dl;
        cv_step = (cv_tgt - cv_cur) * (1.0f / 32.0f);

        for (s = 0; s < (int)DSP_BLOCK; s++) {
            float kc = kc_cur + kc_step * (float)s;
            float x  = mono_f[s] * kc;
            float l, r;

            /* Stage 0: B3 Scanner Vibrato / Chorus (Manuals ONLY; Percussion stays DRY!) */
            if (cv_m > 0) {
                float wet;
                cv_cur += cv_step;
                o->cv_dly[o->cv_pos] = x;
                wet = read_dly_f(o->cv_dly, o->cv_pos, 63u, cv_cur);
                o->cv_pos = (uint8_t)((o->cv_pos + 1u) & 63u);
                o->cv_lp  += (wet - o->cv_lp) * 0.48f;
                x = (cv_m >= 4) ? ((x + o->cv_lp) * 0.78f) : o->cv_lp;
            }
            /* Mix DRY Percussion right after Scanner C/V (NEVER attenuated by Normal-mode -3.5 dB drawbar dip!) */
            x += perc_f[s] * perc_kc;

            /* Authentic 0.55-4.0 kHz woody palladium busbar Key Click transient (2.7 ms, zero idle CPU).
             * b041: lower corner dropped from ~1.2 kHz to ~0.55 kHz for low-mid body under the snap. */
            if (o->click_env > 0.002f && click_amt > 0.0f) {
                uint32_t r = o->click_rng;
                float wn, ck;
                r ^= r << 13; r ^= r >> 17; r ^= r << 5;
                o->click_rng = r;
                wn = (float)((int32_t)(r >> 16) - 32768) * (1.0f / 32768.0f);
                o->click_lp    += (wn - o->click_lp) * 0.44f;         /* ~4.0 kHz LP (no harsh 8-12 kHz hiss) */
                o->click_hp_lp += (o->click_lp - o->click_hp_lp) * 0.075f; /* ~0.55 kHz HP (woody 0.55-4 kHz band) */
                ck = (o->click_lp - o->click_hp_lp) * o->click_env * click_amt;
                o->click_env *= 0.985f; /* ~4.5 ms 9-contact palladium bounce burst */
                x += ck * 2.55f; /* b041: gain trimmed down from 3.20 since the wider band carries more noise energy */
            }

            /* Stage 1: Clean float scale with +3 dB transient headroom so Percussion pops near 0 dBFS cleanly */
            x *= 1220.0f;

            /* Stage 2a: Soft "glue" preamp -- always runs now (independent of DRIVE), giving a gentle
             * pre-compression/cohesion feel before the chosen AMP/DRIVE stage. Previously this
             * alternated with AMP/DRIVE (only ran when drive=0); decoupled per user request so the
             * two no longer fight for the same slot. */
            {
                float u = x * (1.0f / 11000.0f);
                float ub = u + 0.07f;
                float t = ub / (1.0f + 0.22f * org_abs_f(ub)) - 0.068927f; /* b039: 6550 + transformer glue */
                float glued = t * 11000.0f;
                x = x + (glued - x) * glue_scale; /* Character screen: 0 = bypass, 100 = unchanged default */
            }

            /* Stage 2b: 2x-Oversampled Overdrive (Leslie 122 or Marshall Major 200W) + 3-Band Tone Stack */
            if (drv > 0) {
                float sat = organ_overdrive_2x(o, x, drv_pre, drv_out, ts_bass, ts_mid, ts_treb, is_jcm);
                x = x + (sat - x) * drv_wet;
            } else {
                o->od_prev_x = x * (1.0f / 8192.0f); /* keeps the 2x upsampler's history warm for next time */
            }

            /* Stage 3: True 2-Pole Leslie 122 Crossover (225 Hz 15" Drum LP + 720 Hz Jensen V21 Horn HP).
             * Tight 400-500 Hz scoop (b033 low-mid), +3.5 dB @ 1.56 kHz + silky >4.5 kHz air!
             * dry_x snapshot lets the Character screen's "lesdpth" blend Stage 3 back toward the
             * flat direct preamp tone without disturbing the independent cab/tape stages below. */
            float dry_x = x;
            if (o->p.rotary_on) {
                o->xover_lp  += (x - o->xover_lp)  * 0.036f; /* ~225 Hz stage 1 (tight b033 low-mid) */
                o->xover_lp2 += (o->xover_lp - o->xover_lp2) * 0.036f; /* 12 dB/oct tight 15" drum LP */
                o->xover_hp  += (x - o->xover_hp)  * 0.098f; /* ~720 Hz horn HP corner */
                {
                    float lp = o->xover_lp2 * body_g;
                    float hp = x - o->xover_hp;
                    /* Jensen V21 vocal horn formant: +3.5 dB @ 1.56 kHz (Q=1.35) + silky +2.5 dB Air Shelf (>4.5 kHz) */
                    float jh = 1.031523f * hp + o->jensen_z1;
                    float hd_l, hd_r, rf1_l, rf1_r, rf2_l, rf2_r, bd_l, bd_r;
                    o->jensen_z1 = -1.832391f * hp + 1.832391f * jh + o->jensen_z2;
                    o->jensen_z2 =  0.847350f * hp - 0.878873f * jh;
                    o->horn_air_lp += (jh - o->horn_air_lp) * 0.52f; /* b040: gentler Jensen roll-off, keeps 4-6 kHz definition */
                    jh = 0.50f * jh + 0.50f * o->horn_air_lp;
                    jh *= horn_g; /* balanced horn-to-drum ratio (-6..+6 dB via HORN control) */

                    cur_dl  += step_dl;  cur_dr  += step_dr;
                    cur_bdl += step_bdl; cur_bdr += step_bdr;
                    o->horn_dly[o->rot_pos & 511u] = jh;
                    o->bass_dly[o->rot_pos & 127u] = lp;
                    /* Direct front horn lobes through 5-tap directional Jensen V21 FIR per angle */
                    hd_l  = read_dly_fir5(o->horn_dly, (uint16_t)(o->rot_pos & 511u), 511u, cur_dl, org_fir_l[ai]);
                    hd_r  = read_dly_fir5(o->horn_dly, (uint16_t)(o->rot_pos & 511u), 511u, cur_dr, org_fir_r[ai]);
                    /* Side & rear wooden cabinet reflections (2.4 ms & 5.2 ms in 512-sample line) */
                    rf1_l = read_dly_f(o->horn_dly, (uint16_t)(o->rot_pos & 511u), 511u, cur_dr + 106.0f);
                    rf1_r = read_dly_f(o->horn_dly, (uint16_t)(o->rot_pos & 511u), 511u, cur_dl + 118.0f);
                    rf2_l = read_dly_f(o->horn_dly, (uint16_t)(o->rot_pos & 511u), 511u, cur_dl + 228.0f);
                    rf2_r = read_dly_f(o->horn_dly, (uint16_t)(o->rot_pos & 511u), 511u, cur_dr + 214.0f);
                    /* Solid IN-PHASE 15" bass rotor taps (zero low-end mono cancellation!) */
                    bd_l  = read_dly_f(o->bass_dly, (uint16_t)(o->rot_pos & 127u), 127u, cur_bdl);
                    bd_r  = read_dly_f(o->bass_dly, (uint16_t)(o->rot_pos & 127u), 127u, cur_bdr);
                    o->rot_pos = (uint16_t)((o->rot_pos + 1u) & 511u);

                    o->horn_lp_l += (hd_l - o->horn_lp_l) * hf_l;
                    o->horn_lp_r += (hd_r - o->horn_lp_r) * hf_r;
                    o->refl_lp_l += ((rf1_l * 0.65f + rf2_l * 0.35f) - o->refl_lp_l) * 0.26f;
                    o->refl_lp_r += ((rf1_r * 0.65f + rf2_r * 0.35f) - o->refl_lp_r) * 0.26f;
                    o->bass_lp_l += (bd_l - o->bass_lp_l) * bf_l;
                    o->bass_lp_r += (bd_r - o->bass_lp_r) * bf_r;

                    /* Authentic Leslie 122 stereo image: solid in-phase bass drum + wide stereo horn */
                    l = (o->bass_lp_l * bam_l + o->horn_lp_l * am_l + o->refl_lp_l * ram_l) * rot_comp;
                    r = (o->bass_lp_r * bam_r + o->horn_lp_r * am_r + o->refl_lp_r * ram_r) * rot_comp;
                }
            } else {
                /* Rotary OFF: 100% flat direct B3 preamp output (all 9 drawbars flat at C4) */
                l = r = x;
            }
            if (o->p.rotary_on && lesl_scale < 0.999f) {
                l = dry_x + (l - dry_x) * lesl_scale;
                r = dry_x + (r - dry_x) * lesl_scale;
            }

            /* Stage 4: Multi-Resonant Leslie 122 Wooden Cabinet (3 parallel formants: 240 Hz Wood Box +
             * 980 Hz Cabinet Louvers + 2150 Hz Horn Edge Diffraction) — rich real-cabinet body! */
            if (ct > 0) {
                float w1l =  0.0084745f * l + o->cab_lp_l;
                float w1r =  0.0084745f * r + o->cab_lp_r;
                float w2l =  0.0372203f * l + o->cab_m1_l;
                float w2r =  0.0372203f * r + o->cab_m1_r;
                float w3l =  0.1039287f * l + o->cab_h1_l;
                float w3r =  0.1039287f * r + o->cab_h1_r;
                o->cab_lp_l  =  1.9818919f * w1l + o->cab_lp2_l;
                o->cab_lp2_l = -0.0084745f * l   - 0.9830511f * w1l;
                o->cab_lp_r  =  1.9818919f * w1r + o->cab_lp2_r;
                o->cab_lp2_r = -0.0084745f * r   - 0.9830511f * w1r;
                o->cab_m1_l  =  1.9068200f * w2l + o->cab_m2_l;
                o->cab_m2_l  = -0.0372203f * l   - 0.9255594f * w2l;
                o->cab_m1_r  =  1.9068200f * w2r + o->cab_m2_r;
                o->cab_m2_r  = -0.0372203f * r   - 0.9255594f * w2r;
                o->cab_h1_l  =  1.7087161f * w3l + o->cab_h2_l;
                o->cab_h2_l  = -0.1039287f * l   - 0.7921425f * w3l;
                o->cab_h1_r  =  1.7087161f * w3r + o->cab_h2_r;
                o->cab_h2_r  = -0.1039287f * r   - 0.7921425f * w3r;
                l = (l + (w1l * 0.30f + w2l * 0.45f + w3l * 0.55f) * wood_g) * cab_comp;
                r = (r + (w1r * 0.30f + w2r * 0.45f + w3r * 0.55f) * wood_g) * cab_comp;
            } else {
                o->cab_lp_l = o->cab_lp2_l = o->cab_m1_l = o->cab_m2_l = o->cab_h1_l = o->cab_h2_l = 0.0f;
                o->cab_lp_r = o->cab_lp2_r = o->cab_m1_r = o->cab_m2_r = o->cab_h1_r = o->cab_h2_r = 0.0f;
            }

            /* Stage 4c: WOOD Post-Cabinet Warmth (250-850 Hz body + H2 harmonics up to ~1.7 kHz), stereo --
             * moved here (after CAB) per user request; modeled on the real Hammond AO-28 tube preamp box.
             * Runs on L/R independently so the Leslie/cabinet stereo image carries through unchanged. */
            if (ao_amt > 0.0f) {
                float xnl = l * (1.0f / 12288.0f);
                float xnr = r * (1.0f / 12288.0f);
                float ao_hp_l, ao_hp_r, h2_raw_l, h2_raw_r, h2_ac_l, h2_ac_r;
                o->ao_hp_lp_l += (xnl - o->ao_hp_lp_l) * 0.034992f; /* 250 Hz HPF corner */
                o->ao_hp_lp_r += (xnr - o->ao_hp_lp_r) * 0.034992f;
                ao_hp_l = xnl - o->ao_hp_lp_l;
                ao_hp_r = xnr - o->ao_hp_lp_r;
                o->ao_lp_l += (ao_hp_l - o->ao_lp_l) * 0.114059f; /* 850 Hz LPF corner */
                o->ao_lp_r += (ao_hp_r - o->ao_lp_r) * 0.114059f;
                h2_raw_l = o->ao_lp_l * o->ao_lp_l * 0.44f;
                h2_raw_r = o->ao_lp_r * o->ao_lp_r * 0.44f;
                h2_ac_l = h2_raw_l - o->ao_dc_x_l + 0.9974f * o->ao_dc_y_l; /* 18 Hz DC block */
                h2_ac_r = h2_raw_r - o->ao_dc_x_r + 0.9974f * o->ao_dc_y_r;
                o->ao_dc_x_l = h2_raw_l; o->ao_dc_y_l = h2_ac_l;
                o->ao_dc_x_r = h2_raw_r; o->ao_dc_y_r = h2_ac_r;
                l = (l + (o->ao_lp_l * 0.672f + h2_ac_l * 0.952f) * (12288.0f * ao_amt)) * ao_comp;
                r = (r + (o->ao_lp_r * 0.672f + h2_ac_r * 0.952f) * (12288.0f * ao_amt)) * ao_comp;
            }

            /* Stage 4d: GRIT Guitar-Speaker Cone-Breakup Crunch (1.5-4 kHz, odd/3rd-harmonic), stereo --
             * cubic shaping needs no DC blocker since an odd function of a zero-mean signal has no DC term. */
            if (grit_amt > 0.0f) {
                float xnl = l * (1.0f / 12288.0f);
                float xnr = r * (1.0f / 12288.0f);
                float gh_l, gh_r, cube_l, cube_r;
                float grit_comp = 1.0f / (1.0f + 0.18f * grit_amt); /* gentle: edge, not loudness loss */
                o->grit_hp_lp_l += (xnl - o->grit_hp_lp_l) * 0.192420f; /* 1.5 kHz HPF corner */
                o->grit_hp_lp_r += (xnr - o->grit_hp_lp_r) * 0.192420f;
                gh_l = xnl - o->grit_hp_lp_l;
                gh_r = xnr - o->grit_hp_lp_r;
                o->grit_lp_l += (gh_l - o->grit_lp_l) * 0.434420f; /* 4 kHz LPF corner, caps the 1.5-4 kHz band */
                o->grit_lp_r += (gh_r - o->grit_lp_r) * 0.434420f;
                cube_l = o->grit_lp_l * o->grit_lp_l * o->grit_lp_l;
                cube_r = o->grit_lp_r * o->grit_lp_r * o->grit_lp_r;
                l = (l + cube_l * 14.0f * (12288.0f * grit_amt)) * grit_comp; /* gentle crunch, not a distortion */
                r = (r + cube_r * 14.0f * (12288.0f * grit_amt)) * grit_comp;
            }

            /* Stage 4a: Stereo Close-Mic Cabinet/Room Early Reflections (9.3 / 13.7 / 17.9 / 22.1 ms) */
            if (o->p.rotary_on) {
                uint16_t ep = o->er_pos & 1023u;
                float mono_in = 0.5f * (l + r);
                float t0, t1, t2, t3, er_l, er_r, er_g;
                o->er_lp += (mono_in - o->er_lp) * 0.42f; /* ~3.8 kHz warm wood/room damping */
                org_er_buf[ep] = dsp_sat16((int32_t)o->er_lp);
                t0 = (float)org_er_buf[(ep - 410u) & 1023u]; /*  9.3 ms */
                t1 = (float)org_er_buf[(ep - 604u) & 1023u]; /* 13.7 ms */
                t2 = (float)org_er_buf[(ep - 789u) & 1023u]; /* 17.9 ms */
                t3 = (float)org_er_buf[(ep - 975u) & 1023u]; /* 22.1 ms */
                o->er_pos = (uint16_t)((ep + 1u) & 1023u);
                er_l = t0 * 0.30f + t2 * 0.20f; /* b039: positive taps, mono-safe (no comb cancellation) */
                er_r = t1 * 0.30f + t3 * 0.20f;
                er_g = 0.06f * (0.35f + 0.65f * width_g);
                l += er_l * er_g;
                r += er_r * er_g;
            }

            /* Stage 4b: Leslie Stereo Width (0% Mono -> 100% Full 180-deg 3D -> 140% b045 wide-enhance).
             * b045: width_g can now exceed 1.0 (+40% impact), so this always runs (was gated < 0.99f,
             * which was only ever a no-op skip at the untouched default 1.0x). */
            {
                float mid = 0.5f * (l + r);
                float sid = 0.5f * (l - r) * width_g;
                l = mid + sid;
                r = mid - sid;
            }

            /* Stage 5: Post-Leslie Magnetic Tape (silky HF roll-off down to ~2.6 kHz + clean velvet glue) */
            if (tape_amt > 0.0f) {
                o->tape_lp_l += (l - o->tape_lp_l) * tape_a;
                o->tape_lp_r += (r - o->tape_lp_r) * tape_a;
                l = (o->tape_lp_l * tape_mkp) / (1.0f + tape_sat * org_abs_f(o->tape_lp_l * (1.0f / 16384.0f)));
                r = (o->tape_lp_r * tape_mkp) / (1.0f + tape_sat * org_abs_f(o->tape_lp_r * (1.0f / 16384.0f)));
            } else {
                o->tape_lp_l = l;
                o->tape_lp_r = r;
            }

            /* Stage 5b: AIR upper-mid/air shelf (~5 kHz corner), stereo -- opens or closes the
             * brightness/"air" sensation above the shelf; 5 = flat (default, unchanged sound). */
            {
                float high_l, high_r;
                o->air_lp_l += (l - o->air_lp_l) * 0.5095f;
                o->air_lp_r += (r - o->air_lp_r) * 0.5095f;
                high_l = l - o->air_lp_l;
                high_r = r - o->air_lp_r;
                l = o->air_lp_l + high_l * air_gain;
                r = o->air_lp_r + high_r * air_gain;
            }

            /* Stage 6: Transparent Stereo Envelope Peak Limiter (-1.2 dBFS ceiling, 0% hard-clip, ~80 ms release).
             * Character screen's "limit" blends the applied gain reduction toward unity (0 = bypassed here;
             * the master-bus limiter in stage_fx.c still guards the final output either way). */
            {
                float pk = org_abs_f(l);
                float pr = org_abs_f(r);
                float g_app;
                if (pr > pk) pk = pr;
                if (pk * lim_g > 28500.0f)
                    lim_g = 28500.0f / pk;
                else
                    lim_g += (1.0f - lim_g) * 0.00028f;
                g_app = 1.0f + (lim_g - 1.0f) * lim_scale;
                l *= g_app;
                r *= g_app;
            }

            outL[s] += (dsp_sat16((int32_t)l) * gain_q15) >> 12;
            outR[s] += (dsp_sat16((int32_t)r) * gain_q15) >> 12;
        }
        o->out_lim = lim_g;
        o->horn_dl = cur_dl;
        o->horn_dr = cur_dr;
        o->bass_dl = cur_bdl;
        o->bass_dr = cur_bdr;
        o->cv_dl   = cv_cur;
    }
}
