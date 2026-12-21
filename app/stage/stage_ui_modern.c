/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — Original Modern Synth UI (240x240 Banded RGB565 via gfx.c Barlow fonts).
 * Zero extra .pool RAM (reuses cv_px 240x48 strip in 5 bands). Included in app/app.c. */

/* Modern Hardware Synth Palette (RGB565) */
#define MS_BG      RGB(8, 11, 18)      /* deep midnight graphite */
#define MS_PANEL   RGB(14, 20, 32)     /* topbar / card surface */
#define MS_CARD    RGB(18, 25, 40)     /* elevated card */
#define MS_LINE    RGB(34, 46, 68)     /* crisp hairline / empty track */
#define MS_DIM     RGB(108, 124, 152)  /* slate labels */
#define MS_TXT     RGB(240, 246, 255)  /* crisp cool white */
#define MS_CYAN    RGB(56, 189, 248)   /* electric sky blue (primary) */
#define MS_CYAN_D  RGB(16, 62, 92)     /* dark cyan track */
#define MS_MINT    RGB(45, 212, 191)   /* teal / mint (BPM, Play, Slot B) */
#define MS_MINT_D  RGB(16, 72, 66)     /* dark mint track */
#define MS_ORANGE  RGB(251, 146, 60)   /* vibrant coral/orange (Organ, Drive, Drums) */
#define MS_ORNG_D  RGB(92, 46, 18)     /* dark orange track */
#define MS_PURPLE  RGB(168, 85, 247)   /* violet (VA, Insert FX, Chord Pads) */
#define MS_PURP_D  RGB(60, 26, 92)     /* dark purple track */
#define MS_GREEN   RGB(34, 197, 94)    /* emerald ON */
#define MS_RED     RGB(244, 63, 94)    /* coral red REC / OFF alert */

typedef void (*ms_band_cb)(void);

static void ms_render_screen(ms_band_cb fn)
{
    int y;
    for (y = 0; y < 240; y += 48) {
        cv_begin(240u, 48u, MS_BG);
        cv_oy = -y;
        cv_y0 = 0;
        cv_y1 = 48;
        fn();
        cv_blit(0u, (uint32_t)y);
    }
    lcd_sync();
}

static void ms_text_c(int32_t cx, int32_t y, const felucca_font_t *f, const char *s, uint16_t c)
{
    int32_t w = text_w(f, s);
    cv_text(cx - w / 2, y, f, s, c);
}

static void ms_text_r(int32_t rx, int32_t y, const felucca_font_t *f, const char *s, uint16_t c)
{
    int32_t w = text_w(f, s);
    cv_text(rx - w, y, f, s, c);
}

/* Rounded badge / pill */
static void ms_pill(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t bg, uint16_t fg,
                    const felucca_font_t *f, const char *s)
{
    cv_rect(x + 2, y, w - 4, h, bg);
    cv_rect(x, y + 2, w, h - 4, bg);
    cv_rect(x + 1, y + 1, w - 2, h - 2, bg);
    ms_text_c(x + w / 2, y + (h - (int32_t)f->h) / 2, f, s, fg);
}

/* Filled circle (small dot / indicator) */
static void ms_dot(int32_t cx, int32_t cy, int32_t r, uint16_t c)
{
    int32_t dy, dx;
    for (dy = -r; dy <= r; dy++)
        for (dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r * r)
                cv_pset(cx + dx, cy + dy, c);
}

/* Thin circle ring */
static void ms_ring(int32_t cx, int32_t cy, int32_t r, uint16_t c)
{
    int32_t x = r, y = 0, err = 1 - r;
    while (x >= y) {
        cv_pset(cx + x, cy + y, c); cv_pset(cx + y, cy + x, c);
        cv_pset(cx - y, cy + x, c); cv_pset(cx - x, cy + y, c);
        cv_pset(cx - x, cy - y, c); cv_pset(cx - y, cy - x, c);
        cv_pset(cx + y, cy - x, c); cv_pset(cx + x, cy - y, c);
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x) + 1; }
    }
}

/* 24-step precomputed unit circle (x, y) in Q7 (-127..+127) covering 270 deg arc (135 deg -> 405 deg) */
static const int8_t KNOB_ARC[25][2] = {
    {-90, 90}, {-105, 71}, {-117, 49}, {-125, 25}, {-127,  0}, {-125, -25},
    {-117,-49},{-105, -71},{ -90,-90}, { -71,-105},{ -49,-117},{ -25,-125},
    {  0,-127},{  25,-125},{  49,-117},{  71,-105},{  90, -90},{ 105, -71},
    {117, -49},{ 125, -25},{ 127,  0}, { 125,  25},{ 117,  49},{ 105,  71},
    { 90,  90}
};

/* Modern rotary knob with colored arc, white pointer, top label, bottom value */
static void ms_knob(int32_t cx, int32_t cy, int32_t r, int pct_0_100, uint16_t col, uint16_t dim_col,
                    const char *lbl, const char *val, int active)
{
    int i, lit = (pct_0_100 * 24 + 50) / 100;
    if (lit < 0) lit = 0;
    if (lit > 24) lit = 24;

    ms_text_c(cx, cy - r - 13, &FONT_T, lbl, active ? MS_TXT : MS_DIM);
    /* Inner dark dial cap */
    ms_dot(cx, cy, r - 4, active ? MS_CARD : MS_PANEL);
    ms_ring(cx, cy, r - 4, MS_LINE);

    /* 270-deg arc (thick 2px) */
    for (i = 0; i < 24; i++) {
        uint16_t ac = (i < lit) ? col : dim_col;
        int32_t x0 = cx + (KNOB_ARC[i][0] * r) / 127;
        int32_t y0 = cy + (KNOB_ARC[i][1] * r) / 127;
        int32_t x1 = cx + (KNOB_ARC[i + 1][0] * r) / 127;
        int32_t y1 = cy + (KNOB_ARC[i + 1][1] * r) / 127;
        cv_line(x0, y0, x1, y1, ac);
        cv_line(x0, y0 + 1, x1, y1 + 1, ac);
    }
    /* Crisp white pointer needle */
    {
        int32_t px = cx + (KNOB_ARC[lit][0] * (r - 5)) / 127;
        int32_t py = cy + (KNOB_ARC[lit][1] * (r - 5)) / 127;
        cv_line(cx, cy, px, py, MS_TXT);
        ms_dot(px, py, 1, MS_TXT);
    }
    ms_text_c(cx, cy + r + 3, &FONT_XS, val, active ? col : MS_TXT);
}

/* Vertical rounded colored fader bar */
static void ms_fader_v(int32_t x, int32_t y, int32_t w, int32_t h, int val_0_127,
                       uint16_t col, uint16_t track_col, int caught, int dir)
{
    int32_t fh = (val_0_127 * (h - 2)) / 127;
    cv_rect(x + 1, y, w - 2, h, track_col);
    cv_rect(x, y + 1, w, h - 2, track_col);
    if (fh > 0) {
        cv_rect(x + 1, y + h - fh - 1, w - 2, fh, col);
        cv_rect(x, y + h - fh, w, fh > 2 ? fh - 2 : fh, col);
        cv_rect(x + 1, y + h - fh - 1, w - 2, 2, MS_TXT); /* bright cap */
    }
    if (!caught && dir != 0)
        ms_text_c(x + w / 2, y + 2, &FONT_T, dir > 0 ? "^" : "v", MS_TXT);
}

/* Horizontal progress bar */
static void ms_bar_h(int32_t x, int32_t y, int32_t w, int32_t h, int pct, uint16_t col)
{
    int32_t fw = (pct * w) / 100;
    if (fw < 0) fw = 0;
    if (fw > w) fw = w;
    cv_rect(x, y, w, h, MS_LINE);
    if (fw > 0)
        cv_rect(x, y, fw, h, col);
}

static uint16_t ms_eng_color(uint8_t eng)
{
    switch (eng) {
    case ENG_ORGAN: return MS_ORANGE;
    case ENG_FM:    return MS_CYAN;
    case ENG_VA:    return MS_PURPLE;
    case ENG_EP:    return MS_GREEN;
    default:        return RGB(59, 130, 246); /* Royal Blue for Piano */
    }
}

/* Bottom 4-knob strip shared across all native screens (y = 176..239) */
static void ms_draw_knob_strip(const knob_t *k, int active)
{
    static const uint16_t KCOL[4] = {MS_CYAN, MS_MINT, MS_PURPLE, MS_ORANGE};
    static const uint16_t KDIM[4] = {MS_CYAN_D, MS_MINT_D, MS_PURP_D, MS_ORNG_D};
    int i;
    cv_rect(0, 174, 240, 1, MS_LINE);
    cv_rect(0, 175, 240, 65, MS_PANEL);
    for (i = 0; i < 4; i++) {
        int32_t cx = 30 + i * 60;
        int pct;
        if (i > 0) cv_rect(i * 60, 180, 1, 54, MS_LINE);
        if (!k[i].label) continue;
        if (k[i].amt < 0)
            pct = (k[i].n > 1) ? (k[i].cur * 100) / (k[i].n - 1) : 50;
        else
            pct = (int)(k[i].amt * 100.0f + 0.5f);
        ms_knob(cx, 204, 14, pct, KCOL[i], KDIM[i], k[i].label, k[i].value, active == i);
    }
}

/* Top bar shared across all native screens (y = 0..27) */
static void ms_draw_topbar(const char *badge, uint16_t badge_col, const char *title, int bpm, int running,
                           const char *toast0, const char *toast1)
{
    char nb[12];
    cv_rect(0, 0, 240, 26, MS_PANEL);
    cv_rect(0, 26, 240, 1, MS_LINE);
    if (toast0 && toast0[0]) {
        ms_pill(6, 4, 52, 18, MS_CYAN, MS_BG, &FONT_T, toast0);
        cv_text(64, 5, &FONT_B, toast1 && toast1[0] ? toast1 : "", MS_TXT);
        return;
    }
    ms_pill(6, 4, 46, 18, badge_col, MS_BG, &FONT_T, badge);
    cv_text(58, 5, &FONT_B, title, MS_TXT);
    ms_dot(198, 13, 3, running ? MS_GREEN : MS_MINT);
    itoa_s(bpm, nb);
    ms_text_r(234, 6, &FONT_S, nb, MS_TXT);
}

/* ---- Original Modern Boot Screen (no grand piano, clean synth aesthetic) ---- */
static int ms_boot_cur_f;
static void ms_boot_cb(void)
{
    int f = ms_boot_cur_f;
    int pct = (f * 100) / 53;
    int x;
    if (pct > 100) pct = 100;
    /* Subtle concentric halo */
    ms_ring(120, 74, 42, MS_CYAN_D);
    ms_ring(120, 74, 30, MS_MINT_D);
    /* Stylized dual synth waveform across the ring */
    for (x = 40; x < 200; x += 2) {
        int ph1 = ((x - 40) * 6 + f * 12) & 255;
        int ph2 = ((x - 40) * 9 - f * 8) & 255;
        int s1 = (ph1 < 128 ? (ph1 < 64 ? ph1 : 128 - ph1) : -(ph1 < 192 ? ph1 - 128 : 256 - ph1));
        int s2 = (ph2 < 128 ? (ph2 < 64 ? ph2 : 128 - ph2) : -(ph2 < 192 ? ph2 - 128 : 256 - ph2));
        int y1 = 74 + (s1 * 18) / 64;
        int y2 = 74 + (s2 * 10) / 64;
        cv_rect(x, y1, 2, 2, MS_CYAN);
        cv_pset(x, y2, MS_MINT);
    }
    ms_text_c(120, 128, &FONT_M, "MASTER STAGE", MS_TXT);
    ms_pill(72, 158, 96, 18, MS_CARD, MS_CYAN, &FONT_XS, "SMK-37 PRO");
    ms_bar_h(44, 194, 152, 5, pct, MS_CYAN);
    ms_text_c(120, 208, &FONT_T, "SYNTH  ORGAN  FM  DRUMS", MS_DIM);
}

static void ms_draw_boot(int frame)
{
    ms_boot_cur_f = frame;
    ms_render_screen(ms_boot_cb);
}

/* ---- Modern Native Page Renderer ---- */
static struct {
    int page, active;
    const stage_mix_t *mix;
    const stage_ctrl_t *ctrl;
    int bpm;
    const stage_setlist_store_t *sl;
    const stage_fx_t *fx;
    const fmdrum_state_t *drum;
    int sd_ok, pad_mode, chord_pads;
    int edit_slot, fx_sub, para_sub, sys_sub, beat_pulse;
    int octave, voices, sustain_on, arp_on, preset_num;
    int piano_tone, piano_brill, piano_reso, piano_pad;
    const char *preset_name;
    const char *toast0, *toast1;
    knob_t k[4];
    knob_t k2[4];
    int has_k2;
} ms_ui;

static void ms_page_cb(void)
{
    static const uint16_t FCOL[4] = {MS_CYAN, MS_MINT, MS_PURPLE, MS_ORANGE};
    static const uint16_t FDIM[4] = {MS_CYAN_D, MS_MINT_D, MS_PURP_D, MS_ORNG_D};
    const stage_mix_t *mix = ms_ui.mix;
    const stage_ctrl_t *ctrl = ms_ui.ctrl;
    const stage_setlist_store_t *sl = ms_ui.sl;
    const stage_fx_t *fx = ms_ui.fx;
    const fmdrum_state_t *drum = ms_ui.drum;
    uint8_t eng = (uint8_t)mix->slot[0].eng;
    char buf[36], num[12];
    int i;

    if (ms_ui.page == PG_STAGE) {
        int es = (ms_ui.edit_slot && (mix->mode == PERF_LAYER || mix->mode == PERF_SPLIT)) ? 1 : 0;
        uint8_t show_eng = (uint8_t)mix->slot[es].eng;
        ms_draw_topbar(es ? "SLOT B" : stage_eng_short(show_eng), es ? MS_MINT : ms_eng_color(show_eng),
                       ms_ui.preset_name, ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);
        /* Left card: 4 vertical colored faders + bank name */
        cv_rect(6, 33, 102, 134, MS_CARD);
        cv_text(12, 37, &FONT_T, stage_fbank_name(ctrl->fader_bank), MS_CYAN);
        if (ctrl->knob_mode == KNOB_MODE_MIDI_CC)
            ms_text_r(102, 37, &FONT_T, "CC", MS_ORANGE);
        for (i = 0; i < 4; i++) {
            int val = (int)ctrl->fader_val[ctrl->fader_bank][i];
            ms_fader_v(14 + i * 23, 52, 15, 98, val, FCOL[i], FDIM[i],
                       ctrl->pickup[i].caught, ctrl->pickup[i].dir);
            itoa_s(i + 1, num);
            ms_text_c(21 + i * 23, 153, &FONT_T, num, MS_DIM);
        }
        /* Right card: Chord ring + Mode + Slot A/B + BLE/SD status */
        cv_rect(114, 33, 120, 134, MS_CARD);
        ms_pill(120, 38, 52, 16, MS_PANEL, MS_MINT, &FONT_T, stage_mode_name(mix->mode));
        ms_pill(176, 38, 52, 16, sl->ble_enabled ? MS_CYAN_D : MS_PANEL,
                sl->ble_enabled ? MS_CYAN : MS_DIM, &FONT_T, sl->ble_enabled ? "BLE ON" : "BLE OFF");

        /* Center-right area: Live Stage HUD (Preset #, Octave, Active Voices bar & FX/Sustain status pills) */
        {
            /* Live Stage HUD: Preset #, Octave, Active Voices bar & FX/Sustain status pills */
            buf[0] = '#';
            if (ms_ui.preset_num < 10) { buf[1] = '0'; itoa_s(ms_ui.preset_num, buf + 2); }
            else itoa_s(ms_ui.preset_num, buf + 1);
            cv_text(122, 62, &FONT_M, buf, ms_eng_color(show_eng));

            buf[0] = 0; cat_s(buf, "OCT ");
            if (ms_ui.octave > 0) { cat_s(buf, "+"); itoa_s(ms_ui.octave, num); cat_s(buf, num); }
            else { itoa_s(ms_ui.octave, num); cat_s(buf, num); }
            ms_pill(174, 65, 54, 17, ms_ui.octave ? MS_ORNG_D : MS_PANEL,
                    ms_ui.octave ? MS_ORANGE : MS_TXT, &FONT_T, buf);

            /* Mini FX / Sustain / Arp active pills */
            ms_pill(120, 91, 25, 14, fx->p.chorus_mix ? MS_CYAN_D : MS_PANEL,
                    fx->p.chorus_mix ? MS_CYAN : MS_LINE, &FONT_T, "CH");
            ms_pill(148, 91, 25, 14, fx->p.delay_mix ? MS_MINT_D : MS_PANEL,
                    fx->p.delay_mix ? MS_MINT : MS_LINE, &FONT_T, "DL");
            ms_pill(176, 91, 25, 14, fx->p.reverb_mix ? MS_ORNG_D : MS_PANEL,
                    fx->p.reverb_mix ? MS_ORANGE : MS_LINE, &FONT_T, "RV");
            ms_pill(204, 91, 25, 14, (ms_ui.sustain_on || ms_ui.arp_on) ? MS_PURP_D : MS_PANEL,
                    (ms_ui.sustain_on || ms_ui.arp_on) ? MS_PURPLE : MS_LINE, &FONT_T,
                    ms_ui.arp_on ? "AR" : "SU");

            /* Active voices meter */
            cv_text(120, 111, &FONT_T, "VOICES", MS_DIM);
            itoa_s(ms_ui.voices, num);
            ms_text_r(228, 111, &FONT_T, num, ms_ui.voices ? MS_CYAN : MS_DIM);
            ms_bar_h(120, 124, 108, 4, (ms_ui.voices * 100) / 16, MS_CYAN);
        }

        /* Bottom of right card: Slot A/B (active slot highlighted) + SD status */
        buf[0] = 0; cat_s(buf, es ? "A:" : ">A:"); cat_s(buf, stage_eng_short(eng));
        cv_text(120, 136, &FONT_T, buf, es ? MS_DIM : MS_CYAN);
        buf[0] = 0; cat_s(buf, es ? ">B:" : "B:"); cat_s(buf, stage_eng_short((uint8_t)mix->slot[1].eng));
        ms_text_r(228, 136, &FONT_T, buf, es ? MS_MINT : MS_DIM);
        cv_text(120, 151, &FONT_T, ms_ui.sd_ok ? "SD: FAT32" : "FLASH INT",
                ms_ui.sd_ok ? MS_GREEN : MS_DIM);
        if (!stage_ctrl_local_effective(ctrl))
            ms_text_r(228, 151, &FONT_T, "LOC OFF", MS_RED);

    } else if (ms_ui.page == PG_PARA) {
        if (ms_ui.pad_mode == 1) {
            const fmdrum_piece_t *pc = &drum->kit.p[drum->last_piece & 15u];
            ms_draw_topbar("DRUM", MS_ORANGE, pc->name, ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);
            /* 4x4 colored pad matrix (image 5 inspired!) */
            for (i = 0; i < 16; i++) {
                int col_i = i & 3, row_i = i >> 2;
                int32_t px = 6 + col_i * 58, py = 33 + row_i * 33;
                int sel = (i == (int)(drum->last_piece & 15u));
                uint16_t topc = (i < 2) ? MS_ORANGE : (i < 5) ? MS_CYAN : (i < 7) ? MS_GREEN :
                                (i < 10) ? MS_PURPLE : MS_MINT;
                uint16_t bgc = sel ? MS_TXT : MS_CARD;
                cv_rect(px, py, 54, 29, bgc);
                cv_rect(px, py, 54, 3, topc);
                buf[0] = 0;
                {
                    int k;
                    for (k = 0; k < 6 && drum->kit.p[i].name[k]; k++) buf[k] = drum->kit.p[i].name[k];
                    buf[k] = 0;
                }
                ms_text_c(px + 27, py + 10, &FONT_T, buf, sel ? MS_BG : MS_TXT);
            }
        } else if (eng == ENG_ORGAN) {
            /* 2x4 8-Knob Organ Layout (Option 3: K1..K4 top row, K6..K8 + MASTER bottom row --
             * project convention keeps MASTER drawn in box 8/rightmost on every engine's screen,
             * even though the hardware pot it reads is physically K5)
             * + live 9-Drawbar mini-bargraph always visible at top! */
            static const char *const ORGSUB[5] = {
                "1/5 DRAW 1-7", "2/5 DB8-9+PERC", "3/5 BODY+COLOR", "4/5 LESLIE CORE", "5/5 AMP+DRIVE"
            };
            const organ_params_t *p = &mix->slot[0].u.organ.p;
            int sub = (ms_ui.para_sub >= 0 && ms_ui.para_sub < 5) ? ms_ui.para_sub : 0;
            ms_draw_topbar("ORGAN", MS_ORANGE, ORGSUB[sub],
                           ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);
            /* Live 9-Drawbar mini-visor (y = 31..86) */
            cv_rect(6, 31, 228, 56, MS_CARD);
            for (i = 0; i < 9; i++) {
                int32_t bx = 14 + i * 24;
                uint16_t bc = (i < 2) ? MS_ORANGE : (i == 2 || i == 3 || i == 5 || i == 8) ? MS_CYAN : MS_PURPLE;
                uint16_t dc = (i < 2) ? MS_ORNG_D : (i == 2 || i == 3 || i == 5 || i == 8) ? MS_CYAN_D : MS_PURP_D;
                ms_fader_v(bx, 35, 14, 38, (p->drawbar[i] * 127) / 8, bc, dc, 1, 0);
                itoa_s((int)p->drawbar[i], num);
                ms_text_c(bx + 7, 74, &FONT_T, num, bc);
            }
            /* Top Row: K1..K4 cards (y = 92..164) mirroring top physical row of SMK-37 */
            for (i = 0; i < 4; i++) {
                int32_t qx = 4 + i * 59;
                int pct = ms_ui.k[i].amt < 0
                    ? ((ms_ui.k[i].n > 1) ? (ms_ui.k[i].cur * 100) / (ms_ui.k[i].n - 1) : 50)
                    : (int)(ms_ui.k[i].amt * 100.0f + 0.5f);
                uint16_t bg = (ms_ui.active == i) ? MS_PANEL : MS_CARD;
                cv_rect(qx, 92, 55, 70, bg);
                ms_text_c(qx + 27, 97,  &FONT_T, ms_ui.k[i].label ? ms_ui.k[i].label : "", MS_DIM);
                ms_text_c(qx + 27, 118, &FONT_S, ms_ui.k[i].value, MS_TXT);
                ms_bar_h(qx + 5, 148, 45, 5, pct, FCOL[i]);
            }
            /* Bottom Row: K6..K8 + MASTER (y = 170..238) -- MASTER always box 8/rightmost */
            ms_draw_knob_strip(ms_ui.k2, ms_ui.active >= 4 ? ms_ui.active - 4 : -1);
        } else if (eng == ENG_VA || eng == ENG_FM || eng == ENG_SAMPLER || eng == ENG_EP) {
            /* Unified Modern 2x4 8-Knob Layout for VA (4p), FM (4p), Multi-Sampler (1p), Physical EP (2p) */
            if (eng == ENG_VA) {
                static const char *const VASUB[4] = {"1/4 FILTER", "2/4 OSC 1-3", "3/4 ENV ADSR", "4/4 MOD+ANA"};
                static const char *const VAWV[7] = {"SAW", "PULSE", "TRI", "SUPERSAW", "DWGS", "SINE", "MORPH"};
                static const char *const VAFT[5] = {"LP12", "BP12", "HP12", "MOOG24", "PKG"};
                const va_state_t *vs = &mix->slot[0].u.va;
                const va_params_t *p = &vs->p;
                int sub = (ms_ui.para_sub >= 0 && ms_ui.para_sub < 4) ? ms_ui.para_sub : 0;
                ms_draw_topbar("VA SYNTH", MS_CYAN, VASUB[sub],
                               ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);
                cv_rect(6, 31, 112, 56, MS_CARD);
                cv_text(12, 36, &FONT_T, VAWV[p->wave < 7u ? p->wave : 0u], MS_CYAN);
                cv_text(12, 53, &FONT_S, ms_ui.preset_name ? ms_ui.preset_name : "VA PATCH", MS_TXT);
                cv_text(12, 74, &FONT_T, VAFT[p->filt_type < 5u ? p->filt_type : 0u], MS_ORANGE);
                cv_rect(122, 31, 112, 56, MS_CARD);
                cv_text(128, 36, &FONT_T, "CUT", MS_DIM); ms_bar_h(154, 39, 74, 5, p->cutoff, MS_CYAN);
                cv_text(128, 52, &FONT_T, "RES", MS_DIM); ms_bar_h(154, 55, 74, 5, p->reso, MS_ORANGE);
                cv_text(128, 68, &FONT_T, "DRV", MS_DIM); ms_bar_h(154, 71, 74, 5, vs->filt_drive, MS_PURPLE);
            } else if (eng == ENG_FM) {
                static const char *const FMSUB[4] = {"1/4 FM LIVE", "2/4 FILT+LFO", "3/4 FM PLAY", "4/4 FM CORE"};
                const fm_state_t *fs = &mix->slot[0].u.fm;
                const fm_patch_t *fp = &fs->patch;
                int sub = (ms_ui.para_sub >= 0 && ms_ui.para_sub < 4) ? ms_ui.para_sub : 0;
                ms_draw_topbar("FM 6-OP", MS_PURPLE, FMSUB[sub],
                               ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);
                cv_rect(6, 31, 112, 56, MS_CARD);
                cv_text(12, 36, &FONT_T, "DX7 ALGO", MS_DIM);
                itoa_s((int)fp->algorithm + 1, num);
                cv_text(74, 36, &FONT_T, num, MS_PURPLE);
                cv_text(12, 54, &FONT_S, ms_ui.preset_name ? ms_ui.preset_name : "FM PATCH", MS_TXT);
                cv_text(12, 74, &FONT_T, fs->dac_mode ? "DX7 12-BIT DAC" : "PADS 1-16 = 16 FM",
                        fs->dac_mode ? MS_ORANGE : MS_CYAN);
                cv_rect(122, 31, 112, 56, MS_CARD);
                cv_text(128, 36, &FONT_T, "CUT", MS_DIM); ms_bar_h(154, 39, 74, 5, fs->cutoff, MS_CYAN);
                cv_text(128, 52, &FONT_T, "BRT", MS_DIM); ms_bar_h(154, 55, 74, 5, fp->mod_bright, MS_PURPLE);
                cv_text(128, 68, &FONT_T, "DRV", MS_DIM); ms_bar_h(154, 71, 74, 5, fs->drive, MS_ORANGE);
            } else if (eng == ENG_EP) {
                static const char *const EPSUB[3] = {"1/3 EP STAGE", "2/3 EP PHYS", "3/3 EP HYBRID"};
                static const char *const EPAMP[4] = {"SUITCASE", "TWIN AMP", "WURLI 200", "DIRECT DI"};
                const ep_state_t *ep = &mix->slot[0].u.ep;
                int sub = (ms_ui.para_sub >= 0 && ms_ui.para_sub < 3) ? ms_ui.para_sub : 0;
                ms_draw_topbar("RHODES EP", MS_ORANGE, EPSUB[sub],
                               ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);
                cv_rect(6, 31, 112, 56, MS_CARD);
                cv_text(12, 36, &FONT_T, EPAMP[ep->amp_type & 3u], MS_ORANGE);
                cv_text(12, 53, &FONT_S, ms_ui.preset_name ? ms_ui.preset_name : "RHODES 73", MS_TXT);
                if (sub == 2)
                    cv_text(12, 74, &FONT_T, ep_hybrid_validate() ? ep_hybrid_user_name() : "HYB: FACTORY", MS_MINT);
                else
                    cv_text(12, 74, &FONT_T, ep->p.stereo_pan ? "STEREO AUTOPAN" : "MONO VIBRATO", MS_CYAN);
                cv_rect(122, 31, 112, 56, MS_CARD);
                if (sub == 2) {
                    cv_text(128, 36, &FONT_T, "ATK", MS_DIM); ms_bar_h(154, 39, 74, 5, ep->atk_lvl, MS_CYAN);
                    cv_text(128, 52, &FONT_T, "BDY", MS_DIM); ms_bar_h(154, 55, 74, 5, ep->body_lvl, MS_PURPLE);
                    cv_text(128, 68, &FONT_T, "PHY", MS_DIM); ms_bar_h(154, 71, 74, 5, ep->phys_lvl, MS_ORANGE);
                } else {
                    cv_text(128, 36, &FONT_T, "TIN", MS_DIM); ms_bar_h(154, 39, 74, 5, ep->p.tine, MS_CYAN);
                    cv_text(128, 52, &FONT_T, "BRK", MS_DIM); ms_bar_h(154, 55, 74, 5, ep->p.bark, MS_ORANGE);
                    cv_text(128, 68, &FONT_T, "TRM", MS_DIM); ms_bar_h(154, 71, 74, 5, ep->p.trem_depth, MS_MINT);
                }
            } else {
                static const char *const SMPSUB[7] = {"1/7 MULTI-SMP", "2/7 CUTOFF ENV", "3/7 LAYER 2",
                                                        "4/7 LEVELS", "5/7 BODY ENV", "6/7 BODY TONE",
                                                        "7/7 COMPRESSOR"};
                int sub = (ms_ui.para_sub >= 0 && ms_ui.para_sub < 7) ? ms_ui.para_sub : 0;
                ms_draw_topbar("SAMPLER", MS_MINT, SMPSUB[sub],
                               ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);
                cv_rect(6, 31, 112, 56, MS_CARD);
                cv_text(12, 36, &FONT_T, ms_ui.sd_ok ? "SD FAT32" : "FLASH / RAM", ms_ui.sd_ok ? MS_GREEN : MS_CYAN);
                cv_text(12, 53, &FONT_S, ms_ui.preset_name ? ms_ui.preset_name : "SAMPLER", MS_TXT);
                cv_text(12, 74, &FONT_T, "VOICES", MS_DIM);
                itoa_s(ms_ui.voices, num);
                cv_text(58, 74, &FONT_T, num, MS_MINT);
                cv_rect(122, 31, 112, 56, MS_CARD);
                if (sub == 1) {
                    cv_text(128, 40, &FONT_T, "A FILTER THAT", MS_DIM);
                    cv_text(128, 56, &FONT_T, "CLOSES OVER", MS_DIM);
                    cv_text(128, 72, &FONT_T, "TIME, PER NOTE", MS_DIM);
                } else if (sub == 3) {
                    cv_text(128, 40, &FONT_T, "SAMPLE, WOOD AND", MS_DIM);
                    cv_text(128, 56, &FONT_T, "BODY EACH HAVE", MS_DIM);
                    cv_text(128, 72, &FONT_T, "THEIR OWN LEVEL", MS_DIM);
                } else if (sub == 4) {
                    cv_text(128, 40, &FONT_T, "SUS < 100 LETS IT", MS_DIM);
                    cv_text(128, 56, &FONT_T, "SETTLE DOWN EVEN", MS_DIM);
                    cv_text(128, 72, &FONT_T, "WHILE KEY IS DOWN", MS_DIM);
                } else if (sub == 5) {
                    cv_text(128, 40, &FONT_T, "A BELL/PEAK EQ:", MS_DIM);
                    cv_text(128, 56, &FONT_T, "FREQ + GAIN + Q,", MS_DIM);
                    cv_text(128, 72, &FONT_T, "THEN K4 CUTOFF", MS_DIM);
                } else if (sub == 6) {
                    cv_text(128, 40, &FONT_T, "LOWER THR = MORE", MS_DIM);
                    cv_text(128, 56, &FONT_T, "AUTO MAKEUP ON", MS_DIM);
                    cv_text(128, 72, &FONT_T, "THE DECAY TAIL", MS_DIM);
                } else {
                    cv_text(128, 36, &FONT_T, "BRT", MS_DIM); ms_bar_h(154, 39, 74, 5, ms_ui.piano_brill, MS_CYAN);
                    cv_text(128, 52, &FONT_T, "PAD", MS_DIM); ms_bar_h(154, 55, 74, 5, ms_ui.piano_pad, MS_PURPLE);
                    cv_text(128, 68, &FONT_T, "RES", MS_DIM); ms_bar_h(154, 71, 74, 5, ms_ui.piano_reso, MS_ORANGE);
                }
            }
            /* Top Row: K1..K4 cards (y = 92..162) */
            for (i = 0; i < 4; i++) {
                int32_t qx = 4 + i * 59;
                int pct = ms_ui.k[i].amt < 0
                    ? ((ms_ui.k[i].n > 1) ? (ms_ui.k[i].cur * 100) / (ms_ui.k[i].n - 1) : 50)
                    : (int)(ms_ui.k[i].amt * 100.0f + 0.5f);
                uint16_t bg = (ms_ui.active == i) ? MS_PANEL : MS_CARD;
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                cv_rect(qx, 92, 55, 70, bg);
                ms_text_c(qx + 27, 97,  &FONT_T, ms_ui.k[i].label ? ms_ui.k[i].label : "", MS_DIM);
                ms_text_c(qx + 27, 118, &FONT_S, ms_ui.k[i].value, MS_TXT);
                ms_bar_h(qx + 5, 148, 45, 5, pct, FCOL[i]);
            }
            /* Bottom Row: K6..K8 + MASTER (y = 170..238) -- MASTER always box 8/rightmost */
            ms_draw_knob_strip(ms_ui.k2, ms_ui.active >= 4 ? ms_ui.active - 4 : -1);
        }
    } else if (ms_ui.page == PG_FX) {
        static const char *const MODN[4] = {"OFF", "TREM", "PAN", "PHAS"};
        static const char *const EQL[4]  = {"LOW", "LMID", "HMID", "HIGH"};
        static const char *const FXSUB[7] = {
            "1/7 FX MIX", "2/7 ROTARY", "3/7 CHORUS", "4/7 DELAY",
            "5/7 REVERB", "6/7 EQ 4B",  "7/7 INSERT"
        };
        int fsub = (ms_ui.fx_sub >= 0 && ms_ui.fx_sub < 7) ? ms_ui.fx_sub : 0;
        ms_draw_topbar("FX", MS_CYAN, FXSUB[fsub],
                       ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);

        if (fsub == 1 || fsub == 2 || fsub == 3 || fsub == 4 || fsub == 6) {
            /* Dedicated 2x2 Quadrant Editor for ROTARY, CHORUS, DELAY, REVERB, or MOD INSERT */
            const char *p0 = "", *p1 = "";
            uint16_t p0bg = MS_CARD, p0fg = MS_TXT, p1fg = MS_MINT;
            if (fsub == 1) {
                const organ_state_t *og = &mix->slot[0].u.organ;
                p0 = !og->p.rotary_on ? "ROTARY: OFF" : og->p.rotary_fast ? "ROTARY: FAST" : "ROTARY: SLOW";
                p0bg = !og->p.rotary_on ? MS_CARD : og->p.rotary_fast ? MS_ORANGE : MS_CYAN;
                p0fg = !og->p.rotary_on ? MS_DIM : MS_BG;
                p1 = "LESLIE 122 SIM";
            } else if (fsub == 2) {
                p0 = fx->p.chorus_mix ? "CHORUS: ON" : "CHORUS: OFF";
                p0bg = fx->p.chorus_mix ? MS_CYAN : MS_CARD; p0fg = fx->p.chorus_mix ? MS_BG : MS_DIM;
                p1 = "STEREO BBD MOD";
            } else if (fsub == 3) {
                p0 = fx->p.delay_mix ? "DELAY: ON" : "DELAY: OFF";
                p0bg = fx->p.delay_mix ? MS_MINT : MS_CARD; p0fg = fx->p.delay_mix ? MS_BG : MS_DIM;
                p1 = fx->p.delay_pingpong ? "PING-PONG L<->R" : "STEREO NORMAL";
            } else if (fsub == 4) {
                p0 = fx->p.reverb_mix ? "REVERB: ON" : "REVERB: OFF";
                p0bg = fx->p.reverb_mix ? MS_ORANGE : MS_CARD; p0fg = fx->p.reverb_mix ? MS_BG : MS_DIM;
                p1 = "STEREO FDN HALL";
            } else {
                buf[0] = 0; cat_s(buf, "INS: "); cat_s(buf, MODN[fx->p.mod_type & 3u]);
                p0 = buf;
                p0bg = fx->p.mod_type ? MS_PURPLE : MS_CARD; p0fg = fx->p.mod_type ? MS_BG : MS_DIM;
                p1 = fx->p.limiter_on ? "LIMITER: ON" : "LIMITER: OFF";
            }
            ms_pill(8, 32, 102, 16, p0bg, p0fg, &FONT_T, p0);
            ms_pill(116, 32, 116, 16, MS_CARD, p1fg, &FONT_T, p1);
            for (i = 0; i < 4; i++) {
                int32_t qx = 6 + (i & 1) * 116, qy = 54 + (i >> 1) * 58;
                int pct = ms_ui.k[i].amt < 0
                    ? ((ms_ui.k[i].n > 1) ? (ms_ui.k[i].cur * 100) / (ms_ui.k[i].n - 1) : 50)
                    : (int)(ms_ui.k[i].amt * 100.0f + 0.5f);
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                cv_rect(qx, qy, 112, 53, MS_CARD);
                cv_text(qx + 8, qy + 5, &FONT_T, ms_ui.k[i].label ? ms_ui.k[i].label : "", MS_DIM);
                ms_text_c(qx + 56, qy + 19, &FONT_B, ms_ui.k[i].value, FCOL[i]);
                ms_bar_h(qx + 8, qy + 43, 96, 4, pct, FCOL[i]);
            }
        } else {
            /* 1/7 FX MIX overview & 6/7 4-BAND EQ view */
            buf[0] = 0; cat_s(buf, "INS:"); cat_s(buf, MODN[fx->p.mod_type & 3u]);
            ms_pill(8, 32, 72, 16, MS_PURP_D, MS_PURPLE, &FONT_T, buf);
            ms_pill(86, 32, 74, 16, fsub == 0 ? MS_CYAN : MS_CYAN_D,
                    fsub == 0 ? MS_BG : MS_CYAN, &FONT_T, fx->p.delay_pingpong ? "DLY:PINGP" : "DLY:NORM");
            ms_pill(166, 32, 66, 16, fx->p.limiter_on ? MS_MINT_D : MS_CARD,
                    fx->p.limiter_on ? MS_GREEN : MS_DIM, &FONT_T, fx->p.limiter_on ? "LIM:ON" : "LIM:OFF");
            /* Left: 4-Band EQ mixer columns (highlighted when on 6/7 EQ 4B) */
            cv_rect(6, 54, 116, 114, MS_CARD);
            if (fsub == 5) cv_rect(6, 54, 116, 2, MS_MINT);
            cv_text(12, 58, &FONT_T, "4-BAND EQ", fsub == 5 ? MS_MINT : MS_DIM);
            for (i = 0; i < 4; i++) {
                int g = (int)fx->p.eq_gain[i]; /* -12..+12 */
                int v127 = ((g + 12) * 127) / 24;
                ms_fader_v(14 + i * 26, 73, 16, 74, v127, FCOL[i], FDIM[i], 1, 0);
                ms_text_c(22 + i * 26, 151, &FONT_T, EQL[i], FCOL[i]);
            }
            /* Right: Chorus / Delay / Reverb / Mod horizontal meters */
            cv_rect(128, 54, 106, 114, MS_CARD);
            cv_text(134, 60, &FONT_T, "CHORUS", MS_CYAN);   ms_bar_h(134, 73, 92, 5, fx->p.chorus_mix, MS_CYAN);
            cv_text(134, 85, &FONT_T, "DELAY", MS_MINT);    ms_bar_h(134, 98, 92, 5, fx->p.delay_mix, MS_MINT);
            cv_text(134, 110, &FONT_T, "REVERB", MS_ORANGE); ms_bar_h(134, 123, 92, 5, fx->p.reverb_mix, MS_ORANGE);
            cv_text(134, 135, &FONT_T, "MOD DEPTH", MS_PURPLE); ms_bar_h(134, 148, 92, 5, fx->p.mod_depth, MS_PURPLE);
        }

    } else if (ms_ui.sys_sub == 1) { /* GLOBE 2nd tap -> 2/3 Tuning & Pitch Bend Range */
        ms_draw_topbar("TUNING", MS_CYAN, "2/3 BEND+SPLIT", ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);
        for (i = 0; i < 4; i++) {
            int32_t qx = 6 + (i & 1) * 116, qy = 33 + (i >> 1) * 68;
            int pct = ms_ui.k[i].amt < 0 ? 50 : (int)(ms_ui.k[i].amt * 100.0f + 0.5f);
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            cv_rect(qx, qy, 112, 62, MS_CARD);
            cv_text(qx + 8, qy + 6, &FONT_T, ms_ui.k[i].label ? ms_ui.k[i].label : "", MS_DIM);
            ms_text_c(qx + 56, qy + 22, &FONT_M, ms_ui.k[i].value, FCOL[i]);
            ms_bar_h(qx + 8, qy + 52, 96, 4, pct, FCOL[i]);
        }

    } else if (ms_ui.sys_sub == 2) { /* GLOBE 3rd tap -> Quick Shortcuts Help */
        ms_draw_topbar("HELP", MS_CYAN, "SHORTCUTS", ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);
        cv_rect(6, 33, 228, 134, MS_CARD);
        cv_text(14, 39,  &FONT_T, "PATCH x2",    MS_CYAN);   cv_text(88, 39,  &FONT_T, "SLOT A / B FOCUS", MS_TXT);
        cv_text(14, 56,  &FONT_T, "PARA / FX",   MS_MINT);   cv_text(88, 56,  &FONT_T, "TAP CYCLES SUBPAGE", MS_TXT);
        cv_text(14, 73,  &FONT_T, "HOLD SCALE",  MS_PURPLE); cv_text(88, 73,  &FONT_T, "+ KEY = SPLIT LEARN", MS_TXT);
        cv_text(14, 90,  &FONT_T, "HOLD PAD 1S", MS_ORANGE); cv_text(88, 90,  &FONT_T, "SAVE SETLIST TO FLASH", MS_TXT);
        cv_text(14, 107, &FONT_T, "HOLD FX",     MS_RED);    cv_text(88, 107, &FONT_T, "PANIC (ALL NOTES OFF)", MS_TXT);
        cv_text(14, 124, &FONT_T, "HOLD PARA",   MS_ORANGE); cv_text(88, 124, &FONT_T, "SAVE FM DRUM KIT", MS_TXT);
        cv_rect(14, 141, 212, 1, MS_LINE);
        ms_text_c(120, 148, &FONT_T, "K5:BPM  K6:VOL B  K7:REV  K8:MST", MS_MINT);

    } else { /* PG_SYSTEM */
        ms_draw_topbar("SYS", MS_MINT, "SMK-37 PRO", ms_ui.bpm, ms_ui.beat_pulse, ms_ui.toast0, ms_ui.toast1);
        /* 2x2 System cards */
        cv_rect(6, 33, 112, 62, MS_CARD);
        cv_text(14, 39, &FONT_T, "STORAGE", MS_DIM);
        ms_text_c(62, 58, &FONT_B, ms_ui.sd_ok ? "SD FAT32" : "FLASH INT", ms_ui.sd_ok ? MS_GREEN : MS_CYAN);
        cv_text(14, 79, &FONT_T, "16 USER + KIT", MS_DIM);

        cv_rect(122, 33, 112, 62, MS_CARD);
        cv_text(130, 39, &FONT_T, "BLUETOOTH MIDI", MS_DIM);
        ms_text_c(178, 58, &FONT_B, sl->ble_enabled ? "BLE ON" : "BLE OFF", sl->ble_enabled ? MS_CYAN : MS_DIM);
        cv_text(130, 79, &FONT_T, "BT BTN TOGGLE", MS_DIM);

        cv_rect(6, 101, 112, 62, MS_CARD);
        cv_text(14, 107, &FONT_T, "DRUM ENGINE", MS_DIM);
        ms_text_c(62, 126, &FONT_B, drum->use_pcm_sd ? "SD PCM" : "FM 16-PC", MS_ORANGE);
        cv_text(14, 147, &FONT_T, "EDIT IN PARA", MS_DIM);

        cv_rect(122, 101, 112, 62, MS_CARD);
        cv_text(130, 107, &FONT_T, "PAD BRIGHTNESS", MS_DIM);
        itoa_s((int)sl->led_brightness, num); cat_s(num, "%");
        ms_text_c(178, 124, &FONT_M, num, MS_MINT);
        ms_bar_h(130, 152, 96, 4, sl->led_brightness, MS_MINT);
    }

    if (!ms_ui.has_k2)
        ms_draw_knob_strip(ms_ui.k, ms_ui.active);
}
