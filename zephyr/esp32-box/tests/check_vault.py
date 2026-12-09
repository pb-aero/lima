"""Check the box's AeroVault chip file (src/box_vault.c) with aeronode's own vault2 code. Nothing from LIMA's C reads it.

    check_vault.py <aeronode checkout @450cc88> <qemu.log>

The QEMU run (tests/qemu.sh) records the vault from boot, closes it after the 20 s session, reopens it (the survey finds
the run, the writer appends) for 2 s more, then prints the chip file's programmed pages between === BOX VAULT BEGIN/END ===
with the whole file's size and CRC-32. This script:
  - rebuilds the file (erased pages are 0xFF) and checks that CRC: the dump is the file;
  - opens it with vault2_nand.FileNand (aeronode's own chip-file format: refuses any other size);
  - reads it with vault2.read_ring + decode_records: every sector valid, no record cut, one seq chain with exactly
    the one hole find_head leaves at a restart;
  - checks the second run starts where vault2.find_head says a restart on the first run's sectors must;
  - LAYOUT: vault2.layout_payload()'s rows and stream types; v2_start and imu_header events;
  - rows at vault2_service's V2_RATES; health each second; the box's attitude rows equal the session JSONL's at the same
    instants (the JSONL is printed by the same run);
  - IMU: 400 samples/s, step 1, no hole, |mean accel| ~ 1 g;
then repeats the reading on three damaged copies (a flipped byte, a lost page, a wrong whole-file CRC), which must fail.
"""
import ast
import json
import os
import re
import sys
import tempfile
import zlib

import numpy as np

AN, LOG = sys.argv[1], sys.argv[2]
sys.path.insert(0, os.path.join(AN, "scripts", "vault2"))
import vault2 as V  # noqa: E402
import vault2_nand as N  # noqa: E402

tree = ast.parse(open(os.path.join(AN, "scripts", "vault2", "vault2_service.py")).read())
RATES = next(ast.literal_eval(n.value) for n in tree.body
             if isinstance(n, ast.Assign) and getattr(n.targets[0], "id", "") == "V2_RATES")
BLOCK = V.PAGES_PER_BLOCK * V.SECTORS_PER_PAGE * V.SECTOR
PAGE = V.SECTORS_PER_PAGE * V.SECTOR


def parse_log(path):
    pages, end, cur, jsonl = {}, None, None, []
    inside = False
    for ln in open(path, errors="replace"):
        ln = ln.rstrip("\r\n")
        if ln.startswith("=== BOX VAULT BEGIN"):
            inside = True
            continue
        if ln.startswith("=== BOX VAULT END"):
            m = re.search(r"size=(\d+) crc32=([0-9a-f]{8}) pages=(\d+)", ln)
            end = (int(m[1]), int(m[2], 16), int(m[3]))
            inside = False
            continue
        if ln.startswith('{"ts"'):
            jsonl.append(json.loads(ln))
            continue
        if not inside:
            continue
        if ln.startswith("P "):
            cur = int(ln[2:])
            pages[cur] = bytearray()
        else:
            pages[cur] += bytes.fromhex(ln)
    return pages, end, jsonl


def rebuild(pages, size):
    raw = bytearray(b"\xFF" * size)
    for p, b in pages.items():
        raw[p * PAGE:p * PAGE + len(b)] = b
    return bytes(raw)


def read(raw):
    nand = V.SimNand(blocks=len(raw) // BLOCK)
    for s in range(nand.n_sectors):
        b = raw[s * V.SECTOR:(s + 1) * V.SECTOR]
        if b != b"\xFF" * V.SECTOR:
            nand.sec[s] = b
    return nand


def check(raw, end, jsonl, say=print):
    fails = []

    def ok(c, what):
        if say:
            say(("  ok   " if c else "  FAIL ") + what)
        if not c:
            fails.append(what)

    size, crc, npages = end
    ok(len(raw) == size and zlib.crc32(raw) & 0xFFFFFFFF == crc, f"the rebuilt file is the chip file: {size} B, crc32 {crc:08x}")
    ok(size % BLOCK == 0, f"{size // BLOCK} whole blocks of {BLOCK} B")
    with tempfile.TemporaryDirectory() as d:
        f = os.path.join(d, "chip.bin")
        open(f, "wb").write(raw)
        fn = N.FileNand(f, blocks=size // BLOCK, create=False)        # SystemExit on any other size
        first = min(p for p in range(size // PAGE) if raw[p * PAGE:(p + 1) * PAGE] != b"\xFF" * PAGE)
        ok(fn.read_page(first) == raw[first * PAGE:(first + 1) * PAGE], "vault2_nand.FileNand opens it and reads its pages")
        fn.close()
    nand = read(raw)
    ring = V.read_ring(nand)
    d = V.decode_records(ring["records"])
    if say:
        say(f"chip: {nand.blocks} blocks, {len(nand.sec)} sectors written; good {ring['good_sectors']}, bad "
            f"{ring['bad_sectors']}, partial records dropped {ring['dropped_partial']}, seq {ring['seq_first']}.."
            f"{ring['seq_last']}; {len(ring['records'])} records")
    ok(ring["good_sectors"] > 0 and ring["bad_sectors"] == 0, "every written sector has sync + CRC")
    ok(ring["dropped_partial"] == 0, "no record cut")

    starts = [(t, e) for t, e in d["events"] if e.get("kind") == "v2_start"]
    ok(len(starts) == 2, f"two v2_start events (the run, then the reopened vault): {len(starts)}")
    seqs = sorted({h[0] for h in map(V.sector_header, nand.sec.values()) if h})
    if len(starts) == 2:
        a, b = starts[0][1], starts[1][1]
        if say:
            say(f"  v2_start 1: {a}\n  v2_start 2: {b}")
        ok(a["append"] is False and a["start_seq"] == 0 and a["start_sector"] == 0, "the first run starts the empty chip")
        ok(b["append"] is True, "the second appends")
        before = read(raw)
        before.sec = {s: v for s, v in before.sec.items() if V.sector_header(v)[0] < b["start_seq"]}
        ok(V.find_head(before) == (b["start_sector"], b["start_seq"]),
           f"it starts where vault2.find_head says, on the first run's sectors: {V.find_head(before)}")
        holes = [(x, y) for x, y in zip(seqs, seqs[1:]) if y != x + 1]
        ok(holes == [(b["start_seq"] - 2, b["start_seq"])], f"one seq chain, its one hole the restart's: {holes}")
    else:
        ok(False, "seq chain")

    ok(len(d["layout"]) == 2, f"a LAYOUT at each start: {len(d['layout'])}")
    want = json.loads(V.layout_payload({}))
    for _, lay in d["layout"]:
        ok(lay.get("format") == "aerovault-v2-proto" and lay.get("rows") == want["rows"]
           and lay.get("stream_type") == want["stream_type"] and lay.get("imu", {}).get("layout") == want["imu"]["layout"]
           and "run" in lay and "clock" in lay, "LAYOUT: vault2.layout_payload()'s rows, stream types, IMU layout; run + clock")
    hdr = [e for _, e in d["events"] if e.get("kind") == "imu_header"]
    ok(len(hdr) == 2 and all(h["rate_hz"] == 400 and h["step"] == 1 for h in hdr), "an imu_header at each start: 400 Hz, step 1")

    # the rate over the first run (the gate restarts with the writer, so a span across the reopen is not one schedule)
    t2 = starts[1][0] if len(starts) == 2 else float("inf")
    if say:
        say("rows per stream (rate over the first run; V2_RATES the gate):")
    for s, _ in V.SCHEMAS:
        r = d["rows"].get(s, [])
        r1 = [x for x in r if x[0] < t2]
        rate = (len(r1) - 1) / (r1[-1][0] - r1[0][0]) if len(r1) > 1 else 0
        if say:
            say(f"  {s:16s} {len(r):5d} rows ({len(r) - len(r1)} after the reopen) {rate:6.3f} /s  (gate {RATES.get(s)})"
                + (f"  last {r[-1][1]}" if r else ""))
        if s in ("attitude", "global_position", "vfr_hud", "ekf_status"):
            w = RATES[s]
            ok(len(r1) > 10 and 0.8 * w <= rate <= 1.05 * w and len(r) > len(r1), f"{s} at {w}/s, and after the reopen")
        elif s == "health":
            ok(len(r) > 10 and 0.9 <= rate <= 1.05, "health each second")
        else:
            ok(not r, f"no {s} (the box has no such source yet)")

    # the vault's attitude against the session file's, at the same instants (the vault keeps 25 of the 100 a second)
    js = {round(r["ts_mono"] * 1e4): r["data"] for r in jsonl if r.get("stream") == "attitude"}
    att = d["rows"].get("attitude", [])
    joined = [(js[round(t * 1e4)], v) for t, v in att if round(t * 1e4) in js]
    worst = 0.0
    for j, v in joined:
        for k in ("roll", "pitch", "yaw"):
            e = abs(j[k] - v[k])
            worst = max(worst, min(e, 360 - e) if k == "yaw" else e)
    if say:
        say(f"  attitude joined to the session JSONL: {len(joined)} rows, worst |diff| {worst:.4f} deg")
    ok(len(joined) > 400, "the vault's attitude rows inside the session are at the JSONL's instants")
    ok(worst <= 0.0101, "and equal them to the vault's 0.01 deg (the JSONL rounds to 0.01 too)")

    imu = d["imu"]
    n = sum(len(x[3]) for x in imu)
    span = imu[-1][0] - imu[0][0] if imu else 0
    gaps = sum(1 for a, b in zip(imu, imu[1:]) if b[1] != a[1] + a[2] * len(a[3]))
    if say:
        say(f"IMU: {len(imu)} records, {n} samples over {span:.2f} s; index holes {gaps}")
    ok(imu and all(x[2] == 1 for x in imu), "step 1 throughout")
    ok(gaps == 0, "no index hole (the reopened vault continues the grid)")
    ok(imu and abs(n - (imu[-1][1] + len(imu[-1][3]) - imu[0][1])) == 0, "every sample of the grid kept")
    ok(imu and all(abs((t - (1.0 + f / 400))) < 1e-4 for t, f, _, _ in imu), "a record's time is its first sample's (1 s + index / 400)")
    if imu:
        allv = np.concatenate([x[3] for x in imu]).astype(float)
        g = np.linalg.norm(allv[:, :3].mean(0)) / 2048
        if say:
            say(f"  mean accel {allv[:, :3].mean(0) / 2048} g (|{g:.3f}|), gyro x range {allv[:, 3].min() / 16.4:.1f}.."
                f"{allv[:, 3].max() / 16.4:.1f} dps")
        ok(abs(g - 1) < 0.05, "|mean accel| ~ 1 g")
    ok(not d["seal"] and not d["lock"] and not d["clock"], "no SEAL, LOCK or CLOCK (no landing lock, no UTC yet)")
    return fails


def main():
    pages, end, jsonl = parse_log(LOG)
    if end is None:
        sys.exit("no === BOX VAULT END === in the log")
    print(f"dump: {len(pages)} programmed pages of {end[0] // PAGE} ({end[2]} said)")
    raw = rebuild(pages, end[0])
    fails = check(raw, end, jsonl)
    print("vault:", "PASS" if not fails else f"FAIL ({len(fails)})")

    print("negative controls (each must fail):")
    neg_ok = True
    first = min(pages)
    b = bytearray(raw)
    b[first * PAGE + 100] ^= 0x01
    bad = bytearray(raw)
    p = sorted(pages)[len(pages) // 2]
    bad[p * PAGE:(p + 1) * PAGE] = b"\xFF" * PAGE
    for name, r, e in [("a flipped byte in a sector body", bytes(b), (end[0], zlib.crc32(b), end[2])),
                       ("a lost page mid-run", bytes(bad), (end[0], zlib.crc32(bad), end[2])),
                       ("the file's CRC wrong", raw, (end[0], end[1] ^ 1, end[2]))]:
        f = check(r, e, jsonl, say=None)
        print(f"  {'caught' if f else 'MISSED'}: {name}" + (f" ({f[0]})" if f else ""))
        neg_ok &= bool(f)
    print("ALL PASS" if not fails and neg_ok else "FAIL")
    sys.exit(0 if not fails and neg_ok else 1)


main()
