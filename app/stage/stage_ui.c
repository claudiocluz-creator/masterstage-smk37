/* SPDX-License-Identifier: MPL-2.0
 * Master Stage Firmware — Stage Performance, Organ Drawbars & System OLED Pages (Phase 5).
 *
 * Uses draw.c's banded RGB565 primitives (zero extra .pool RAM). Included in app/app.c. */

static const char *stage_eng_short(uint8_t eng)
{
    switch (eng) {
    case ENG_SAMPLER: return "PCM";
    case ENG_ORGAN:   return "ORG";
    case ENG_FM:      return "FM";
    case ENG_VA:      return "VA";
    case ENG_EP:      return "RHODES";
    default:          return "---";
    }
}

static const char *stage_mode_name(stage_perf_mode_t m)
{
    switch (m) {
    case PERF_LAYER:  return "LAYER";
    case PERF_SPLIT:  return "SPLIT";
    case PERF_ACCOMP: return "ACCOMP";
    default:          return "SINGLE";
    }
}

static const char *stage_fbank_name(stage_fader_bank_t b)
{
    switch (b) {
    case FADER_BANK_FX:       return "FX";
    case FADER_BANK_DRAWBARS: return "DRAWB";
    default:                  return "MIXER";
    }
}

/* 1. Main Stage Screen: Setlist, Mode/Engines, Chord, BPM/Arranger, 4 Faders + Soft Takeover arrows */
static void stage_page_main(const stage_mix_t *mix, const stage_ctrl_t *ctrl,
                            const arranger_t *arr, const stage_setlist_store_t *sl)
{
    static const char *const NOTE_N[12] = {"C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B"};
    const setlist_slot_t *cur = &sl->slot[sl->active_slot & 15u];
    char line[36], num[12];
    int i;

    /* Active Setlist Name & Mode Badge */
    text(14, 34, &F_HEAD12, cur->used ? cur->name : "STAGE INIT", GOLD_HI, 1, 'l', 1.0f);
    text(226, 34, &F_HEAD11, stage_mode_name(mix->mode), IVORY, 1, 'r', 0.9f);
    hairline(12, 228, 52, GOLD_DIM, 0.7f, 0);

    /* Slot A / Slot B Engine summary */
    line[0] = 0;
    cat_s(line, "A: "); cat_s(line, stage_eng_short((uint8_t)mix->slot[0].eng));
    cat_s(line, "   B: "); cat_s(line, stage_eng_short((uint8_t)mix->slot[1].eng));
    text(14, 60, &F_TEXT12, line, IVORY, 0, 'l', 0.95f);

    /* Detected Chord + Arranger BPM/Var */
    line[0] = 0;
    cat_s(line, NOTE_N[arr->chord.root % 12u]);
    cat_s(line, " ");
    cat_s(line, chord_qual_name(arr->chord.qual));
    if (arr->chord.locked) cat_s(line, " [L]");
    text(14, 82, &F_HEAD12, line, GOLD, 1, 'l', 1.0f);

    line[0] = 0;
    itoa_s((int)arr->bpm, num);
    cat_s(line, num); cat_s(line, " BPM ");
    cat_s(line, arr->running ? "RUN" : (arr->sync_start ? "SYNC" : "STOP"));
    text(226, 82, &F_TEXT11, line, IVORY_DIM, 0, 'r', 0.9f);

    /* 4 Faders bar meters + Soft Takeover Pickup direction indicator (^ / v) */
    text(14, 108, &F_HEAD9, stage_fbank_name(ctrl->fader_bank), GOLD_DIM, 1, 'l', 0.9f);
    if (!stage_ctrl_local_effective(ctrl))
        text(120, 108, &F_HEAD9, "LOCAL OFF", FELT_HI, 1, 'c', 1.0f);
    if (ctrl->knob_mode == KNOB_MODE_MIDI_CC)
        text(226, 108, &F_HEAD9, "KNOB CC", GOLD_HI, 1, 'r', 1.0f);

    for (i = 0; i < STAGE_NFADERS; i++) {
        int x0 = 24 + i * 52, y0 = 124, bw = 34, bh = 52;
        int val = (int)ctrl->fader_val[ctrl->fader_bank][i];
        int fh  = (val * bh) / 127;
        rect(x0, y0, x0 + bw, y0 + bh, LACQ1, 220);
        if (fh > 0)
            rect(x0 + 2, y0 + bh - fh, x0 + bw - 2, y0 + bh, ctrl->pickup[i].caught ? GOLD : GOLD_DIM, 230);
        if (!ctrl->pickup[i].caught && ctrl->pickup[i].dir != 0)
            text(x0 + bw / 2, y0 + 2, &F_TEXT11, ctrl->pickup[i].dir > 0 ? "^" : "v", IVORY, 0, 'c', 1.0f);
    }
}

/* 2. Organ Tonewheel Drawbars Screen (9 drawbars 0..8 + Perc / Drive / Rotary status) */
static void stage_page_drawbars(const organ_state_t *org)
{
    static const char *const DB_LBL[ORG_NDRAWBARS] = {"16","5","8","4","2","2","1","1","1"};
    int i;
    char st[36];
    for (i = 0; i < ORG_NDRAWBARS; i++) {
        int x0 = 15 + i * 24, y0 = 42, bw = 18, bh = 104;
        int lvl = org->p.drawbar[i];
        int fh  = (lvl * bh) / 8;
        rgb_t col = (i == 0 || i == 1) ? COPPER : (i == 2 || i == 3 || i == 5 || i == 8) ? IVORY : GREY;
        rect(x0, y0, x0 + bw, y0 + bh, LACQ1, 210);
        if (fh > 0)
            rect(x0 + 2, y0, x0 + bw - 2, y0 + fh, col, 235);
        text(x0 + bw / 2, y0 + bh + 4, &F_HEAD9, DB_LBL[i], IVORY_DIM, 0, 'c', 0.9f);
    }
    st[0] = 0;
    cat_s(st, org->p.rotary_fast ? "ROT:FAST  " : "ROT:SLOW  ");
    cat_s(st, org->p.perc_on ? (org->p.perc_3rd ? "PERC:3RD" : "PERC:2ND") : "PERC:OFF");
    text(120, 166, &F_TEXT11, st, GOLD, 0, 'c', 0.95f);
}

/* 3. System & FX Menu Screen: SD status, BLE On/Off, LED Brightness, Local Control, Delay Ping-Pong, Drum Kit */
static void stage_page_system(int sd_ok, const stage_ctrl_t *ctrl, const stage_setlist_store_t *sl,
                              const stage_fx_t *fx, const fmdrum_state_t *drum)
{
    char line[36], num[12];
    text(18, 34, &F_TEXT12, sd_ok ? "MICROSD:  MOUNTED (FAT32)" : "MICROSD:  FLASH FALLBACK",
         sd_ok ? GOLD_HI : IVORY_DIM, 0, 'l', 1.0f);
    text(18, 54, &F_TEXT12, sl->ble_enabled ? "BLE MIDI: ON" : "BLE MIDI: OFF (STAGE SAVE)",
         sl->ble_enabled ? GOLD : IVORY_DIM, 0, 'l', 1.0f);
    line[0] = 0;
    cat_s(line, "PAD LEDS: "); itoa_s((int)sl->led_brightness, num); cat_s(line, num); cat_s(line, "%");
    text(18, 74, &F_TEXT12, line, IVORY, 0, 'l', 0.95f);
    text(18, 94, &F_TEXT12, stage_ctrl_local_effective(ctrl) ? "LOCAL:    ON (INTERNAL)" : "LOCAL:    OFF (MIDI CTRL)",
         IVORY, 0, 'l', 0.95f);
    text(18, 114, &F_TEXT12, ctrl->knob_mode == KNOB_MODE_MIDI_CC ? "KNOBS:    LATCH MIDI CC" : "KNOBS:    ENGINE PARAMS",
         IVORY, 0, 'l', 0.95f);
    line[0] = 0;
    cat_s(line, "DELAY:    "); cat_s(line, (fx && fx->p.delay_pingpong) ? "PING-PONG" : "NORMAL");
    text(18, 134, &F_TEXT12, line, GOLD, 0, 'l', 0.95f);
    line[0] = 0;
    cat_s(line, "DRUMS:    "); cat_s(line, (drum && drum->use_pcm_sd) ? "SD PCM (/BANKS)" : "FM KIT (16PC)");
    text(18, 154, &F_TEXT12, line, GOLD_DIM, 0, 'l', 0.95f);
}

/* 4. FM Drum Kit Editor Screen (last triggered piece + K1..K8 live parameters) */
static void stage_page_fmdrum(const fmdrum_state_t *drum)
{
    static const char *const MODE_N[3] = {"TONE", "SNARE", "METAL"};
    const fmdrum_piece_t *pc;
    char line[36], num[12];
    if (!drum) return;
    pc = &drum->kit.p[drum->last_piece & 15u];

    line[0] = 0;
    cat_s(line, "PAD "); itoa_s((int)(drum->last_piece & 15u) + 1, num); cat_s(line, num);
    cat_s(line, ": "); cat_s(line, pc->name);
    text(14, 34, &F_HEAD12, line, GOLD_HI, 1, 'l', 1.0f);
    text(226, 34, &F_HEAD11, MODE_N[pc->tone_mode < 3u ? pc->tone_mode : 0u], IVORY, 1, 'r', 0.9f);
    hairline(12, 228, 52, GOLD_DIM, 0.7f, 0);

    line[0] = 0; cat_s(line, "K1 PIT:"); itoa_s((int)pc->pitch, num); cat_s(line, num);
    cat_s(line, "   K2 SWP:"); itoa_s((int)pc->sweep, num); cat_s(line, num);
    text(16, 66, &F_TEXT12, line, IVORY, 0, 'l', 0.95f);

    line[0] = 0; cat_s(line, "K3 DEC:"); itoa_s((int)pc->decay, num); cat_s(line, num);
    cat_s(line, "   K4 MOD:"); itoa_s((int)pc->mod_index, num); cat_s(line, num);
    text(16, 92, &F_TEXT12, line, IVORY, 0, 'l', 0.95f);

    line[0] = 0; cat_s(line, "K5 NOI:"); itoa_s((int)pc->noise_fb, num); cat_s(line, num);
    cat_s(line, "   K6 VOL:"); itoa_s((int)pc->volume, num); cat_s(line, num);
    text(16, 118, &F_TEXT12, line, IVORY, 0, 'l', 0.95f);

    line[0] = 0; cat_s(line, "K7 PAN:"); itoa_s((int)pc->pan, num); cat_s(line, num);
    cat_s(line, "   CHK:"); itoa_s((int)pc->choke_group, num); cat_s(line, num);
    text(16, 144, &F_TEXT12, line, GOLD, 0, 'l', 0.95f);
}

/* 5. Native Engine Parameters Screen (PARA button) */
static void stage_page_params(const stage_mix_t *mix, const fmdrum_state_t *drum, int pad_mode,
                              int piano_tone, int piano_brill, int piano_reso, int piano_pad)
{
    char line[40], num[12];
    if (pad_mode == 1) {
        stage_page_fmdrum(drum);
        return;
    }
    if (mix->slot[0].eng == ENG_ORGAN) {
        const organ_params_t *p = &mix->slot[0].u.organ.p;
        stage_page_drawbars(&mix->slot[0].u.organ);
        line[0] = 0;
        cat_s(line, "DRV:"); itoa_s((int)p->drive, num); cat_s(line, num);
        cat_s(line, "  CLK:"); itoa_s((int)p->key_click, num); cat_s(line, num);
        text(120, 26, &F_HEAD9, line, GOLD_HI, 1, 'c', 1.0f);
        return;
    }
    if (mix->slot[0].eng == ENG_VA) {
        static const char *const VMOD[3] = {"POLY", "MONO", "LEGATO"};
        const va_params_t *p = &mix->slot[0].u.va.p;
        text(16, 36, &F_HEAD12, "VA / SUPERSAW PARAMS", GOLD_HI, 1, 'l', 1.0f);
        hairline(12, 228, 54, GOLD_DIM, 0.7f, 0);
        line[0] = 0; cat_s(line, "CUTOFF: "); itoa_s((int)p->cutoff, num); cat_s(line, num);
        cat_s(line, "   RESO: "); itoa_s((int)p->reso, num); cat_s(line, num);
        text(16, 70, &F_TEXT12, line, IVORY, 0, 'l', 0.95f);
        line[0] = 0; cat_s(line, "GLIDE:  "); itoa_s((int)p->glide, num); cat_s(line, num);
        cat_s(line, "   VOICE: "); cat_s(line, VMOD[p->poly_mode < 3u ? p->poly_mode : 0u]);
        text(16, 98, &F_TEXT12, line, GOLD, 0, 'l', 0.95f);
        line[0] = 0; cat_s(line, "DETUNE: "); itoa_s((int)p->detune, num); cat_s(line, num);
        cat_s(line, "   SUB:  "); itoa_s((int)p->sub_level, num); cat_s(line, num);
        text(16, 126, &F_TEXT12, line, IVORY_DIM, 0, 'l', 0.95f);
        return;
    }
    if (mix->slot[0].eng == ENG_FM) {
        const fm_patch_t *p = &mix->slot[0].u.fm.patch;
        text(16, 36, &F_HEAD12, p->name[0] ? p->name : "FM 6-OP DX7", GOLD_HI, 1, 'l', 1.0f);
        hairline(12, 228, 54, GOLD_DIM, 0.7f, 0);
        line[0] = 0; cat_s(line, "ALGO: "); itoa_s((int)p->algorithm + 1, num); cat_s(line, num);
        cat_s(line, "   FEEDBACK: "); itoa_s((int)p->feedback, num); cat_s(line, num);
        text(16, 74, &F_TEXT12, line, IVORY, 0, 'l', 0.95f);
        line[0] = 0; cat_s(line, "MOD LVL: "); itoa_s((int)p->op[1].level, num); cat_s(line, num);
        cat_s(line, "   REL: "); itoa_s((int)p->op[0].r[3], num); cat_s(line, num);
        text(16, 104, &F_TEXT12, line, GOLD, 0, 'l', 0.95f);
        return;
    }
    /* Piano PCM params */
    {
        static const char *const PT[4] = {"CONCERT", "STUDIO", "VINTAGE", "JAZZ"};
        text(16, 36, &F_HEAD12, "ACOUSTIC PIANO PARAMS", GOLD_HI, 1, 'l', 1.0f);
        hairline(12, 228, 54, GOLD_DIM, 0.7f, 0);
        line[0] = 0; cat_s(line, "TONE: "); cat_s(line, PT[piano_tone & 3]);
        cat_s(line, "  BRILL: "); itoa_s(piano_brill, num); cat_s(line, num);
        text(16, 74, &F_TEXT12, line, IVORY, 0, 'l', 0.95f);
        line[0] = 0; cat_s(line, "RESO: "); itoa_s(piano_reso, num); cat_s(line, num);
        cat_s(line, "  PAD: "); itoa_s(piano_pad, num); cat_s(line, num);
        text(16, 104, &F_TEXT12, line, GOLD, 0, 'l', 0.95f);
    }
}

/* 6. Native FX & 4-Band EQ Screen (FX button) */
static void stage_page_fx(const stage_fx_t *fx)
{
    static const char *const MOD_N[4] = {"OFF", "TREMOLO", "AUTOPAN", "PHASER"};
    const stage_fx_params_t *p = &fx->p;
    char line[40], num[12];
    text(16, 36, &F_HEAD12, "STAGE FX & MASTER EQ", GOLD_HI, 1, 'l', 1.0f);
    hairline(12, 228, 54, GOLD_DIM, 0.7f, 0);

    line[0] = 0; cat_s(line, "CHORUS: "); itoa_s((int)p->chorus_mix, num); cat_s(line, num);
    cat_s(line, "%   REVERB: "); itoa_s((int)p->reverb_mix, num); cat_s(line, num); cat_s(line, "%");
    text(16, 70, &F_TEXT12, line, IVORY, 0, 'l', 0.95f);

    line[0] = 0; cat_s(line, "DELAY:  "); itoa_s((int)p->delay_mix, num); cat_s(line, num);
    cat_s(line, "%  "); cat_s(line, p->delay_pingpong ? "[PING-PONG]" : "[NORMAL]");
    text(16, 98, &F_TEXT12, line, GOLD, 0, 'l', 0.95f);

    line[0] = 0; cat_s(line, "INSERT: "); cat_s(line, MOD_N[p->mod_type < 4u ? p->mod_type : 0u]);
    cat_s(line, " ("); itoa_s((int)p->mod_depth, num); cat_s(line, num); cat_s(line, "%)");
    text(16, 126, &F_TEXT12, line, IVORY, 0, 'l', 0.95f);

    line[0] = 0; cat_s(line, "LIMITER: "); cat_s(line, p->limiter_on ? "ON" : "OFF");
    cat_s(line, "  EQ L:"); itoa_s((int)p->eq_gain[0], num); cat_s(line, num);
    cat_s(line, " H:"); itoa_s((int)p->eq_gain[3], num); cat_s(line, num);
    text(16, 154, &F_TEXT12, line, IVORY_DIM, 0, 'l', 0.95f);
}
