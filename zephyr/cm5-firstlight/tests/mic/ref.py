"""ref.py — tests/mic/test.c's output against BB2's own audio path (aeronode at the pinned commit):

  decimation  aerovault_service.Decimator (scipy lfilter + every 3rd), np.round, clip to int16, fed in uneven reads
              exactly as vault2_service.audio_feed does (its own read sizes, not the C's): every 16 kHz sample equal;
              the unrounded outputs within 1e-9 (np.convolve's summation order is not ours);
  blocks      audio_feed's 1024-sample blocks and its partial last one, AHDR "<BBHIH" field for field;
  FLAC        every C block decoded by vault2.decode_audio (libsndfile) == the reference block, sample for sample;
              its size against libsndfile's own encoding of the same block (vault2.encode_audio), reported and bounded;
  edge blocks n from 1 to 4096: silence, extremes, full-range noise (VERBATIM / RICE2 paths), tones.

  python3 ref.py <ref dir> <test binary> <seed> <work dir>
"""
import json
import subprocess
import sys

import numpy as np


def subframe(flac: bytes) -> str:
    """our one-frame stream -> its subframe kind: constant, verbatim, fixedN/rice or fixedN/rice2"""
    f = flac[42:]                                   # "fLaC" + metadata block header + STREAMINFO
    extra = {6: 1, 7: 2}.get(f[2] >> 4, 0)          # block size stored after the frame number
    s = 5 + extra + 1                               # sync(2) codes(2) frame number(1) [block size] crc8(1)
    t = (f[s] >> 1) & 0x3F
    if t == 0:
        return "constant"
    if t == 1:
        return "verbatim"
    order = t - 8
    return f"fixed{order}/" + ("rice2" if f[s + 1 + 2 * order] >> 6 == 1 else "rice")


def main():
    ref, binary, seed, work = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
    sys.path[:0] = [f"{ref}/scripts", f"{ref}/scripts/vault2"]
    import aerovault_service as S1
    import vault2 as V
    rng = np.random.default_rng(seed)
    bad = 0

    def fail(what, got, want):
        nonlocal bad
        bad += 1
        if bad <= 10:
            print(f"  seed {seed}: {what}: C {got!r} != reference {want!r}")

    # ── a capture: 4-ch or 2-ch S32, the mic left-justified 24-bit (low byte 0), through segments that exercise it
    nch = int(rng.choice([2, 4]))
    keep = [0] if nch == 2 else [0, 1]
    fs = 48000
    segs = []
    for _ in range(int(rng.integers(8, 14))):
        n = int(rng.integers(fs // 10, fs * 2))
        t = np.arange(n) / fs
        kind = int(rng.integers(0, 7))
        if kind == 0:
            x = np.zeros(n)                                            # silence: CONSTANT subframes
        elif kind == 1:
            x = rng.normal(0, 10 ** rng.uniform(-4, -0.5), n)          # room noise .. loud
        elif kind == 2:
            f0, f1 = rng.uniform(50, 20000, 2)
            x = 0.7 * np.sin(2 * np.pi * (f0 + (f1 - f0) * t / t[-1] / 2) * t)
        elif kind == 3:
            x = np.sign(np.sin(2 * np.pi * rng.uniform(50, 3000) * t))  # full-scale square: the FIR overshoots, clip
        elif kind == 4:
            x = np.full(n, rng.uniform(-1, 1))                          # DC
        elif kind == 5:
            x = np.zeros(n)
            x[rng.integers(0, n, 20)] = rng.choice([-1.0, 1.0], 20)     # clicks
        else:
            x = rng.uniform(-1, 1, n)                                   # anything
        segs.append(x)
    sig = np.concatenate(segs)
    s24 = np.clip(np.round(sig * 8388608), -8388608, 8388607).astype(np.int64)
    cap = np.zeros((len(sig), nch), np.int32)
    for c in range(nch):
        cap[:, c] = (np.roll(s24, 37 * c) << 8).astype(np.int32)
    if rng.random() < 0.5:                                              # and sometimes junk in the low byte
        cap[:, 0] |= rng.integers(0, 256, len(sig)).astype(np.int32)
    cap.tofile(f"{work}/in.s32")

    out = subprocess.run([binary, "stream", f"{work}/in.s32", str(nch), ",".join(map(str, keep)), f"{work}/y.f64"],
                         capture_output=True, text=True, check=True).stdout
    got = [json.loads(ln) for ln in out.splitlines()]

    # ── the reference: audio_feed's loop body
    dec = {c: S1.Decimator() for c in keep}
    buf = {c: np.zeros(0, np.int16) for c in keep}
    first = {c: 0 for c in keep}
    want, yref = [], []
    at = 0
    while at < len(cap):
        m = int(rng.integers(1, 9000))
        x = cap[at:at + m]
        at += m
        for c in keep:
            y = dec[c]((x[:, c] >> 16).astype(np.float64))
            if c == keep[0]:
                yref.append(y)
            buf[c] = np.concatenate([buf[c], np.clip(np.round(y), -32768, 32767).astype(np.int16)])
            while len(buf[c]) >= 1024:
                want.append((c, first[c], buf[c][:1024]))
                buf[c], first[c] = buf[c][1024:], first[c] + 1024
    for c in keep:
        if len(buf[c]):
            want.append((c, first[c], buf[c]))
    want.sort(key=lambda w: (w[1], w[0]))
    got.sort(key=lambda g: (g["first"], g["ch"]))

    yref = np.concatenate(yref)
    yc = np.fromfile(f"{work}/y.f64", np.float64)
    if len(yc) != len(yref):
        fail("16 kHz outputs", len(yc), len(yref))
    else:
        dy = float(np.max(np.abs(yc - yref)))
        ri = np.clip(np.round(yc), -32768, 32767) != np.clip(np.round(yref), -32768, 32767)
        if dy > 1e-9 or ri.any():
            fail("unrounded outputs", f"max diff {dy:g}, {int(ri.sum())} round differently", "<= 1e-9, none")

    if len(got) != len(want):
        fail("blocks", len(got), len(want))
    ours = theirs = 0
    kinds = {}
    clipped = 0
    for g, (c, j, blk) in zip(got, want):
        p = bytes.fromhex(g["payload"])
        h = V.AHDR.unpack(p[:V.AHDR.size])
        if h != (c, V.CODECS["flac"], 1600, j & 0xFFFFFFFF, len(blk)) or (g["ch"], g["first"]) != (c, j):
            fail("AHDR", h, (c, 3, 1600, j, len(blk)))
            continue
        y = V.decode_audio(p[V.AHDR.size:], "flac", len(blk))
        if len(y) != len(blk) or not np.array_equal(y, blk):
            fail(f"block ch {c} first {j}: decoded samples", y[:8].tolist(), blk[:8].tolist())
        ours += len(p) - V.AHDR.size
        kinds[subframe(p[V.AHDR.size:])] = kinds.get(subframe(p[V.AHDR.size:]), 0) + 1
        theirs += len(V.encode_audio(blk, "flac")[0])
        clipped += int(np.sum((blk == 32767) | (blk == -32768)))

    # ── edge blocks
    lens, parts = [], []
    for n in (1, 2, 3, 15, 16, 17, 255, 256, 257, 1000, 1023, 1024, 1025, 2048, 4096):
        for kind in range(9):
            if kind == 0:
                x = np.full(n, int(rng.integers(-32768, 32768)))
            elif kind == 1:
                x = np.where(np.arange(n) % 2, 32767, -32768)
            elif kind == 2:
                x = rng.integers(-32768, 32768, n)
            elif kind == 3:
                x = np.round(20000 * np.sin(np.arange(n) * rng.uniform(0.001, 3))) + rng.integers(-3, 4, n)
            elif kind == 4:
                x = rng.integers(-40, 41, n)
            elif kind == 5:                                            # smooth and large: FIXED order 4 wins
                x = np.round(30000 * np.sin(np.arange(n) * rng.uniform(0.05, 0.3)))
            elif kind == 8:                                            # one loud partition in a quiet block: RICE2
                x = rng.integers(-30, 31, n)
                x[: max(1, n // 8)] = rng.integers(-32768, 32768, max(1, n // 8))
            else:                                                      # tone + noise: the middle orders win
                a, w, s = 10 ** rng.uniform(2, 4.4), rng.uniform(0.2, 1.5), 10 ** rng.uniform(0, 2.5)
                x = np.clip(np.round(a * np.sin(np.arange(n) * w) + rng.normal(0, s, n)), -32768, 32767)
            lens.append(n)
            parts.append(np.asarray(x, np.int16))
    np.concatenate(parts).astype("<i2").tofile(f"{work}/edge.s16")
    out = subprocess.run([binary, "flac", f"{work}/edge.s16", ",".join(map(str, lens))],
                         capture_output=True, text=True, check=True).stdout.splitlines()
    for n, x, hx in zip(lens, parts, out):
        try:
            y = V.decode_audio(bytes.fromhex(hx), "flac", n)
        except Exception as e:  # noqa: BLE001 - libsndfile's refusal is the finding
            y = np.array([], np.int16)
            fail(f"edge n={n}", f"undecodable ({e})", "decodable")
            continue
        kinds[subframe(bytes.fromhex(hx))] = kinds.get(subframe(bytes.fromhex(hx)), 0) + 1
        if not np.array_equal(y, x):
            fail(f"edge n={n} decoded", y[:6].tolist(), x[:6].tolist())
    if len(out) != len(lens):
        fail("edge blocks", len(out), len(lens))

    # every encoder path, exercised (an encoder chooses by cost, so a broken path can simply stop being chosen)
    seen = {k.split("/")[0] for k in kinds} | {k.split("/")[1] for k in kinds if "/" in k}
    for need in ("constant", "verbatim", "fixed1", "fixed2", "fixed3", "fixed4", "rice", "rice2"):
        if need not in seen:
            fail("encoder paths exercised", sorted(kinds), f"includes {need}")
    ratio = ours / max(theirs, 1)
    if ratio > 1.15:
        fail("FLAC size vs libsndfile", f"{ratio:.3f}x", "<= 1.15x")
    print(f"seed {seed}: {bad} mismatches; {len(sig) / fs:.1f} s of {nch}-ch capture, kept {keep}; {len(got)} blocks "
          f"({clipped} clipped samples); FLAC {ours} B vs libsndfile {theirs} B ({ratio:.3f}x); "
          f"{len(lens)} edge blocks; subframes {dict(sorted(kinds.items()))}; |y - y_ref| max {float(np.max(np.abs(yc - yref))) if len(yc) == len(yref) else -1:.3g}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
