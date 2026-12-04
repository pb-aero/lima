"""F10 reader parity: scenario generator, and aeronode's own f10_reader.main() run against a fake F10.

  ref.py gen <out.scn> <kind> <seed>      kind: flight | edges | stuck | warm
  ref.py py  <f10_reader.py dir> <scn> <trace> <workdir>

The Python side is not a re-implementation: it imports f10_reader.py as deployed and calls its main() with a fake
serial port, clock, MQTT client and SIGTERM, all scripted by the scenario. test_f10.c drives src/f10.c through the
same fake (same rules, written again in C) and both write one trace:

  W <hex>                every serial write
  P <line>               every print()
  J <row>                every MQTT row, canonical (keys sorted, ints bare, floats f%.17g, "strings", null/true/false)
  F db <len> <hex>       a saved database;  M ...  its .json;  C <line>  the coarse position written
  E end | E stopped      how the run ended

The fake F10 (both sides): reads take 50 ms (pyserial's timeout) plus (k * 7919 % 1000) * 1e-7 s and return what arrived by then, up to
4096 bytes; read_now/in_waiting return what has arrived; sleep advances the clock. Writes are answered: NAV-SAT and
MON-RF polls with the scenario's next payload (10 / 12 ms later), an MGA-DBD poll with the scenario's next dump, and
every MGA frame with an MGA-ACK (4 ms later; refused if its index is in REFUSE).
"""
import bisect
import json
import os
import random
import struct
import sys
import time as _time
import types

T0, W0 = 1000.0, 1795000000.0


def checksum(b):
    a = c = 0
    for x in b:
        a = (a + x) & 0xFF
        c = (c + a) & 0xFF
    return bytes([a, c])


def ubx(cls, mid, p=b""):
    body = bytes([cls, mid]) + struct.pack("<H", len(p)) + p
    return b"\xb5\x62" + body + checksum(body)


# ------------------------------------------------------------------------------------------------- scenario files

def load(path):
    s = {"events": [], "sats": [], "rfs": [], "dumps": [], "refuse": set(), "blob": None, "meta": None, "coarse": None}
    for line in open(path):
        k, _, v = line.rstrip("\n").partition(" ")
        if k == "HDR":
            end, stop, db, acc, why = v.split(" ", 4)
            s.update(end=float(end), stop=float(stop), db=db == "1", acc=None if acc == "none" else float(acc), why=why)
        elif k == "E":
            t, h = v.split(" ")
            s["events"].append((float(t), bytes.fromhex(h)))
        elif k == "SAT":
            s["sats"].append(bytes.fromhex(v))
        elif k == "RF":
            s["rfs"].append(bytes.fromhex(v))
        elif k == "DUMP":
            gap, *frames = v.split(" ")
            s["dumps"].append((float(gap), [bytes.fromhex(f) for f in frames if f]))
        elif k == "REFUSE":
            s["refuse"] = {int(x) for x in v.split()}
        elif k == "DBBLOB":
            s["blob"] = bytes.fromhex(v)
        elif k == "DBMETA":
            s["meta"] = v.split(" ")
        elif k == "COARSE":
            s["coarse"] = v + "\n"
    return s


# ------------------------------------------------------------------------------------------------- the generator

def pvt_payload(rng, itow, fix_ok, hacc_mm, valid, fixtype=3, sec=None):
    y, mo, d = 2026, rng.randint(1, 12), rng.randint(1, 28)
    h, mi, se = rng.randint(0, 23), rng.randint(0, 59), rng.randint(0, 59) if sec is None else sec
    return struct.pack("<IHBBBBBBIiBBBBiiiiIIiiiiiIIH", itow, y, mo, d, h, mi, se, valid, rng.randint(0, 10 ** 6),
                       rng.randint(-10 ** 9 + 1, 10 ** 9 - 1), fixtype, 0x01 if fix_ok else 0x00, rng.randint(0, 255),
                       rng.randint(0, 30), rng.randint(-1800000000, 1800000000), rng.randint(-900000000, 900000000),
                       rng.randint(-500000, 3000000), rng.randint(-500000, 3000000), hacc_mm, rng.randint(500, 200000),
                       rng.randint(-60000, 60000), rng.randint(-60000, 60000), rng.randint(-20000, 20000),
                       rng.randint(0, 90000), rng.randint(0, 36000000), rng.randint(50, 5000), rng.randint(0, 10 ** 7),
                       rng.randint(50, 9999)) + bytes(14 + rng.choice([0, 0, 0, 0, 8]))   # 92 B (+ reserved)


def dop_payload(rng, itow):
    return struct.pack("<IHHHHHHH", itow, *[rng.randint(30, 2000) for _ in range(7)])


def rf_payload(rng, kind="normal"):
    if kind == "short":
        return bytes([0, rng.randint(1, 3), 0, 0]) + bytes(rng.randint(0, 30))
    ids = [0, 1] if kind == "normal" else [rng.choice([0, 1, 2, 7]) for _ in range(rng.randint(1, 4))]
    p = bytes([0, len(ids), 0, 0])
    for i in ids:
        p += struct.pack("<BBBBI4sHHBBBBB3s", i, rng.randint(0, 255), rng.choice([0, 1, 2, 2, 2, 3, 4, 9]),
                         rng.choice([0, 1, 1, 2, 5]), 0, bytes(4), rng.randint(0, 300), rng.randint(0, 8191),
                         rng.randint(0, 255), 0, 0, 0, 255, bytes(3))
    return p


def sat_payload(rng, n, dead=False, trunc=False):
    p = struct.pack("<IBBH", rng.randint(0, 10 ** 8), 1, n, 0)
    for _ in range(n):
        cno = 0 if dead else rng.choice([0, 0, 12, 18, 25, 30, 31, 38, 44, 51, 30])
        flags = rng.choice([0, 0x08, 0x08, 0x0F, 0x07]) if not dead else 0
        p += struct.pack("<BBBbhhI", rng.randint(0, 6), rng.randint(1, 40), cno, 10, 100, 0, flags)
    if trunc:
        p = p[:-rng.randint(1, 11)]
    return p


def dbd_entry(rng):
    return bytes([rng.randint(0, 255) for _ in range(rng.choice([12, 52, 60, 76, 84]))])


def gen(path, kind, seed):
    rng = random.Random(f"{kind}-{seed}")
    ev = []
    sats, rfs, dumps, refuse = [], [], [], set()
    blob = meta = coarse = None
    acc, why = rng.choice([(0.5, "chrony synchronised"), (5.0, "the RTC carries the time"), (None, "no time source")])
    stop = -1.0
    db = True
    if kind == "flight":
        end = rng.uniform(330, 380)
        first_fix = rng.uniform(15, 25)
        stop = end - rng.uniform(4, 12) if rng.random() < 0.8 else -1.0
        ev_rate = 0.2
        corrupt = 0.01
    elif kind == "stuck":
        end = rng.uniform(800, 1000)
        first_fix = 1e9 if rng.random() < 0.6 else rng.uniform(300, 500)
        stop = end - 5 if rng.random() < 0.5 else -1.0
        db = rng.random() < 0.5
        ev_rate = 0.2
        corrupt = 0.0
    elif kind == "warm":
        end = rng.uniform(15, 25)
        first_fix = 1e9 if rng.random() < 0.7 else rng.uniform(4, 8)
        stop = rng.uniform(8, 12)
        ev_rate = 0.2
        corrupt = 0.0
    else:  # edges
        end = rng.uniform(40, 90)
        first_fix = rng.uniform(2, 10)
        stop = rng.uniform(20, end) if rng.random() < 0.5 else -1.0
        db = rng.random() < 0.3
        ev_rate = rng.choice([0.2, 0.1, 0.05])
        corrupt = 0.15

    if stop >= 0:
        end = max(end, stop + 45)                    # room for a shutdown dump to run to its 30 s timeout

    line = [0.0]                                     # when the UART line is free again

    def put(t, frame):
        """On the wire at 230400 baud (43.4 us a byte), never overlapping the frame before it, in pieces of up to 32 bytes
        (the PL011 FIFO) that arrive when their last byte does; now and then a piece held back (a slow reader)."""
        bt = 10 / 230400
        start = max(t, line[0])
        i = 0
        while i < len(frame):
            k = min(len(frame) - i, rng.choice([32, 32, 32, 16, 7, 1]))
            ev.append((start + (i + k) * bt, frame[i:i + k]))
            i += k
        line[0] = start + len(frame) * bt

    t = T0 + rng.uniform(0.1, 0.4)
    itow = rng.randint(0, 500000) * 200
    hacc = 90000
    while t < T0 + end:
        fix = t - T0 >= first_fix and not (kind == "edges" and rng.random() < 0.1)
        if fix:
            hacc = max(900, int(hacc * rng.uniform(0.85, 0.99)))
        valid = rng.choice([0x07, 0x07, 0x07, 0x03, 0x37, 0x0F, 0x04])
        p = pvt_payload(rng, itow, fix, hacc if fix else rng.randint(50000, 4000000), valid,
                        fixtype=rng.choice([3, 3, 3, 2, 4]) if fix else rng.choice([0, 0, 3]))
        r = rng.random()
        dop_itow = itow if rng.random() > 0.05 else itow + 200
        if kind == "edges" and r < 0.05:
            put(t, ubx(0x01, 0x07, p[:rng.randint(60, 91)]))             # short PVT: ignored
        elif kind == "edges" and r < 0.15:
            put(t, ubx(0x01, 0x04, dop_payload(rng, dop_itow)))          # DOP first (another firmware)
            put(t, ubx(0x01, 0x07, p))
        elif kind == "edges" and r < 0.22:
            put(t, ubx(0x01, 0x07, p))                                   # its DOP never comes
        else:
            put(t, ubx(0x01, 0x07, p))
            put(t, ubx(0x01, 0x04, dop_payload(rng, dop_itow)))
        if itow // 200 % 5 == 0:
            put(t, ubx(0x01, 0x20, bytes(16)))                  # NAV-TIMEGPS: not read
        if rng.random() < corrupt:
            g = rng.random()
            if g < 0.3:
                put(t, bytes(rng.randint(0, 255) for _ in range(rng.randint(1, 40))))
            elif g < 0.5:
                bad = bytearray(ubx(0x01, 0x07, pvt_payload(rng, itow, True, 1000, 7)))
                bad[rng.randint(2, len(bad) - 1)] ^= 1 << rng.randint(0, 7)
                put(t, bytes(bad))
            elif g < 0.65:
                put(t, b"\xb5\x62\x01\x07" + struct.pack("<H", rng.choice([rng.randint(1025, 1100), rng.randint(1025, 65535)])) + bytes(10))
            elif g < 0.8:
                put(t, ubx(0x13, 0x80, dbd_entry(rng)))          # DBD outside a dump: ignored
            elif g < 0.9:
                put(t, b"\xb5" + ubx(0x05, 0x01, b"\x06\x8a"))  # half a sync, then an ACK
            else:
                put(t, ubx(0x01, 0x07, pvt_payload(rng, itow, True, 1000, 7, sec=rng.randint(0, 59))))
        itow += 200
        t += ev_rate + rng.uniform(-0.004, 0.004)

    # poll answers
    for i in range(200):
        if kind == "stuck":
            dead = i < 120 or i > 160 or rng.random() < 0.02     # 240 s dead, 80 s alive, then dead again
            sats.append(sat_payload(rng, 0 if dead and rng.random() < 0.5 else rng.randint(0, 6), dead=dead))
            rfs.append(rf_payload(rng))
        else:
            k = rng.random()
            sats.append(sat_payload(rng, rng.randint(0, 24) if k > 0.1 else 0, trunc=kind == "edges" and k > 0.9))
            rfs.append(rf_payload(rng, "normal" if kind != "edges" or k < 0.6 else rng.choice(["odd", "short"])))
    if kind == "edges" and rng.random() < 0.3:
        sats = []                                                         # MON-RF without a NAV-SAT
    if kind == "edges" and rng.random() < 0.2:
        rfs = []                                                          # no MON-RF answer at all
    for i in range(4):
        v = rng.choice(["whole", "whole", "few", "empty", "timeout"]) if i or kind == "warm" else "whole"
        if v == "whole":
            dumps.append((rng.uniform(0.01, 0.05), [dbd_entry(rng) for _ in range(rng.randint(20, 40))]))
        elif v == "few":
            dumps.append((0.03, [dbd_entry(rng) for _ in range(rng.randint(1, 19))]))
        elif v == "empty":
            dumps.append((0.03, []))
        else:
            dumps.append((1.5, [dbd_entry(rng) for _ in range(30)]))     # never quiet for 2 s: timeout at 30 s
    if kind == "warm" or rng.random() < 0.3:
        nb = rng.choice([0, 3, 25, 60])
        blob = b"".join(ubx(0x13, 0x80, dbd_entry(rng)) for _ in range(nb))
        if nb and rng.random() < 0.3:
            blob = blob[:-rng.randint(1, 20)]                             # truncated last entry
        if kind == "warm" or rng.random() < 0.8:
            pos = kind == "warm" or rng.random() < 0.7
            meta = ["2026-11-3%dT0%d:1%d:00Z" % (rng.randint(0, 0), rng.randint(0, 9), rng.randint(0, 9))]
            if pos:
                meta += ["%r" % rng.uniform(-60, 60), "%r" % rng.uniform(-180, 180), "%r" % rng.uniform(-50, 3000),
                         "%r" % rng.uniform(0.5, 40)]
        refuse = set(rng.sample(range(70), rng.randint(0, 6)))
        refuse |= {k for k in (0, 1) if rng.random() < 0.3}               # the time / position refused
    if rng.random() < 0.3:
        coarse = rng.choice(["12.3 45.6 20000", "-33.9 18.3 20000", "0.0 0.0 20000"])
    ev.sort(key=lambda e: e[0])     # stable: equal times keep their order
    with open(path, "w") as fh:
        fh.write(f"HDR {end + T0!r} {stop + T0 if stop >= 0 else -1.0!r} {int(db)} {acc if acc is not None else 'none'} {why}\n")
        for t, b in ev:
            fh.write(f"E {t!r} {b.hex()}\n")
        for p in sats:
            fh.write(f"SAT {p.hex()}\n")
        for p in rfs:
            fh.write(f"RF {p.hex()}\n")
        for gap, frames in dumps:
            fh.write(f"DUMP {gap!r} {' '.join(f.hex() for f in frames)}\n")
        fh.write(f"REFUSE {' '.join(str(k) for k in sorted(refuse))}\n")
        if blob is not None:
            fh.write(f"DBBLOB {blob.hex()}\n")
        if meta is not None:
            fh.write(f"DBMETA {' '.join(meta)}\n")
        if coarse is not None:
            fh.write(f"COARSE {coarse}\n")


# ------------------------------------------------------------------------------------------------- the fake F10

class End(Exception):
    pass


class Fake:
    def __init__(self, s, trace):
        self.s, self.trace = s, trace
        self.t = T0
        self.seq = 0
        self.q = [[t, i, b, 0] for i, (t, b) in enumerate(sorted(s["events"], key=lambda e: e[0]))]
        self.seq = len(self.q)
        self.h = 0                   # q[h:] not yet read; entries [time, seq, bytes, offset]
        self.n_sat = self.n_rf = self.n_dump = self.n_mga = 0
        self.stop_fired = False
        self.k = 0                   # blocking reads so far
        self.handler = None

    def add(self, t, b):
        bisect.insort(self.q, [t, self.seq, b, 0], lo=self.h)
        self.seq += 1

    # time
    def monotonic(self):
        return self.t

    def wall(self):
        return W0 + (self.t - T0)

    def sleep(self, s):
        self.t += s

    # serial
    def _take(self, n):
        out = b""
        while self.h < len(self.q) and self.q[self.h][0] <= self.t and len(out) < n:
            e = self.q[self.h]
            k = min(n - len(out), len(e[2]) - e[3])
            out += e[2][e[3]:e[3] + k]
            e[3] += k
            if e[3] == len(e[2]):
                self.h += 1
        return out

    @property
    def in_waiting(self):
        n, i = 0, self.h
        while i < len(self.q) and self.q[i][0] <= self.t:
            n += len(self.q[i][2]) - self.q[i][3]
            i += 1
        return n

    def read(self, n, blocking):
        if blocking:                 # main(): s.read(4096), timeout 0.05
            if self.t >= self.s["end"]:
                raise End
            self.t += 0.05 + (self.k * 7919 % 1000) * 1e-7      # pyserial's 50 ms, plus a little jitter
            self.k += 1
            if self.s["stop"] >= 0 and not self.stop_fired and self.t >= self.s["stop"]:
                self.stop_fired = True
                self.handler(15, None)
        return self._take(n)

    def write(self, b):
        b = bytes(b)
        self.trace.append("W " + b.hex())
        i = 0
        while i + 8 <= len(b):
            n = struct.unpack_from("<H", b, i + 4)[0]
            cls, mid, p = b[i + 2], b[i + 3], b[i + 6:i + 6 + n]
            if (cls, mid) == (0x01, 0x35) and n == 0:
                if self.s["sats"]:
                    self.add(self.t + 0.010, ubx(0x01, 0x35, self.s["sats"][self.n_sat % len(self.s["sats"])]))
                self.n_sat += 1
            elif (cls, mid) == (0x0A, 0x38) and n == 0:
                if self.s["rfs"]:
                    self.add(self.t + 0.012, ubx(0x0A, 0x38, self.s["rfs"][self.n_rf % len(self.s["rfs"])]))
                self.n_rf += 1
            elif (cls, mid) == (0x13, 0x80) and n == 0:
                if self.s["dumps"]:
                    gap, frames = self.s["dumps"][self.n_dump % len(self.s["dumps"])]
                    for j, f in enumerate(frames):
                        self.add(self.t + 0.05 + j * gap, ubx(0x13, 0x80, f))
                self.n_dump += 1
            elif cls == 0x13 and mid in (0x40, 0x80) and n > 0:
                ok = self.n_mga not in self.s["refuse"]
                self.add(self.t + 0.004, ubx(0x13, 0x60, bytes([1 if ok else 0, 0, 0 if ok else 2, mid]) + p[:4].ljust(4, b"\0")))
                self.n_mga += 1
            i += 8 + n

    def flush(self):
        pass


def canon(v):
    if v is None:
        return "null"
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, int):
        return str(v)
    if isinstance(v, float):
        return "f%.17g" % v
    if isinstance(v, str):
        return '"%s"' % v
    raise TypeError(type(v))


def run_py(srcdir, scn, out, work):
    s = load(scn)
    trace = []
    sys.path.insert(0, srcdir)
    import f10_reader as F
    fk = Fake(s, trace)

    class Port:                       # serial.Serial(port, baud, timeout)
        """read_now() asks in_waiting and then reads that many: that read does not wait. main() reads 4096 and waits."""
        def __init__(self, *a, **k):
            self.now = False

        @property
        def in_waiting(self):
            n = fk.in_waiting
            self.now = n > 0         # read_now() reads only when something is waiting
            return n

        def read(self, n):
            now, self.now = self.now, False
            return fk.read(n, blocking=not now)
        write = staticmethod(fk.write)
        flush = staticmethod(fk.flush)

    class Client:
        def __init__(self, *a, **k):
            pass

        def reconnect_delay_set(self, *a):
            pass

        def connect_async(self, *a, **k):
            pass

        def loop_start(self):
            pass

        def publish(self, topic, payload, qos=0):
            m = json.loads(payload)
            trace.append("J " + f"{m['stream']} {m['ts']}" + "".join(f" {k}={canon(m['data'][k])}" for k in sorted(m["data"])))

    serial_mod = types.ModuleType("serial")
    serial_mod.Serial = Port
    paho = types.ModuleType("paho")
    paho_mqtt = types.ModuleType("paho.mqtt")
    client_mod = types.ModuleType("paho.mqtt.client")
    client_mod.Client = Client
    client_mod.CallbackAPIVersion = types.SimpleNamespace(VERSION2=2)
    paho.mqtt = paho_mqtt
    paho_mqtt.client = client_mod
    sys.modules.update({"serial": serial_mod, "paho": paho, "paho.mqtt": paho_mqtt, "paho.mqtt.client": client_mod})

    F.time = types.SimpleNamespace(monotonic=fk.monotonic, time=fk.wall, sleep=fk.sleep, strftime=_time.strftime,
                                   gmtime=lambda t=None: _time.gmtime(fk.wall() if t is None else t))
    F.signal = types.SimpleNamespace(SIGTERM=15, signal=lambda sig, h: setattr(fk, "handler", h))
    F.print = lambda *a, **k: trace.append("P " + " ".join(str(x) for x in a))
    F.boot_uptime = lambda: (fk.t - T0) + 7.25
    F.time_accuracy_s = lambda *a, **k: (s["acc"], s["why"])
    os.makedirs(work, exist_ok=True)
    db = os.path.join(work, "f10_dbd.ubx")
    posf = os.path.join(work, "coarse_pos")
    F.POSF = posf
    F.save_coarse_pos.__defaults__ = (posf,)
    F.restore.__defaults__ = (fk.wall, None, 0.01)
    if s["blob"] is not None:
        open(db, "wb").write(s["blob"])
    if s["meta"] is not None:
        mt = s["meta"]
        pos = {"lat": float(mt[1]), "lon": float(mt[2]), "alt_m": float(mt[3]), "hacc_m": float(mt[4])} if len(mt) > 1 else None
        json.dump({"utc": mt[0], "entries": 0, "bytes": 0, "position": pos}, open(db + ".json", "w"))
    if s["coarse"] is not None:
        open(posf, "w").write(s["coarse"])
    real_write = F.write_atomic

    def write_atomic(path, data, mode=0o644):
        if path == db:
            trace.append(f"F db {len(data)} {data.hex()}")
        elif path == db + ".json":
            m = json.loads(data)
            p = m["position"]
            trace.append(f"M utc={m['utc']} entries={m['entries']} bytes={m['bytes']} pos=" +
                         (",".join(canon(p[k]) for k in ("lat", "lon", "alt_m", "hacc_m")) if p else "null"))
        elif path == posf:
            trace.append("C " + data.decode().rstrip("\n"))
        real_write(path, data, mode)
    F.write_atomic = write_atomic
    sys.argv = ["f10_reader.py", "--port", "/dev/ttyAMA0", "--baud", "230400", "--db", db if s["db"] else ""]
    try:
        F.main()
        trace.append("E stopped")
    except End:
        trace.append("E end")
    open(out, "w").write("".join(x + "\n" for x in trace))


if __name__ == "__main__":
    if sys.argv[1] == "gen":
        gen(sys.argv[2], sys.argv[3], int(sys.argv[4]))
    elif sys.argv[1] == "py":
        run_py(sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5])
