#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Master Stage Firmware — Korg M1 Piano Block-ADPCM Bank Builder (ERK1 format).

Converts Kriminal_M1_Z8.zip (mono 96 kHz 24-bit WAVs) into app/assets/m1_piano.bank (~75 KiB)
using the exact 16-filter Block-ADPCM codec from app/dsp/erk_codec.h and exact 12-TET pitch table.
"""
import io
import math
import struct
import wave
import zipfile
from pathlib import Path
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
ZIP_PATH = Path("/mnt/c/Users/Cláudio/Downloads/Kriminal_M1_Z8.zip")
OUT_BANK = ROOT / "app" / "assets" / "m1_piano.bank"

ERK_MAGIC = 0x314B5245
FS = 44100
BLK = 32
BLKB = 17
NODAMP_KEY = 90

# Exact 16 predictive filters from app/dsp/erk_codec.h (Q6) — MUST match erk_filt[16][2]
ERK_FILT = [
    (0, 0), (60, 0), (122, -60), (115, -52),
    (126, -63), (124, -61), (118, -58), (108, -52),
    (98, -55), (88, -50), (76, -46), (60, -40),
    (40, -36), (16, -32), (30, 0), (-30, -24),
]

ZONES = [
    (24, "Kriminal M1 Z8/M1_Piano_C1.wav"),
    (30, "Kriminal M1 Z8/M1_Piano_F#1.wav"),
    (36, "Kriminal M1 Z8/M1_Piano_C2.wav"),
    (42, "Kriminal M1 Z8/M1_Piano_F#2.wav"),
    (48, "Kriminal M1 Z8/M1_Piano_C3.wav"),
    (54, "Kriminal M1 Z8/M1_Piano_F#3.wav"),
    (60, "Kriminal M1 Z8/M1_Piano_C4.wav"),
    (66, "Kriminal M1 Z8/M1_Piano_F#4.wav"),
    (72, "Kriminal M1 Z8/M1_Piano_C5.wav"),
    (78, "Kriminal M1 Z8/M1_Piano_F#5.wav"),
    (84, "Kriminal M1 Z8/M1_Piano_C6.wav"),
    (96, "Kriminal M1 Z8/M1_Piano_C7.wav"),
    (102, "Kriminal M1 Z8/M1_Piano_F#7.wav"),
]


def rate_of(root):
    return 22050 if root < 48 else 26000 if root < 72 else 30000


def read_wav_f64(raw_bytes):
    with wave.open(io.BytesIO(raw_bytes)) as w:
        sr = w.getframerate()
        sw = w.getsampwidth()
        b = w.readframes(w.getnframes())
    if sw == 3:
        arr = np.frombuffer(b, dtype=np.uint8).reshape(-1, 3)
        s = (arr[:, 0].astype(np.int32) | (arr[:, 1].astype(np.int32) << 8) | (arr[:, 2].astype(np.int32) << 16))
        s = np.where(s >= 0x800000, s - 0x1000000, s).astype(np.float64) / 8388608.0
    elif sw == 2:
        s = np.frombuffer(b, dtype="<i2").astype(np.float64) / 32768.0
    else:
        raise ValueError(f"Unsupported sample width {sw}")
    return s, sr


def resample_linear_aa(x, sr_in, sr_out):
    # Simple low-pass moving average anti-aliasing before interpolation (sr_in=96000 -> ~24000 = ~4x)
    ratio = sr_in / sr_out
    k = max(1, int(round(ratio)))
    if k > 1:
        ker = np.hanning(2 * k + 1)
        ker /= ker.sum()
        x = np.convolve(x, ker, mode="same")
    n_out = int(round(len(x) * sr_out / sr_in))
    idx = np.linspace(0, len(x) - 1, n_out, dtype=np.float64)
    i0 = np.floor(idx).astype(np.int64)
    i1 = np.minimum(i0 + 1, len(x) - 1)
    frac = idx - i0
    return x[i0] * (1.0 - frac) + x[i1] * frac


def smooth_rms(sig, win):
    """Centered moving RMS envelope to flatten any amplitude modulation inside a loop."""
    w = max(8, int(win))
    ker = np.ones(w, dtype=np.float64) / w
    sq = np.convolve(sig * sig, ker, mode="same")
    return np.sqrt(np.maximum(sq, 1e-12))


def find_harmonic_loop(y, ls0, fsz, root_midi):
    """Block-aligned loop start near ls0 using a short exact-integer harmonic loop (96..720 smp = >40 Hz)
    so there is ZERO 2-10 Hz tremolo, with equal-power crossfade and exact RMS matching."""
    ls = max(BLK * 4, (ls0 // BLK) * BLK)
    f0 = 440.0 * (2.0 ** ((root_midi - 69) / 12.0))
    T = fsz / f0  # samples per fundamental period

    # Pick k (number of periods) giving 96 <= k*T <= 720 with smallest fractional-sample pitch error
    best_k, best_score = None, 1e9
    max_k = max(2, int(720.0 / T) + 1)
    for k in range(1, max_k + 1):
        lp = k * T
        if lp < 96.0:
            continue
        if lp > 720.0 and best_k is not None:
            break
        err_cents = abs(lp - round(lp)) / lp * 1200.0
        # Prefer shortest loop with < 0.8 cents pitch error
        score = err_cents + 0.0005 * lp
        if score < best_score:
            best_score = score
            best_k = k
    if best_k is None:
        best_k = max(1, int(round(128.0 / T)))
    target_lp = max(96, int(round(best_k * T)))

    if ls + target_lp + 64 >= len(y):
        ls = max(BLK * 2, ((len(y) - target_lp - 64) // BLK) * BLK)
    if ls < BLK * 2 or ls + target_lp >= len(y):
        le = (len(y) // BLK) * BLK
        return BLK * 2, max(BLK * 4, le), y[:max(BLK * 4, le)].copy()

    # Sample-exact fine search (+/- 2 samples around exact harmonic period) for maximum phase correlation
    x_len = max(32, min(target_lp // 2, ls - BLK, 160))
    tpl = y[ls - x_len:ls]
    t_norm = np.sqrt(np.sum(tpl * tpl)) + 1e-12
    best_r, best_le = -2.0, ls + target_lp
    lo = max(ls + 64, ls + target_lp - 2)
    hi = min(len(y) - 1, ls + target_lp + 3)
    for le in range(lo, hi):
        seg = y[le - x_len:le]
        r = float(np.dot(seg, tpl)) / (t_norm * (np.sqrt(np.sum(seg * seg)) + 1e-12))
        if r > best_r:
            best_r = r
            best_le = le

    out = y[:best_le].copy()
    # Equal-power crossfade over x_len samples at loop end -> seamless handoff back to ls
    ang = np.linspace(0.0, 0.5 * math.pi, x_len)
    out[best_le - x_len:best_le] = out[best_le - x_len:best_le] * np.cos(ang) + y[ls - x_len:ls] * np.sin(ang)

    # Match loop RMS to pre-loop level so there is zero volume step at loop entry
    pre_rms = float(np.sqrt(np.mean(out[max(0, ls - x_len):ls] ** 2)) + 1e-9)
    lp_rms = float(np.sqrt(np.mean(out[ls:best_le] ** 2)) + 1e-9)
    if lp_rms > 1e-5 and pre_rms > 1e-5:
        ratio = max(0.7, min(1.4, pre_rms / lp_rms))
        out[ls:best_le] *= ratio
    return ls, best_le, out


def decode_block_adpcm(adp, n_samples):
    """Exact bit-for-bit replica of erk_dec_next() in app/dsp/erk_codec.h for round-trip verification."""
    out = np.zeros(n_samples, dtype=np.int16)
    s1, s2 = 0, 0
    pos = 0
    for off in range(0, len(adp), BLKB):
        h = adp[off]
        sh = h & 15
        c1, c2 = ERK_FILT[h >> 4]
        step = 1 << sh
        for k in range(BLK):
            if pos >= n_samples:
                return out
            b = adp[off + 1 + (k >> 1)]
            n = (b >> 4) if (k & 1) else (b & 15)
            s = ((c1 * s1 + c2 * s2 + 32) >> 6) + ((n ^ 8) - 8) * step
            if s < -32768:
                s = -32768
            elif s > 32767:
                s = 32767
            s2, s1 = s1, s
            out[pos] = s
            pos += 1
    return out


def encode_block_adpcm(pcm_i16, loop_pos):
    """Encode mono int16 array into ERK1 Block-ADPCM searching all 16 filters for highest SNR."""
    pad = (-len(pcm_i16)) % BLK
    if pad:
        pcm = np.concatenate([pcm_i16, np.zeros(pad, dtype=np.int16)])
    else:
        pcm = pcm_i16
    out = bytearray()
    s1, s2 = 0, 0
    h1, h2 = 0, 0
    for blk in range(0, len(pcm), BLK):
        if blk == loop_pos:
            h1, h2 = s1, s2
        seg = pcm[blk:blk + BLK]
        best_err = 1e30
        best_hdr = 0
        best_nibs = None
        best_s1, best_s2 = s1, s2
        # Search all 16 filters from erk_codec.h for maximum SNR
        for fi in range(16):
            c1, c2 = ERK_FILT[fi]
            # Estimate residual peak to pick shift
            ts1, ts2 = s1, s2
            peak = 1
            for k in range(BLK):
                pred = (c1 * ts1 + c2 * ts2 + 32) >> 6
                err = int(seg[k]) - pred
                if abs(err) > peak:
                    peak = abs(err)
                ts2, ts1 = ts1, int(seg[k])
            sh0 = 0
            while (7 << sh0) < peak and sh0 < 15:
                sh0 += 1
            for sh in (sh0, max(0, sh0 - 1)):
                ts1, ts2 = s1, s2
                nibs = [0] * BLK
                sse = 0.0
                step = 1 << sh
                half = step >> 1
                for k in range(BLK):
                    pred = (c1 * ts1 + c2 * ts2 + 32) >> 6
                    diff = int(seg[k]) - pred
                    q = (diff + half) >> sh if diff >= 0 else -((-diff + half) >> sh)
                    if q < -8:
                        q = -8
                    elif q > 7:
                        q = 7
                    v = pred + q * step
                    if v < -32768:
                        v = -32768
                    elif v > 32767:
                        v = 32767
                    e = int(seg[k]) - v
                    sse += e * e
                    nibs[k] = (q + 8) ^ 8
                    ts2, ts1 = ts1, v
                if sse < best_err:
                    best_err = sse
                    best_hdr = (fi << 4) | (sh & 0x0F)
                    best_nibs = nibs
                    best_s1, best_s2 = ts1, ts2
        s1, s2 = best_s1, best_s2
        out.append(best_hdr)
        for k in range(0, BLK, 2):
            out.append((best_nibs[k] & 0x0F) | ((best_nibs[k + 1] & 0x0F) << 4))
    return bytes(out), h1, h2


def main():
    assert ZIP_PATH.exists(), f"Missing {ZIP_PATH}"
    smps = []
    payload = bytearray()
    fits = []
    roots = [z[0] for z in ZONES]

    with zipfile.ZipFile(ZIP_PATH) as zf:
        for idx, (root, fname) in enumerate(ZONES):
            x, sr_in = read_wav_f64(zf.read(fname))
            # Onset trim (find first sample > 1% of peak, keep 2ms pre-roll)
            pk = np.max(np.abs(x)) + 1e-12
            x /= pk
            nz = np.nonzero(np.abs(x) > 0.015)[0]
            start = max(0, int(nz[0]) - int(0.002 * sr_in)) if len(nz) else 0
            x = x[start:]

            fsz = rate_of(root)
            y = resample_linear_aa(x, sr_in, fsz)

            # Estimate M1 punchy piano decay (dB/s) from RMS at 0.15s and 0.9s
            def rms_at(t0, dur=0.08):
                a = min(len(y) - 1, int(t0 * fsz))
                b = min(len(y), int((t0 + dur) * fsz))
                return float(np.sqrt(np.mean(y[a:b] ** 2)) + 1e-9) if b > a else 1e-6

            r_a = rms_at(0.12)
            r_b = rms_at(0.70)
            # 35% faster fadeout than raw WAV tail so M1 Piano decays tightly without droning
            s1_raw = max(-24.0, min(-5.8, 20.0 * math.log10(r_b / r_a) / 0.58))
            s1 = max(-28.0, s1_raw * 1.35)
            s2 = s1 * 0.72
            tk = 0.60
            fits.append((s1, s2, tk))

            # Longer natural attack + tiny exact-harmonic loop (<25 ms = >40 Hz -> ZERO tremolo!)
            att_s = float(np.interp(root, [24, 60, 96], [0.38, 0.30, 0.18]))
            max_n = min(len(y), int((att_s + 0.08) * fsz))
            y = y[:max_n].copy()

            # Keep punchy M1 attack at 100%, taper post-attack sustain body ~25% lower (0.75x)
            # without boosting the tail above the attack!
            t = np.arange(len(y)) / fsz
            att_hold = 0.055
            taper_end = att_s * 0.85
            body_gain = np.where(
                t <= att_hold,
                1.0,
                np.where(t < taper_end, 1.0 - 0.25 * ((t - att_hold) / max(0.01, taper_end - att_hold)), 0.75),
            )
            y *= body_gain
            y /= (np.max(np.abs(y)) + 1e-12)

            ls, le, y_cut = find_harmonic_loop(y, int(att_s * fsz), fsz, root)
            y16 = np.clip(np.round(y_cut * 30000.0), -32767, 32767).astype(np.int16)

            # RMS-normalize playback gain so M1 Piano matches Salamander level cleanly
            krms = float(np.sqrt(np.mean((y16[:min(len(y16), int(0.18 * fsz))] / 32768.0) ** 2)) + 1e-9)
            gain = min(65535, max(1024, int(round(0.16 / krms * 4096.0))))

            adp, h1, h2 = encode_block_adpcm(y16, ls)
            dec = decode_block_adpcm(adp, len(y16))
            sig_p = float(np.mean(y16.astype(np.float64) ** 2)) + 1e-12
            err_p = float(np.mean((y16.astype(np.float64) - dec.astype(np.float64)) ** 2)) + 1e-12
            snr_db = 10.0 * math.log10(sig_p / err_p)
            assert snr_db >= 29.0, f"Low ADPCM SNR on zone {root}: {snr_db:.1f} dB"
            smps.append((len(payload), len(y16), ls, le - ls, h1, h2, fsz, gain))
            payload.extend(adp)
            print(f"  zone MIDI {root:3d} ({fname.split('/')[-1]:16s}): {len(y16):5d} smp, ls={ls:5d}, lp={le-ls:4d}, SNR={snr_db:.1f} dB")

    # Single tiny release thump (160 samples = 85 bytes)
    rel_t = np.arange(160) / 22050.0
    rel_y = (np.sin(2.0 * np.pi * 120.0 * rel_t) * np.exp(-rel_t / 0.005) * 8000.0).astype(np.int16)
    rel_adp, _, _ = encode_block_adpcm(rel_y, 0)
    rels = [(len(payload), len(rel_y), 0, 0, 0, 0, 22050, 2048)]
    payload.extend(rel_adp)

    # Build 88-key table (MIDI 21..108) with exact 12-TET pitch (< 0.5 cents error, inc < 65536)
    def mult(dbs):
        return int(round((2 ** 30) * (10.0 ** (dbs * BLK / FS / 20.0))))

    keys_bytes = bytearray()
    for k in range(21, 109):
        best = None
        for z, root in enumerate(roots):
            fsz = smps[z][6]
            inc = int(round(65536.0 * fsz / FS * (2.0 ** ((k - root) / 12.0))))
            if 1024 <= inc < 65536:
                dist = abs(k - root)
                if best is None or dist < best[0]:
                    best = (dist, z, inc)
        assert best is not None, f"No valid zone for MIDI {k}"
        _, z, inc = best
        root = roots[z]
        sounding = root + 12.0 * math.log2(inc * FS / (65536.0 * smps[z][6]))
        assert abs(sounding - k) < 0.005, f"Pitch error at MIDI {k}: {sounding}"

        s1, s2, tk = fits[z]
        sh = 2.0 ** (-(k - root) / 12.0 * 0.4)
        r1 = float(np.interp(k, [21, 108], [-120.0, -240.0]))
        r2 = float(np.interp(k, [21, 108], [-45.0, -90.0]))
        p = 0.5 + 0.25 * (k - 64.5) / 43.5
        pl, pr = math.cos(p * math.pi / 2.0), math.sin(p * math.pi / 2.0)
        f0 = 440.0 * (2.0 ** ((k - 69) / 12.0))
        afl = 1.0 - math.exp(-2.0 * math.pi * min(18000.0, max(4000.0, 8.0 * f0)) / FS)
        tau = float(np.interp(k, [21, 108], [3.5, 1.4]))
        dark = int(round(65535.0 * math.exp(-BLK / (FS * tau))))
        flags = 1 if k >= NODAMP_KEY else 0
        keys_bytes.extend(struct.pack(
            "<IIIIHHHHHHBBBB",
            mult(s1 / sh), mult(s2 / sh), mult(r1), mult(r2),
            int(round(tk * sh * FS / BLK)), inc,
            int(round(pl * 32767.0)), int(round(pr * 32767.0)),
            int(round(afl * 16384.0)), dark, z, flags, 0, 0
        ))

    # Velocity table (1 layer, punchy M1 curve)
    vel_bytes = bytearray()
    for v in range(128):
        amp = (v / 127.0) ** 1.5
        fc = 19000.0 * (2.0 ** (-1.8 * ((1.0 - v / 127.0) ** 1.4)))
        av = 1.0 - math.exp(-2.0 * math.pi * fc / FS)
        vel_bytes.extend(struct.pack("<HHHBB", int(round(amp * 32767.0)), int(round(av * 16384.0)), 0, 0, 0))

    hdr = struct.pack("<IHHHHIHH", ERK_MAGIC, len(smps), 1, len(rels), 0, len(payload), 2048, 0)
    out = bytearray(hdr)
    out.extend(keys_bytes)
    out.extend(vel_bytes)
    for s in smps:
        out.extend(struct.pack("<IIIIhhHH", *s))
    for r in rels:
        out.extend(struct.pack("<IIIIhhHH", *r))
    out.extend(payload)

    OUT_BANK.write_bytes(out)
    print(f"m1_piano.bank: {len(out)} B ({len(out)/1024:.1f} KiB, {len(smps)} zones x 1 layer, all 88 keys verified <0.5c)")


if __name__ == "__main__":
    main()
