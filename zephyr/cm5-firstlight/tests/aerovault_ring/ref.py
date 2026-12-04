#!/usr/bin/env python3
"""Reference side of the AeroVault ring parity test.

  ref.py gen   <out.scn> <kind> <seed>     write a scenario (kind: full | clean)
  ref.py py    <vault2_dir> <scn> <outdir>  run vault2.py's own Writer (page_mode, as vault2_service runs it)
  ref.py check <vault2_dir> <scn> <outdir>  compare the C run with the Python run, and read both with vault2.read_ring

A scenario is what vault2_service's writer_loop does to a Writer, as lines:
  C <blocks> <lo> <hi> <bad,..|->   the chip (SimNand) and the region
  X                                 a (re)start: find_head over the region, then a new Writer (and a new process: the
                                    RAM tail is lost, MtdNand's erased-by-this-process set is empty)
  A <type> <t_us> <arrival_us> <hex payload>   Writer.add
  F <t_us>                          Writer.flush  (SEAL / stop / landing lock)
  G <now_us> <age_us>               the service's age rule: flush if open_age(now) >= age
  T <offset>                        a torn page: flip a byte of the page programmed last (both sides do the same)
Times are integer microseconds; the Python side is handed t_us / 1e6 seconds, as time.monotonic() would give.
"""
from __future__ import annotations

import random
import struct
import sys
import zlib


def gen(path: str, kind: str, seed: int) -> None:
    rng = random.Random(seed)
    if kind == "full":      # wraps ~1.7x round a 25-good-block region, two restarts (one after a tear), late rows
        blocks, lo, hi, bad, secs = 48, 2, 30, [5, 17, 18, 40], 260
    elif kind == "clean":   # no wrap, no tear, flushed before the restart: every record must come back
        blocks, lo, hi, bad, secs = 16, 0, 16, [3], 20
    elif kind == "torn":    # as full but no wrap, so the torn page, the lost RAM tails and the seq holes stay on the chip
        blocks, lo, hi, bad, secs = 24, 0, 24, [7], 60
    else:
        raise SystemExit(f"unknown kind {kind}")
    t0 = 1_000_000_000 + rng.randrange(1_000_000)
    ev = []                                   # (arrival, order, line)

    def add(rtype, t, arr, payload):
        ev.append((arr, len(ev), f"A {rtype} {t} {arr} {payload.hex() or '-'}"))

    # IMU: 20 ms blocks at 400 Hz (vault2_service.synthetic_feed); arrival a block later
    i = 0
    t = t0
    while t < t0 + secs * 1_000_000:
        n = 8
        rows = struct.pack(f"<{6 * n}h", *[rng.randrange(-32768, 32768) for _ in range(6 * n)])
        add(6, t, t + 20_000 + rng.randrange(3000), struct.pack("<IHH", i, 1, n) + rows)
        i += n
        t += 20_000 + rng.randrange(-40, 41)
    # audio: 64 ms blocks, FLAC-sized, two channels
    t = t0 + 5_000
    while t < t0 + secs * 1_000_000:
        for ch in (0, 1):
            add(7, t, t + 64_000 + rng.randrange(8000), bytes(rng.randrange(256) for _ in range(rng.randrange(300, 1600))))
        t += 64_000
    # rows: attitude 25 Hz, gps 5 Hz, baro 10 Hz (fixed sizes per type); MQTT hop 5-60 ms
    for rtype, hz, size in ((16, 25, 12), (17, 5, 24), (18, 10, 6)):
        t = t0 + rng.randrange(40_000)
        while t < t0 + secs * 1_000_000:
            add(rtype, t, t + rng.randrange(5_000, 60_000), bytes(rng.randrange(256) for _ in range(size)))
            t += 1_000_000 // hz
    # events, some empty; LAYOUT (~2.1 KB, spans five sectors) at start and every 30 s
    for k in range(secs // 3):
        t = t0 + rng.randrange(secs * 1_000_000)
        add(3, t, t + rng.randrange(1000), bytes(rng.randrange(32, 127) for _ in range(rng.choice([0, 0, 5, 80, 200]))))
    for k in range(0, secs, 30):
        t = t0 + k * 1_000_000
        add(1, t, t, bytes(rng.randrange(32, 127) for _ in range(2100)))
    if kind in ("full", "torn"):
        # late rows stamped 3.3-8 s before they arrive (an MQTT backlog): dt out of i16 range -> the "time" flush
        for k in range(40):
            arr = t0 + rng.randrange(10_000_000, secs * 1_000_000)
            add(17, arr - rng.randrange(3_300_000, 8_000_000), arr, bytes(24))
        # a record stamped in the future of its sector by > 3.2767 s
        for k in range(10):
            arr = t0 + rng.randrange(10_000_000, secs * 1_000_000)
            add(3, arr + rng.randrange(3_300_000, 5_000_000), arr, b"{}")
    # writer-loop ticks: the age rule every 20 ms; SEAL flushes now and then
    now = t0
    while now < t0 + secs * 1_000_000 + 200_000:
        ev.append((now, len(ev), f"G {now} 250000"))
        now += 20_000
    for k in range(8):
        tt = t0 + rng.randrange(secs * 1_000_000)
        ev.append((tt, len(ev), f"F {tt}"))
    # restarts
    if kind in ("full", "torn"):
        r1, r2 = t0 + secs * 1_000_000 // 3, t0 + 2 * secs * 1_000_000 // 3
        ev.append((r1, len(ev), "X"))                          # RAM tail lost
        ev.append((r2, len(ev), f"T {rng.randrange(2048)}"))   # power cut mid-program...
        ev.append((r2 + 1, len(ev), "X"))                      # ...and the restart after it
    else:
        r1 = t0 + secs * 1_000_000 // 2
        ev.append((r1, len(ev), f"F {r1}"))
        ev.append((r1 + 1, len(ev), "X"))
    ev.sort(key=lambda e: (e[0], e[1]))
    end = ev[-1][0] + 1
    with open(path, "w") as f:
        f.write(f"C {blocks} {lo} {hi} {','.join(map(str, bad)) or '-'}\nX\n")
        for _, _, line in ev:
            f.write(line + "\n")
        f.write(f"F {end}\n")                                  # writer_loop's flush at Stop


def parse(path: str):
    lines = open(path).read().split("\n")
    _, blocks, lo, hi, bad = lines[0].split()
    bad = [] if bad == "-" else [int(x) for x in bad.split(",")]
    return int(blocks), int(lo), int(hi), bad, [ln.split() for ln in lines[1:] if ln]


def load_v2(vdir: str):
    sys.path.insert(0, vdir)
    import vault2 as V  # noqa: E402
    return V


def run_py(vdir: str, scn: str, out: str) -> None:
    V = load_v2(vdir)
    blocks, lo, hi, bad, ops = parse(scn)

    class LogNand(V.SimNand):
        def __init__(self, *a, **k):
            super().__init__(*a, **k)
            self.ops, self.last_page = [], None

        def erase(self, block):
            self.ops.append(f"E {block}")
            return super().erase(block)

        def program_page(self, first_sector, sectors):
            page = first_sector // V.SECTORS_PER_PAGE
            self.ops.append(f"P {page}")
            self.last_page = page
            return super().program_page(first_sector, sectors)

    nand = LogNand(blocks=blocks, bad=bad)
    w, heads = None, []
    for op in ops:
        c = op[0]
        if c == "X":
            k, seq = V.find_head(nand, (lo, hi))
            heads.append(f"{k} {seq}")
            w = V.Writer(nand, page_mode=True, keep_log=False, region=(lo, hi), start_k=k, start_seq=seq)
        elif c == "A":
            payload = b"" if op[4] == "-" else bytes.fromhex(op[4])
            w.add(int(op[1]), int(op[2]) / 1e6, payload, int(op[3]) / 1e6)
        elif c == "F":
            w.flush(int(op[1]) / 1e6, "seal")
        elif c == "G":
            now = int(op[1]) / 1e6
            if w.open_age(now) >= int(op[2]) / 1e6:
                w.flush(now, "age")
        elif c == "T":
            off = int(op[1])
            s = nand.last_page * V.SECTORS_PER_PAGE + off // V.SECTOR
            d = bytearray(nand.read(s))
            d[off % V.SECTOR] ^= 0x5A
            nand.sec[s] = bytes(d)
    img = bytearray(b"\xFF" * (blocks * V.SECTORS_PER_BLOCK * V.SECTOR))
    for s, d in nand.sec.items():
        img[s * V.SECTOR:(s + 1) * V.SECTOR] = d
    open(f"{out}/py_image.bin", "wb").write(img)
    open(f"{out}/py_ops.txt", "w").write("\n".join(nand.ops) + "\n")
    open(f"{out}/py_heads.txt", "w").write("\n".join(heads) + "\n")


def nand_from_image(V, img: bytes, blocks: int, bad):
    n = V.SimNand(blocks=blocks, bad=bad)
    for s in range(len(img) // V.SECTOR):
        d = img[s * V.SECTOR:(s + 1) * V.SECTOR]
        if d != b"\xFF" * V.SECTOR:
            n.sec[s] = d
    return n


def rec_lines(recs) -> list[str]:
    return [f"{t} {round(tm * 1e6)} {len(p)} {zlib.crc32(p) & 0xFFFFFFFF:08x}" for t, tm, p in recs]


def check(vdir: str, scn: str, out: str) -> int:
    V = load_v2(vdir)
    blocks, lo, hi, bad, ops = parse(scn)
    fails = 0

    def same(name, a, b):
        nonlocal fails
        if a == b:
            print(f"  {name}: identical")
            return True
        fails += 1
        print(f"  {name}: DIFFER")
        return False

    pimg, cimg = open(f"{out}/py_image.bin", "rb").read(), open(f"{out}/c_image.bin", "rb").read()
    if not same(f"chip image ({len(pimg)} bytes)", pimg, cimg):
        for p in range(len(pimg) // 2048):
            if pimg[p * 2048:(p + 1) * 2048] != cimg[p * 2048:(p + 1) * 2048]:
                a, b = pimg[p * 2048:(p + 1) * 2048], cimg[p * 2048:(p + 1) * 2048]
                i = next(j for j in range(2048) if a[j] != b[j])
                print(f"    first differing page {p}, byte {i} (sector {i // 512}, offset {i % 512}): "
                      f"py {a[i]:02x} c {b[i]:02x}")
                break
    pops, cops = open(f"{out}/py_ops.txt").read().split("\n"), open(f"{out}/c_ops.txt").read().split("\n")
    same(f"chip operations in order ({len(pops) - 1}: erases + page programs)", pops, cops)
    same("restart heads (find_head)", open(f"{out}/py_heads.txt").read(), open(f"{out}/c_heads.txt").read())

    rp = V.read_ring(nand_from_image(V, pimg, blocks, bad))
    rc = V.read_ring(nand_from_image(V, cimg, blocks, bad))
    lp, lc = rec_lines(rp["records"]), rec_lines(rc["records"])
    same(f"vault2.read_ring of both images ({len(lp)} records)", lp, lc)
    c_sorted = open(f"{out}/c_records_sorted.txt").read().split("\n")[:-1]
    c_walk = open(f"{out}/c_records_walk.txt").read().split("\n")[:-1]
    same("C reader (seq-sorted) vs vault2.read_ring", c_sorted, lp)
    same("C ring walk (address order from the head) vs vault2.read_ring", c_walk, lp)
    print(f"  read_ring: good {rp['good_sectors']}, bad {rp['bad_sectors']}, dropped_partial {rp['dropped_partial']}, "
          f"seq {rp['seq_first']}..{rp['seq_last']}")

    # what went in vs what came out
    adds = [op for op in ops if op[0] == "A"]
    want = [(int(o[1]), int(o[2]), b"" if o[4] == "-" else bytes.fromhex(o[4])) for o in adds]
    if "clean" in scn:
        got = rp["records"]
        ok = len(got) == len(want) and all(
            g[0] == w[0] and g[2] == w[2] and abs(round(g[1] * 1e6) - w[1]) <= 50 for g, w in zip(got, want))
        if ok:
            print(f"  clean run: all {len(want)} records came back in order, payloads equal, times within 50 us")
        else:
            fails += 1
            print(f"  clean run: MISMATCH ({len(got)} read, {len(want)} written)")
    else:
        print(f"  {len(want)} records written; {len(lp)} readable (the ring overwrote the oldest; a tear and two "
              f"restarts cost the rest)")
    return fails


def dt_rounding(n: int = 200_000, seed: int = 3) -> None:
    """Where vault2.py's float dt (round((t - base) / 100e-6) on seconds) and the port's integer half-to-even dt part."""
    rng = random.Random(seed)

    def c_dt(d):
        q, r = divmod(d, 100)
        return q + (1 if 2 * r > 100 or (2 * r == 100 and q & 1) else 0)

    diff_any = diff_half = halves = 0
    for i in range(n):
        base = 1_000_000_000 + rng.randrange(10**9)
        d = rng.randrange(-3_276_800, 3_276_800)
        if i % 2:
            d = d - d % 100 + 50                    # force an exact half tick
        t = base + d
        py = int(round((t / 1e6 - base / 1e6) / 100e-6))
        halves += d % 100 == 50
        if py != c_dt(d):
            diff_any += 1
            diff_half += d % 100 == 50
    print(f"why the port copies vault2.py's float dt: an integer half-to-even dt disagrees with it on {diff_any} of "
          f"{n} random (base, t) pairs, {diff_half} of them on the {halves} exact 50 us half ticks")


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "gen":
        gen(sys.argv[2], sys.argv[3], int(sys.argv[4]))
    elif cmd == "py":
        run_py(sys.argv[2], sys.argv[3], sys.argv[4])
    elif cmd == "check":
        sys.exit(1 if check(sys.argv[2], sys.argv[3], sys.argv[4]) else 0)
    elif cmd == "dt":
        dt_rounding()
    elif cmd == "dump":              # ref.py dump <vault2_dir> <dump> <outdir>: vault2.read_ring over a box's dump
        V = load_v2(sys.argv[2])
        import vault2_nand as N  # noqa: E402
        import json
        with open(sys.argv[3], "rb") as fh:          # vault2_decode.load_dump's reading of the format
            head = json.loads(fh.readline())
            pages = {}
            while True:
                h = fh.read(4)
                if len(h) < 4:
                    break
                data = fh.read(head.get("page", N.PAGE))
                if len(data) < N.PAGE:
                    break
                pages[struct.unpack("<I", h)[0]] = data
        r = V.read_ring(N.DumpNand(pages, head["blocks"], head.get("bad", ())))
        lines = rec_lines(r["records"])
        open(f"{sys.argv[4]}/py_dump.txt", "w").write("\n".join(lines) + ("\n" if lines else ""))
        print(f"  vault2.read_ring: {len(lines)} records; good sectors {r['good_sectors']}, bad {r['bad_sectors']}, "
              f"dropped_partial {r['dropped_partial']}, seq {r['seq_first']}..{r['seq_last']}")
    elif cmd == "mkdump":            # ref.py mkdump <chip image> <scenario> <out>: an image as vault2_service.py dump writes it
        blocks, lo, hi, bad, _ = parse(sys.argv[3])
        img = open(sys.argv[2], "rb").read()
        import json
        with open(sys.argv[4], "wb") as f:
            f.write((json.dumps({"format": "vault2-dump-1", "host": "harness", "blocks": blocks, "bad": bad,
                                 "region": [lo, hi], "page": 2048}) + "\n").encode())
            for b in range(lo, hi):
                if b in bad:
                    continue
                for p in range(b * 64, (b + 1) * 64):
                    d = img[p * 2048:(p + 1) * 2048]
                    if d == b"\xFF" * 2048:
                        break
                    f.write(struct.pack("<I", p) + d)
    elif cmd == "layout":            # ref.py layout <vault2_dir> <bytes the C string compiled to>
        V = load_v2(sys.argv[2])
        sys.path.insert(0, __import__("os").path.dirname(__import__("os").path.abspath(__file__)))
        import gen_layout  # noqa: E402
        want, got = gen_layout.payload(V), open(sys.argv[3], "rb").read()
        print(f"LAYOUT: compiled C string {'==' if want == got else '!='} vault2.layout_payload() ({len(want)} bytes)")
        sys.exit(want != got)
