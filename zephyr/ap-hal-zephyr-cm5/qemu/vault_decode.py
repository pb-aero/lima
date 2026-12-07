"""Read the QEMU image's RAM vault chip (a raw dump of vault_ram) with aeronode's own vault2 reader and check that it holds what
the 6X's AeroVault held: ArduPlane's MAVLink as rows at V2_RATES, the IMU, CLOCK on the F10's UTC, health, LAYOUT, events.

    vault_decode.py DUMP REF_DIR SECONDS_RUN

REF_DIR holds vault2.py and vault2_service.py from aeronode at the pin (vault.sh fetches them). Nothing from LIMA's C decodes
the chip here: if this passes, the bytes the C wrote are what aeronode's reader understands."""
import ast
import datetime
import os
import struct
import sys

import numpy as np

dump, ref, secs = sys.argv[1], sys.argv[2], float(sys.argv[3])
sys.path.insert(0, ref)
import vault2 as V  # noqa: E402

tree = ast.parse(open(os.path.join(ref, "vault2_service.py")).read())
RATES = next(ast.literal_eval(n.value) for n in tree.body
             if isinstance(n, ast.Assign) and getattr(n.targets[0], "id", "") == "V2_RATES")

raw = open(dump, "rb").read()
nand = V.SimNand(blocks=len(raw) // (V.SECTORS_PER_BLOCK * V.SECTOR))
for s in range(nand.n_sectors):
    b = raw[s * V.SECTOR:(s + 1) * V.SECTOR]
    if b != b"\xFF" * V.SECTOR:
        nand.sec[s] = b
ring = V.read_ring(nand)
d = V.decode_records(ring["records"])
fails = []


def check(ok, what):
    print(("  ok   " if ok else "  FAIL ") + what)
    if not ok:
        fails.append(what)


print(f"chip: {nand.blocks} blocks, {len(nand.sec)} sectors written; good {ring['good_sectors']}, bad {ring['bad_sectors']}, "
      f"partial records dropped {ring['dropped_partial']}, seq {ring['seq_first']}..{ring['seq_last']}")
check(ring["good_sectors"] > 0 and ring["bad_sectors"] == 0, "every written sector has sync + CRC")
check(ring["dropped_partial"] == 0, "no record cut")
ts = [t for _, t, _ in ring["records"]]
span = max(ts) - min(ts) if ts else 0
print(f"records: {len(ring['records'])} over {span:.1f} s of the vault clock")

check(len(d["layout"]) >= 1, f"LAYOUT records: {len(d['layout'])}")
if d["layout"]:
    lay = d["layout"][0][1]
    print(f"  LAYOUT: format {lay.get('format')}, imu {lay.get('imu')}, clock {lay.get('clock')!r}")
    print(f"  run: {lay.get('run')}")
    check(lay.get("format") == "aerovault-v2-proto" and "run" in lay and "clock" in lay, "LAYOUT is aerovault-v2-proto with run + clock")
    want = __import__("json").loads(V.layout_payload({}))
    check(lay.get("rows") == want["rows"] and lay.get("stream_type") == want["stream_type"],
          "LAYOUT rows + stream types are vault2's own")

kinds = [e.get("kind") for _, e in d["events"]]
print(f"events: {kinds[:12]}{' ...' if len(kinds) > 12 else ''}")
check("v2_start" in kinds, "v2_start event")
check("imu_header" in kinds, "imu_header event")
for _, e in d["events"]:
    if e.get("kind") == "imu_header":
        print(f"  imu_header: {e}")

print("rows per stream (rate over the stream's own span; V2_RATES the gate):")
for s, _ in V.SCHEMAS:
    r = d["rows"].get(s, [])
    want = RATES.get(s)
    if len(r) > 1:
        rate = (len(r) - 1) / (r[-1][0] - r[0][0])
        print(f"  {s:16s} {len(r):5d} rows  {rate:6.2f} /s  (gate {want})  last {r[-1][1]}")
    else:
        rate = 0
        print(f"  {s:16s} {len(r):5d} rows")
    if want:
        check(len(r) > 10 and 0.8 * want <= rate <= 1.05 * want, f"{s} at {want}/s")
h = d["rows"].get("health", [])
check(len(h) > 10, "health rows each second")
g = d["rows"].get("gps_raw", [])
if g:
    last = g[-1][1]
    check(abs(last["lat"] - 12.3) < 1e-6 and abs(last["lon"] - 45.6) < 1e-6 and last["fix_type"] >= 3,
          "gps_raw is the synthetic F10's fix (12.3 N 45.6 E, 3D)")

imu = d["imu"]
n = sum(len(x[3]) for x in imu)
print(f"IMU: {len(imu)} records, {n} samples")
check(n > 0, "IMU samples recorded")
if imu:
    step = imu[0][2]
    gaps = sum(1 for a, b in zip(imu, imu[1:]) if b[1] != a[1] + a[2] * len(a[3]))
    t0, t1 = imu[0][0], imu[-1][0]
    idx_rate = (imu[-1][1] - imu[0][1]) / (t1 - t0) if t1 > t0 else 0
    kept = sum(len(x[3]) for x in imu[:-1]) / (t1 - t0) if t1 > t0 else 0
    allv = np.concatenate([x[3] for x in imu]).astype(float)
    print(f"  step {step}; source index rate {idx_rate:.1f}/s; kept {kept:.1f} samples/s; index holes between records {gaps}")
    print(f"  mean accel {allv[:, :3].mean(0) / 2048} g, mean gyro {allv[:, 3:].mean(0) / 16.4} dps")
    check(all(x[2] == step for x in imu), "one step throughout")
    hdr = [e for _, e in d["events"] if e.get("kind") == "imu_header"]
    if hdr:
        r = hdr[-1]["rate_hz"]
        check(step == max(1, round(r / 400)) and abs(kept - r / step) <= 0.03 * r / step,
              f"step {step} = rint({r:.0f} / 400), kept {kept:.1f}/s = rate / step")
        check(abs(idx_rate - r) <= 0.03 * r, "source index rate = imu_header rate_hz (Mean20 runs on it)")
    check(abs(np.linalg.norm(allv[:, :3].mean(0)) / 2048 - 1) < 0.1, "|mean accel| ~ 1 g (the board at rest)")

c = d["clock"]
check(len(c) > 10, f"CLOCK records: {len(c)}")
if c:
    off = np.array([u - m for _, (m, u) in c]) / 1e6
    utc = datetime.datetime.fromtimestamp(c[-1][1][1] / 1e6, datetime.timezone.utc)
    print(f"  last CLOCK: mono {c[-1][1][0] / 1e6:.3f} s -> UTC {utc.isoformat()}; offset spread {np.ptp(off) * 1e3:.1f} ms")
    check(all(abs(t - m / 1e6) < 0.01 for t, (m, _) in c), "CLOCK's mono is its record time")
    check(2020 <= utc.year <= 2040, "CLOCK UTC is a real date")
    check(np.ptp(off) < 0.5, "UTC-mono offset steady (< 0.5 s spread)")
print(f"seal {len(d['seal'])}, lock {len(d['lock'])}")
check(not d["lock"], "no LOCK (nothing landed)")
print("PASS" if not fails else f"FAIL ({len(fails)}): {fails}")
sys.exit(1 if fails else 0)
