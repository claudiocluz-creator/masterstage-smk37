#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Master Stage Firmware — Refine fallback_stage.bank (Concert / Bright / Felt pianos).

Reads the untouched 9 Salamander Grand zones from app/assets/erik37.bank and applies:
  1. Zero-tremolo short exact-harmonic sustain loop (<25 ms = >40 Hz, replacing slow 2-4 Hz beating loops)
  2. Post-attack sustain body tapered ~25% lower (0.75x) for cleaner clarity
  3. ~35% faster fadeout (s1, s2, tk in the 88-key table)
"""
import math
import struct
from pathlib import Path
import numpy as np

from build_m1_bank import (
    ERK_MAGIC, FS, BLK, BLKB,
    decode_block_adpcm, encode_block_adpcm, find_harmonic_loop,
)

ROOT = Path(__file__).resolve().parents[1]
SRC_BANK = ROOT / "app" / "assets" / "erik37.bank"
OUT_BANK = ROOT / "app" / "assets" / "fallback_stage.bank"
ERK_KEYS = 88


def to_db_s(m):
    return 20.0 * math.log10(max(1, m) / (2 ** 30)) * (FS / BLK)


def from_db_s(dbs):
    m = int(round((2 ** 30) * (10.0 ** (dbs * BLK / FS / 20.0))))
    return max(1, min((2 ** 30) - 1, m))


def main():
    raw = SRC_BANK.read_bytes()
    magic, nzones, nlayers, nrel, pad, data_size, rel_gain, pad2 = struct.unpack_from("<IHHHHIHH", raw, 0)
    assert magic == ERK_MAGIC, "erik37.bank magic mismatch"
    off = 20
    key_fmt = "<IIIIHHHHHHBBBB"
    keys = [list(struct.unpack_from(key_fmt, raw, off + i * 32)) for i in range(ERK_KEYS)]
    off += ERK_KEYS * 32
    vel_bytes = raw[off:off + 128 * 8]
    off += 128 * 8
    smp_fmt = "<IIIIhhHH"
    smps = [struct.unpack_from(smp_fmt, raw, off + i * 24) for i in range(nzones * nlayers)]
    off += nzones * nlayers * 24
    rels = [struct.unpack_from(smp_fmt, raw, off + i * 24) for i in range(nrel)]
    off += nrel * 24
    payload = raw[off:off + data_size]

    # Recover exact root MIDI note of each original zone
    zone_roots = {}
    for idx, k in enumerate(keys):
        z_old = k[10]
        if z_old not in zone_roots:
            midi_key = 21 + idx
            rate = smps[z_old * nlayers][6]
            root_est = midi_key - 12.0 * math.log2((k[5] * 44100.0) / (65536.0 * rate))
            zone_roots[z_old] = int(round(root_est))

    keep_zones = sorted(set(z for z in [0, 2, 4, 6, 8, 10, 12, 14, nzones - 1] if 0 <= z < nzones))
    new_smps = []
    new_payload = bytearray()

    for z in keep_zones:
        s_off, s_len, s_loop, s_llen, h1, h2, rate, gain = smps[z * nlayers + min(1, nlayers - 1)]
        root = zone_roots[z]
        nblks = (s_len + BLK - 1) // BLK
        chunk = payload[s_off:s_off + nblks * BLKB]

        # Decode original Salamander zone to float64
        pcm_orig = decode_block_adpcm(chunk, s_len)
        y = pcm_orig.astype(np.float64) / 32768.0

        # Taper post-attack sustain body ~25% lower (keep attack 0..55ms at 100%, body at 0.75x)
        t = np.arange(len(y)) / float(rate)
        att_end = max(0.14, min(0.35, s_loop / float(rate)))
        att_hold = 0.055
        body_gain = np.where(
            t <= att_hold,
            1.0,
            np.where(t < att_end, 1.0 - 0.25 * ((t - att_hold) / max(0.01, att_end - att_hold)), 0.75),
        )
        y *= body_gain

        # Place short exact-harmonic loop (<25 ms = >40 Hz -> ZERO slow tremolo!)
        ls0 = min(max(s_loop, int(0.16 * rate)), max(BLK * 4, len(y) - 800))
        ls, le, y_cut = find_harmonic_loop(y, ls0, rate, root)
        y16 = np.clip(np.round(y_cut * 32767.0), -32767, 32767).astype(np.int16)

        adp, nh1, nh2 = encode_block_adpcm(y16, ls)
        dec = decode_block_adpcm(adp, len(y16))
        sig_p = float(np.mean(y16.astype(np.float64) ** 2)) + 1e-12
        err_p = float(np.mean((y16.astype(np.float64) - dec.astype(np.float64)) ** 2)) + 1e-12
        snr_db = 10.0 * math.log10(sig_p / err_p)
        assert snr_db >= 28.0, f"Low SNR on fallback zone {root}: {snr_db:.1f} dB"

        new_smps.append((len(new_payload), len(y16), ls, le - ls, nh1, nh2, rate, gain))
        new_payload.extend(adp)
        print(f"  salamander MIDI {root:3d}: {len(y16):5d} smp, ls={ls:5d}, lp={le-ls:3d} ({rate/max(1,le-ls):5.1f} Hz), SNR={snr_db:.1f} dB")

    # Keep single release thump
    new_rels = []
    if nrel > 0:
        r_off, r_len, r_loop, r_llen, h1, h2, rate, gain = rels[0]
        bsize = ((r_len + BLK - 1) // BLK) * BLKB
        new_rels.append((len(new_payload), r_len, r_loop, r_llen, h1, h2, rate, gain))
        new_payload.extend(payload[r_off:r_off + bsize])

    # Remap 88 keys with exact 12-TET pitch AND ~35% faster fadeout (s1, s2, tk)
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
        assert best is not None
        _, z_new, inc = best
        # 35% faster sustain decay (s1, s2) and 30% shorter knee (tk)
        s1_db = min(-7.0, to_db_s(k2[0]) * 1.35)
        s2_db = min(-3.2, to_db_s(k2[1]) * 1.35)
        k2[0] = from_db_s(s1_db)
        k2[1] = from_db_s(s2_db)
        k2[4] = max(64, int(round(k2[4] * 0.70)))
        k2[5] = inc
        k2[10] = z_new
        k2[12] = 0
        sounding = zone_roots[keep_zones[z_new]] + 12.0 * math.log2(inc * 44100.0 / (65536.0 * new_smps[z_new][6]))
        assert abs(sounding - midi_key) < 0.005, f"Key {midi_key} pitch error: {sounding}"
        new_keys.extend(struct.pack(key_fmt, *k2))

    # Velocity table (1 layer)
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
    OUT_BANK.write_bytes(out)
    print(f"fallback_stage.bank: {len(out)} B ({len(out)/1024:.1f} KiB, {len(keep_zones)} zones, zero-tremolo loops + 35% faster fadeout)")


if __name__ == "__main__":
    main()
