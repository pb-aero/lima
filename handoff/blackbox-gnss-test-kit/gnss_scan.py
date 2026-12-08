#!/usr/bin/env python3
"""Read-only RF scan of the AeroNode's u-blox DAN-F10N GNSS receiver.

usage: gnss_scan.py [--port /dev/ttyAMA0] [--baud auto|230400|38400|...] [--secs 12]
                    [--label NAME --out DIR] [--check]

Sends ONLY empty-payload poll requests: UBX-MON-VER, MON-RF, MON-SPAN, NAV-SAT, NAV-SIG, NAV-PVT.
It changes no receiver setting and never reads or prints position (from NAV-PVT it keeps fixType,
numSV and hAcc only).

Reports:
  MON-RF   per RF block (0 = L1, 1 = L5): noisePerMS, agcCnt (0-8191, shown as %; LOWER = the front
           end turned its gain DOWN because more power is arriving), jamInd (0-255, narrowband CW
           indicator), jammingState (0 = unknown means the monitor is off, NOT "no jamming").
  MON-SPAN the receiver's own spectrum per block: 256 points, 64 MHz span, 250 kHz per point,
           uncalibrated dB, plus the front-end gain (PGA) it used.
  NAV-SIG  C/N0 per satellite per band (L1 / L5).
With --out, writes LABEL_spectrum.csv, LABEL_signals.csv and LABEL_rf.csv into DIR.

Needs python3 and pyserial (Raspberry Pi OS: sudo apt install python3-serial).
Only one program may hold the serial port: stop anything else using it first.
"""
import argparse
import os
import statistics as st
import struct
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("pyserial is missing: sudo apt install python3-serial   (or: pip3 install pyserial)")

ap = argparse.ArgumentParser()
ap.add_argument("--port", default=os.environ.get("GNSS_PORT", "/dev/ttyAMA0"))
ap.add_argument("--baud", default="auto")
ap.add_argument("--secs", type=float, default=12)
ap.add_argument("--label")
ap.add_argument("--out")
ap.add_argument("--peak-db", type=float, default=6.0)
ap.add_argument("--check", action="store_true", help="only find the baud rate and print the firmware")
a = ap.parse_args()

GNSS = {0: "GPS", 1: "SBAS", 2: "GAL", 3: "BDS", 5: "QZSS", 6: "GLO", 7: "NavIC"}
JAM = {0: "unknown", 1: "ok", 2: "WARNING", 3: "CRITICAL"}
ANT = {0: "init", 1: "dontknow", 2: "ok", 3: "short", 4: "open"}
# NAV-SIG sigIds on the L5 / E5a / B2a band (u-blox interface description); the rest tracked here are L1 / E1 / B1.
L5_SIG = {0: {6, 7}, 2: {3, 4}, 3: {7, 8}, 5: {8, 9}, 7: {0}}
BAUDS = [230400, 38400, 115200, 9600, 460800]


def frame(cls, mid, payload=b""):
    body = bytes([cls, mid]) + struct.pack("<H", len(payload)) + payload
    ca = cb = 0
    for c in body:
        ca = (ca + c) & 0xFF
        cb = (cb + ca) & 0xFF
    return b"\xb5\x62" + body + bytes([ca, cb])


MON_VER = frame(0x0A, 0x04)
POLLS = [frame(0x0A, 0x38), frame(0x0A, 0x31), frame(0x01, 0x35), frame(0x01, 0x07), frame(0x01, 0x43)]


def frames(buf):
    """Yield (cls, mid, payload) for every checksum-valid UBX frame; return the unread tail."""
    out = []
    while True:
        i = buf.find(b"\xb5\x62")
        if i < 0 or len(buf) < i + 6:
            break
        cls, mid, ln = buf[i + 2], buf[i + 3], struct.unpack_from("<H", buf, i + 4)[0]
        if ln > 4096:                      # garbage that looks like a header
            buf = buf[i + 2:]
            continue
        if len(buf) < i + 8 + ln:
            break
        ca = cb = 0
        for c in buf[i + 2:i + 6 + ln]:
            ca = (ca + c) & 0xFF
            cb = (cb + ca) & 0xFF
        ok = buf[i + 6 + ln] == ca and buf[i + 7 + ln] == cb
        if ok:
            out.append((cls, mid, buf[i + 6:i + 6 + ln]))
            buf = buf[i + 8 + ln:]
        else:
            buf = buf[i + 2:]
    return out, buf


def find_baud(port):
    for b in BAUDS:
        with serial.Serial(port, b, timeout=0.1) as s:
            s.reset_input_buffer()
            buf, t = b"", time.time()
            while time.time() - t < 1.5:
                if not buf:
                    s.write(MON_VER)
                buf += s.read(4096)
                got, buf = frames(buf)
                if got:
                    return b
    return None


def version(port, baud):
    with serial.Serial(port, baud, timeout=0.1) as s:
        s.write(MON_VER)
        buf, t = b"", time.time()
        while time.time() - t < 2:
            buf += s.read(4096)
            got, buf = frames(buf)
            for cls, mid, p in got:
                if (cls, mid) == (0x0A, 0x04) and len(p) >= 40:
                    sw = p[0:30].split(b"\0")[0].decode(errors="replace")
                    hw = p[30:40].split(b"\0")[0].decode(errors="replace")
                    ext = [p[o:o + 30].split(b"\0")[0].decode(errors="replace") for o in range(40, len(p), 30)]
                    return f"sw {sw} hw {hw} " + " ".join(e for e in ext if e)
    return "no MON-VER reply"


if not os.path.exists(a.port):
    sys.exit(f"{a.port} does not exist. Set the GNSS UART with --port or GNSS_PORT.")
baud = find_baud(a.port) if a.baud == "auto" else int(a.baud)
if baud is None:
    sys.exit(f"No UBX reply on {a.port} at any of {BAUDS}. Is another program holding the port "
             f"(sudo fuser -v {a.port}), is the GNSS powered, is this the right UART?")
print(f"receiver: {a.port} @ {baud} baud, {version(a.port, baud)}")
if a.check:
    sys.exit(0)

rf_rows, span_rows, seen = [], [], {}
sat_last = pvt_last = sig_last = None


def handle(cls, mid, p):
    global sat_last, pvt_last, sig_last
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
with serial.Serial(a.port, baud, timeout=0.1) as s:
    while time.time() - t0 < a.secs:
        if time.time() >= next_poll:
            for f in POLLS:
                s.write(f)
                time.sleep(0.05)
            next_poll = time.time() + 2.0
        buf += s.read(8192)
        got, buf = frames(buf)
        for cls, mid, p in got:
            seen[f"{cls:02x}-{mid:02x}"] = seen.get(f"{cls:02x}-{mid:02x}", 0) + 1
            handle(cls, mid, p)

pre = os.path.join(a.out, a.label + "_") if a.out and a.label else None
if pre:
    os.makedirs(a.out, exist_ok=True)

print(f"scan {a.secs:.0f} s; messages {dict(sorted(seen.items()))}")
if pvt_last:
    print(f"NAV-PVT  fixType {pvt_last[0]}  numSV {pvt_last[1]}  hAcc {pvt_last[2]:.1f} m")
print(f"MON-RF   {len(rf_rows)} block reports" + ("" if rf_rows else "  (no reply)"))
rf_csv = ["block,jamming_state,ant_status,noise_per_ms,agc_cnt,jam_ind"]
for blk in sorted({r[0] for r in rf_rows}):
    rr = [r for r in rf_rows if r[0] == blk]
    jams = sorted({JAM[r[1]] for r in rr})
    print(f"  block {blk} ({'L1' if blk == 0 else 'L5'}): jammingState {'/'.join(jams)}  "
          f"antStatus {ANT.get(rr[-1][2], rr[-1][2])}  "
          f"noisePerMS {min(r[3] for r in rr)}-{max(r[3] for r in rr)}  "
          f"agcCnt {100*min(r[4] for r in rr)/8191:.1f}-{100*max(r[4] for r in rr)/8191:.1f} %  "
          f"jamInd {min(r[5] for r in rr)}-{max(r[5] for r in rr)}")
    rf_csv += [",".join(str(x) for x in r) for r in rr]
print(f"MON-SPAN {len(span_rows)} block spectra" + ("" if span_rows else "  (no reply)"))
by_blk = {}
for k, spec, span, res, centre, pga in span_rows:
    by_blk.setdefault(k, []).append((spec, span, res, centre, pga))
spec_csv = ["freq_mhz,block,db,pga_db"]
for k, lst in sorted(by_blk.items()):
    spec = [st.fmean(col) for col in zip(*[x[0] for x in lst])]    # mean over the polls
    _, span, res, centre, pga = lst[-1]
    f0 = centre - span / 2
    freqs = [(f0 + j * res) / 1e6 for j in range(256)]
    inner = spec[8:-8]                                            # skip the filter skirts
    floor = st.median(inner)
    print(f"  block {k}: centre {centre/1e6:.3f} MHz span {span/1e6:.1f} MHz res {res/1e3:.0f} kHz "
          f"PGA {pga} dB; {len(lst)} scans; median {floor:.1f} dB, minus PGA {floor - pga:.1f} dB")
    peaks = [(freqs[j], spec[j] - floor) for j in range(8, 248) if spec[j] - floor >= a.peak_db
             and spec[j] >= spec[j - 1] and spec[j] >= spec[j + 1]]
    for f, d in sorted(peaks, key=lambda x: -x[1])[:12]:
        print(f"    peak {f:9.3f} MHz  +{d:4.1f} dB over the band median")
    spec_csv += [f"{freqs[j]:.4f},{k},{spec[j]:.2f},{pga}" for j in range(256)]
if sat_last:
    allc = sorted((c for v in sat_last.values() for c, _ in v if c), reverse=True)
    used = sum(u for v in sat_last.values() for _, u in v)
    print(f"NAV-SAT  {len(allc)} tracked, {used} used; top C/N0 {allc[:8]}")
sig_csv = ["gnss,sv,band,cno_dbhz,quality"]
if sig_last is not None:
    print("NAV-SIG  C/N0 dB-Hz per signal (quality >= 4 = code locked)")
    for band in ("L1", "L5"):
        locked = sorted((s[3] for s in sig_last if s[2] == band and s[4] >= 4), reverse=True)
        print(f"  {band}: {len(locked)} locked; C/N0 {locked}")
    sig_csv += [",".join(str(x) for x in s) for s in sig_last]
if pre:
    for name, rows in (("spectrum", spec_csv), ("signals", sig_csv), ("rf", rf_csv)):
        with open(pre + name + ".csv", "w") as fh:
            fh.write("\n".join(rows) + "\n")
    print(f"saved {pre}spectrum.csv, {pre}signals.csv, {pre}rf.csv")
if not (rf_rows or span_rows or sig_last):
    sys.exit("No scan data received.")
