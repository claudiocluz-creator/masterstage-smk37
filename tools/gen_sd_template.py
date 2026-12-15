#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Master Stage Firmware — Fallback Flash Bank (~72 KiB) & SD_CARD_TEMPLATE Generator (Phase 5).

Generates:
  1. app/assets/fallback_stage.bank (~70 KiB ERK1 subset from erik37.bank, freeing ~320 KiB XIP Flash for BLE + Stage UI)
  2. SD_CARD_TEMPLATE/
       BANKS/   PIANO.MSB (full Salamander 392 KiB), EPIANO.MSB, STRINGS.MSB, BRASS.MSB, BASS.MSB, DRUMS.MSB
       DX7/     CLASSICS.SYX (valid 4,104-byte 32-voice DX7 SysEx bank)
       STYLES/  SAMBA.STY, BOSSA.STY, POP80S.STY, BALLAD.STY, FUNK.STY (MST1 binary styles)
       README_SD.txt
"""
import math
import shutil
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC_BANK = ROOT / "app" / "assets" / "erik37.bank"
FALLBACK_BANK = ROOT / "app" / "assets" / "fallback_stage.bank"
SD_DIR = ROOT / "SD_CARD_TEMPLATE"

ERK_MAGIC = 0x314B5245
MS_MAGIC  = 0x3142534D
STY_MAGIC = 0x3154534D
ERK_KEYS  = 88
ERK_BLK   = 32
ERK_BLKB  = 17


# ---------------------------------------------------------------- 1. Fallback ERK1 Bank (~70 KiB)
def build_fallback_bank():
    raw = SRC_BANK.read_bytes()
    magic, nzones, nlayers, nrel, pad, data_size, rel_gain, pad2 = struct.unpack_from("<IHHHHIHH", raw, 0)
    assert magic == ERK_MAGIC, "erik37.bank magic mismatch"
    off = 20
    # erk_key: <IIIIHHHHHHBBBB = 32 bytes
    key_fmt = "<IIIIHHHHHHBBBB"
    keys = [list(struct.unpack_from(key_fmt, raw, off + i * 32)) for i in range(ERK_KEYS)]
    off += ERK_KEYS * 32
    vel_bytes = raw[off:off + 128 * 8]
    off += 128 * 8
    # erk_smp: <IIIIhhHH = 24 bytes
    smp_fmt = "<IIIIhhHH"
    smps = [struct.unpack_from(smp_fmt, raw, off + i * 24) for i in range(nzones * nlayers)]
    off += nzones * nlayers * 24
    rels = [struct.unpack_from(smp_fmt, raw, off + i * 24) for i in range(nrel)]
    off += nrel * 24
    payload = raw[off:off + data_size]

    # Recover exact root MIDI note of each original zone from erik37.bank:
    # build_bank.py: inc = round(65536 * rate / 44100 * 2**((midi_key - root) / 12))
    zone_roots = {}
    for idx, k in enumerate(keys):
        z_old = k[10]
        if z_old not in zone_roots:
            midi_key = 21 + idx
            rate = smps[z_old * nlayers][6]
            root_est = midi_key - 12.0 * math.log2((k[5] * 44100.0) / (65536.0 * rate))
            zone_roots[z_old] = int(round(root_est))

    # Pick 9 evenly-spaced zones ALWAYS including the highest zone (nzones - 1) so no key ever exceeds inc=65535
    keep_zones = [0, 2, 4, 6, 8, 10, 12, 14, nzones - 1]
    keep_zones = sorted(set(z for z in keep_zones if 0 <= z < nzones))
    new_smps = []
    new_payload = bytearray()
    for z in keep_zones:
        s = smps[z * nlayers + min(1, nlayers - 1)]
        s_off, s_len, s_loop, s_llen, h1, h2, rate, gain = s
        nblks = (s_len + ERK_BLK - 1) // ERK_BLK
        bsize = nblks * ERK_BLKB
        chunk = payload[s_off:s_off + bsize]
        new_smps.append((len(new_payload), s_len, s_loop, s_llen, h1, h2, rate, gain))
        new_payload.extend(chunk)

    new_rels = []
    if nrel > 0:
        r = rels[0]
        r_off, r_len, r_loop, r_llen, h1, h2, rate, gain = r
        bsize = ((r_len + ERK_BLK - 1) // ERK_BLK) * ERK_BLKB
        new_rels.append((len(new_payload), r_len, r_loop, r_llen, h1, h2, rate, gain))
        new_payload.extend(payload[r_off:r_off + bsize])

    # Remap each of the 88 keys (MIDI 21..108) to the nearest kept zone whose inc < 65536 (exact 12-TET pitch!)
    new_keys = bytearray()
    for idx, k in enumerate(keys):
        k2 = list(k)
        midi_key = 21 + idx
        best = None
        for z_new, z_orig in enumerate(keep_zones):
            rate = new_smps[z_new][6]
            root = zone_roots[z_orig]
            inc = int(round(65536.0 * rate / 44100.0 * (2.0 ** ((midi_key - root) / 12.0))))
            if 1024 <= inc < 65536:
                dist = abs(midi_key - root)
                if best is None or dist < best[0]:
                    best = (dist, z_new, inc)
        assert best is not None, f"No valid zone with inc < 65536 for MIDI key {midi_key}"
        _, z_new, inc = best
        k2[5] = inc
        k2[10] = z_new
        k2[12] = 0  # single release sample
        # Verify sounding MIDI pitch within 0.5 cents of exact 12-TET
        sounding = zone_roots[keep_zones[z_new]] + 12.0 * math.log2(inc * 44100.0 / (65536.0 * new_smps[z_new][6]))
        assert abs(sounding - midi_key) < 0.005, f"Key {midi_key} pitch error: {sounding}"
        new_keys.extend(struct.pack(key_fmt, *k2))

    # Velocity table: point l0=0, l1=0, w=0 for 1-layer fallback
    new_vel = bytearray()
    for i in range(128):
        amp, a_c, w, l0, l1 = struct.unpack_from("<HHHBB", vel_bytes, i * 8)
        new_vel.extend(struct.pack("<HHHBB", amp, a_c, 0, 0, 0))

    hdr = struct.pack("<IHHHHIHH", ERK_MAGIC, len(keep_zones), 1, len(new_rels), 0, len(new_payload), rel_gain, 0)
    out = bytearray(hdr)
    out.extend(new_keys)
    out.extend(new_vel)
    for s in new_smps:
        out.extend(struct.pack(smp_fmt, *s))
    for r in new_rels:
        out.extend(struct.pack(smp_fmt, *r))
    out.extend(new_payload)
    FALLBACK_BANK.write_bytes(out)
    print(f"fallback_stage.bank: {len(out)} B ({len(out)/1024:.1f} KiB, {len(keep_zones)} zones x 1 layer)")
    return len(out)


# ---------------------------------------------------------------- 2. Simple ADPCM Block Encoder (filter 0, shift)
def encode_adpcm_mono(samples_i16):
    """Pure-Python Block-ADPCM encoder compatible with app/dsp/erk_codec.h (32 samples -> 17 bytes)."""
    pad = (-len(samples_i16)) % ERK_BLK
    pcm = list(samples_i16) + [0] * pad
    out = bytearray()
    for blk in range(0, len(pcm), ERK_BLK):
        seg = pcm[blk:blk + ERK_BLK]
        peak = max(abs(x) for x in seg) or 1
        sh = 0
        while (7 << sh) < peak and sh < 15:
            sh += 1
        out.append(sh & 0x0F)  # filter 0 (c1=0, c2=0)
        for i in range(0, ERK_BLK, 2):
            q0 = max(-8, min(7, int(round(seg[i] / (1 << sh)))))
            q1 = max(-8, min(7, int(round(seg[i + 1] / (1 << sh)))))
            n0 = (q0 + 8) ^ 8
            n1 = (q1 + 8) ^ 8
            out.append((n0 & 0x0F) | ((n1 & 0x0F) << 4))
    return bytes(out), len(pcm)


def synth_tone_pcm(freq, dur_s, fs, harmonics, decay_s):
    n = int(dur_s * fs)
    out = []
    for i in range(n):
        t = i / fs
        env = math.exp(-t / decay_s) * min(1.0, t / 0.005)
        v = sum(amp * math.sin(2.0 * math.pi * freq * h * t) for h, amp in harmonics)
        out.append(max(-32767, min(32767, int(v * env * 22000))))
    return out


def synth_drum_pcm(kind, fs=22050):
    n = int(0.18 * fs)
    out = []
    rng = 0x12345678
    for i in range(n):
        t = i / fs
        rng = (rng * 1664525 + 1013904223) & 0xFFFFFFFF
        noise = ((rng >> 16) / 32768.0) - 1.0
        if kind == "surdo":
            f = 62.0 + 45.0 * math.exp(-t / 0.025)
            v = math.sin(2.0 * math.pi * f * t) * math.exp(-t / 0.11)
        elif kind == "snare":
            v = (0.5 * math.sin(2.0 * math.pi * 185.0 * t) + 0.5 * noise) * math.exp(-t / 0.06)
        elif kind == "tamborim":
            v = (0.7 * math.sin(2.0 * math.pi * 620.0 * t) + 0.3 * noise) * math.exp(-t / 0.035)
        else:  # shaker / hat
            v = noise * math.exp(-t / 0.025)
        out.append(max(-32767, min(32767, int(v * 28000))))
    return out


def write_msb1_chromatic(path, kind, harmonics, decay_s):
    fs = 22050
    roots = [36, 48, 60, 72, 84]
    payload = bytearray()
    smps = []
    for r in roots:
        freq = 440.0 * (2.0 ** ((r - 69) / 12.0))
        pcm = synth_tone_pcm(freq, 0.35, fs, harmonics, decay_s)
        adp, n_s = encode_adpcm_mono(pcm)
        smps.append((len(payload), n_s, 128, n_s - 128, 0, 0, fs, 4096))
        payload.extend(adp)

    # ms_bank_hdr: <IBBBBHHIHHHH = 24 bytes
    hdr = struct.pack("<IBBBBHHIHHHH", MS_MAGIC, kind, 21, 88, 1, len(roots), 0, len(payload), 0, 10, 120, 0)
    keys = bytearray()
    for k in range(88):
        midi = 21 + k
        z = min(range(len(roots)), key=lambda i: abs(roots[i] - midi))
        inc = int(round((fs / 44100.0) * (2.0 ** ((midi - roots[z]) / 12.0)) * 65536.0))
        inc = max(2048, min(65000, inc))
        # erk_key (32 B) + choke(B) + ms_flags(B) + reserved(H) = 36 B
        keys.extend(struct.pack("<IIIIHHHHHHBBBBBBH",
                                1070000000, 1072000000, 960000000, 900000000,
                                200, inc, 23170, 23170, 4096, 65400, z, 0, 0, 0, 0, 0, 0))
    vels = bytearray()
    for v in range(128):
        amp = int(32767 * ((max(1, v) / 127.0) ** 1.1))
        vels.extend(struct.pack("<HHHBB", amp, 12000, 0, 0, 0))
    out = bytearray(hdr) + keys + vels
    for s in smps:
        out.extend(struct.pack("<IIIIhhHH", *s))
    out.extend(payload)
    path.write_bytes(out)


def write_msb1_drums(path):
    fs = 22050
    kinds = ["surdo", "snare", "tamborim", "shaker"]
    payload = bytearray()
    smps = []
    for k in kinds:
        adp, n_s = encode_adpcm_mono(synth_drum_pcm(k, fs))
        smps.append((len(payload), n_s, 0, 0, 0, 0, fs, 4096))
        payload.extend(adp)
    hdr = struct.pack("<IBBBBHHIHHHH", MS_MAGIC, 2, 36, 16, 1, len(kinds), 0, len(payload), 0, 2, 80, 0)
    keys = bytearray()
    for i in range(16):
        z = i % len(kinds)
        choke = 1 if i in (0, 1) else (2 if i in (6, 8) else 0)
        keys.extend(struct.pack("<IIIIHHHHHHBBBBBBH",
                                1073741824, 1073741824, 900000000, 800000000,
                                100, 32768, 23170, 23170, 16384, 65535, z, 0, 0, 0, choke, 0x06, 0))
    vels = bytearray()
    for v in range(128):
        amp = int(32767 * (max(1, v) / 127.0))
        vels.extend(struct.pack("<HHHBB", amp, 16384, 0, 0, 0))
    out = bytearray(hdr) + keys + vels
    for s in smps:
        out.extend(struct.pack("<IIIIhhHH", *s))
    out.extend(payload)
    path.write_bytes(out)


# ---------------------------------------------------------------- 3. DX7 32-Voice .SYX Bank (4,104 B)
def write_dx7_classics_syx(path):
    names = [
        "E.PIANO 1 ", "DYNO EP   ", "WURLI FM  ", "FM CLAV   ",
        "DX BRASS 1", "BRASS STAB", "LATELY BAS", "SLAP BASS ",
        "TUBULAR BL", "FM MARIMBA", "HARPSICHRD", "FM GUITAR ",
        "FM LEAD   ", "WARM PAD  ", "GLASS PAD ", "FM ORGAN  ",
        "RHODES MK2", "TINE BELL ", "SYNTH STR ", "ANALOG BRS",
        "FUNK CLAV ", "DEEP SUB  ", "VIBRAPHONE", "KALIMBA   ",
        "STEEL DRUM", "ACCORDION ", "FLUTE FM  ", "SAX FM    ",
        "CHOIR AAH ", "SWEEP PAD ", "SOLO LEAD ", "CHURCH ORG"
    ]
    data = bytearray()
    for idx, name in enumerate(names):
        v = bytearray(128)
        alg = [4, 4, 4, 15, 21, 21, 15, 4, 4, 4, 4, 4, 0, 4, 4, 31][idx % 16]
        fb  = 5 + (idx % 3)
        for op in range(6):
            off = (5 - op) * 17
            v[off + 0] = 96 if idx % 4 != 3 else 45
            v[off + 1] = 45
            v[off + 2] = 25
            v[off + 3] = 58
            v[off + 4] = 99
            v[off + 5] = 78 if op in (0, 2, 4) else 45
            v[off + 6] = 0
            v[off + 7] = 0
            v[off + 12] = (7 + ((op - 2) if op % 2 == 0 else 0)) << 3
            v[off + 13] = 4 << 2
            v[off + 14] = 99 if op in (0, 2, 4) else 68
            v[off + 15] = ((14 if (op == 3 and idx in (0, 1, 16, 17)) else (1 + (op % 2))) << 1)
            v[off + 16] = 0
        v[110] = alg & 0x1F
        v[111] = fb & 0x07
        v[118:128] = name.encode("ascii")[:10].ljust(10, b" ")
        data.extend(v)
    chk = (-sum(data)) & 0x7F
    syx = bytes([0xF0, 0x43, 0x00, 0x09, 0x20, 0x00]) + bytes(data) + bytes([chk, 0xF7])
    assert len(syx) == 4104
    path.write_bytes(syx)


# ---------------------------------------------------------------- 4. Binary MST1 .STY Styles
def write_sty(path, name, bpm, beats_per_bar, pattern_kind):
    len_ticks = beats_per_bar * 24
    # sty_file_t: magic(I) + name(16s) + bpm(B) + beats(B) + flags(H) + 7 * sty_sec_data_t
    # sty_sec_data_t: len_ticks(H) + nevents(H) + 64 * (tick(H), trk(B), note(B), vel(B), dur(B))
    out = bytearray(struct.pack("<I16sBBH", STY_MAGIC, name.encode("ascii")[:15].ljust(16, b"\x00"), bpm, beats_per_bar, 0))
    for sec in range(7):
        evs = []
        if pattern_kind == "samba":
            evs += [(0, 0, 36, 95, 6), (24, 0, 37, 118, 6)]
            for t in range(0, len_ticks, 6):
                evs.append((t, 0, 42, 85 if t % 12 == 0 else 58, 3))
            evs += [(0, 1, 36, 100, 14), (18, 1, 43, 85, 6), (24, 1, 43, 105, 16)]
            if sec != 6:
                evs += [(12, 2, 60, 75, 8), (12, 2, 64, 75, 8), (12, 2, 67, 75, 8)]
        elif pattern_kind == "bossa":
            evs += [(0, 0, 36, 90, 6), (18, 0, 36, 75, 6), (24, 0, 36, 95, 6), (42, 0, 36, 75, 6)]
            evs += [(0, 0, 38, 82, 4), (18, 0, 38, 80, 4), (36, 0, 38, 85, 4)]
            evs += [(0, 1, 36, 95, 18), (24, 1, 43, 95, 18)]
            if sec != 6:
                evs += [(0, 2, 60, 70, 12), (18, 2, 64, 72, 12), (36, 2, 67, 70, 10)]
        else:  # pop80s / ballad / funk (4/4 = 96 ticks)
            evs += [(0, 0, 36, 110, 6), (48, 0, 36, 105, 6), (24, 0, 38, 105, 6), (72, 0, 38, 110, 6)]
            step = 12 if pattern_kind == "ballad" else 6
            for t in range(0, len_ticks, step):
                evs.append((t, 0, 42, 85 if t % 24 == 0 else 60, 4))
            evs += [(0, 1, 36, 105, 20), (48, 1, 43, 100, 20)]
            if pattern_kind == "funk":
                evs += [(18, 1, 36, 95, 6), (66, 1, 43, 95, 6)]
            if sec != 6:
                evs += [(24, 2, 60, 78, 12), (24, 2, 64, 78, 12), (24, 2, 67, 78, 12)]
        evs = evs[:64]
        out.extend(struct.pack("<HH", len_ticks, len(evs)))
        for e in evs:
            out.extend(struct.pack("<HBBBB", *e))
        for _ in range(64 - len(evs)):
            out.extend(b"\x00" * 6)
    path.write_bytes(out)


def main():
    build_fallback_bank()
    for sub in ("BANKS", "DX7", "STYLES"):
        (SD_DIR / sub).mkdir(parents=True, exist_ok=True)

    shutil.copyfile(SRC_BANK, SD_DIR / "BANKS" / "PIANO.MSB")
    write_msb1_chromatic(SD_DIR / "BANKS" / "EPIANO.MSB",  1, [(1, 1.0), (2, 0.35), (3, 0.15), (7, 0.08)], 0.55)
    write_msb1_chromatic(SD_DIR / "BANKS" / "STRINGS.MSB", 1, [(1, 0.8), (2, 0.5), (3, 0.35), (4, 0.25), (5, 0.15)], 1.2)
    write_msb1_chromatic(SD_DIR / "BANKS" / "BRASS.MSB",   1, [(1, 0.7), (2, 0.65), (3, 0.5), (4, 0.35), (5, 0.25)], 0.8)
    write_msb1_chromatic(SD_DIR / "BANKS" / "BASS.MSB",    1, [(1, 1.0), (2, 0.45), (3, 0.2)], 0.4)
    write_msb1_drums(SD_DIR / "BANKS" / "DRUMS.MSB")

    write_dx7_classics_syx(SD_DIR / "DX7" / "CLASSICS.SYX")

    write_sty(SD_DIR / "STYLES" / "SAMBA.STY",  "SAMBA GROOVE", 104, 2, "samba")
    write_sty(SD_DIR / "STYLES" / "BOSSA.STY",  "BOSSA NOVA",   118, 2, "bossa")
    write_sty(SD_DIR / "STYLES" / "POP80S.STY", "POP ROCK 80S", 116, 4, "pop80s")
    write_sty(SD_DIR / "STYLES" / "BALLAD.STY", "STAGE BALLAD",  74, 4, "ballad")
    write_sty(SD_DIR / "STYLES" / "FUNK.STY",   "FUNK GROOVE",  108, 4, "funk")

    (SD_DIR / "README_SD.txt").write_text(
        "M-VAVE SMK-37 Pro — Master Stage Firmware MicroSD Layout (FAT32, 512-byte sectors)\n"
        "=================================================================================\n"
        "Copie as pastas BANKS/, DX7/ e STYLES/ diretamente para a raiz do seu cartao MicroSD FAT32:\n"
        "  /BANKS/PIANO.MSB    - Salamander Grand Piano V3 completo (392 KiB)\n"
        "  /BANKS/EPIANO.MSB   - Electric Piano cromatico (Block-ADPCM)\n"
        "  /BANKS/STRINGS.MSB  - Strings / Pad cromatico\n"
        "  /BANKS/BRASS.MSB    - Stage Brass cromatico\n"
        "  /BANKS/BASS.MSB     - Synth / Electric Bass\n"
        "  /BANKS/DRUMS.MSB    - Kit de Bateria / Percussao Samba com choke groups\n"
        "  /DX7/CLASSICS.SYX   - Banco DX7 de 32 vozes (4.104 bytes)\n"
        "  /STYLES/*.STY       - Estilos do Mini Arranjador (Samba, Bossa, Pop 80s, Ballad, Funk)\n",
        encoding="utf-8",
    )
    print(f"SD_CARD_TEMPLATE generated in {SD_DIR}")


if __name__ == "__main__":
    main()
