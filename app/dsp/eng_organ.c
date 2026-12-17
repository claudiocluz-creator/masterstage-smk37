/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Authentic 91-Tonewheel Hammond B3 & 3D Leslie 122 Engine.
 * Clean-room single-precision FPU tonewheel + 3D multi-tap Leslie 122 (zero double, zero inline 64-bit multiplies). */
#include <string.h>
#include "dsp_math.h"
#include "eng_organ.h"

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
static float org_atk_hd[8][128] ORG_POOL_ATTR;
static float org_fir_l[256][5]  ORG_POOL_ATTR; /* 5-tap directional Jensen V21 horn FIR per angle L (5 KB) */
static float org_fir_r[256][5]  ORG_POOL_ATTR; /* 5-tap directional Jensen V21 horn FIR per angle R (5 KB) */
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
    uint32_t seed = 0x51A7B301u;
    int i, c;
    if (org_tables_ready)
        return;
    /* 1. Build 8 HD 128-sample (2.9 ms) contact-bounce curves with authentic palladium chatter bursts */
    for (c = 0; c < 8; c++) {
        int burst_len = 20 + (c * 9); /* 20..83 samples (~0.45..1.9 ms burst) */
        for (i = 0; i < 128; i++) {
            float t = (float)(i + 1) * (1.0f / 128.0f);
            float v = t;
            seed = seed * 1664525u + 1013904223u;
            if (i < burst_len) {
                float r = (float)((int32_t)((seed >> 16) & 255u) - 128) * (1.0f / 128.0f);
                /* Sharp electrical contact chatter (0..1.35) -> authentic 2-10 kHz key click */
                v = 0.45f + 0.45f * t + r * 0.72f * (1.0f - (float)i / (float)burst_len);
                if (v < 0.0f) v = 0.0f;
                if (v > 1.35f) v = 1.35f;
            } else {
                v = 0.85f + 0.15f * ((float)(i - burst_len) / (float)(128 - burst_len));
            }
            org_atk_hd[c][i] = v;
        }
    }
    /* 2. Build 256-angle physical Leslie 122 horn geometry:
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
        org_rot_aml[i] = 0.56f + 0.50f * dir_l;
        org_rot_amr[i] = 0.56f + 0.50f * dir_r;
        org_rot_lpl[i] = 0.50f + 0.42f * dir_l; /* 0.08 rear wood shadow .. 0.92 open 5 kHz on-axis */
        org_rot_lpr[i] = 0.50f + 0.42f * dir_r;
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
    o->rot_slow_dhz = 7u;      /* Authentic Leslie 122 Chorale Slow = 0.7 Hz (~42 RPM) */
    o->rot_fast_dhz = 65u;     /* Authentic Leslie 122 Tremolo Fast = 6.5 Hz (390 RPM) */
    o->pre_glue     = 35u;     /* AO-28 Pre-Leslie Warmth (0..100) */
    o->cab_tone     = 62u;     /* Additive Woody Cab 260 Hz resonance (+4.5 dB) */
    o->cab_body     = 45u;     /* 15-inch woody cabinet body */
    o->tape_warm    = 10u;     /* Post-Leslie Tape silky HF roll-off (0..100, 10 keeps 5 kHz open) */
    o->rot_width    = 100u;    /* Leslie stereo width: 100% = full 180 deg 3D */
    o->horn_bal     = 6u;      /* Horn balance: 6 = 0 dB (-6..+6 dB) */
    o->xt_leak      = 50u;     /* B3 magnetic crosstalk leakage (50 = authentic -48 dB) */
    o->od_type      = 0u;      /* 0 = Leslie 122 Tube, 1 = Marshall Major 200W (Jon Lord) */
    o->od_bass      = 5u;      /* 3-Band Overdrive Tone Stack: 5 = flat (0..10) */
    o->od_mid       = 5u;
    o->od_treb      = 5u;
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
            int semi = o->p.perc_3rd ? 19 : 12;
            o->perc_wheel = (uint8_t)note_to_wheel(key + semi);
            o->perc_env   = o->p.perc_soft ? 1.63f : 2.97f; /* +1 dB authentic B3 percussion pop */
            o->perc_z1    = org_sin_f(o->w_ph[o->perc_wheel]);
        }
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
    for (k = 0; k < ORG_NKEYS; k++) {
        if (o->key_state[k] == 2u || o->key_state[k] == 1u) {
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
    o->perc_z1    = 0.0f;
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
    float xt_sc   = (float)(o->xt_leak > 100u ? 100u : o->xt_leak) * 0.02f; /* 50 -> 1.0x (-48 dB) */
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
            }
            for (d = 0; d < ndb; d++) {
                int idx = active_db[d];
                int wh = note_to_wheel(midi + DRAWBAR_SEMI[idx]);
                float contrib = db_lin[idx] * key_taper_f(midi, idx);
                target[wh] += contrib;
                /* Path 1: Warm B3 Tonewheel H2 & Compartment Leakage (70% VB3 analog density @ LEAK=50):
                 * - Low/mid drawbars (16', 5-1/3', 8', 4'): rich H2 (~-31 dBc) + subtle lower-compartment warmth
                 * - Upper drawbars (2-2/3'..1'): musical H2 (~-36 dBc) + wiring/terminal-strip sheen */
                if (xt_sc > 0.0f) {
                    float h2_c = (idx <= 3) ? 0.026f : 0.015f;
                    if (wh + 12 < ORG_NWHEELS)
                        target[wh + 12] += contrib * (h2_c * xt_sc);
                    if (idx >= 1 && idx <= 3 && wh >= 12)
                        target[wh - 12] += contrib * (0.012f * xt_sc);
                    /* Paths 2 & 3 (Single mode only): Wiring + Terminal strip leakage */
                    if (full_xt) {
                        if (wh + 19 < ORG_NWHEELS)
                            target[wh + 19] += contrib * (0.0045f * xt_sc);
                        if (wh + 24 < ORG_NWHEELS)
                            target[wh + 24] += contrib * (0.0055f * xt_sc);
                    }
                }
            }
        }
    }

    /* 3. Authentic B3 key-count compression curve + Normal Percussion impedance dip */
    kc_tgt = (nkeys_down > 1) ? (1.0f / (1.0f + 0.08f * (float)(nkeys_down - 1))) : 1.0f;
    if (o->p.perc_on && !o->p.perc_soft)
        kc_tgt *= 0.65f;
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
        if (g0 <= 0.0005f && tgt > 0.0f && bp == 0u) {
            o->w_start[w] = 0.0f;
            bp = 1u;
        } else if (tgt <= 0.0f && g0 > 0.0005f && bp == 0u) {
            o->w_start[w] = g0;
            bp = 5u;
        }
        {
            uint32_t ph = o->w_ph[w];
            if (bp >= 1u && bp <= 4u) {
                const float *sh = org_atk_hd[w & 7];
                int base = (int)(bp - 1u) * 32;
                float g_base = o->w_start[w];
                float dg = tgt - g_base;
                for (s = 0; s < (int)DSP_BLOCK; s++) {
                    float t_lin = (float)(base + s + 1) * (1.0f / 128.0f);
                    float b_val = sh[base + s];
                    float env   = t_lin + (b_val - t_lin) * click_amt;
                    float sv;
                    ph += inc;
                    sv = org_sin_f(ph);
                    mono_f[s] += sv * (g_base + dg * env);
                    if (pt > 0.0f) perc_f[s] += sv * pt;
                }
                if (bp == 4u) { o->w_gain[w] = tgt; o->w_bpos[w] = 0u; }
                else { o->w_gain[w] = g_base + dg * ((float)bp * 0.25f); o->w_bpos[w] = (uint8_t)(bp + 1u); }
            } else if (bp >= 5u && bp <= 8u) {
                const float *sh = org_atk_hd[w & 7];
                int base = (int)(bp - 5u) * 32;
                float g_from = o->w_start[w];
                float r_click = click_amt * 0.5f;
                for (s = 0; s < (int)DSP_BLOCK; s++) {
                    float t_lin = 1.0f - (float)(base + s + 1) * (1.0f / 128.0f);
                    float b_val = 1.0f - sh[base + s];
                    float env   = t_lin + (b_val - t_lin) * r_click;
                    float sv;
                    ph += inc;
                    sv = org_sin_f(ph);
                    mono_f[s] += sv * (g_from * env);
                    if (pt > 0.0f) perc_f[s] += sv * pt;
                }
                if (bp == 8u) { o->w_gain[w] = 0.0f; o->w_bpos[w] = 0u; }
                else { o->w_gain[w] = g_from * (1.0f - (float)(bp - 4u) * 0.25f); o->w_bpos[w] = (uint8_t)(bp + 1u); }
            } else {
                float step = (tgt - g0) * (1.0f / 32.0f);
                float g = g0;
                for (s = 0; s < (int)DSP_BLOCK; s++) {
                    float sv;
                    ph += inc;
                    sv = org_sin_f(ph);
                    mono_f[s] += sv * g;
                    if (pt > 0.0f) perc_f[s] += sv * pt;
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
        float dec = (nkeys_down > 0) ? (o->p.perc_fast ? 0.9968f : 0.9990f) : 0.85f;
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
        float body_g  = 2.10f + (float)o->cab_body * 0.0130f;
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
        /* Woody Leslie 122 cabinet resonance (260 Hz, Q=1.0): ADDITIVE (0=OFF, 1..100 adds up to +6.6 dB) */
        int32_t ct = (int32_t)o->cab_tone;
        float wood_g = (ct > 0) ? ((float)ct * 0.0115f) : 0.0f;
        /* AO-28 Pre-Leslie Warmth (0..100), Post-Leslie Tape (0..100), Stereo Width (0..100), Horn Bal (-6..+6 dB) */
        static const float HORN_DB[13] = {
            0.501f, 0.562f, 0.631f, 0.708f, 0.794f, 0.891f, 1.000f,
            1.122f, 1.259f, 1.413f, 1.585f, 1.778f, 1.995f
        };
        float ao_amt   = (float)(o->pre_glue > 100u ? 100u : o->pre_glue) * 0.01f;
        float ao_comp  = 1.0f / (1.0f + 0.18f * ao_amt);
        float tape_amt = (float)(o->tape_warm > 100u ? 100u : o->tape_warm) * 0.01f;
        float tape_a   = 1.0f - tape_amt * 0.72f; /* analog 15/7.5 ips tape roll-off down to ~2.6 kHz @ 100% */
        float tape_sat = 0.09f * tape_amt;        /* clean velvet magnetic hysteresis (zero fuzz @ 100%) */
        float tape_mkp = 1.0f + 0.06f * tape_amt; /* gentle makeup gain so TAPE stays full & warm */
        float perc_kc  = (nkeys_down > 1) ? (1.0f / (1.0f + 0.18f * (float)(nkeys_down - 1))) : 1.0f;
        float width_g  = (float)(o->rot_width > 100u ? 100u : o->rot_width) * 0.01f;
        float horn_g   = 0.78f * HORN_DB[o->horn_bal > 12u ? 12u : o->horn_bal];
        float rot_comp = 1.0f / (1.0f + 0.0032f * (float)(o->cab_body > 100u ? 100u : o->cab_body)
                                      + 0.045f * (float)(o->horn_bal > 6u ? (o->horn_bal - 6u) : 0u));
        float cab_comp = (ct > 0) ? (1.0f / (1.0f + 0.34f * wood_g)) : 1.0f;
        float lim_g    = (o->out_lim > 0.01f && o->out_lim <= 1.0f) ? o->out_lim : 1.0f;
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

            /* Stage 1: Clean float scale matched to OrganVave/B3 headroom (zero clipping with Woody Cab boost) */
            x *= 1520.0f;

            /* Stage 1b: AO-28 Pre-Leslie Tube Warmth (clean band-limited <650 Hz H2 + low-mid body, constant loudness) */
            if (ao_amt > 0.0f) {
                float xn = x * (1.0f / 12288.0f);
                float h2_raw, h2_ac;
                o->ao_lp += (xn - o->ao_lp) * 0.088f; /* ~650 Hz LP -> zero high-frequency IMD2 */
                h2_raw = o->ao_lp * o->ao_lp * 0.18f;
                h2_ac  = h2_raw - o->ao_dc_x + 0.9974f * o->ao_dc_y; /* 18 Hz DC block */
                o->ao_dc_x = h2_raw;
                o->ao_dc_y = h2_ac;
                x = (x + (o->ao_lp * 0.22f + h2_ac * 0.32f) * (12288.0f * ao_amt)) * ao_comp;
            }

            /* Stage 2: 2x-Oversampled Overdrive (Leslie 122 or Marshall JCM900) + 3-Band Tone Stack */
            if (drv > 0) {
                float sat = organ_overdrive_2x(o, x, drv_pre, drv_out, ts_bass, ts_mid, ts_treb, is_jcm);
                x = x + (sat - x) * drv_wet;
            } else {
                o->od_prev_x = x * (1.0f / 8192.0f);
            }

            /* Stage 3: True 2-Pole Leslie 122 Crossover (285 Hz 15" Drum LP + 990 Hz Jensen V21 Horn HP).
             * Gives rich 150-300 Hz body, clean 300-800 Hz scoop (no nasal FM hump!), and living 1-5 kHz horn! */
            if (o->p.rotary_on) {
                o->xover_lp  += (x - o->xover_lp)  * 0.040f; /* ~285 Hz stage 1 */
                o->xover_lp2 += (o->xover_lp - o->xover_lp2) * 0.040f; /* 12 dB/oct deep warm 15" drum LP */
                o->xover_hp  += (x - o->xover_hp)  * 0.130f; /* ~990 Hz horn HP corner */
                {
                    float lp = o->xover_lp2 * body_g;
                    float hp = x - o->xover_hp;
                    /* Jensen V21 vocal horn throat formant: +3.5 dB @ 1.45 kHz (Q=1.0, DF-II Transposed) */
                    float jh = 1.038388f * hp + o->jensen_z1;
                    float hd_l, hd_r, rf1_l, rf1_r, rf2_l, rf2_r, bd_l, bd_r;
                    o->jensen_z1 = -1.806042f * hp + 1.806042f * jh + o->jensen_z2;
                    o->jensen_z2 =  0.806892f * hp - 0.845280f * jh;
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

            /* Stage 4: Additive Leslie 122 Cabinet Mid/Presence Resonance (400 Hz - 2500 Hz @ -3 dB, f0=1000 Hz, Q=0.476).
             * Sums warm 400..2500 Hz cabinet projection (0=OFF .. 100=+6.6 dB) WITHOUT cutting bass or treble! */
            if (ct > 0) {
                float wl = 0.1297492f * l + o->cab_lp_l;
                float wr = 0.1297492f * r + o->cab_lp_r;
                o->cab_lp_l  =  1.7228659f * wl + o->cab_lp2_l;
                o->cab_lp2_l = -0.1297492f * l  - 0.7405016f * wl;
                o->cab_lp_r  =  1.7228659f * wr + o->cab_lp2_r;
                o->cab_lp2_r = -0.1297492f * r  - 0.7405016f * wr;
                l = (l + wl * wood_g) * cab_comp;
                r = (r + wr * wood_g) * cab_comp;
            } else {
                o->cab_lp_l = o->cab_lp2_l = 0.0f;
                o->cab_lp_r = o->cab_lp2_r = 0.0f;
            }

            /* Stage 4b: Leslie Stereo Width (0% Mono -> 100% Full 180-deg 3D) */
            if (width_g < 0.99f) {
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

            /* Stage 6: Transparent Stereo Envelope Peak Limiter (-2.3 dBFS ceiling, 0% hard-clip, ~80 ms release) */
            {
                float pk = org_abs_f(l);
                float pr = org_abs_f(r);
                if (pr > pk) pk = pr;
                if (pk * lim_g > 25000.0f)
                    lim_g = 25000.0f / pk;
                else
                    lim_g += (1.0f - lim_g) * 0.00028f;
                l *= lim_g;
                r *= lim_g;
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
