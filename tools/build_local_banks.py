#!/usr/bin/env python3
"""
Local-only SF2 -> 2-Layer Mixed-Rate MSB1 Flash Bank Converter (Option A: ~120 KB total).
Converts user's local SoundFonts into C header arrays inside app/dsp/local_banks/ (gitignored):
  1. NORD GRAND 1 (Stg 2)  (~82 KB, 7 zones x 2 layers: mp 16 kHz + ff 22-30 kHz hybrid, 40/60 body-retention)
  2. STEREO BRASS ENS      (~64 KB, 8 zones x 2 layers: mp 16 kHz + hybrid HD, flat-splice loops)

Piano 1 (Nord Piano 5 + LX5 Concert Piano Layer 0, ~174 KB) was removed to free Flash; see
app/app.c's MS_LOCAL_NPRESETS (now 3: Nord Grand 1, Brass Ens, SD / USB RAM).
"""
import os, struct, zipfile, math
import numpy as np

ERK_FILT = [
    (0, 0), (60, 0), (122, -60), (115, -52),
    (126, -63), (124, -61), (118, -58), (108, -52),
    (98, -55), (88, -50), (76, -46), (60, -40),
    (40, -36), (16, -32), (30, 0), (-30, -24),
]

def find_chunk(d, tag, start=12, end=None):
    end = end or len(d)
    pos = start
    while pos + 8 <= end:
        cid = d[pos:pos+4].decode('latin1')
        sz = struct.unpack_from('<I', d, pos+4)[0]
        if cid == tag:
            return pos+8, sz
        if cid == 'LIST':
            lt = d[pos+8:pos+12].decode('latin1')
            if lt == tag:
                return pos+12, sz-4
            r = find_chunk(d, tag, pos+12, pos+8+sz)
            if r:
                return r
        pos += 8 + sz + (sz & 1)
    return None

def parse_sf2_zones(data):
    """Return list of dicts: {key_lo, key_hi, vel_lo, vel_hi, root, sr, pcm (float32 mono)}"""
    sm_off, _ = find_chunk(data, 'smpl')
    sh_off, sh_sz = find_chunk(data, 'shdr')
    ib_off, ib_sz = find_chunk(data, 'ibag')
    ig_off, ig_sz = find_chunk(data, 'igen')

    shdrs = []
    for i in range(0, sh_sz - 46, 46):
        nm = data[sh_off+i:sh_off+i+20].split(b'\0')[0].decode('latin1', 'ignore')
        st, en, lst, len_, sr, pitch, corr, link, stype = struct.unpack_from('<IIIIIBbHH', data, sh_off+i+20)
        shdrs.append(dict(name=nm, st=st, en=en, lst=lst, len_=len_, sr=sr, pitch=pitch, link=link, stype=stype))

    zones = []
    nb = ib_sz // 4
    for b in range(nb - 1):
        g0 = struct.unpack_from('<H', data, ib_off + b*4)[0]
        g1 = struct.unpack_from('<H', data, ib_off + (b+1)*4)[0]
        kr = (0, 127)
        vr = (0, 127)
        ovr_root = None
        smp_id = None
        for g in range(g0, g1):
            op, amt = struct.unpack_from('<HH', data, ig_off + g*4)
            if op == 43: kr = (amt & 0xFF, (amt >> 8) & 0xFF)
            elif op == 44: vr = (amt & 0xFF, (amt >> 8) & 0xFF)
            elif op == 58: ovr_root = amt & 0xFF
            elif op == 53: smp_id = amt
        if smp_id is None or smp_id >= len(shdrs):
            continue
        sh = shdrs[smp_id]
        # Avoid stereo double-counting: keep mono (1) or left (4), and mix with linked right if present
        if sh['stype'] == 2:
            continue
        raw = np.frombuffer(data, dtype='<i2', count=sh['en'] - sh['st'], offset=sm_off + sh['st']*2).astype(np.float32) / 32768.0
        if sh['stype'] == 4 and sh['link'] < len(shdrs):
            sh2 = shdrs[sh['link']]
            n2 = min(len(raw), sh2['en'] - sh2['st'])
            raw2 = np.frombuffer(data, dtype='<i2', count=n2, offset=sm_off + sh2['st']*2).astype(np.float32) / 32768.0
            raw = raw[:n2] * 0.5 + raw2 * 0.5
        root = ovr_root if ovr_root is not None else sh['pitch']
        if root == 0 or root > 127:
            root = (kr[0] + kr[1]) // 2
        zones.append(dict(key_lo=kr[0], key_hi=kr[1], vel_lo=vr[0], vel_hi=vr[1], root=root, sr=sh['sr'], pcm=raw))
    return zones

def resample_mono(pcm, sr_in, sr_out):
    if sr_in == sr_out:
        return pcm.copy()
    # Simple low-pass prefilter before downsampling to avoid aliasing
    ratio = sr_out / float(sr_in)
    if ratio < 0.95:
        # 5-tap windowed sinc-like anti-alias filter
        k = np.array([0.08, 0.24, 0.36, 0.24, 0.08], dtype=np.float32)
        if ratio < 0.5:
            pcm = np.convolve(pcm, k, mode='same')
        pcm = np.convolve(pcm, k, mode='same')
    n_out = max(64, int(round(len(pcm) * ratio)))
    idx = np.linspace(0, len(pcm) - 1, n_out, dtype=np.float64)
    i0 = np.floor(idx).astype(np.int64)
    i1 = np.minimum(i0 + 1, len(pcm) - 1)
    frac = (idx - i0).astype(np.float32)
    return pcm[i0] * (1.0 - frac) + pcm[i1] * frac

def trim_leading_silence(pcm, thresh=0.004):
    idx = np.where(np.abs(pcm) > thresh)[0]
    if len(idx) == 0:
        return pcm
    st = max(0, int(idx[0]) - 8)
    return pcm[st:]

def smooth_rms(sig, win):
    w = max(8, int(win))
    ker = np.ones(w, dtype=np.float64) / w
    sq = np.convolve(sig * sig, ker, mode='same')
    return np.sqrt(np.maximum(sq, 1e-12))

def make_looped_sample(pcm, sr, target_n, midi_note, is_brass=False, diag=None):
    """Build a 100% glitch-free, zero-tremolo harmonic loop (exact build_m1_bank.py method):
    - loop_start is a multiple of 32 (required by erk_codec.h)
    - loop_len is SAMPLE-EXACT integer number of fundamental periods (96..720 smp, >40 Hz -> ZERO 5-10 Hz tremolo!)
    - RMS inside loop is flattened & matched to pre-loop level -> ZERO volume wobble!"""
    pcm = trim_leading_silence(pcm).astype(np.float64)
    f0 = 440.0 * (2.0 ** ((midi_note - 69) / 12.0))
    T = float(sr) / max(f0, 27.5)

    # Pick k periods giving 96 <= k*T <= 720 (or up to 1200 for deep bass) with <0.8 cents pitch error.
    # (Brass carries a slow ~1-2 Hz chorus/beat drift between the ensemble's real players, inherent to
    # the source; tried lengthening this loop to span more of that drift, but it measured WORSE -- a
    # longer window lets the drift move further across it, widening the wrap-point mismatch. A short
    # loop plus picking WHERE it sits -- see ls search below -- works better.)
    max_lp_cap = 1200.0 if midi_note < 40 else 720.0
    best_k, best_score = None, 1e9
    max_k = max(2, int(max_lp_cap / T) + 1)
    for k in range(1, max_k + 1):
        lp = k * T
        if lp < 96.0:
            continue
        if lp > max_lp_cap and best_k is not None:
            break
        err_cents = abs(lp - round(lp)) / lp * 1200.0
        score = err_cents + 0.0005 * lp
        if score < best_score:
            best_score = score
            best_k = k
    if best_k is None:
        best_k = max(1, int(round(128.0 / T)))
    target_lp = max(96, int(round(best_k * T)))

    # Place loop_start as late as budget allows (maximize real natural attack/decay before loop!)
    ls_latest = max(32 * 6, ((target_n - target_lp - 32) // 32) * 32)
    if ls_latest + target_lp + 64 >= len(pcm):
        ls_latest = max(32 * 4, ((len(pcm) - target_lp - 64) // 32) * 32)
    if len(pcm) < ls_latest + target_lp + 64:
        pcm = np.pad(pcm, (0, ls_latest + target_lp + 64 - len(pcm)))

    def fine_search(ls):
        # Sample-exact fine search (+/- 24 samples around exact harmonic period, was +/- 3: a wider
        # net finds a cleaner splice point for the inharmonic partials a single-f0 period estimate
        # misses) for max waveform correlation.
        x_len = max(32, min(target_lp // 2, ls - 32, 320))
        tpl = pcm[ls - x_len:ls]
        t_norm = float(np.sqrt(np.sum(tpl * tpl))) + 1e-12
        best_r, best_le = -2.0, ls + target_lp
        lo = max(ls + 64, ls + target_lp - 24)
        hi = min(len(pcm) - 1, ls + target_lp + 25)
        for le in range(lo, hi):
            seg = pcm[le - x_len:le]
            r = float(np.dot(seg, tpl)) / (t_norm * (float(np.sqrt(np.sum(seg * seg))) + 1e-12))
            if r > best_r:
                best_r = r
                best_le = le
        return best_r, best_le, x_len

    if not is_brass:
        ls = ls_latest
        best_r, best_le, x_len = fine_search(ls)
    else:
        # Brass (ensemble): a short loop always freezes some instant of the players' slow chorus
        # drift. Rather than widen that window (tried, measured worse), try several candidate loop
        # placements across the note and keep whichever one sits at a locally FLAT point of that
        # drift -- i.e. the level just before the loop already nearly matches the level just after
        # it, so the wrap-around is a small step instead of a jump.
        candidates = sorted(set(max(32 * 6, (c // 32) * 32) for c in
                                 np.linspace(32 * 10, ls_latest, 6).astype(int)))
        best_combo, ls, best_r, best_le, x_len = 1e18, ls_latest, -2.0, ls_latest + target_lp, 320
        cand_log = []
        for ls_try in candidates:
            if ls_try + target_lp + 64 >= len(pcm) or ls_try < 32 * 6:
                continue
            r, le, w = fine_search(ls_try)
            lvl_before = float(np.sqrt(np.mean(pcm[max(0, ls_try - w):ls_try] ** 2)) + 1e-9)
            lvl_after = float(np.sqrt(np.mean(pcm[le:le + w] ** 2)) + 1e-9)
            db_mismatch = abs(20.0 * np.log10(lvl_before / lvl_after))
            combo = db_mismatch - 2.0 * r      # minimize level mismatch, maximize correlation
            cand_log.append(dict(ls=int(ls_try), le=int(le), r=float(r), db_mismatch=float(db_mismatch), combo=float(combo)))
            if combo < best_combo:
                best_combo, ls, best_r, best_le, x_len = combo, ls_try, r, le, w
        if diag is not None:
            diag['candidates'] = cand_log

    loop_len = best_le - ls
    out = pcm[:best_le].copy()

    # Flatten amplitude slope inside the loop so start and end have IDENTICAL RMS (zero tremolo!)
    win_rms = max(32, int(round(T * 2.0)))
    env_lp = smooth_rms(pcm[max(0, ls - win_rms):min(len(pcm), best_le + win_rms)], win_rms)
    off_e = ls - max(0, ls - win_rms)
    seg_env = env_lp[off_e:off_e + loop_len]
    ref_rms = float(np.mean(seg_env)) + 1e-9
    if ref_rms > 1e-5:
        gain_flat = np.clip(ref_rms / np.maximum(seg_env, ref_rms * 0.25), 0.5, 2.0)
        out[ls:best_le] *= gain_flat

    # Equal-power crossfade over x_len samples at loop end -> seamless handoff back to ls
    ang = np.linspace(0.0, 0.5 * math.pi, x_len)
    out[best_le - x_len:best_le] = out[best_le - x_len:best_le] * np.cos(ang) + pcm[ls - x_len:ls] * np.sin(ang)

    # Match loop RMS to pre-loop level so there is zero volume step at loop entry
    pre_rms = float(np.sqrt(np.mean(out[max(0, ls - x_len):ls] ** 2)) + 1e-9)
    lp_rms = float(np.sqrt(np.mean(out[ls:best_le] ** 2)) + 1e-9)
    if lp_rms > 1e-5 and pre_rms > 1e-5:
        out[ls:best_le] *= max(0.75, min(1.35, pre_rms / lp_rms))

    # Pad to next 32-sample ADPCM block boundary with seamless loop continuation (erk_codec reads full 32-sample blocks!)
    pad_n = (32 - (len(out) % 32)) % 32
    if pad_n > 0:
        out = np.concatenate([out, out[ls:ls + pad_n]])

    # Peak normalize to ~0.92 so ADPCM uses full dynamic range, store gain to undo normalization
    peak = float(np.max(np.abs(out))) + 1e-6
    scale = 0.92 / peak
    out_i16 = np.clip(np.round(out * scale * 32767.0), -32768, 32767).astype(np.int32)
    gain_q12 = min(4095, max(256, int(round((1.0 / scale) * 4096.0))))
    if diag is not None:
        diag.update(ls=int(ls), le=int(best_le), r=float(best_r), f0=float(f0), T=float(T),
                    target_lp=int(target_lp), best_k=int(best_k))
    return out_i16, ls, loop_len, gain_q12

def encode_adpcm(samples_i32, loop_start):
    """Exact 16-filter MSE-optimal Block-ADPCM encoder matching app/dsp/erk_codec.h."""
    n = (len(samples_i32) // 32) * 32
    out = bytearray()
    s1 = 0
    s2 = 0
    h1_loop = 0
    h2_loop = 0
    for blk in range(0, n, 32):
        if blk == loop_start:
            h1_loop, h2_loop = s1, s2
        seg = samples_i32[blk:blk+32]
        best_err = 1 << 62
        best_hdr = 0
        best_nibs = None
        best_s1 = s1
        best_s2 = s2
        for fidx, (c1, c2) in enumerate(ERK_FILT):
            # Quick residual range estimate
            ts1, ts2 = s1, s2
            max_r = 0
            for x in seg:
                pred = (c1 * ts1 + c2 * ts2 + 32) >> 6
                r = abs(int(x) - pred)
                if r > max_r: max_r = r
                ts2, ts1 = ts1, int(x)
            sh = 0
            while sh < 12 and (7 << sh) < max_r:
                sh += 1
            # Try sh and max(0, sh-1)
            for sh_try in (sh, max(0, sh - 1)) if sh > 0 else (0,):
                ts1, ts2 = s1, s2
                step = 1 << sh_try
                half = step >> 1
                err = 0
                nibs = [0] * 32
                for j, x in enumerate(seg):
                    pred = (c1 * ts1 + c2 * ts2 + 32) >> 6
                    diff = int(x) - pred
                    q = (diff + half) >> sh_try if diff >= 0 else -((-diff + half) >> sh_try)
                    if q < -8: q = -8
                    elif q > 7: q = 7
                    rec = pred + q * step
                    if rec < -32768: rec = -32768
                    elif rec > 32767: rec = 32767
                    d = int(x) - rec
                    err += d * d
                    nibs[j] = (q + 8) ^ 8
                    ts2, ts1 = ts1, rec
                    if err >= best_err:
                        break
                if err < best_err:
                    best_err = err
                    best_hdr = (fidx << 4) | sh_try
                    best_nibs = nibs
                    best_s1, best_s2 = ts1, ts2
        out.append(best_hdr)
        for j in range(0, 32, 2):
            out.append((best_nibs[j] & 15) | ((best_nibs[j+1] & 15) << 4))
        s1, s2 = best_s1, best_s2
    return bytes(out), h1_loop, h2_loop

def pick_zone(zones_all, root_tgt, vel_tgt, pool=None):
    pool = zones_all if pool is None else pool
    best = None
    best_score = 1e9
    for z in pool:
        vmid = 0.5 * (z['vel_lo'] + z['vel_hi'])
        # Strong preference for matching velocity band, then closest pitch
        v_pen = 0.0 if (z['vel_lo'] <= vel_tgt <= z['vel_hi']) else abs(vmid - vel_tgt) * 2.0
        p_pen = abs(z['root'] - root_tgt) * 3.0
        sc = v_pen + p_pen
        if sc < best_score:
            best_score = sc
            best = z
    return best

def build_msb1_2layer(name, zones_all, target_roots, vel_lo_pick, vel_hi_pick, total_budget_bytes, is_brass=False, zones_l0=None):
    """Build 2-layer mixed-rate MSB1 binary with body-retention dynamic mixer.
    zones_l0: optional separate SF2 zone pool for Layer 0 (body); defaults to zones_all (same source
    as Layer 1) when omitted. Lets the warm/cheap body layer be pulled from a different recording
    than the crisp top layer -- e.g. a different piano's low end mixed with this one's attack."""
    zones_l0_src = zones_l0 if zones_l0 is not None else zones_all
    nz = len(target_roots)
    nl = 2
    key_min = 21 if not is_brass else 36
    key_count = 88 if not is_brass else 72
    # Fixed header + tables overhead:
    # ms_bank_hdr (24) + ms_key[key_count] (key_count*36) + erk_vel[128] (1024) + erk_smp[nz*2] (nz*2*24)
    hdr_bytes = 24 + key_count * 36 + 128 * 8 + (nz * nl) * 24
    data_budget = total_budget_bytes - hdr_bytes
    # Allocate ~38% of data budget to Layer 0 (mp, 16 kHz) and ~62% to Layer 1 (ff, hybrid 20-30 kHz)
    bytes_per_z0 = int((data_budget * 0.38) / nz)
    bytes_per_z1 = int((data_budget * 0.62) / nz)

    smps = []
    zone_roots = []
    zone_sr0 = []
    data_buf = bytearray()

    for zi, r_tgt in enumerate(target_roots):
        z0 = pick_zone(zones_all, r_tgt, vel_lo_pick, zones_l0_src)
        z1 = pick_zone(zones_all, r_tgt, vel_hi_pick)
        root_note = z0['root']
        # Mixed sample rates: Layer 0 = 16 kHz warm body; Layer 1 = Hybrid HD (18k lows, 24k mids, 30k highs)
        sr0 = 16000
        sr1 = 18000 if root_note < 48 else (24000 if root_note < 72 else 30000)
        if is_brass:
            sr0 = 16000
            sr1 = 22050 if root_note < 72 else 26000

        # Samples count from ADPCM byte budget (17 bytes = 32 samples)
        n0 = (bytes_per_z0 // 17) * 32
        n1 = (bytes_per_z1 // 17) * 32

        p0 = resample_mono(z0['pcm'], z0['sr'], sr0)
        p1 = resample_mono(z1['pcm'], z1['sr'], sr1)
        # If z1 root differs slightly from z0 root, pitch-shift z1 to match z0 root cleanly
        if z1['root'] != root_note:
            sr1_adj = int(round(sr1 * (2.0 ** ((z1['root'] - root_note) / 12.0))))
            p1 = resample_mono(z1['pcm'], z1['sr'], sr1_adj)

        i0, lp0, lplen0, g0 = make_looped_sample(p0, sr0, n0, root_note, is_brass)
        i1, lp1, lplen1, g1 = make_looped_sample(p1, sr1, n1, root_note, is_brass)

        off0 = len(data_buf)
        b0, h1_0, h2_0 = encode_adpcm(i0, lp0)
        data_buf.extend(b0)
        off1 = len(data_buf)
        b1, h1_1, h2_1 = encode_adpcm(i1, lp1)
        data_buf.extend(b1)

        smps.append((off0, lp0 + lplen0, lp0, lplen0, h1_0, h2_0, sr0, g0))
        smps.append((off1, lp1 + lplen1, lp1, lplen1, h1_1, h2_1, sr1, g1))
        zone_roots.append(root_note)
        zone_sr0.append(sr0)

    # Pad data_buf to 4-byte boundary
    while len(data_buf) & 3:
        data_buf.append(0)

    # Build ms_key table (32 bytes each: erk_key 28 B + choke 1 + flags 1 + res 2)
    keys_bin = bytearray()
    for ki in range(key_count):
        midi = key_min + ki
        # Find nearest zone
        best_z = min(range(nz), key=lambda z: abs(zone_roots[z] - midi))
        semi = midi - zone_roots[best_z]
        sr0 = zone_sr0[best_z]
        inc = int(round((sr0 / 44100.0) * (2.0 ** (semi / 12.0)) * 65536.0))
        inc = max(256, min(65535, inc))
        # Natural decay curve per key (piano decays faster in treble; brass holds longer!)
        if is_brass:
            m1 = int(round((0.5 ** (1.0 / (1378.0 * 6.0))) * (1 << 30)))
            m2 = int(round((0.5 ** (1.0 / (1378.0 * 8.0))) * (1 << 30)))
            mr1 = int(round((0.001 ** (1.0 / (1378.0 * 0.08))) * (1 << 30)))
            mr2 = mr1
            knee = 400
            a_floor = 9500
            dark = 65500
            flags = 0
        else:
            # Master Stage: scaled down ~6.3x from the original 3.8s/0.35s floor so a HELD middle-C
            # note reaches the -84 dB auto-kill point in ~10 s (was ~60 s) -- the old decay rang on
            # so long it spent nearly all of a held note's life exposed to the loop's imperfections.
            t_hl = max(0.055, 0.6 * (0.5 ** ((midi - 36) / 36.0)))
            m1 = int(round((0.5 ** (1.0 / (1378.0 * t_hl))) * (1 << 30)))
            m2 = int(round((0.5 ** (1.0 / (1378.0 * t_hl * 1.9))) * (1 << 30)))
            mr1 = int(round((0.01 ** (1.0 / (1378.0 * 0.09))) * (1 << 30)))
            mr2 = int(round((0.01 ** (1.0 / (1378.0 * 0.16))) * (1 << 30)))
            knee = int(round(1378.0 * 0.35))
            a_floor = min(14500, max(2400, int(2400 + (midi - 21) * 110)))
            dark = 65460
            flags = 1 if midi >= 89 else 0 # ERK_NODAMP top notes
        # Gentle stereo pan across keyboard
        pan = (midi - 21) / 87.0
        pan = 0.25 + pan * 0.50
        pan_l = int(round(math.cos(pan * math.pi * 0.5) * 32767.0))
        pan_r = int(round(math.sin(pan * math.pi * 0.5) * 32767.0))
        keys_bin.extend(struct.pack('<IIIIHHHHHHBBBBBBH',
            m1, m2, mr1, mr2, knee, inc, pan_l, pan_r, a_floor, dark,
            best_z, flags, 0, 0, 0, 0, 0))

    # Build erk_vel[128] for the ADDITIVE hybrid layering (piano only, erk.c MS_KIND_PIANO path):
    # Layer 0 (16 kHz warm body) always plays at full weight, every velocity, through the whole
    # note including the sustain loop -- it's the cheap low-rate "grave e corpo" foundation.
    # Layer 1 (18-30 kHz crisp) is summed on top only during the attack, starting low from v=30
    # and rising to a strong but headroom-safe peak at v=127; erk.c always settles back onto
    # Layer 0 alone before the sustain loop, so only one sample ever loops (no 2-loop beating risk).
    vel_bin = bytearray()
    for v in range(128):
        vf = v / 127.0
        amp = int(round((0.10 + 0.90 * (vf ** 1.45)) * 32767.0))
        a_coef = int(round((0.18 + 0.82 * (vf ** 1.15)) * 16384.0))
        if v <= 30:
            w = 0
            l0, l1 = 0, 0
        else:
            t = (v - 30) / 97.0
            w = int(round((t ** 0.85) * 0.85 * 32767.0))
            l0, l1 = 0, 1
        vel_bin.extend(struct.pack('<HHHBB', amp, a_coef, w, l0, l1))

    smp_bin = bytearray()
    for (off, ln, lp, lplen, h1, h2, sr, g) in smps:
        smp_bin.extend(struct.pack('<IIIIhhHH', off, ln, lp, lplen, h1, h2, sr, g))

    kind = 1 if is_brass else 0
    hdr = struct.pack('<IBBBBHHIHHHH',
        0x3142534D, kind, key_min, key_count, nl, nz, 0, len(data_buf),
        0, 0, 80 if is_brass else 0, 0)
    full = hdr + keys_bin + vel_bin + smp_bin + data_buf
    print(f'  [{name}] {len(full):6d} B ({len(full)/1024:.1f} KB) | zones={nz} x {nl} layers | data={len(data_buf)} B')
    return full

def write_c_header(path, sym, blob):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8') as f:
        f.write(f'/* Auto-generated local bank ({len(blob)} bytes) — gitignored */\n')
        f.write(f'#ifndef {sym}_H\n#define {sym}_H\n#include <stdint.h>\n')
        f.write(f'static const uint8_t {sym}_DATA[{len(blob)}] __attribute__((aligned(4))) = {{\n')
        for i in range(0, len(blob), 16):
            chunk = ','.join(f'0x{b:02x}' for b in blob[i:i+16])
            f.write(f'    {chunk},\n')
        f.write(f'}};\n#endif\n')

def write_wav_mono16(path, samples_i32, sr):
    """Minimal 16-bit PCM mono WAV writer, for tools/loop_editor.html's audit mode (Tab A)."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    data = struct.pack(f'<{len(samples_i32)}h', *[int(max(-32768, min(32767, s))) for s in samples_i32])
    with open(path, 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', 36 + len(data)) + b'WAVE')
        f.write(b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 1, sr, sr * 2, 2, 16))
        f.write(b'data' + struct.pack('<I', len(data)) + data)

def export_preview(name, zones_all, target_roots, vel_lo_pick, vel_hi_pick, total_budget_bytes, out_dir, is_brass=False, zones_l0=None):
    """For tools/loop_editor.html's Tab A (audit the already-built preset): one WAV + one JSON sidecar
    a zone, matching exactly what build_msb1_2layer() bakes into the real firmware bank -- same
    pick_zone(), resample_mono(), make_looped_sample() calls (same n0/n1 byte budget too), just
    writing a WAV instead of ADPCM."""
    import json
    zones_l0_src = zones_l0 if zones_l0 is not None else zones_all
    slug = name.lower().replace(' ', '_')
    os.makedirs(out_dir, exist_ok=True)
    nz = len(target_roots)
    key_count = 88 if not is_brass else 72
    hdr_bytes = 24 + key_count * 36 + 128 * 8 + (nz * 2) * 24
    data_budget = total_budget_bytes - hdr_bytes
    bytes_per_z0 = int((data_budget * 0.38) / nz)
    bytes_per_z1 = int((data_budget * 0.62) / nz)
    n0 = (bytes_per_z0 // 17) * 32
    n1 = (bytes_per_z1 // 17) * 32
    for r_tgt in target_roots:
        z0 = pick_zone(zones_all, r_tgt, vel_lo_pick, zones_l0_src)
        z1 = pick_zone(zones_all, r_tgt, vel_hi_pick)
        root_note = z0['root']
        sr0 = 16000
        sr1 = 18000 if root_note < 48 else (24000 if root_note < 72 else 30000)
        if is_brass:
            sr0 = 16000
            sr1 = 22050 if root_note < 72 else 26000
        p0 = resample_mono(z0['pcm'], z0['sr'], sr0)
        p1 = resample_mono(z1['pcm'], z1['sr'], sr1)
        if z1['root'] != root_note:
            sr1_adj = int(round(sr1 * (2.0 ** ((z1['root'] - root_note) / 12.0))))
            p1 = resample_mono(z1['pcm'], z1['sr'], sr1_adj)
        for li, (p, sr, n) in enumerate(((p0, sr0, n0), (p1, sr1, n1))):
            diag = {}
            i, ls, lplen, g = make_looped_sample(p, sr, n, root_note, is_brass, diag=diag)
            base = f'{slug}_r{root_note}_l{li}'
            write_wav_mono16(os.path.join(out_dir, base + '.wav'), i.tolist(), sr)
            diag['sr'] = sr
            diag['midi_note'] = root_note
            diag['name'] = f'{name} L{li} (root {root_note})'
            diag['loop_len'] = int(lplen)
            with open(os.path.join(out_dir, base + '.json'), 'w', encoding='utf-8') as f:
                json.dump(diag, f, indent=1)
    print(f'  [{name}] preview WAVs+JSON written to {out_dir}')

def main():
    import sys
    dl = '/mnt/c/Users/Cláudio/Downloads' if os.name != 'nt' else r'C:\Users\Cláudio\Downloads'
    out_dir = '/mnt/f/Smk37 Firmmaster/app/dsp/local_banks' if os.name != 'nt' else r'f:\Smk37 Firmmaster\app\dsp\local_banks'
    preview = '--preview' in sys.argv
    preview_dir = os.path.join(out_dir, 'preview')
    print('Converting 2 local SoundFonts (Option A: 2-layer mixed-rate + body-retention)...')
    # Piano 1 (Nord Piano 5 + LX5 Concert Piano Layer 0) was dropped to free ~174 KB Flash;
    # app/app.c's MS_LOCAL_NPRESETS is now 3: Nord Grand 1, Brass Ens, SD / USB RAM.

    with zipfile.ZipFile(os.path.join(dl, 'Nord_Stage_2_Grand_piano_1.zip')) as z:
        z_ng1 = parse_sf2_zones(z.read('Grand 1 Piano Nord Stage 2.sf2'))
    ng1_roots = [33, 45, 54, 62, 70, 79, 91]
    b_ng1 = build_msb1_2layer('NORD GRAND 1', z_ng1, ng1_roots, 50, 110, 170 * 1024, is_brass=False)
    write_c_header(os.path.join(out_dir, 'nord_grand1_bank.h'), 'LOCAL_NORD_G1', b_ng1)
    if preview:
        export_preview('NORD GRAND 1', z_ng1, ng1_roots, 50, 110, 170 * 1024, preview_dir, is_brass=False)

    # 8 zones (half of the 16 real ones available): fewer zones leaves headroom, and the fix for the
    # ensemble's chorus/beat tremolo is make_looped_sample()'s flat-splice-point search (is_brass=True
    # below), not more zones or a longer loop window (a longer window measured worse -- see there).
    z_brs = parse_sf2_zones(open(os.path.join(dl, 'Stereo_Brass_Ens.sf2'), 'rb').read())
    brs_roots = [36, 42, 48, 54, 60, 66, 72, 78]
    b_brs = build_msb1_2layer('BRASS ENS', z_brs, brs_roots, 80, 127, 64 * 1024, is_brass=True)
    write_c_header(os.path.join(out_dir, 'brass_ens_bank.h'), 'LOCAL_BRASS_ENS', b_brs)
    if preview:
        export_preview('BRASS ENS', z_brs, brs_roots, 80, 127, 64 * 1024, preview_dir, is_brass=True)

    tot = len(b_ng1) + len(b_brs)
    print(f'TOTAL 2 local Flash banks: {tot} B ({tot/1024:.1f} KB)')
    if preview:
        print(f'Preview WAVs+JSON for tools/loop_editor.html (Tab A) in {preview_dir}')

if __name__ == '__main__':
    main()
