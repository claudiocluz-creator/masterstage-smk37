/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Hybrid Physical + Sample Electric Piano Engine (Rhodes / Wurlitzer / Clavinet). */
#include <string.h>
#include "dsp_math.h"
#include "eng_ep.h"
#if defined(__has_include) && __has_include("local_banks/cp80_hyb_data.h")
#define EP_HAS_CP80_REAL 1
#include "local_banks/cp80_hyb_data.h"
#else
#define EP_HAS_CP80_REAL 0
#endif

#if defined(PLAT_HOST) || defined(SD_HOST_TEST)
#define EP_POOL_ATTR
#else
#define EP_POOL_ATTR __attribute__((section(".pool")))
#endif

/* Dedicated 16 KiB RAM slot for custom .SF2/.WAV EPH1 Attack + Body Loop samples (0 impact on Layer!) */
static uint8_t ep_hyb_ram[EP_HYB_RAM_BYTES] EP_POOL_ATTR;

uint8_t *ep_hybrid_ram_ptr(void) { return ep_hyb_ram; }

int ep_hybrid_validate(void)
{
    const ep_hyb_hdr_t *h = (const ep_hyb_hdr_t *)ep_hyb_ram;
    uint32_t max_d = EP_HYB_RAM_BYTES - EP_HYB_HDR_BYTES;
    if (h->magic[0] != 'E' || h->magic[1] != 'P' || h->magic[2] != 'H' || h->magic[3] != '1')
        return 0;
    if (h->sr_hz < 8000u || h->sr_hz > 48000u)
        return 0;
    if ((uint32_t)h->atk_len > max_d)
        return 0;
    if ((uint32_t)h->body_off + (uint32_t)h->body_len > max_d)
        return 0;
    if (h->body_len > 0u && h->body_loop_start >= h->body_len)
        return 0;
    return (h->atk_len > 0u || h->body_len > 0u) ? 1 : 0;
}

const char *ep_hybrid_user_name(void)
{
    if (!ep_hybrid_validate())
        return "EMPTY";
    return ((const ep_hyb_hdr_t *)ep_hyb_ram)->name[0]
        ? ((const ep_hyb_hdr_t *)ep_hyb_ram)->name : "USER EP";
}

void ep_hybrid_on_loaded(ep_state_t *ep)
{
    const ep_hyb_hdr_t *h = (const ep_hyb_hdr_t *)ep_hyb_ram;
    if (!ep || !ep_hybrid_validate())
        return;
    if (h->atk_len > 0u) {
        ep->atk_smp = EP_ATK_USER;
        if (ep->atk_lvl < 45u) ep->atk_lvl = 68u;
    }
    if (h->body_len > 0u) {
        ep->body_smp = EP_BDY_USER;
        if (ep->body_lvl < 45u) ep->body_lvl = 72u;
        if (ep->phys_lvl > 70u) ep->phys_lvl = 45u;
    }
}

/* 4 Factory 64-sample Harmonic Body Loops (stored in Flash = 256 B, 0 B RAM!):
 * 0: Suitcase (warm hollow 1st+2nd+3rd), 1: Mark I (woody 1st+2nd+5th),
 * 2: Wurli 200A (asymmetric steel reed bite), 3: Dyno Bell (crystalline 80s overtones) */
static const int8_t EP_BODY_LUT[4][64] = {
    {  0, 18, 35, 51, 66, 79, 90, 98,104,107,108,107,103, 98, 92, 84,
      76, 68, 60, 52, 44, 37, 30, 23, 17, 11,  5,  0, -5,-10,-15,-20,
     -26,-32,-38,-45,-53,-61,-69,-77,-85,-93,-99,-104,-108,-110,-110,-108,
    -104,-99,-92,-84,-75,-65,-55,-45,-35,-26,-18,-12, -7, -4, -2, -1 },
    {  0, 24, 46, 65, 80, 90, 96, 98, 97, 94, 90, 86, 82, 78, 72, 65,
      56, 45, 34, 24, 15,  8,  3, -1, -4, -7,-11,-17,-24,-33,-43,-53,
     -62,-70,-77,-82,-86,-89,-91,-93,-94,-94,-93,-90,-85,-78,-69,-59,
     -48,-38,-29,-22,-17,-14,-13,-13,-14,-15,-16,-16,-14,-11, -7, -3 },
    {  0, 30, 58, 82, 98,106,104, 94, 78, 60, 44, 34, 30, 32, 38, 44,
      48, 46, 38, 24,  6,-14,-32,-46,-54,-56,-52,-44,-36,-30,-28,-32,
     -40,-52,-66,-80,-92,-100,-104,-102,-94,-82,-68,-54,-42,-34,-30,-30,
     -34,-40,-46,-50,-50,-46,-38,-28,-18,-10, -4, -1,  0,  0,  0,  0 },
    {  0, 36, 66, 84, 86, 74, 54, 34, 24, 28, 44, 66, 84, 92, 86, 68,
      44, 22, 10, 12, 26, 46, 62, 66, 56, 34,  6,-20,-38,-44,-38,-24,
     -10, -4, -8,-22,-42,-62,-76,-80,-72,-54,-34,-20,-16,-24,-42,-64,
     -82,-90,-84,-68,-46,-26,-16,-18,-30,-48,-64,-70,-62,-44,-22, -6 }
};

/* 4 Factory 64-sample Attack Bursts (woody hammer / reed strike / clav pluck / CP80 hammer) */
static const int8_t EP_ATK_LUT[4][64] = {
    {  0, 62,110, 94, 32,-48,-98,-84,-20, 54, 92, 72, 12,-52,-82,-58,
      -8, 46, 74, 52,  6,-40,-66,-44, -2, 34, 54, 36,  2,-28,-44,-28,
       0, 22, 36, 22,  0,-18,-28,-18,  0, 14, 22, 14,  0,-10,-16,-10,
       0,  8, 12,  8,  0, -6, -8, -4,  0,  4,  6,  2,  0, -2, -2,  0 },
    {  0, 84,120, 70,-40,-112,-76, 36,104, 68,-34,-96,-60, 30, 84, 50,
     -26,-74,-42, 22, 64, 34,-18,-54,-28, 16, 46, 22,-12,-38,-18, 10,
      30, 14, -8,-24,-10,  6, 18,  8, -4,-14, -6,  4, 10,  4, -2, -8,
      -4,  2,  6,  2, -2, -4, -2,  2,  4,  2,  0, -2,  0,  0,  0,  0 },
    {  0,118, 86,-64,-120,-24, 96, 74,-52,-104,-18, 82, 60,-42,-88,-14,
      70, 50,-34,-74,-10, 58, 40,-28,-60, -8, 48, 32,-22,-48, -6, 38,
      24,-16,-38, -4, 30, 18,-12,-30, -2, 22, 14, -8,-22, -2, 16, 10,
      -6,-14,  0, 10,  6, -4,-10,  0,  6,  4, -2, -6,  0,  2,  2,  0 },
    {  0, 48, 92,116,102, 54,-14,-74,-104,-92,-46, 16, 68, 92, 78, 36,
     -18,-62,-80,-64,-26, 18, 54, 68, 52, 18,-18,-46,-56,-42,-12, 16,
      38, 46, 32,  8,-14,-32,-36,-24, -6, 12, 24, 28, 18,  4,-10,-18,
     -20,-12, -2,  8, 14, 14,  8,  0, -6,-10, -8, -4,  0,  4,  4,  0 }
};

static const char *const EP_NAMES[EP_NPRESETS] = {
    "SUITCASE 73", "STAGE 73",    "BARK MARK I", "DYNO RHODES",
    "MELLOW MK2",  "WURLI 200A",  "BARK WURLI",  "SUPERTRAMP",
    "CLAVINET D6", "MUTED CLAV",  "CP-80 GRAND", "PIANET T",
    "LA BELL EP",  "TREM RHODES", "DARK NEO EP", "USER HYBRID"
};

/* Helper: scale 32-bit phase increment by Q8 ratio without 64-bit multiply (pi32v2 safe) */
static uint32_t ep_mul_q8(uint32_t inc, uint16_t ratio_q8)
{
    uint32_t hi = (inc >> 8) * (uint32_t)ratio_q8;
    uint32_t lo = ((inc & 255u) * (uint32_t)ratio_q8) >> 8;
    return hi + lo;
}

const char *ep_preset_name(int preset_idx)
{
    int idx = (preset_idx < 0 || preset_idx >= EP_NPRESETS) ? 0 : preset_idx;
    return EP_NAMES[idx];
}

void ep_preset(ep_state_t *ep, int preset_idx)
{
    static const ep_params_t P[EP_NPRESETS] = {
        /* tine, bark, decay (50 = calibrated sweet spot!), trem_d, trem_r, stereo, ratio, thump */
        { 46, 38, 50, 46, 40, 1,  7, 38 }, /* 0:  Suitcase 73 (MPB / Soul / Stevie Wonder) */
        { 44, 52, 50,  0, 40, 1,  7, 44 }, /* 1:  Stage 73 (dry Rhodes Mark I / Herbie) */
        { 54, 84, 50,  0, 40, 1,  7, 52 }, /* 2:  Bark Mark I (Chick Corea / Fusion) */
        { 78, 34, 50, 26, 38, 1, 14, 30 }, /* 3:  Dyno Rhodes (80s Pop / David Foster) */
        { 28, 22, 50, 34, 24, 1,  7, 26 }, /* 4:  Mellow Mk2 (Ballad / Lo-Fi) */
        { 56, 60, 50, 36, 54, 0,  3, 48 }, /* 5:  Wurli 200A (Ray Charles / Queen) */
        { 62, 86, 50, 22, 58, 0,  3, 54 }, /* 6:  Bark Wurli (Pink Floyd / Blues) */
        { 68, 52, 50,  0, 52, 0,  3, 50 }, /* 7:  Supertramp (Logical Song bright Wurli) */
        { 84, 78, 50,  0, 45, 0,  5, 68 }, /* 8:  Clavinet D6 (Superstition / Funk) */
        { 66, 68, 50,  0, 45, 0,  5, 74 }, /* 9:  Muted Clav (Funk / Reggae percussive) */
        { 58, 36, 50,  0, 36, 1, 11, 42 }, /* 10: CP-80 Grand (Real Yamaha CP-80 Hybrid!) */
        { 34, 24, 50, 18, 36, 1,  5, 28 }, /* 11: Pianet T (Beatles / 60s Vintage) */
        { 86, 20, 50, 32, 28, 1, 14, 22 }, /* 12: LA Bell EP (D-50 / MKS-20 Worship) */
        { 48, 44, 50, 78, 66, 1,  7, 38 }, /* 13: Trem Rhodes (The Doors fast autopan) */
        { 30, 48, 50, 24, 28, 1,  7, 34 }, /* 14: Dark Neo EP (Glasper / Cory Henry) */
        { 42, 40, 50, 30, 38, 1,  7, 30 }, /* 15: User Hybrid (16 KiB custom .SF2/.WAV) */
    };
    typedef struct {
        uint8_t  amp_type, tone, symmetry, key_off, tine_tone, amp_drive;
        uint16_t ratio1_q8, ratio2_q8;
        uint8_t  atk_smp, atk_lvl, body_smp, body_lvl, phys_lvl, atk_dec, body_tone;
    } ep_phys_t;
    /* True Euler-Bernoulli cantilever beam & steel reed ratios + Hybrid LA factory layers (phys_lvl = 50 default!) */
    static const ep_phys_t PH[EP_NPRESETS] = {
        /* amp,             tone, sym, koff, ttone, drv,  r1,    r2,    asmp,         alvl, bsmp,         blvl, plvl, adec, bton */
        { EP_AMP_SUITCASE,  54,   58,  34,   52,    12,   1605u, 4493u, EP_ATK_MK1,   38,   EP_BDY_SUIT,  66,   50,   48,   58 }, /* 0 */
        { EP_AMP_TWIN,      62,   68,  40,   58,    22,   1605u, 4493u, EP_ATK_MK1,   46,   EP_BDY_MK1,   68,   50,   44,   66 }, /* 1 */
        { EP_AMP_TWIN,      68,   86,  44,   64,    38,   1605u, 4493u, EP_ATK_MK1,   54,   EP_BDY_MK1,   70,   50,   42,   72 }, /* 2 */
        { EP_AMP_TWIN,      78,   48,  28,   74,    10,   3277u, 5120u, EP_ATK_CP80,  48,   EP_BDY_DYNO,  70,   50,   56,   82 }, /* 3 */
        { EP_AMP_SUITCASE,  40,   42,  26,   38,     8,   1605u, 4493u, EP_ATK_MK1,   24,   EP_BDY_SUIT,  72,   50,   40,   42 }, /* 4 */
        { EP_AMP_WURLI,     58,   76,  42,   54,    24,   1523u, 3686u, EP_ATK_WURLI, 48,   EP_BDY_WURLI, 68,   50,   42,   62 }, /* 5 */
        { EP_AMP_WURLI,     66,   90,  46,   62,    56,   1523u, 3686u, EP_ATK_WURLI, 56,   EP_BDY_WURLI, 72,   50,   46,   70 }, /* 6 */
        { EP_AMP_WURLI,     74,   68,  44,   68,    18,   1523u, 3686u, EP_ATK_WURLI, 58,   EP_BDY_WURLI, 68,   50,   38,   76 }, /* 7 */
        { EP_AMP_TWIN,      82,   84,  58,   78,    34,   1032u, 2312u, EP_ATK_CLAV,  64,   EP_BDY_WURLI, 62,   50,   32,   84 }, /* 8 */
        { EP_AMP_WURLI,     46,   78,  64,   48,    28,   1032u, 2312u, EP_ATK_CLAV,  70,   EP_BDY_WURLI, 58,   50,   22,   44 }, /* 9 */
        { EP_AMP_DIRECT,    80,   48,  28,   70,    10,   2818u, 4864u, EP_ATK_CP80,  78,   EP_BDY_MK1,   72,   50,   72,   84 }, /* 10 */
        { EP_AMP_SUITCASE,  48,   42,  24,   42,     8,   1290u, 3328u, EP_ATK_MK1,   28,   EP_BDY_SUIT,  66,   50,   40,   50 }, /* 11 */
        { EP_AMP_DIRECT,    78,   34,  20,   82,     6,   3277u, 5120u, EP_ATK_CP80,  58,   EP_BDY_DYNO,  74,   50,   66,   88 }, /* 12 */
        { EP_AMP_SUITCASE,  56,   64,  34,   54,    16,   1605u, 4493u, EP_ATK_MK1,   40,   EP_BDY_SUIT,  68,   50,   46,   60 }, /* 13 */
        { EP_AMP_SUITCASE,  38,   74,  36,   42,    20,   1605u, 4493u, EP_ATK_MK1,   32,   EP_BDY_SUIT,  74,   50,   44,   38 }, /* 14 */
        { EP_AMP_SUITCASE,  64,   54,  28,   56,    10,   1605u, 4493u, EP_ATK_USER,  72,   EP_BDY_USER,  74,   50,   58,   72 }, /* 15 */
    };
    int idx = (preset_idx < 0 || preset_idx >= EP_NPRESETS) ? 0 : preset_idx;
    ep->p = P[idx];
    ep->amp_type  = PH[idx].amp_type;
    ep->tone      = PH[idx].tone;
    ep->symmetry  = PH[idx].symmetry;
    ep->key_off   = PH[idx].key_off;
    ep->tine_tone = PH[idx].tine_tone;
    ep->amp_drive = PH[idx].amp_drive;
    ep->ratio1_q8 = PH[idx].ratio1_q8;
    ep->ratio2_q8 = PH[idx].ratio2_q8;
    ep->atk_smp   = PH[idx].atk_smp;
    ep->atk_lvl   = PH[idx].atk_lvl;
    ep->body_smp  = PH[idx].body_smp;
    ep->body_lvl  = PH[idx].body_lvl;
    ep->phys_lvl  = PH[idx].phys_lvl;
    ep->atk_dec   = PH[idx].atk_dec;
    ep->body_tone = PH[idx].body_tone;
    ep->cab_lp = ep->cab_hp = ep->cab_mid_lp = 0.0f;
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

static uint32_t ep_calc_hyb_inc(int key, int root, uint16_t sr_hz, uint32_t bend_q16)
{
    float rk = (float)dsp_bend_inc(dsp_midi_inc(key), bend_q16);
    float rr = (float)dsp_midi_inc(root);
    float ratio = (rr > 1.0f) ? (rk / rr) : 1.0f;
    float inc = ((float)sr_hz * (4096.0f / 44100.0f)) * ratio;
    if (inc < 256.0f) inc = 256.0f;
    if (inc > 65536.0f) inc = 65536.0f;
    return (uint32_t)inc;
}

void ep_bend(ep_state_t *ep, uint32_t ratio_q16)
{
    int i;
    int user_ok = ep_hybrid_validate();
    const ep_hyb_hdr_t *h = (const ep_hyb_hdr_t *)ep_hyb_ram;
    ep->bend_q16 = ratio_q16 ? ratio_q16 : 65536u;
    for (i = 0; i < EP_MAX_VOICES; i++) {
        if (ep->v[i].active) {
            uint32_t b = dsp_bend_inc(dsp_midi_inc(ep->v[i].key), ep->bend_q16);
            ep->v[i].inc_body  = b;
            ep->v[i].inc_tine  = ep_mul_q8(b, ep->ratio1_q8);
            ep->v[i].inc_tine2 = ep_mul_q8(b, ep->ratio2_q8);
            if (ep->body_smp == EP_BDY_USER && user_ok)
                ep->v[i].bdy_inc_q12 = ep_calc_hyb_inc(ep->v[i].key, h->body_root, h->sr_hz, ep->bend_q16);
        }
    }
}

void ep_note_on(ep_state_t *ep, int key, int vel)
{
    int i, slot = -1, oldest = 0;
    float min_e = 10.0f;
    int cap = ep->max_voices > EP_MAX_VOICES ? EP_MAX_VOICES : ep->max_voices;
    int user_ok = ep_hybrid_validate();
    const ep_hyb_hdr_t *h = (const ep_hyb_hdr_t *)ep_hyb_ram;
    ep_voice_t *v;
    uint32_t inc;
    uint16_t r1, r2;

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
    r1 = (uint16_t)(ep->ratio1_q8 + (key > 48 ? (key - 48) / 3 : 0));
    r2 = ep->ratio2_q8;
    v->key        = (uint8_t)key;
    v->vel        = (uint8_t)vel;
    v->active     = 1;
    v->tail       = 0;
    v->ph_body    = 0u;
    v->ph_tine    = 0u;
    v->ph_tine2   = 0u;
    v->inc_body   = inc;
    v->inc_tine   = ep_mul_q8(inc, r1);
    v->inc_tine2  = ep_mul_q8(inc, r2);
    /* Hybrid Sample Playheads */
    v->atk_pos_q12 = 0u;
    v->bdy_pos_q12 = 0u;
    v->env_atk_smp = 32767;
    v->bdy_lp      = 0;
    if (ep->atk_smp == EP_ATK_USER && user_ok)
        v->atk_inc_q12 = ep_calc_hyb_inc(key, h->atk_root, h->sr_hz, ep->bend_q16);
#if EP_HAS_CP80_REAL
    else if (ep->atk_smp == EP_ATK_CP80)
        v->atk_inc_q12 = ep_calc_hyb_inc(key, (int)CP80_ROOT, (uint16_t)CP80_SR_HZ, ep->bend_q16);
#endif
    else
        v->atk_inc_q12 = (inc >> 14) ? (inc >> 14) : 1024u;
    if (ep->body_smp == EP_BDY_USER && user_ok)
        v->bdy_inc_q12 = ep_calc_hyb_inc(key, h->body_root, h->sr_hz, ep->bend_q16);
#if EP_HAS_CP80_REAL
    else if (ep->atk_smp == EP_ATK_CP80 && ep->body_smp == EP_BDY_MK1)
        v->bdy_inc_q12 = ep_calc_hyb_inc(key, (int)CP80_ROOT, (uint16_t)CP80_SR_HZ, ep->bend_q16);
#endif
    else
        v->bdy_inc_q12 = inc;

    v->env_body  = 1.0f;
    v->env_tine  = 1.0f;
    v->env_tine2 = (vel > 40) ? (int32_t)((vel - 30) * 260) : 0;
    v->env_thump = (int32_t)ep->p.thump * 220;
    v->env_koff  = 0;
    v->pitch_env = (int32_t)(vel * vel) >> 2;
    v->thump_lp  = 0;
}

void ep_note_off(ep_state_t *ep, int key)
{
    int i;
    for (i = 0; i < EP_MAX_VOICES; i++) {
        if (ep->v[i].active == 1 && ep->v[i].key == (uint8_t)key) {
            if (ep->sustain) {
                ep->v[i].active = 2u;
            } else {
                ep->v[i].active = 3u;
                if (ep->key_off > 0u && ep->v[i].env_body > 0.04f)
                    ep->v[i].env_koff = (int32_t)ep->key_off * 140;
            }
        }
    }
}

void ep_sustain(ep_state_t *ep, int val_0_127)
{
    int on = val_0_127 >= 64;
    int i;
    ep->sustain = (uint8_t)on;
    if (!on) {
        for (i = 0; i < EP_MAX_VOICES; i++) {
            if (ep->v[i].active == 2) {
                ep->v[i].active = 3;
                if (ep->key_off > 0u && ep->v[i].env_body > 0.04f)
                    ep->v[i].env_koff = (int32_t)ep->key_off * 110;
            }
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
    float min_e = 10.0f;
    for (i = 0; i < EP_MAX_VOICES; i++) {
        if ((ep->v[i].active == 3 || ep->v[i].tail) && ep->v[i].env_body < min_e) {
            min_e = ep->v[i].env_body;
            pick = i;
        }
    }
    if (pick >= 0) {
        ep->v[pick].active = 0;
        ep->v[pick].env_body = 0.0f;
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
    int i, s, any_active = 0;
    int32_t tine_lvl, bark_amt, sym_amt, atk_dec_q15, trem_d, trem_lfo, gl, gr;
    float dec_base_f, tine_dec_f;
    int user_ok = ep_hybrid_validate();
    const ep_hyb_hdr_t *uh = (const ep_hyb_hdr_t *)ep_hyb_ram;
    const int8_t *udata = (const int8_t *)(ep_hyb_ram + EP_HYB_HDR_BYTES);
    int bdy_lp_sh = 5 - ((int)ep->body_tone * 5) / 100; /* 5 (dark) .. 0 (bright) */
    if (bdy_lp_sh < 0) bdy_lp_sh = 0;

    if (gain_q15 <= 0)
        return;

    /* Recalibrated float exponential decay: DECAY = 50 equals old 80 (0.998944f -> rich ~7s Rhodes sustain!) */
    {
        float dt = (float)(ep->p.decay > 100u ? 100u : ep->p.decay) * 0.01f;
        dec_base_f = (dt <= 0.5f)
            ? (0.9960f + dt * 0.005888f)
            : (0.998944f + (dt - 0.5f) * 0.001552f);
        tine_dec_f = 0.9720f + ((float)ep->tine_tone * 0.00022f); /* ~45ms .. ~260ms bell shimmer */
    }
    tine_lvl    = (int32_t)ep->p.tine;
    bark_amt    = (int32_t)ep->p.bark + ((int32_t)ep->morph_val >> 2);
    if (bark_amt > 100) bark_amt = 100;
    sym_amt     = (int32_t)ep->symmetry;
    atk_dec_q15 = 26500 + (((int32_t)ep->atk_dec * 5600) / 100);

    memset(mono, 0, sizeof(mono));

    for (i = 0; i < EP_MAX_VOICES; i++) {
        ep_voice_t *v = &ep->v[i];
        int32_t vel_q8, env_q15, tine_q15, body_g, phys_g, atk_g, bdy_g, tine1_g, tine2_g, bark_g, asym_g;
        float k_dec_f;
        uint32_t ib, it1, it2;
        if (!v->active)
            continue;
        if (v->env_body < 0.0004f && v->env_koff < 32) {
            v->active = 0;
            continue;
        }
        any_active = 1;
        /* Gentle physical key scaling (higher tines decay naturally faster, lower tines sustain long & warm) */
        k_dec_f = dec_base_f - (v->key > 52u ? (float)(v->key - 52u) * 0.000018f : 0.0f);
        if (k_dec_f < 0.9920f) k_dec_f = 0.9920f;
        if (v->active == 3) k_dec_f = 0.9740f; /* smooth ~100 ms felt damper release */

        env_q15  = (int32_t)(v->env_body * 32767.0f);
        tine_q15 = (int32_t)(v->env_tine * 32767.0f);
        vel_q8   = 44 + (((int32_t)v->vel * 212) >> 7);
        body_g   = (env_q15 * vel_q8) >> 8;
        /* Recalibrated PHYS level: PHYS = 50 equals old 16 (0.16x -> smooth musical range 0..32%) */
        {
            int32_t phys_eff = ((int32_t)ep->phys_lvl * 32 + 50) / 100;
            phys_g   = (body_g * phys_eff) / 100;
            tine1_g  = (((((tine_q15 * tine_lvl) >> 8) * (((int32_t)v->vel * (int32_t)v->vel) >> 7)) >> 7) * phys_eff) / 100;
            tine2_g  = (((((v->env_tine2 * tine_lvl) >> 9) * (int32_t)v->vel) >> 9) * phys_eff) / 100;
        }
        bdy_g    = (body_g * (int32_t)ep->body_lvl) / 100;
        atk_g    = ((((v->env_atk_smp * vel_q8) >> 8) * (int32_t)ep->atk_lvl) / 100);
        bark_g   = ((bark_amt * (int32_t)v->vel) >> 7);
        asym_g   = ((sym_amt * (int32_t)v->vel) >> 8);

        ib = v->inc_body;
        if (v->pitch_env > 64) {
            ib += (uint32_t)(((int32_t)(ib >> 13) * (v->pitch_env >> 8)));
            v->pitch_env = (v->pitch_env * 26800) >> 15;
        }
        it1 = v->inc_tine;
        it2 = v->inc_tine2;

        for (s = 0; s < (int)DSP_BLOCK; s++) {
            int32_t x = 0;
            v->ph_body  += ib;
            v->ph_tine  += it1;
            v->ph_tine2 += it2;

            /* LAYER 1: Physical Tine / Reed Model */
            if (ep->phys_lvl > 0u) {
                int32_t b = dsp_sin_q15(v->ph_body);
                int32_t t1, t2;
                if (asym_g > 4)
                    b += (dsp_sin_q15(v->ph_body << 1) * asym_g) >> 8;
                if (bark_g > 16)
                    b += (dsp_sin_q15(v->ph_body + (v->ph_body << 1)) * (bark_g >> 1)) >> 9;
                t1 = (dsp_sin_q15(v->ph_tine) * tine1_g) >> 15;
                t2 = (v->env_tine2 > 64) ? ((dsp_sin_q15(v->ph_tine2) * tine2_g) >> 15) : 0;
                x = ((b * phys_g) >> 15) + t1 + t2;
            }

            /* LAYER 2: Real Attack Transient Sample (4 Factory, Real CP-80, or USER 16 KiB EPH1 RAM) */
            if (ep->atk_smp != EP_ATK_OFF && ep->atk_lvl > 0u && v->env_atk_smp > 64) {
                int32_t as = 0;
                if (ep->atk_smp == EP_ATK_USER && user_ok && uh->atk_len > 1u) {
                    uint32_t idx = v->atk_pos_q12 >> 12;
                    if (idx + 1u < (uint32_t)uh->atk_len) {
                        int32_t frac = (int32_t)(v->atk_pos_q12 & 4095u);
                        int32_t s0 = (int32_t)udata[idx] << 8;
                        int32_t s1 = (int32_t)udata[idx + 1u] << 8;
                        as = s0 + (((s1 - s0) * frac) >> 12);
                        v->atk_pos_q12 += v->atk_inc_q12;
                    } else {
                        v->env_atk_smp = 0;
                    }
#if EP_HAS_CP80_REAL
                } else if (ep->atk_smp == EP_ATK_CP80) {
                    uint32_t idx = v->atk_pos_q12 >> 12;
                    if (idx + 1u < CP80_ATK_LEN) {
                        int32_t frac = (int32_t)(v->atk_pos_q12 & 4095u);
                        int32_t s0 = (int32_t)CP80_ATK_PCM[idx] << 8;
                        int32_t s1 = (int32_t)CP80_ATK_PCM[idx + 1u] << 8;
                        as = s0 + (((s1 - s0) * frac) >> 12);
                        v->atk_pos_q12 += v->atk_inc_q12;
                    } else {
                        v->env_atk_smp = 0;
                    }
#endif
                } else if (ep->atk_smp >= 1u && ep->atk_smp <= 4u) {
                    uint32_t idx = (v->atk_pos_q12 >> 12) & 63u;
                    int32_t frac = (int32_t)(v->atk_pos_q12 & 4095u);
                    const int8_t *tbl = EP_ATK_LUT[ep->atk_smp - 1u];
                    int32_t s0 = (int32_t)tbl[idx] << 8;
                    int32_t s1 = (int32_t)tbl[(idx + 1u) & 63u] << 8;
                    as = s0 + (((s1 - s0) * frac) >> 12);
                    v->atk_pos_q12 += (v->inc_tine >> 18) + 512u;
                }
                x += (as * atk_g) >> 15;
            }

            /* LAYER 3: Real Body Loop Sample (4 Factory, Real CP-80, or USER 16 KiB EPH1 RAM, faded by env_body) */
            if (ep->body_smp != EP_BDY_OFF && ep->body_lvl > 0u) {
                int32_t bs = 0;
                if (ep->body_smp == EP_BDY_USER && user_ok && uh->body_len > 1u) {
                    const int8_t *bd = udata + uh->body_off;
                    uint32_t len = (uint32_t)uh->body_len;
                    uint32_t lp  = (uint32_t)uh->body_loop_start;
                    uint32_t idx = v->bdy_pos_q12 >> 12;
                    uint32_t nx;
                    int32_t frac = (int32_t)(v->bdy_pos_q12 & 4095u);
                    if (idx >= len) {
                        uint32_t span = len - lp;
                        if (span == 0u) span = 1u;
                        idx = lp + ((idx - lp) % span);
                        v->bdy_pos_q12 = (idx << 12) | (uint32_t)frac;
                    }
                    nx = (idx + 1u < len) ? (idx + 1u) : lp;
                    {
                        int32_t s0 = (int32_t)bd[idx] << 8;
                        int32_t s1 = (int32_t)bd[nx] << 8;
                        bs = s0 + (((s1 - s0) * frac) >> 12);
                    }
                    v->bdy_pos_q12 += v->bdy_inc_q12;
#if EP_HAS_CP80_REAL
                } else if (ep->atk_smp == EP_ATK_CP80 && ep->body_smp == EP_BDY_MK1) {
                    uint32_t idx = v->bdy_pos_q12 >> 12;
                    uint32_t nx;
                    int32_t frac = (int32_t)(v->bdy_pos_q12 & 4095u);
                    if (idx >= CP80_BDY_LEN) {
                        idx %= CP80_BDY_LEN;
                        v->bdy_pos_q12 = (idx << 12) | (uint32_t)frac;
                    }
                    nx = (idx + 1u < CP80_BDY_LEN) ? (idx + 1u) : 0u;
                    {
                        int32_t s0 = (int32_t)CP80_BDY_PCM[idx] << 8;
                        int32_t s1 = (int32_t)CP80_BDY_PCM[nx] << 8;
                        bs = s0 + (((s1 - s0) * frac) >> 12);
                    }
                    v->bdy_pos_q12 += v->bdy_inc_q12;
#endif
                } else if (ep->body_smp >= 1u && ep->body_smp <= 4u) {
                    uint32_t idx = v->ph_body >> 26; /* 0..63 */
                    int32_t frac = (int32_t)((v->ph_body >> 18) & 255u);
                    const int8_t *tbl = EP_BODY_LUT[ep->body_smp - 1u];
                    int32_t s0 = (int32_t)tbl[idx] << 8;
                    int32_t s1 = (int32_t)tbl[(idx + 1u) & 63u] << 8;
                    bs = s0 + (((s1 - s0) * frac) >> 8);
                }
                if (bdy_lp_sh > 0) {
                    v->bdy_lp += (bs - v->bdy_lp) >> bdy_lp_sh;
                    bs = v->bdy_lp;
                }
                x += (bs * bdy_g) >> 15;
            }

            /* Shared Asymmetric Magnetic Pickup Saturation (shapes ALL 3 layers together!) */
            if (bark_g > 6) {
                int32_t bias = (asym_g * 22);
                int32_t drv  = 256 + (bark_g * 5);
                int32_t sat  = dsp_tanh_q15(((x + bias) * drv) >> 8) - dsp_tanh_q15((bias * drv) >> 8);
                x = x + (((sat - x) * bark_g) >> 7);
            }

            /* Filtered woody hammer thump (Key-On) + felt damper noise (Key-Off) */
            if (v->env_thump > 48 || v->env_koff > 32) {
                int32_t n;
                ep->noise_rng = ep->noise_rng * 1664525u + 1013904223u;
                n = ((int32_t)(ep->noise_rng >> 17) & 0x7FFF) - 16384;
                v->thump_lp += (n - v->thump_lp) >> 4;
                if (v->env_thump > 48) {
                    x += (v->thump_lp * v->env_thump) >> 15;
                    v->env_thump = (v->env_thump * 28200) >> 15;
                }
                if (v->env_koff > 32) {
                    x += (v->thump_lp * v->env_koff) >> 16;
                    v->env_koff = (v->env_koff * 29600) >> 15;
                }
            }
            mono[s] += x >> 2;
        }
        v->env_body   *= k_dec_f;
        v->env_tine   *= tine_dec_f;
        v->env_tine2   = (v->env_tine2 * 27200) >> 15;
        v->env_atk_smp = (v->env_atk_smp * atk_dec_q15) >> 15;
    }

    if (!any_active)
        return;

    /* Built-in Stereo Suitcase Autopan / Mono Wurli Tremolo */
    ep->trem_ph += 3000000u + (uint32_t)ep->p.trem_rate * 220000u;
    trem_lfo = dsp_sin_q15(ep->trem_ph);
    trem_d = (int32_t)ep->p.trem_depth + ((int32_t)ep->morph_val >> 1);
    if (trem_d > 100) trem_d = 100;
    if (trem_d > 0) {
        int32_t mod = (trem_lfo * trem_d) >> 8;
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

    /* Vintage Amp/Cabinet Voicing (Suitcase / Twin / Wurli / Direct) + Tube Drive + Tone */
    {
        float tone_a = 0.08f + ((float)ep->tone * 0.0082f);
        float drv_g  = (float)ep->amp_drive * 0.055f;
        float drv_mk = 1.0f / (1.0f + drv_g * 0.35f);
        float bass_g = (ep->amp_type == EP_AMP_SUITCASE) ? 0.32f :
                       (ep->amp_type == EP_AMP_TWIN)     ? 0.14f :
                       (ep->amp_type == EP_AMP_WURLI)    ? -0.18f : 0.0f;
        float mid_g  = (ep->amp_type == EP_AMP_WURLI)    ? 0.36f :
                       (ep->amp_type == EP_AMP_TWIN)     ? -0.12f : 0.06f;
        float lp_cap = (ep->amp_type == EP_AMP_WURLI)    ? 0.38f :
                       (ep->amp_type == EP_AMP_SUITCASE) ? 0.55f : 0.90f;
        if (tone_a > lp_cap) tone_a = lp_cap;

        for (s = 0; s < (int)DSP_BLOCK; s++) {
            float x = (float)mono[s] * (1.0f / 32768.0f);
            ep->cab_hp     += 0.026f * (x - ep->cab_hp);
            ep->cab_mid_lp += 0.14f  * (x - ep->cab_mid_lp);
            if (ep->amp_type != EP_AMP_DIRECT) {
                float low = ep->cab_hp;
                float mid = ep->cab_mid_lp - low;
                x = x + low * bass_g + mid * mid_g;
            }
            ep->cab_lp += tone_a * (x - ep->cab_lp);
            x = ep->cab_lp;
            if (ep->amp_drive > 0u) {
                float ax = x < 0.0f ? -x : x;
                x = (x * (1.0f + drv_g) / (1.0f + drv_g * ax)) * drv_mk;
            }
            {
                int32_t xi = dsp_sat16((int32_t)(x * 32768.0f));
                int32_t l = (xi * gl) >> 15;
                int32_t r = (xi * gr) >> 15;
                outL[s] += (l * (gain_q15 >> 3)) >> 9;
                outR[s] += (r * (gain_q15 >> 3)) >> 9;
            }
        }
    }
}
