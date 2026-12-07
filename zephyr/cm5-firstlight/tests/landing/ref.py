#!/usr/bin/env python3
"""Grade src/landing.c against aeronode's own landing.py (Landing, Mean20) and gps_gate.usable_fix.

  ref.py <refdir> <test binary> <seed> <n_flights>      exit 0 = everything agrees

<refdir>/scripts/vault2/landing.py and <refdir>/scripts/gps_gate.py at the pinned commit (run.sh fetches them).

Generated flights, each a fresh Landing on both sides, fed the same gps_raw rows (the values exactly as vault_mav
hands them on: round(vel / 100 * 1.94384, 2) kt, round(alt_mm / 1000, 2) m, round(h_acc_mm / 1000, 2) m or None)
and the same 20 ms mean |a| peaks. Shapes: parked / taxi, takeoff, climbs that do and do not pass 100 m, fly-bys
low and fast with hard bumps, landings with and without an impact over the threshold, landings at a higher field
(the disarm), a stop and a new takeoff, power-up in flight, a clock that starts at exactly 0.0, unusable fixes
(2D, < 6 satellites, h_acc > 10 m), no speed (vel 65535), GPS gaps. Every event (the compact JSON box.event writes)
must match byte for byte; the fire as the dict Landing._fire returns.
Then Mean20.peak on random blocks (holes in the sample index, odd rates), and repr(round(x, n)).
"""
from __future__ import annotations

import json
import math
import os
import random
import subprocess
import sys

REF, BIN, SEED, NF = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
sys.path[:0] = [os.path.join(REF, "scripts", "vault2"), os.path.join(REF, "scripts")]
import landing as L  # noqa: E402
import numpy as np  # noqa: E402

rng = random.Random(SEED)
fails = 0


def gps_row(t, h_msl, v_ms, bad=None):
    fix, sats, hacc_mm, vel = 3, rng.randint(6, 20), rng.choice([0, rng.randint(500, 9900)]), int(round(v_ms * 100))
    vel = max(0, min(65534, vel))
    r = rng.random()
    if bad or r < 0.03:
        k = bad or rng.choice(["2d", "sats", "hacc", "novel", "nofix"])
        if k == "2d":
            fix = 2
        elif k == "sats":
            sats = rng.randint(0, 5)
        elif k == "hacc":
            hacc_mm = rng.randint(10001, 60000)
        elif k == "novel":
            vel = 65535
        else:
            fix = rng.choice([0, 1])
    if rng.random() < 0.01:
        fix = rng.choice([4, 5, 6])
    alt_mm = int(round(h_msl * 1000))
    d = {"fix_type": fix, "satellites": sats,
         "alt_msl_m": round(alt_mm / 1000.0, 2) if fix >= 3 else None,
         "gps_groundspeed_kt": round(vel / 100.0 * 1.94384, 2) if vel != 65535 else None,
         "h_acc_m": round(hacc_mm / 1000.0, 2) if hacc_mm != 0 else None}
    return ("G", t, d)


def flight():
    """[("G", t, dict) | ("I", t, peak)] for one flight."""
    out = []
    field = rng.choice([rng.uniform(-50, 3000), 0.0, 100.0])
    t = rng.choice([0.0, 0.0, rng.uniform(0, 1e5)])
    h, v = 0.0, 0.0
    gps_dt = rng.choice([0.2, 0.2, 0.2, 0.1, 1.0])

    def run(dur, h1, v1, bump=(0.9, 1.3), bump_p=0.05, bad=None):
        nonlocal t, h, v
        h0, v0, n = h, v, max(1, int(dur / gps_dt))
        for i in range(n):
            t += gps_dt * rng.uniform(0.8, 1.2) if rng.random() > 0.005 else rng.uniform(2, 12)   # a GPS gap
            f = (i + 1) / n
            h, v = h0 + (h1 - h0) * f, max(0.0, v0 + (v1 - v0) * f)
            out.append(gps_row(t, field + h + rng.gauss(0, 0.4), v + rng.gauss(0, 0.2), bad))
            for _ in range(rng.randint(0, 3)):
                ti = t + rng.uniform(0, gps_dt)
                pk = rng.uniform(*bump) if rng.random() > bump_p else rng.uniform(1.5, 4.5)
                out.append(("I", ti, round(pk, rng.choice([3, 6, 12]))))
        out.sort(key=lambda e: e[1])

    shape = rng.choice(["normal", "normal", "normal", "flyby", "low", "higher_field", "two", "inflight", "noimpact",
                        "bad_fixes"])
    if shape == "inflight":
        h, v = rng.uniform(150, 900), rng.uniform(40, 70)
        run(rng.uniform(5, 60), h, v)
    else:
        run(rng.uniform(0, 420), 0, rng.choice([0, 0, 1.5, 5]))             # parked / taxi
        run(rng.uniform(5, 25), 0, rng.uniform(25, 45))                      # takeoff roll
    top = rng.uniform(40, 95) if shape == "low" else rng.uniform(110, 1500)
    run(rng.uniform(20, 200), top, rng.uniform(35, 70))                      # climb
    run(rng.uniform(0, 200), top, rng.uniform(35, 70), bad="sats" if shape == "bad_fixes" else None)
    if shape == "flyby":
        run(rng.uniform(20, 60), rng.uniform(2, 14), rng.uniform(35, 60), bump_p=0.3)   # low and fast, bumps
        run(rng.uniform(20, 60), rng.uniform(150, 400), rng.uniform(40, 60))
    ground = rng.uniform(20, 300) if shape == "higher_field" else 0.0
    run(rng.uniform(30, 200), ground + rng.uniform(2, 10), rng.uniform(28, 40))         # approach
    impact = (0.9, 1.4) if shape == "noimpact" else (1.0, 3.5)
    run(rng.uniform(2, 8), ground, rng.uniform(15, 25), bump=impact, bump_p=0 if shape == "noimpact" else 0.4)
    run(rng.uniform(5, 40), ground, rng.choice([0.0, 2.0, 6.0]), bump=(0.95, 1.1), bump_p=0)   # rollout
    run(rng.uniform(0, 120), ground, 0.0, bump=(0.98, 1.02), bump_p=0)                   # stopped
    if shape == "two":
        run(rng.uniform(5, 25), ground, rng.uniform(25, 45))
        run(rng.uniform(20, 100), rng.uniform(110, 600), 50)
        run(rng.uniform(30, 100), ground + 3, 30)
        run(rng.uniform(5, 40), ground, 0.0, bump=(1.0, 3.0), bump_p=0.3)
    return out


def typed(pairs):
    """(key, value, type): 0.0 == -0.0 stays equal, 2 != 2.0 does not."""
    return [(k, v, type(v).__name__) for k, v in pairs]


def hx(x):
    return "-" if x is None else float(x).hex()


def py_flight(ev, g):
    land = L.Landing(g)
    res = []
    for kind, t, x in ev:
        events, trig = land.on_gps(x, t) if kind == "G" else land.on_impact(x, t)
        for e in events:   # box.event(**e): the JSON it writes, read back as (key, value) pairs in order
            s = json.dumps({"kind": e["kind"], **{k: v for k, v in e.items() if k != "kind"}}, separators=(",", ":"),
                           default=str)
            res.append(("E", t, typed(json.loads(s, object_pairs_hook=list))))
        if trig:
            res.append(("F", t, typed(json.loads(json.dumps(trig), object_pairs_hook=list))))
    return res


def same(what, a, b, show=4):
    global fails
    if a == b:
        print(f"  {what}: {len(a)} agree")
        return
    fails += 1
    print(f"  {what}: DIFFER (python {len(a)}, C {len(b)})")
    k = 0
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            print(f"    [{i}] python {x}\n    [{i}] C      {y}")
            k += 1
            if k >= show:
                break


def main() -> int:
    global fails
    lines, py = [], []
    kinds = {}
    for _ in range(NF):
        g = rng.choice([2.0, 2.0, 2.0, 2.5, 1.8, 2.1, 3.0])
        ev = flight()
        lines.append(f"C {g.hex()}")
        for kind, t, x in ev:
            if kind == "G":
                lines.append(f"G {t.hex()} {x['fix_type']} {x['satellites']} {hx(x['alt_msl_m'])} "
                             f"{hx(x['gps_groundspeed_kt'])} {hx(x['h_acc_m'])}")
            else:
                lines.append(f"I {t.hex()} {x.hex()}")
        r = py_flight(ev, g)
        for e in r:
            k = {a: b for a, b, _ in e[2]}["reason" if e[0] == "F" else "kind"]
            kinds[k] = kinds.get(k, 0) + 1
        py += r
    out = subprocess.run([BIN], input="\n".join(lines).encode() + b"\n", capture_output=True, check=True).stdout.decode()
    c = []
    for line in out.splitlines():
        p = line.split(" ", 2)
        if p[0] in ("E", "F"):
            # values, in key order: 0.0 == -0.0 here on purpose. A median over equal 0.0 / -0.0 altitudes may pick
            # either (numpy's partition and qsort order equal keys differently); the formatting itself is checked
            # byte for byte below (repr of round(x, n), signed zeros included).
            c.append((p[0], float.fromhex(p[1]), typed(json.loads(p[2], object_pairs_hook=list))))
    print(f"landing seed {SEED}: {NF} flights, {len(lines)} inputs; python: " +
          ", ".join(f"{k} {v}" for k, v in sorted(kinds.items())))
    same("events + fires", py, c)

    # Mean20
    pm, cm, ml = [], [], ["M0"]
    m20 = L.Mean20()
    idx = rng.randrange(1 << 20)
    fs, lsb = rng.choice([1000.0, 1600.0, 400.0, 1125.0, 8000.0, 100.0, 25.0, 1066.6]), rng.choice([2048.0, 4096.0, 16384.0])
    for b in range(4000):
        if rng.random() < 0.01:
            m20, ml = L.Mean20(), ml + ["M0"]
            fs, lsb = rng.choice([1000.0, 1600.0, 400.0, 1125.0, 8000.0, 100.0, 25.0, 1066.6]), rng.choice([2048.0, 16384.0])
        n = rng.choice([1, 2, 5, 8, 16, 32, 64, 100])
        if rng.random() < 0.05:
            idx += rng.randint(1, 50)        # a hole: the mean restarts
        acc = [[rng.randint(-32768, 32767) if rng.random() < 0.02 else int(rng.gauss(0, lsb * 0.3)) + (int(lsb) if a == 2 else 0)
                for a in range(3)] for _ in range(n)]
        acc = [[max(-32768, min(32767, v)) for v in s] for s in acc]
        p = m20.peak(acc, lsb, idx, fs)
        pm.append(p)
        ml.append(f"M {idx} {fs.hex()} {lsb.hex()} {n} " + " ".join(str(v) for s in acc for v in s))
        idx += n
    out = subprocess.run([BIN], input="\n".join(ml).encode() + b"\n", capture_output=True, check=True).stdout.decode()
    cm = [None if line[2:] == "-" else float.fromhex(line[2:]) for line in out.splitlines() if line.startswith("P ")]
    worst, mismatch = 0.0, 0
    for a, b in zip(pm, cm):
        if (a is None) != (b is None):
            mismatch += 1
        elif a is not None:
            worst = max(worst, abs(a - b) / max(1.0, abs(a)))
    ok = len(pm) == len(cm) and mismatch == 0 and worst < 1e-12
    print(f"  Mean20.peak: {sum(p is not None for p in pm)}/{len(pm)} blocks with a peak, presence mismatches "
          f"{mismatch}, worst relative difference {worst:.1e} (numpy's convolve sums in its own order) "
          f"{'agree' if ok else 'DIFFER'}")
    if not ok:
        fails += 1

    # repr(round(x, n))
    xs = [(rng.choice([rng.uniform(-3000, 3000), rng.randint(-10**6, 10**6) / 64, rng.uniform(-1e6, 1e6), -0.0, 0.0,
                       -0.04, 0.05, 100.0, 1e12 + 0.25]), rng.choice([1, 1, 2])) for _ in range(5000)]
    out = subprocess.run([BIN], input="".join(f"R {x.hex()} {n}\n" for x, n in xs).encode(), capture_output=True,
                         check=True).stdout.decode()
    got = [line[2:] for line in out.splitlines() if line.startswith("r ")]
    want = [json.dumps(round(x, n)) for x, n in xs]
    bad = [(x, n, w, g) for (x, n), w, g in zip(xs, want, got) if w != g]
    print(f"  repr(round(x, n)) as json.dumps writes it: {len(xs) - len(bad)}/{len(xs)} agree")
    for b in bad[:3]:
        print(f"    {b}")
    if bad:
        fails += 1
    print("PASS" if not fails else f"FAIL ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
