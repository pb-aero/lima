#!/usr/bin/env python3
"""Read-only RF/interference check of a u-blox receiver (written for BB1's DAN-F10N).

usage: ubx_rf.py [/dev/ttyAMA0] [baud] [secs] [--csv spectrum.csv]

Sends ONLY poll requests (empty-payload reads): UBX-MON-RF, UBX-MON-SPAN, UBX-NAV-SAT, UBX-NAV-PVT.
Changes no configuration. NEVER prints position: from NAV-PVT it reads fixType, numSV and hAcc only.

What it reports:
  MON-RF   per RF block: jammingState (0 unknown, 1 ok, 2 warning, 3 critical), antStatus, noisePerMS,
           agcCnt (0-8191, shown as %; a LOW value means the front end turned its gain DOWN for strong
           in-band power), jamInd (0-255, narrowband CW indicator).
  MON-SPAN per RF block: the receiver's own spectrum (256 bins, 0.25 dB units), its centre, span,
           resolution and PGA gain; the floor (median) and every bin standing >= --peak-db above it.
           --csv writes freq_mhz,block,db for every bin.
  NAV-SAT  tracked satellites and their C/N0 by constellation.
One reader per tty: stop whatever holds the port first (see gnss_peek_run.sh on BB1).
"""
import statistics as st
import struct
import sys
import time

import serial

args = [a for a in sys.argv[1:] if not a.startswith("--")]
port = args[0] if len(args) > 0 else "/dev/ttyAMA0"
baud = int(args[1]) if len(args) > 1 else 230400
secs = float(args[2]) if len(args) > 2 else 12
csv_path = sys.argv[sys.argv.index("--csv") + 1] if "--csv" in sys.argv else None
peak_db = float(sys.argv[sys.argv.index("--peak-db") + 1]) if "--peak-db" in sys.argv else 6.0

GNSS = {0: "GPS", 1: "SBAS", 2: "GAL", 3: "BDS", 5: "QZSS", 6: "GLO", 7: "NavIC"}
JAM = {0: "unknown", 1: "ok", 2: "WARNING", 3: "CRITICAL"}
ANT = {0: "init", 1: "dontknow", 2: "ok", 3: "short", 4: "open"}


def frame(cls, mid, payload=b""):
    body = bytes([cls, mid]) + struct.pack("<H", len(payload)) + payload
    a = b = 0
    for c in body:
        a = (a + c) & 0xFF
        b = (b + a) & 0xFF
    return b"\xb5\x62" + body + bytes([a, b])


POLLS = [frame(0x0A, 0x38), frame(0x0A, 0x31), frame(0x01, 0x35), frame(0x01, 0x07), frame(0x01, 0x43)]
rf_rows, span_rows, sat_last, pvt_last, seen = [], [], None, None, {}
sig_last = None
# UBX-NAV-SIG sigIds on the L5/E5a/B2a band (u-blox interface description); everything else tracked here is L1/E1/B1.
L5_SIG = {0: {6, 7}, 2: {3, 4}, 3: {7, 8}, 5: {8, 9}, 7: {0}}


def handle(cls, mid, p):
    global sat_last, pvt_last
    if (cls, mid) == (0x0A, 0x38) and len(p) >= 4:
        for k in range(p[1]):
            o = 4 + 24 * k
            if o + 24 > len(p):
                break
            noise, agc = struct.unpack_from("<HH", p, o + 12)
            rf_rows.append((p[o], p[o + 1] & 3, p[o + 2], noise, agc, p[o + 16]))
    elif (cls, mid) == (0x0A, 0x31) and len(p) >= 4:
        for k in range(p[1]):
            o = 4 + 272 * k
            if o + 272 > len(p):
                break
            spec = [v * 0.25 for v in p[o:o + 256]]
            span, res, centre = struct.unpack_from("<III", p, o + 256)
            span_rows.append((k, spec, span, res, centre, p[o + 268]))
    elif (cls, mid) == (0x01, 0x35) and len(p) >= 8:
        per = {}
        for k in range(p[5]):
            o = 8 + 12 * k
            if o + 12 > len(p):
                break
            fl = struct.unpack_from("<I", p, o + 8)[0]
            per.setdefault(GNSS.get(p[o], p[o]), []).append((p[o + 2], bool(fl & 0x08)))
        sat_last = per
    elif (cls, mid) == (0x01, 0x43) and len(p) >= 8:
        global sig_last
        sigs = []
        for k in range(p[1]):
            o = 8 + 16 * k
            if o + 16 > len(p):
                break
            gid, sid, cno, q = p[o], p[o + 2], p[o + 6], p[o + 7]
            band = "L5" if sid in L5_SIG.get(gid, set()) else "L1"
            sigs.append((GNSS.get(gid, gid), p[o + 1], band, cno, q))
        sig_last = sigs
    elif (cls, mid) == (0x01, 0x07) and len(p) >= 92:
        pvt_last = (p[20], p[23], struct.unpack_from("<I", p, 40)[0] / 1000)   # fixType, numSV, hAcc m


buf, t0, next_poll = b"", time.time(), 0.0
with serial.Serial(port, baud, timeout=0.1) as s:
    while time.time() - t0 < secs:
        if time.time() >= next_poll:
            for f in POLLS:
                s.write(f)
                time.sleep(0.05)
            next_poll = time.time() + 2.0
        buf += s.read(8192)
        while True:
            i = buf.find(b"\xb5\x62")
            if i < 0 or len(buf) < i + 6:
                break
            cls, mid, ln = buf[i + 2], buf[i + 3], struct.unpack_from("<H", buf, i + 4)[0]
            if len(buf) < i + 8 + ln:
                break
            a = b = 0
            for c in buf[i + 2:i + 6 + ln]:
                a = (a + c) & 0xFF
                b = (b + a) & 0xFF
            ok = buf[i + 6 + ln] == a and buf[i + 7 + ln] == b
            p = buf[i + 6:i + 6 + ln]
            buf = buf[i + 8 + ln:]
            if ok:
                seen[f"{cls:02x}-{mid:02x}"] = seen.get(f"{cls:02x}-{mid:02x}", 0) + 1
                handle(cls, mid, p)

print(f"port {port} {baud} baud, {secs:.0f} s; messages {dict(sorted(seen.items()))}")
if pvt_last:
    print(f"NAV-PVT  fixType {pvt_last[0]}  numSV {pvt_last[1]}  hAcc {pvt_last[2]:.1f} m")
print(f"MON-RF   {len(rf_rows)} block reports" + ("" if rf_rows else "  (no reply: not supported or port busy)"))
for blk in sorted({r[0] for r in rf_rows}):
    rr = [r for r in rf_rows if r[0] == blk]
    jams = sorted({JAM[r[1]] for r in rr})
    print(f"  block {blk}: jammingState {'/'.join(jams)}  antStatus {ANT.get(rr[-1][2], rr[-1][2])}  "
          f"noisePerMS {min(r[3] for r in rr)}-{max(r[3] for r in rr)}  "
          f"agcCnt {min(r[4] for r in rr)}-{max(r[4] for r in rr)} ({100*min(r[4] for r in rr)/8191:.1f}-"
          f"{100*max(r[4] for r in rr)/8191:.1f} %)  jamInd {min(r[5] for r in rr)}-{max(r[5] for r in rr)}")
print(f"MON-SPAN {len(span_rows)} block spectra" + ("" if span_rows else "  (no reply: not supported or port busy)"))
by_blk = {}
for k, spec, span, res, centre, pga in span_rows:
    by_blk.setdefault(k, []).append((spec, span, res, centre, pga))
csv_lines = ["freq_mhz,block,db"]
for k, lst in sorted(by_blk.items()):
    spec = [st.fmean(col) for col in zip(*[x[0] for x in lst])]   # mean over the polls
    _, span, res, centre, pga = lst[-1]
    f0 = centre - span / 2
    freqs = [(f0 + j * res) / 1e6 for j in range(256)]
    inner = spec[8:-8]                                           # skip the filter skirts
    floor = st.median(inner)
    print(f"  block {k}: centre {centre/1e6:.3f} MHz span {span/1e6:.1f} MHz res {res/1e3:.0f} kHz PGA {pga} dB  "
          f"{len(lst)} scans; floor {floor:.1f} dB, range {min(inner):.1f}-{max(inner):.1f} dB")
    peaks = [(freqs[j], spec[j] - floor) for j in range(8, 248) if spec[j] - floor >= peak_db
             and spec[j] >= spec[j - 1] and spec[j] >= spec[j + 1]]
    for f, d in sorted(peaks, key=lambda x: -x[1])[:12]:
        print(f"    peak {f:9.3f} MHz  +{d:4.1f} dB over floor")
    if not peaks:
        print(f"    no bin stands {peak_db:.0f} dB or more above the floor")
    csv_lines += [f"{freqs[j]:.4f},{k},{spec[j]:.2f}" for j in range(256)]
if csv_path and span_rows:
    open(csv_path, "w").write("\n".join(csv_lines) + "\n")
    print(f"spectrum written to {csv_path}")
if sat_last:
    allc = sorted((c for v in sat_last.values() for c, _ in v if c), reverse=True)
    used = sum(u for v in sat_last.values() for _, u in v)
    print(f"NAV-SAT  {len(allc)} tracked, {used} used; top C/N0 {allc[:8]}")
    for g, v in sorted(sat_last.items()):
        print(f"  {g:5s} {len(v):2d} sv  C/N0 {sorted((c for c, _ in v), reverse=True)}")
if sig_last is not None:
    print(f"NAV-SIG  {len(sig_last)} signals (C/N0 dB-Hz per signal; qualityInd >= 4 = code locked)")
    for band in ("L1", "L5"):
        rows = [s for s in sig_last if s[2] == band]
        locked = sorted((s[3] for s in rows if s[4] >= 4), reverse=True)
        print(f"  {band}: {len(rows)} signals, {len(locked)} locked; C/N0 locked {locked}")
    both = {}
    for g, sv, band, cno, q in sig_last:
        if q >= 4:
            both.setdefault((g, sv), {})[band] = cno
    pairs = [(k, v["L1"], v["L5"]) for k, v in sorted(both.items()) if "L1" in v and "L5" in v]
    for (g, sv), c1, c5 in pairs:
        print(f"    {g:4s} {sv:3d}  L1 {c1:2d}  L5 {c5:2d}  (L5 - L1 {c5 - c1:+d} dB)")
