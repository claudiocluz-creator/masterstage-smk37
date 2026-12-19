#!/usr/bin/env python3
"""
Generate app/dsp/organ_b3_tables.h (Flash-only tables, 0 bytes extra .pool RAM):
  1. B3_WHEEL_WAVE[8][256] (4 KB): 8 real 1955 Hammond B3 tonewheel profiles (complex tooth -> pure LC)
  2. B3_WHEEL_TAPER[91]    (364 B): subtle physical per-wheel calibration taper (OrganVave/B3 1955)
  3. B3_XT_MAP[91][8]      (1.45 KB): physical 1955 B3 compartment (+/-48, +/-12, +/-24, +/-7, +/-19, +/-1) crosstalk
  4. B3_CLICK_ENV[9][128]  (2.3 KB): 9 staggered palladium-contact bounce envelopes (0.2..3.5 ms stagger)
  5. B3_CAB_FIR[32]        (128 B): 32-tap wooden Leslie 122 cabinet + Jensen V21 acoustic FIR
"""
import math, os
import numpy as np

OUT = '/mnt/f/Smk37 Firmmaster/app/dsp/organ_b3_tables.h' if os.name != 'nt' else r'f:\Smk37 Firmmaster\app\dsp\organ_b3_tables.h'

def gen_wheel_waves():
    # Harmonic amplitudes (H1..H5) calibrated from 7 real Hammond/clonewheel FFT measurements:
    # Real B3 (PianoGroove/Charette), Hammond XK-5, M-Solo, Viscount Legend, Motif ES, VB3 2.3.1.
    # Preserves warm H2 (-32..-45 dBc) for living wooden whistle while cleaning H3/H4 (-55..-68 dBc)!
    profiles = [
        (1.00, 0.1260, 0.0790, 0.0320, 0.0160), # 0: wheels 0..11  (C1..B1: H2 -18, H3 -22 dBc complex tooth)
        (1.00, 0.0400, 0.0200, 0.0080, 0.0),    # 1: wheels 12..23 (C2..B2: H2 -28, H3 -34 dBc Legend/B3 bass)
        None,                                    # 2: wheels 24..35 (C3..B3) -> measured, see MEASURED_PROFILES
        None,                                    # 3: wheels 36..47 (C4..B4) -> measured, see MEASURED_PROFILES
        None,                                    # 4: wheels 48..59 (C5..B5) -> measured, see MEASURED_PROFILES
        (1.00, 0.0025, 0.0004, 0.0,    0.0),    # 5: wheels 60..71 (C6..B6: H2 -52, H3 -68 dBc XK-5 crystal high)
        (1.00, 0.0016, 0.0,    0.0,    0.0),    # 6: wheels 72..83 (C7..B7: H2 -56 dBc pure silky flute)
        (1.00, 0.0006, 0.0,    0.0,    0.0),    # 7: wheels 84..90 (C8..F#8: H2 -64 dBc pure top)
    ]
    # Perfis 2/3/4 (16', 5-1/3'/8', 4') substituidos por magnitude+fase REAIS medidas por media
    # sincrona (ate 300 ciclos) de gravacoes isoladas de cada drawbar do VB3 1.4 (2026-12-18),
    # com Leslie e Drive desligados. Cada roda tem uma fase de H2/H3 propria e distinta -- ao
    # contrario da formula generica (fase fixa +0.18/+0.12 rad) usada nos outros perfis, o que
    # era a causa do som "repetitivo"/digital que o usuario relatou entre os 4 primeiros drawbars.
    MEASURED_PROFILES = {
        # perfil: (h2_mag, h2_phase_rad, h3_mag, h3_phase_rad)
        # 2: roda ~130 Hz (C3 d1, 16'): H2 -33.9 dB/160.8 deg, H3 -58.5 dB/-59.1 deg
        2: (0.02018, math.radians(160.8), 0.00119, math.radians(-59.1)),
        # 3: roda ~262/392 Hz (C3 d3 + C4 d1 + C3 d2, 8'/5-1/3'): H2 -28.3 dB/-133.7 deg, H3 -70.9 dB/278 deg
        3: (0.03846, math.radians(-133.7), 0.000285, math.radians(278.0)),
        # 4: roda ~524 Hz (C3 d4 + C4 d3, 4'): H2 -27.1 dB/-21.45 deg, H3 -71.3 dB/281.75 deg
        4: (0.04416, math.radians(-21.45), 0.000272, math.radians(281.75)),
    }
    tbl = []
    for prof_idx, entry in enumerate(profiles):
        row = []
        if entry is None:
            h2, ph2, h3, ph3 = MEASURED_PROFILES[prof_idx]
            for i in range(256):
                th = (2.0 * math.pi * i) / 256.0
                v = (1.00 * math.sin(th)
                     + h2 * math.sin(2.0 * th + ph2)
                     + h3 * math.sin(3.0 * th + ph3))
                row.append(v)
        else:
            (h1, h2, h3, h4, h5) = entry
            for i in range(256):
                th = (2.0 * math.pi * i) / 256.0
                v = (h1 * math.sin(th)
                     + h2 * math.sin(2.0 * th + 0.18)
                     + h3 * math.sin(3.0 * th)
                     + h4 * math.sin(4.0 * th + 0.12)
                     + h5 * math.sin(5.0 * th))
                row.append(v)
        pk = max(abs(x) for x in row)
        row = [int(round((x / pk) * 32000.0)) for x in row]
        tbl.append(row)
    return tbl

def gen_wheel_taper():
    # Authentic subtle per-wheel mechanical/pickup calibration variation (+/- 0.7 dB organic unevenness)
    taper = []
    seed = 0x1955B301
    for w in range(91):
        seed = (seed * 1664525 + 1013904223) & 0xFFFFFFFF
        jitter = (((seed >> 16) & 0xFF) / 255.0 - 0.5) * 0.12  # +/-6% organic wheel variance
        # Slight physical drop at very top (wheels 78..90)
        hi_drop = 1.0 - max(0, w - 76) * 0.012
        taper.append(max(0.75, min(1.12, (1.0 + jitter) * hi_drop)))
    return taper

def gen_woody_bump():
    # b043: +1 dB low-mid "woody" bump (200-800 Hz, raised-cosine, peak at 400 Hz) applied only to
    # drawbars 1-4 (16', 5-1/3', 8', 4'), so they read slightly warmer/more wooden than drawbars 5-9.
    bump = []
    for w in range(91):
        freq = 32.703 * (2.0 ** (w / 12.0))  # wheel 0 = C1 = 32.70 Hz
        if 200.0 <= freq <= 800.0:
            x = math.log2(freq / 400.0)  # -1 at 200 Hz, 0 at 400 Hz, +1 at 800 Hz
            db = 1.0 * (math.cos(x * math.pi / 2.0) ** 2)
        else:
            db = 0.0
        bump.append(10.0 ** (db / 20.0))
    return bump

def gen_xt_map():
    # Physical 1955 Hammond B3 generator compartment + terminal strip crosstalk (8 neighbors per wheel)
    # In a B3, wheels w and w+/-48 share the same physical compartment (bin)!
    # Plus transformer/wiring coupling at +/-12, +/-24, +/-7, +19, +/-1
    offsets = [
        (+48, 0.0110), (-48, 0.0095),  # Same physical B3 generator bin (non-octave hash!)
        (+12, 0.0220), (-12, 0.0105),  # Octave transformer coupling
        (+19, 0.0065), (+24, 0.0070),  # Terminal strip harmonics
        (+7,  0.0055), (+1,  0.0040),  # Adjacent wiring harness leakage
    ]
    rows = []
    seed = 0xB3195577
    for w in range(91):
        entries = []
        for (off, base_g) in offsets:
            seed = (seed * 1664525 + 1013904223) & 0xFFFFFFFF
            var = 0.80 + (((seed >> 16) & 0xFF) / 255.0) * 0.40
            dst = w + off
            if 0 <= dst < 91:
                # Scale to uint8 (255 = 0.050 linear gain -> ~ -26 dB max)
                g_u8 = max(1, min(255, int(round((base_g * var / 0.050) * 255.0))))
                entries.append((dst, g_u8))
            else:
                entries.append((255, 0))
        rows.append(entries)
    return rows

def gen_click_envs():
    # 9 staggered palladium-contact bounce envelopes (0..3.0 ms stagger across the 9 drawbar busbars)
    staggers = [0, 7, 14, 4, 19, 11, 24, 9, 16] # samples @ 44.1 kHz (0..0.55 ms initial stagger + bounce)
    envs = []
    seed = 0x51A7B309
    for b in range(9):
        row = []
        st = staggers[b]
        for s in range(128):
            if s < st:
                v = 0.0
            else:
                t = (s - st) / float(max(1, 128 - st))
                # Fast physical contact closure + 2-3 micro-bounces in first 2 ms
                base = min(1.0, t * 4.5)
                if t < 0.55:
                    seed = (seed * 1664525 + 1013904223) & 0xFFFFFFFF
                    rnd = (((seed >> 16) & 0xFF) / 255.0) * 2.0 - 1.0
                    bounce = math.sin(t * 28.0 + b * 1.1) * (1.0 - t / 0.55) * 0.42 + rnd * 0.18 * (1.0 - t / 0.55)
                    v = max(0.0, min(1.35, base + bounce))
                else:
                    v = 1.0
            row.append(int(round(v * 16384.0)))
        envs.append(row)
    return envs

def gen_leslie_cab_fir():
    # 32-tap linear-phase FIR calibrated to OrganVave's b_whirl wooden Leslie 122 cabinet + Jensen V21 signature:
    # Warm woody body (180-550 Hz), Jensen V21 throat presence (1.1-2.2 kHz), smooth >5.2 kHz air roll-off
    N = 32
    fs = 44100.0
    nfft = 256
    freqs = np.linspace(0.0, fs / 2.0, nfft // 2 + 1)
    mag = np.ones_like(freqs)
    for i, f in enumerate(freqs):
        # Smooth wooden cabinet response (zero ringing, additive-ready)
        wood_body = 0.30 * math.exp(-0.5 * ((f - 310.0) / 140.0) ** 2)
        horn_mid  = 0.42 * math.exp(-0.5 * ((f - 1450.0) / 580.0) ** 2)
        hi_roll   = 1.0 / (1.0 + (f / 5200.0) ** 2.4)
        sub_roll  = (f / 70.0) / math.sqrt(1.0 + (f / 70.0) ** 2) if f > 0 else 0.0
        mag[i] = (0.72 + wood_body + horn_mid) * hi_roll * (0.35 + 0.65 * sub_roll)
    # Zero-phase IFFT + Hann window to 32 taps
    h_full = np.fft.irfft(mag, nfft)
    h_shift = np.roll(h_full, N // 2)[:N]
    win = np.hanning(N)
    h = h_shift * win
    # Normalize DC/passband energy cleanly
    s = np.sum(h)
    if abs(s) > 1e-6:
        h = h / s
    return [float(x) for x in h]

def main():
    waves = gen_wheel_waves()
    taper = gen_wheel_taper()
    bump = gen_woody_bump()
    xt = gen_xt_map()
    clicks = gen_click_envs()
    fir = gen_leslie_cab_fir()

    with open(OUT, 'w', encoding='utf-8') as f:
        f.write('/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception\n')
        f.write(' * Auto-generated OrganVave-compatible Hammond B3 1955 Flash Tables (~8.2 KB Flash, 0 B .pool RAM). */\n')
        f.write('#ifndef ORGAN_B3_TABLES_H\n#define ORGAN_B3_TABLES_H\n#include <stdint.h>\n\n')

        f.write('/* 1. 8 real 1955 B3 tonewheel profiles (complex-tooth C1..B2 -> warm transformer -> LC high) */\n')
        f.write('static const int16_t B3_WHEEL_WAVE[8][256] = {\n')
        for r in waves:
            f.write('    {\n')
            for i in range(0, 256, 16):
                f.write('        ' + ','.join(f'{v:6d}' for v in r[i:i+16]) + ',\n')
            f.write('    },\n')
        f.write('};\n\n')

        f.write('/* 2. Per-wheel 1955 B3 physical calibration taper (91 wheels) */\n')
        f.write('static const float B3_WHEEL_TAPER[91] = {\n')
        for i in range(0, 91, 8):
            f.write('    ' + ', '.join(f'{v:.4f}f' for v in taper[i:i+8]) + ',\n')
        f.write('};\n\n')

        f.write('/* 2b. +1 dB low-mid woody bump (200-800 Hz) for drawbars 1-4 only (91 wheels) */\n')
        f.write('static const float B3_WOODY_BUMP[91] = {\n')
        for i in range(0, 91, 8):
            f.write('    ' + ', '.join(f'{v:.4f}f' for v in bump[i:i+8]) + ',\n')
        f.write('};\n\n')

        f.write('/* 3. Physical 1955 B3 generator compartment (+/-48 bin) + wiring crosstalk (91 x 8 pairs) */\n')
        f.write('typedef struct { uint8_t dst; uint8_t gain; } b3_xt_pair_t;\n')
        f.write('static const b3_xt_pair_t B3_XT_MAP[91][8] = {\n')
        for r in xt:
            f.write('    {' + ', '.join(f'{{{d},{g}}}' for d, g in r) + '},\n')
        f.write('};\n\n')

        f.write('/* 4. 9 staggered palladium-contact bounce envelopes (Q14: 16384 = 1.0) */\n')
        f.write('static const int16_t B3_CLICK_ENV[9][128] = {\n')
        for r in clicks:
            f.write('    {\n')
            for i in range(0, 128, 16):
                f.write('        ' + ','.join(f'{v:6d}' for v in r[i:i+16]) + ',\n')
            f.write('    },\n')
        f.write('};\n\n')

        f.write('/* 5. 32-tap Wooden Leslie 122 Cabinet + Jensen V21 FIR (OrganVave b_whirl signature) */\n')
        f.write('static const float B3_CAB_FIR[32] = {\n')
        for i in range(0, 32, 8):
            f.write('    ' + ', '.join(f'{v:.6f}f' for v in fir[i:i+8]) + ',\n')
        f.write('};\n\n#endif /* ORGAN_B3_TABLES_H */\n')
    print(f'Wrote {OUT} successfully!')

if __name__ == '__main__':
    main()
