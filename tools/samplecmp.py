#!/usr/bin/env python3
"""samplecmp.py MAME CART [options] -- the cart's samples against MAME's sound

How close a plugin's sound is to MAME's: each one's level, how late one is
against the other (by cross-correlation), and how much is left when the
cart's is scaled onto MAME's and taken away. Standard library only.

  tools/samplecmp.py mame.wav cart.s16
  tools/samplecmp.py mame.wav model.f32@48000 --at 6000
  tools/samplecmp.py --self-test

Each FILE is one of:
  NAME.wav          16-bit PCM or 32-bit float, any rate, any channels
                    (MAME's -wavwrite; channels are averaged)
  NAME.s16[@RATE]   raw int16, little-endian, one channel; RATE defaults to
                    the cart's sample rate (lib/arcade: 100 samples every
                    60,359 console cycles, about 5,930.6 a second)
  NAME.f32@RATE     raw float32, little-endian, one channel (a model's own
                    output, or MAME's sound hook)

The two are compared at the lower of their rates (or --at): the faster one
is averaged over each of the slower one's samples, as the cart's samples are
the mean of the board's output over their time. Both then lose their
resting level (a high-pass at --hp Hz) and the first --skip seconds. MAME's
clipped samples (at an int16 end) are left out of the sums.

The lag is looked for in a window of 10 seconds that starts where MAME's
sound does (its first tenth of a second 20 dB over --silence), and not
before --skip, so a game that starts quiet still lines up. --window FROM
SECONDS sets it by hand.

It prints each one's peak and RMS in dBFS (int16 and WAV against full
scale, float32 against 1.0), the lag found in the window, the correlation
and the gain (MAME / cart) over the rest, the difference's level under
MAME's, and the worst second. With --min-corr, it exits 1 below that.

A run that is silent all through (under --silence dBFS RMS after the
high-pass, -80 by default) has nothing to line up. Two silent runs are a
match: it says so, and their correlation counts as 1. When only one is
silent it says which, and exits 1, --min-corr or not.
"""
import argparse
import array
import itertools
import math
import operator
import os
import struct
import sys
import tempfile

CART_HZ = 100 * 3579545 / 60359.0       # lib/arcade's ARC_PCM_N in ARC_PCM_PERIOD_T


class Stream:
    """a file's sound, one channel, as fractions of its full scale"""
    def __init__(self, name, rate, x, full, clip=None):
        self.name, self.rate, self.clip = name, rate, clip
        self.x = x if full == 1.0 else array.array("d", (v / full for v in x))


def read_wav(path):
    with open(path, "rb") as f:
        d = f.read()
    if d[:4] != b"RIFF" or d[8:12] != b"WAVE":
        raise SystemExit(f"samplecmp: {path} isn't a WAV file")
    i, fmt, data = 12, None, None
    while i + 8 <= len(d):
        tag, n = d[i:i + 4], struct.unpack("<I", d[i + 4:i + 8])[0]
        if tag == b"fmt ":
            fmt = struct.unpack("<HHIIHH", d[i + 8:i + 24])
        elif tag == b"data":
            data = d[i + 8:i + 8 + n]
        i += 8 + n + (n & 1)
    if not fmt or data is None:
        raise SystemExit(f"samplecmp: {path} has no fmt or data")
    kind, ch, rate, _, _, bits = fmt
    if kind == 0xFFFE:                  # WAVE_FORMAT_EXTENSIBLE: the kind is in its GUID
        kind = 3 if bits == 32 else 1
    if kind == 1 and bits == 16:
        a, full, ends = array.array("h"), 32768.0, (-32768, 32767)
    elif kind == 3 and bits == 32:
        a, full, ends = array.array("f"), 1.0, None
    else:
        raise SystemExit(f"samplecmp: {path}: 16-bit PCM or 32-bit float only (it's kind {kind}, {bits} bits)")
    a.frombytes(data[:len(data) - len(data) % a.itemsize])
    if sys.byteorder != "little":
        a.byteswap()
    clip = None
    if ends:
        clip = bytearray(len(a) // ch)
    if ch == 1:
        x = array.array("d", a)
        if ends:
            for k, v in enumerate(a):
                if v in ends:
                    clip[k] = 1
    else:
        x = array.array("d", bytes(8 * (len(a) // ch)))
        for k in range(len(a) // ch):
            s = a[k * ch:(k + 1) * ch]
            x[k] = sum(s) / ch
            if ends and any(v in ends for v in s):
                clip[k] = 1
    return Stream(path, float(rate), x, full, clip)


def read_raw(spec):
    path, _, rate = spec.partition("@")
    ext = os.path.splitext(path)[1].lower()
    if ext == ".s16":
        a, full = array.array("h"), 32768.0
        rate = float(rate) if rate else CART_HZ
    elif ext == ".f32":
        if not rate:
            raise SystemExit(f"samplecmp: {path}: a .f32 file needs its rate: {path}@48000")
        a, full, rate = array.array("f"), 1.0, float(rate)
    else:
        raise SystemExit(f"samplecmp: {path}: .wav, .s16 or .f32")
    with open(path, "rb") as f:
        d = f.read()
    a.frombytes(d[:len(d) - len(d) % a.itemsize])
    if sys.byteorder != "little":
        a.byteswap()
    clip = None
    if ext == ".s16":
        clip = bytearray(1 if v in (-32768, 32767) else 0 for v in a)
    return Stream(path, rate, array.array("d", a), full, clip)


def read(spec):
    if os.path.splitext(spec.partition("@")[0])[1].lower() == ".wav":
        if "@" in spec:
            raise SystemExit("samplecmp: a WAV file has its rate in it")
        return read_wav(spec)
    return read_raw(spec)


class Boxer:
    """a stream averaged over each sample of a slower rate, from a phase
    (in its own samples), with its clipped samples (prefix sums: each phase
    is quick)"""
    def __init__(self, s, rate):
        self.s, self.step = s, s.rate / rate
        if self.step < 1 - 1e-9:
            raise SystemExit(f"samplecmp: {s.name} is slower ({s.rate:g} Hz) than the rate wanted ({rate:g} Hz)")
        self.same = abs(self.step - 1) < 1e-9
        if not self.same:
            self.sum = array.array("d", itertools.accumulate(s.x, initial=0.0))
            self.clips = array.array("l", itertools.accumulate(s.clip, initial=0)) if s.clip else None

    def phases(self):
        return 1 if self.same else int(math.ceil(self.step))

    def get(self, phase=0):
        if self.same:
            return self.s.x, self.s.clip
        st, n, sm, cl = self.step, len(self.s.x), self.sum, self.clips
        count = int((n - phase) / st)
        edges = [int(phase + k * st) for k in range(count + 1)]
        out = array.array("d", ((sm[e] - sm[b]) / (e - b) for b, e in zip(edges, edges[1:])))
        clip = bytearray(1 if cl[e] != cl[b] else 0 for b, e in zip(edges, edges[1:])) if cl else None
        return out, clip


def highpass(x, hz, rate):
    a, px, y = math.exp(-2 * math.pi * hz / rate), x[0] if x else 0.0, 0.0
    out = array.array("d", bytes(8 * len(x)))
    for k, v in enumerate(x):
        y = a * (y + v - px)
        px = v
        out[k] = y
    return out


def dot(a, b):
    return math.fsum(map(operator.mul, a, b))


def best_lag(m, c, lo, hi, most):
    """the lag (cart later by it, in samples) with the highest correlation over m[lo:hi]"""
    best = (-2.0, 0)
    hi = min(hi, len(m), len(c) - most)
    lo = max(lo, most)
    if hi - lo < 100:
        raise SystemExit("samplecmp: too little to compare: shorten --skip or --window")
    mm = m[lo:hi]
    sxx = dot(mm, mm)
    for lag in range(-most, most + 1):
        cc = c[lo + lag:hi + lag]
        syy = dot(cc, cc)
        r = dot(mm, cc) / math.sqrt(sxx * syy + 1e-300)
        if r > best[0]:
            best = (r, lag)
    return best[1], best[0]


def dbfs(v):
    return f"{20 * math.log10(v):.1f} dBFS" if v > 1e-12 else "under -240 dBFS"


def level(s):
    peak = max((abs(v) for v in s.x), default=0.0)
    rms = math.sqrt(dot(s.x, s.x) / max(len(s.x), 1))
    clipped = sum(s.clip) if s.clip else 0
    t = f", {clipped} clipped ({100.0 * clipped / max(len(s.x), 1):.2f}%)" if s.clip is not None and clipped else ""
    return (f"{s.rate:g} Hz, {len(s.x) / s.rate:.1f} s, peak {dbfs(peak)}, rms {dbfs(rms)}{t}")


def corr_at(m, c, lo, hi, lag):
    mm, cc = m[lo:hi], c[lo + lag:hi + lag]
    return dot(mm, cc) / math.sqrt(dot(mm, mm) * dot(cc, cc) + 1e-300)


def rms_from(x, lo):
    return math.sqrt(dot(x[lo:], x[lo:]) / max(len(x) - lo, 1))


def sound_starts(m, rate, frm, silence):
    """where m's sound starts, in samples from frm: its first tenth of a
    second 20 dB over the silence line (frm if none is)"""
    block = max(1, int(rate / 10))
    loud = 10 ** ((silence + 20) / 20)
    for k in range(frm, len(m) - block + 1, block):
        if rms_from(m[k:k + block], 0) >= loud:
            return k
    return frm


def compare(ms, cs, at=None, hp=20.0, skip=1.0, window=None, max_lag=0.01, out=print, silence=-80.0):
    """(lag, correlation, gain, dB under, silent): silent is None, "both",
    "mame" or "cart" (the one of the two alone that is)"""
    rate = at or min(ms.rate, cs.rate)
    mb = Boxer(ms, rate)
    c = highpass(Boxer(cs, rate).get()[0], hp, rate)
    m0, mclip = mb.get(0)
    m = highpass(m0, hp, rate)
    # silent all through, after the high-pass and the skip?
    quiet = 10 ** (silence / 20)
    start = int(skip * rate)
    m_rms, c_rms = rms_from(m, start), rms_from(c, start)
    if m_rms < quiet or c_rms < quiet:
        out(f"MAME: {ms.name}, {level(ms)}")
        out(f"cart: {cs.name}, {level(cs)}")
        heard = f"RMS from {start / rate:.1f} s after a {hp:g} Hz high-pass: MAME's {dbfs(m_rms)}, the cart's {dbfs(c_rms)}"
        if m_rms < quiet and c_rms < quiet:
            out(f"both silent ({heard}, under {silence:g} dBFS): a match")
            return 0, 1.0, float("nan"), float("inf"), "both"
        alone = "mame" if m_rms < quiet else "cart"
        out(f"only {'MAME' if alone == 'mame' else 'the cart'} is silent ({heard}, the line {silence:g} dBFS): no match")
        return 0, 0.0, float("nan"), 0.0, alone
    most = max(1, int(round(max_lag * rate)))
    if window is None:
        w0 = sound_starts(m, rate, max(start, int(rate)), silence)
        w1 = min(w0 + int(10.0 * rate), len(m) - most, len(c) - most)
        if w0 > max(start, int(rate)):
            out(f"MAME's sound starts at {w0 / rate:.1f} s: the lag is looked for from there")
    else:
        w0 = int(window[0] * rate)
        w1 = w0 + int(window[1] * rate)
    lag, wr = best_lag(m, c, w0, w1, most)
    # then to a sample of MAME's: each phase of its averaging, the lags beside
    phase = 0
    lo_w, hi_w = max(w0, most + 1), min(w1, len(m) - 1, len(c) - most - 1)
    for p in range(1, mb.phases()):
        mp, cp = mb.get(p)
        mp = highpass(mp, hp, rate)
        for lg in (lag - 1, lag, lag + 1):
            if abs(lg) > most:
                continue
            r = corr_at(mp, c, lo_w, min(hi_w, len(mp)), lg)
            if r > wr:
                wr, lag, phase, m, mclip = r, lg, p, mp, cp
    lo, hi = max(int(skip * rate), most), min(len(m), len(c) - most)
    keep = [k for k in range(lo, hi) if not (mclip and mclip[k])]
    mm = array.array("d", (m[k] for k in keep))
    cc = array.array("d", (c[k + lag] for k in keep))
    sxx, syy, sxy = dot(mm, mm), dot(cc, cc), dot(mm, cc)
    corr = sxy / math.sqrt(sxx * syy + 1e-300)
    gain = sxy / (syy + 1e-300)
    res = math.fsum((a - gain * b) ** 2 for a, b in zip(mm, cc))
    under = 10 * math.log10(sxx / res) if res > 0 else float("inf")
    out(f"MAME: {ms.name}, {level(ms)}")
    out(f"cart: {cs.name}, {level(cs)}")
    late_s = lag / rate - phase / ms.rate
    out(f"compared at {rate:g} Hz from {lo / rate:.1f} s, after a {hp:g} Hz high-pass: the cart is "
        f"{abs(1000.0 * late_s):.3f} ms {'late' if late_s >= 0 else 'early'} ({lag} of its samples, less {phase} of MAME's; "
        f"correlation {wr:.4f} in the window)")
    out(f"correlation {corr:.4f}, gain {gain:.4g} (MAME / cart), the difference {under:.1f} dB under MAME")
    # each second on its own
    sec = int(rate)
    worst, at_s, low = 2.0, 0, 0
    for s0 in range(lo, hi - sec + 1, sec):
        idx = [k for k in range(s0, s0 + sec) if not (mclip and mclip[k])]
        a = array.array("d", (m[k] for k in idx))
        b = array.array("d", (c[k + lag] for k in idx))
        saa, sbb = dot(a, a), dot(b, b)
        if saa < 1e-8 * max(len(a), 1):     # MAME silent (under -80 dBFS) for the second
            continue
        r = dot(a, b) / math.sqrt(saa * sbb + 1e-300)
        if r < worst:
            worst, at_s = r, s0 / rate
        if r < 0.95:
            low += 1
    if worst <= 1:
        out(f"per second: worst correlation {worst:.4f} at {at_s:.0f} s, {low} seconds under 0.95")
    return lag, corr, gain, under, None


def verdict(corr, silent, min_corr, out=print):
    """the exit status: 1 when only one is silent, or under --min-corr"""
    if silent in ("mame", "cart"):
        return 1
    if min_corr is not None and corr < min_corr:
        out(f"samplecmp: correlation {corr:.4f} is under {min_corr}")
        return 1
    return 0


# ---- the self-test: made-up signals, written as each kind of file ------------------------------
def self_test():
    rnd = 12345

    def noise():
        nonlocal rnd
        rnd = (rnd * 1103515245 + 12345) & 0x7FFFFFFF
        return rnd / 0x7FFFFFFF - 0.5

    fails = []

    def check(ok, what):
        if not ok:
            fails.append(what)

    hz, secs = 48000, 12
    # "MAME": two tones, a sweep, some noise and a resting level, clipped near the end
    ref = []
    for k in range(hz * secs):
        t = k / hz
        v = 0.25 * math.sin(2 * math.pi * 440 * t) + 0.15 * math.sin(2 * math.pi * (200 + 30 * t) * t) + 0.02 * noise() + 0.1
        if 11.0 < t < 11.01:
            v *= 6
        ref.append(max(-1.0, min(32767 / 32768, v)))
    # "the cart": that, a sample each cart sample's time, 3 samples late, 0.7 times as loud, a different resting level
    step = hz / CART_HZ
    cart, j, edge = [], 0, step
    while edge <= len(ref):
        e = int(edge)
        cart.append(math.fsum(ref[j:e]) / (e - j))
        j, edge = e, edge + step
    late = 3
    cart = [0.0] * late + cart[:-late]
    with tempfile.TemporaryDirectory() as d:
        wav = os.path.join(d, "mame.wav")
        pcm = array.array("h", (max(-32768, min(32767, int(round(v * 32768)))) for v in ref))
        if sys.byteorder != "little":
            pcm.byteswap()
        with open(wav, "wb") as f:
            f.write(b"RIFF" + struct.pack("<I", 36 + 2 * len(pcm)) + b"WAVE")
            f.write(b"fmt " + struct.pack("<IHHIIHH", 16, 1, 1, hz, 2 * hz, 2, 16))
            f.write(b"data" + struct.pack("<I", 2 * len(pcm)) + pcm.tobytes())
        s16 = os.path.join(d, "cart.s16")
        a = array.array("h", (int(round((0.7 * v - 0.05) * 32767)) for v in cart))
        if sys.byteorder != "little":
            a.byteswap()
        with open(s16, "wb") as f:
            f.write(a.tobytes())
        f32 = os.path.join(d, "model.f32")
        b = array.array("f", [0.0] * 16 + [2.0 * v for v in ref[:-16]])     # 2 samples late at 6 kHz
        if sys.byteorder != "little":
            b.byteswap()
        with open(f32, "wb") as f:
            f.write(b.tobytes())
        quiet = lambda *_: None
        lag, corr, gain, under, _ = compare(read(wav), read(s16), out=quiet)
        check(lag == late, f"the cart's lag: {lag}, not {late}")
        check(corr > 0.999, f"the cart's correlation {corr:.5f}")
        check(abs(gain - 1 / 0.7) < 0.01, f"the cart's gain {gain:.4f}, not {1 / 0.7:.4f}")
        check(under > 40, f"the cart's difference only {under:.1f} dB under")
        lag, corr, gain, under, _ = compare(read(wav), read(f32 + "@48000"), at=6000, max_lag=0.002, out=quiet)
        check(lag == 2 and corr > 0.999 and abs(gain - 0.5) < 0.01, f"the model at 48 kHz: lag {lag}, corr {corr:.4f}, gain {gain:.4f}")
        # something else entirely: no correlation to speak of
        other = os.path.join(d, "other.s16")
        o = array.array("h", (int(8000 * noise()) for _ in range(len(cart))))
        if sys.byteorder != "little":
            o.byteswap()
        with open(other, "wb") as f:
            f.write(o.tobytes())
        _, corr, _, _, silent = compare(read(wav), read(other), out=quiet)
        check(abs(corr) < 0.2 and silent is None, f"unrelated sound's correlation {corr:.3f}")
        check(verdict(corr, silent, 0.9, out=quiet) == 1 and verdict(0.999, None, 0.9, out=quiet) == 0, "the verdict on a correlation")
        # silent runs: nothing but a resting level and a hiss under -80 dBFS
        def raw(name, values):
            path = os.path.join(d, name)
            r = array.array("h", (int(round(v)) for v in values))
            if sys.byteorder != "little":
                r.byteswap()
            with open(path, "wb") as f:
                f.write(r.tobytes())
            return path
        n = len(cart)
        hush = raw("hush.s16", (-1200 + (noise() > 0.49) for _ in range(n)))           # MAME: still, then a click a while
        hush2 = raw("hush2.s16", (300 + 2 * (noise() > 0.45) for _ in range(n)))       # the cart: another resting level
        tone = raw("tone.s16", (6000 * math.sin(2 * math.pi * 300 * k / CART_HZ) for k in range(n)))
        lag, corr, _, _, silent = compare(read(hush), read(hush2), out=quiet)
        check(silent == "both" and corr == 1.0 and verdict(corr, silent, 0.99, out=quiet) == 0,
              f"two silent runs: {silent}, correlation {corr}")
        _, corr, _, _, silent = compare(read(tone), read(hush2), out=quiet)
        check(silent == "cart" and verdict(corr, silent, None, out=quiet) == 1, f"the cart alone silent: {silent}")
        _, corr, _, _, silent = compare(read(hush), read(tone), out=quiet)
        check(silent == "mame" and verdict(corr, silent, None, out=quiet) == 1, f"MAME alone silent: {silent}")
        zeros = raw("zeros.s16", (0 for _ in range(n)))                               # (nothing at all)
        _, corr, _, _, silent = compare(read(zeros), read(hush), out=quiet)
        check(silent == "both", f"all zeros and a resting level: {silent}")
        # the line is --silence: the clicks (about -110 and -97 dBFS) count at -130
        _, _, _, _, silent = compare(read(hush), read(hush2), out=quiet, silence=-130)
        check(silent is None, f"silent at -130 dBFS: {silent}")
        # a game that starts silent: 13 s of nothing, then a tone with a hiss,
        # the cart's 2 samples late (the fixed 1-11 s window had no sound in it)
        late_tone = [0.0] * int(13 * CART_HZ) + [6000 * math.sin(2 * math.pi * 300 * k / CART_HZ) + 3000 * noise()
                                                  for k in range(int(6 * CART_HZ))]
        lm = raw("late-mame.s16", late_tone)
        lc = raw("late-cart.s16", [0.0, 0.0] + late_tone[:-2])
        lag, corr, _, _, silent = compare(read(lm), read(lc), out=quiet)
        check(silent is None and lag == 2 and corr > 0.99, f"a game that starts silent: lag {lag}, correlation {corr:.4f}")
        # the clipped samples are left out
        ms = read(wav)
        check(ms.clip is not None and sum(ms.clip) > 0, "no clipped samples found in the WAV")
    if fails:
        for f in fails:
            print("samplecmp self-test: FAIL:", f)
        return 1
    print("samplecmp self-test: all passed")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mame", nargs="?", help="MAME's sound: .wav, .s16[@RATE] or .f32@RATE")
    ap.add_argument("cart", nargs="?", help="the cart's (or a model's) sound, the same kinds")
    ap.add_argument("--at", type=float, help="compare at this rate (default: the slower file's)")
    ap.add_argument("--hp", type=float, default=20.0, help="the high-pass's pole, Hz (default 20)")
    ap.add_argument("--skip", type=float, default=1.0, help="seconds left out at the start (default 1)")
    ap.add_argument("--window", type=float, nargs=2, metavar=("FROM", "SECONDS"),
                    help="where to look for the lag (default: 10 s from where MAME's sound starts, after --skip)")
    ap.add_argument("--max-lag", type=float, default=0.01, help="the most lag to look for, seconds (default 0.01)")
    ap.add_argument("--min-corr", type=float, help="exit 1 if the correlation is under this")
    ap.add_argument("--silence", type=float, default=-80.0, metavar="DBFS",
                    help="a run under this RMS after the high-pass is silent (default -80)")
    ap.add_argument("--self-test", action="store_true", help="check this tool on made-up sound, and exit")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if not a.mame or not a.cart:
        ap.error("MAME's file and the cart's")
    _, corr, _, _, silent = compare(read(a.mame), read(a.cart), a.at, a.hp, a.skip, tuple(a.window) if a.window else None, a.max_lag,
                                    silence=a.silence)
    return verdict(corr, silent, a.min_corr)


if __name__ == "__main__":
    sys.exit(main())
