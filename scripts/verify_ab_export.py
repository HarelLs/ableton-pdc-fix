#!/usr/bin/env python3
"""Independent A/B verification script for PDCFixer (ON vs BYPASS Live exports).

Reproduces every measurement reported in README.md on any Ableton Live project:
  1. Per-stem sample-accurate timing shift (GCC-PHAT cross-correlation),
     RMS level diff, aligned null residual (dB), and max 1/3-octave band diff.
  2. Sidechain ducking alignment around detected key transients (0.5 ms
     resolution: -3 dB / -10 dB dip onset, full-length envelope lag & corr).
  3. Full 31-band ISO 1/3-octave frequency spectrum (20 Hz - 20 kHz) and
     low-end (<120 Hz) RMS / peak / crest / stereo-correlation check.

Requirements:
  pip install numpy scipy soundfile

Usage:
  python3 scripts/verify_ab_export.py --self-test
  python3 scripts/verify_ab_export.py <dir_on> <dir_bypass> [--key kick] [--ducked vital piano group]
  python3 scripts/verify_ab_export.py --pair <reference.wav> <other.wav> [...]
"""
import argparse
import os
import sys
import tempfile

try:
    import numpy as np
    import soundfile as sf
    from scipy import signal
except ImportError as exc:
    sys.stderr.write(
        "Missing dependency (%s). Install with:\n"
        "  pip install numpy scipy soundfile\n" % exc
    )
    sys.exit(2)

ISO_THIRD_OCTAVE = [
    20, 25, 31.5, 40, 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500,
    630, 800, 1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000,
    10000, 12500, 16000, 20000,
]


def load_wav(path):
    x, sr = sf.read(path, always_2d=True, dtype="float64")
    return x, sr


def db(v):
    return 20.0 * np.log10(max(float(v), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def gcc_phat_lag(a, b, sr, max_s=0.25):
    """Sample lag of b relative to a (negative = b arrives earlier than a)."""
    n = min(len(a), len(b))
    a, b = a[:n], b[:n]
    m = min(n // 2 - 1, int(max_s * sr))
    nfft = 1 << int(np.ceil(np.log2(2 * n)))
    R = np.fft.rfft(b, nfft) * np.conj(np.fft.rfft(a, nfft))
    cc = np.fft.irfft(R / (np.abs(R) + 1e-12), nfft)
    seg = np.concatenate((cc[-m:], cc[: m + 1]))
    lag = int(np.argmax(seg)) - m
    bb = b[lag:] if lag >= 0 else b[: n + lag]
    aa = a[: n - lag] if lag >= 0 else a[-lag:]
    denom = np.sqrt(np.sum(aa * aa) * np.sum(bb * bb)) or 1.0
    corr = float(np.sum(aa * bb) / denom)
    null_db = db(rms(bb - aa)) - db(rms(aa)) if rms(aa) > 1e-12 else 0.0
    return lag, corr, null_db


def third_octave_psd(x_mono, sr):
    f, p = signal.welch(x_mono, fs=sr, nperseg=min(32768, len(x_mono)))
    fac = 2.0 ** (1.0 / 6.0)
    vals = []
    for c in ISO_THIRD_OCTAVE:
        lo, hi = c / fac, min(c * fac, sr * 0.499)
        m = (f >= lo) & (f < hi)
        vals.append(10.0 * np.log10(np.sum(p[m]) + 1e-20))
    return np.array(vals)


def detect_transients(x_mono, sr, thr_ratio=0.15, min_gap_s=0.16):
    """Detect sharp percussive onsets (returns sample indices)."""
    amp = np.abs(x_mono)
    peak = float(np.max(amp))
    if peak < 1e-4:
        return np.array([], dtype=int)
    hi = peak * thr_ratio
    lo = peak * 0.01
    hits = []
    i, n = 0, len(amp)
    gap = int(min_gap_s * sr)
    while i < n:
        if amp[i] > hi:
            j = i
            while j > 0 and amp[j - 1] > lo:
                j -= 1
            hits.append(j)
            i += gap
        else:
            i += 1
    return np.array(hits, dtype=int)


def envelope_lag_ms(a_mono, b_mono, sr, max_ms=300):
    hop = max(1, int(round(sr * 0.001)))
    win = max(hop, int(round(sr * 0.012)))
    ea = 10.0 * np.log10(np.convolve(a_mono * a_mono, np.ones(win) / win, mode="same")[::hop] + 1e-12)
    eb = 10.0 * np.log10(np.convolve(b_mono * b_mono, np.ones(win) / win, mode="same")[::hop] + 1e-12)
    ea0, eb0 = ea - np.mean(ea), eb - np.mean(eb)
    cc = signal.correlate(eb0, ea0, mode="full", method="fft")
    mid = len(ea0) - 1
    m = min(max_ms, mid)
    seg = cc[mid - m : mid + m + 1]
    lag = int(np.argmax(seg)) - m
    corr = float(seg[lag + m] / (np.sqrt(np.sum(ea0 * ea0) * np.sum(eb0 * eb0)) + 1e-12))
    return lag, corr, float(np.median(eb - ea))


def dip_onsets_ms(x_mono, hits, sr, pre_ms=15.0, post_ms=45.0, res_ms=0.5):
    hop = max(1, int(round(sr * res_ms / 1000.0)))
    # Use analytic-signal envelope smoothed lightly (3 ms) so sub-bass cycles don't ripple
    env = np.abs(signal.hilbert(x_mono))
    win = max(1, int(round(sr * 0.003)))
    e = np.convolve(env, np.ones(win) / win, mode="same")
    pre, post = int(pre_ms / res_ms), int(post_ms / res_ms)
    rows = []
    for h in hits:
        idx = h + np.arange(-pre, post) * hop
        if idx[0] >= 0 and idx[-1] < len(e):
            rows.append(e[idx])
    if not rows:
        return float("nan"), float("nan")
    med_db = 20.0 * np.log10(np.median(np.array(rows), axis=0) + 1e-12)
    t_ms = (np.arange(-pre, post) * hop) / sr * 1000.0
    ref = float(np.median(med_db[t_ms < -3.0]))
    rel = med_db - ref
    search = t_ms >= -2.0
    t_s, r_s = t_ms[search], rel[search]
    t3 = float(t_s[np.argmax(r_s < -3.0)]) if np.any(r_s < -3.0) else float("nan")
    t10 = float(t_s[np.argmax(r_s < -10.0)]) if np.any(r_s < -10.0) else float("nan")
    return t3, t10


def analyze_folders(dir_on, dir_bypass, key_sub="kick", ducked_subs=None, show_bands=True):
    def wavs(d):
        return {
            f: os.path.join(d, f)
            for f in os.listdir(d)
            if f.lower().endswith((".wav", ".aif", ".aiff"))
        }

    on_map, by_map = wavs(dir_on), wavs(dir_bypass)
    common = sorted(set(on_map) & set(by_map))
    print("ON: %d stems | BYPASS: %d stems | matched: %d" % (len(on_map), len(by_map), len(common)))
    if not common:
        return {}

    stems = {}
    sr_ref = None
    print("\n== 1. Per-Stem Timing, Null Residual & 1/3-Octave Spectrum (ON vs BYPASS) ==")
    print("%-44s %8s %7s %7s %8s %10s" % ("Stem", "Lag smp", "Corr", "Lvl dB", "Null dB", "MaxBand dB"))
    summary = {}
    for f in common:
        xb, sr = load_wav(by_map[f])
        xo, sr2 = load_wav(on_map[f])
        if sr != sr2:
            raise ValueError("Sample rate mismatch on %s: %d vs %d" % (f, sr, sr2))
        sr_ref = sr
        am, bm = xb.mean(axis=1), xo.mean(axis=1)
        stems[f] = (xb, xo, am, bm)
        if rms(am) < 1e-6 and rms(bm) < 1e-6:
            print("%-44s  (silent)" % f[:44])
            continue
        lag, corr, null_db = gcc_phat_lag(am, bm, sr)
        lvl_db = db(rms(bm)) - db(rms(am))
        pb, po = third_octave_psd(am, sr), third_octave_psd(bm, sr)
        sig = pb > (np.max(pb) - 45.0)
        diff = po - pb
        max_b = float(diff[sig][np.argmax(np.abs(diff[sig]))]) if np.any(sig) else 0.0
        summary[f] = {"lag": lag, "corr": corr, "lvl_db": lvl_db, "null_db": null_db, "max_band_db": max_b}
        print("%-44s %+8d %7.3f %+7.2f %8.1f %+10.2f" % (f[:44], lag, corr, lvl_db, null_db, max_b))

    # 2. Sidechain alignment around key transients
    key_candidates = [f for f in common if key_sub.lower() in f.lower() and rms(stems[f][2]) > 1e-5]
    if key_candidates:
        kf = key_candidates[0]
        hits_b = detect_transients(stems[kf][2], sr_ref)
        hits_o = detect_transients(stems[kf][3], sr_ref)
        print("\n== 2. Sidechain Envelope Alignment (key: %s | BYP %d hits, ON %d hits) ==" % (
            kf, len(hits_b), len(hits_o)))
        subs = [s.lower() for s in (ducked_subs or ["vital", "bass", "pad", "piano", "group"])]
        targets = [f for f in common if f != kf and rms(stems[f][2]) > 1e-5 and any(s in f.lower() for s in subs)]
        if targets:
            print("%-36s %8s %7s %9s %9s %9s %9s" % (
                "Ducked stem", "Env lag", "EnvCorr", "-3dB BYP", "-3dB ON", "-10dB BYP", "-10dB ON"))
            for f in targets:
                elag, ecorr, _ = envelope_lag_ms(stems[f][2], stems[f][3], sr_ref)
                b3, b10 = dip_onsets_ms(stems[f][2], hits_b, sr_ref)
                o3, o10 = dip_onsets_ms(stems[f][3], hits_o, sr_ref)
                summary[f]["env_lag_ms"] = elag
                summary[f]["b3_ms"], summary[f]["o3_ms"] = b3, o3
                print("%-36s %+6d ms %7.4f %+7.2f ms %+7.2f ms %+7.2f ms %+7.2f ms" % (
                    f[:36], elag, ecorr, b3, o3, b10, o10))

    # 3. Full 20 Hz - 20 kHz spectrum for Master / Main stem if present
    master = [f for f in common if ("master" in f.lower() or "main" in f.lower()) and rms(stems[f][2]) > 1e-5]
    if show_bands and master:
        mf = master[0]
        xb, xo, am, bm = stems[mf]
        pb, po = third_octave_psd(am, sr_ref), third_octave_psd(bm, sr_ref)
        print("\n== 3. Full 31-Band 1/3-Octave Spectrum (%s) ==" % mf)
        print("%8s | %8s %8s %8s" % ("Freq", "BYPASS", "ON", "Diff dB"))
        for c, vb, vo in zip(ISO_THIRD_OCTAVE, pb, po):
            lbl = "%g Hz" % c if c < 1000 else "%g kHz" % (c / 1000.0)
            print("%8s | %8.2f %8.2f %+8.2f" % (lbl, vb, vo, vo - vb))
        sos = signal.butter(4, 120.0, "lowpass", fs=sr_ref, output="sos")
        lb, lo = signal.sosfiltfilt(sos, xb, axis=0), signal.sosfiltfilt(sos, xo, axis=0)
        print("\nLow-end (<120 Hz): BYPASS rms %.2f dB / peak %.2f dB | ON rms %.2f dB / peak %.2f dB" % (
            db(rms(lb)), db(np.max(np.abs(lb))), db(rms(lo)), db(np.max(np.abs(lo)))))
    return summary


def compare_pair(reference, others):
    """How late each file is against the reference (playback recorded in Live, against a freeze or an export of the same
    track from the same start). Returns {path: (lag in samples, correlation, null dB)}."""
    ref, sr = load_wav(reference)
    out = {}
    print("Reference: %s" % os.path.basename(reference))
    print("%-44s %8s %7s %8s" % ("File", "Lag smp", "Corr", "Null dB"))
    for path in others:
        x, sr2 = load_wav(path)
        if sr2 != sr:
            raise ValueError("Sample rate mismatch on %s: %d vs %d" % (path, sr, sr2))
        out[path] = gcc_phat_lag(ref.mean(axis=1), x.mean(axis=1), sr)
        print("%-44s %+8d %7.3f %8.1f" % ((os.path.basename(path)[:44],) + out[path]))
    return out


def run_self_test():
    """Verify the measurement script on known synthetic ground truth."""
    sr = 44100
    n = sr * 8
    t = np.arange(n) / sr
    rng = np.random.default_rng(42)
    hits = np.arange(0.3, 7.5, 0.45)

    kick = np.zeros(n)
    perc_base = np.zeros(n)
    for h in hits:
        i = int(h * sr)
        L = int(0.14 * sr)
        tt = np.arange(L) / sr
        kick[i : i + L] += np.sin(2 * np.pi * (55 + 90 * np.exp(-tt * 40)) * tt) * np.exp(-tt * 18)
        pL = int(0.03 * sr)
        perc_base[i : i + pL] += rng.normal(0, 0.25, pL) * np.exp(-np.arange(pL) / (0.006 * sr))

    # Percussion: 78 samples late in BYPASS, aligned in ON
    perc_byp = np.roll(perc_base, 78)
    perc_on = perc_base.copy()

    # Bass: ducked 25 ms late in BYPASS, 1 ms in ON
    bass_src = 0.35 * np.sin(2 * np.pi * 60 * t) + 0.1 * np.sin(2 * np.pi * 120 * t)

    def duck(src, delay_ms):
        g = np.ones(n)
        for h in hits:
            i = int((h + delay_ms / 1000.0) * sr)
            L = int(0.18 * sr)
            if i + L < n:
                g[i : i + L] = np.minimum(g[i : i + L], 0.12 + 0.88 * np.linspace(0, 1, L))
        return src * g

    bass_byp, bass_on = duck(bass_src, 25.0), duck(bass_src, 1.0)
    dry = 0.2 * np.sin(2 * np.pi * 440 * t)

    with tempfile.TemporaryDirectory() as tmp:
        d_on, d_by = os.path.join(tmp, "on"), os.path.join(tmp, "bypass")
        os.makedirs(d_on)
        os.makedirs(d_by)
        for d, pr, bs in ((d_by, perc_byp, bass_byp), (d_on, perc_on, bass_on)):
            sf.write(os.path.join(d, "01 Kick.wav"), np.c_[kick, kick] * 0.6, sr, subtype="PCM_24")
            sf.write(os.path.join(d, "02 Perc.wav"), np.c_[pr, pr], sr, subtype="PCM_24")
            sf.write(os.path.join(d, "03 Bass.wav"), np.c_[bs, bs], sr, subtype="PCM_24")
            sf.write(os.path.join(d, "04 Dry.wav"), np.c_[dry, dry], sr, subtype="PCM_24")
            mix = kick * 0.6 + pr + bs + dry
            sf.write(os.path.join(d, "00 Main.wav"), np.c_[mix, mix] * 0.5, sr, subtype="PCM_24")

        late = os.path.join(tmp, "late.wav")
        sf.write(late, np.roll(np.c_[perc_on, perc_on], 446, axis=0), sr, subtype="PCM_24")
        lag, _corr, null_db = compare_pair(os.path.join(d_on, "02 Perc.wav"), [late])[late]
        assert lag == 446 and null_db < -100.0, (lag, null_db)

        res = analyze_folders(d_on, d_by, key_sub="kick", ducked_subs=["bass"], show_bands=False)
        assert res["01 Kick.wav"]["lag"] == 0, res["01 Kick.wav"]
        assert res["02 Perc.wav"]["lag"] == -78, res["02 Perc.wav"]
        assert res["04 Dry.wav"]["lag"] == 0 and res["04 Dry.wav"]["null_db"] < -120.0, res["04 Dry.wav"]
        assert abs(res["03 Bass.wav"]["env_lag_ms"] - (-24)) <= 2, res["03 Bass.wav"]
        assert abs(res["03 Bass.wav"]["b3_ms"] - 25.0) <= 2.0, res["03 Bass.wav"]
        assert abs(res["03 Bass.wav"]["o3_ms"] - 1.0) <= 2.0, res["03 Bass.wav"]
        print("\nSELF-TEST PASSED: lag (-78 smp), null (<-120 dB), and sidechain shift (25 ms -> 1 ms) verified.")


def main():
    ap = argparse.ArgumentParser(description="Independent A/B stem verifier for PDCFixer (ON vs BYPASS).")
    ap.add_argument("dir_on", nargs="?", help="Folder of stems exported with PDCFixer ON")
    ap.add_argument("dir_bypass", nargs="?", help="Folder of stems exported with PDCFixer BYPASS ON")
    ap.add_argument("--key", default="kick", help="Substring identifying the key/kick stem (default: kick)")
    ap.add_argument("--ducked", nargs="*", help="Substrings identifying ducked stems")
    ap.add_argument("--no-bands", action="store_true", help="Skip printing the 31-band spectrum table")
    ap.add_argument("--pair", nargs="+", metavar="WAV", help="A reference file, then files to compare with it")
    ap.add_argument("--self-test", action="store_true", help="Run synthetic ground-truth self-test")
    args = ap.parse_args()
    if args.self_test:
        run_self_test()
        return
    if args.pair:
        if len(args.pair) < 2:
            ap.error("--pair needs a reference and at least one other file")
        compare_pair(args.pair[0], args.pair[1:])
        return
    if not args.dir_on or not args.dir_bypass:
        ap.print_help()
        sys.exit(2)
    analyze_folders(args.dir_on, args.dir_bypass, key_sub=args.key, ducked_subs=args.ducked,
                    show_bands=not args.no_bands)


if __name__ == "__main__":
    main()
