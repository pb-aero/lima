#!/usr/bin/env python3
"""Parity of the box's collector C (src/cs_store.c, src/cs_json.c) with aeronode's own Python.

The Python side is aeronode's code, not a copy: Collector._should_store, _tally, _base_stream, _content and
_DEDUP_IGNORE are lifted out of src/aeronode/collector.py with ast (the module itself needs paho, SQLite and the rest),
and the MAVLink decoders come from importing src/aeronode/sensors/mavlink_source.py. time.monotonic() is replaced by
each record's own time, the one thing the C takes as an argument.

    parity.py gen  <aeronode src> <mav sample .jsonl.gz> <config.toml> <cases.txt> <expect.txt>
    parity.py check <expect.txt> <got.txt>

cases.txt (read by tests/parity_main.c), one item per line, strings hex-encoded:
    CFG heartbeat dedupe keep_sev            then  DROP <hex>... / EXEMPT <hex>... / RATE <hex> <hz> ... / END
    NEW                                      a new session (begin_recording resets _last_stored/_last_data)
    REC <now> <stream-hex> <nfields>         then nfields F lines; NONE <now> <stream-hex> is data=None
    F <key-hex> n | b 0/1 | i <int> | f <float.hex()> | s <hex> | o <nfields> (then that many F lines)
    REPR <float.hex()>                       print repr(x) as json.dumps writes it
    DEC <stream> <mav_seq> <v>...            decode one MAVLink message of a box stream (fields in DEC_FIELDS order;
                                             ints in decimal, floats as the float32's float.hex()): print json.dumps
    ENC <stream> <seq> <v>...                the same fields as a MAVLink 2 frame (src/box_mavlink.c): print its hex,
                                             against pymavlink's own MAVLink_message.pack (sysid 1, compid 1)
expect.txt / got.txt: one line per REC/NONE ("stored", "dropped_cap", ...) followed by the json.dumps line of the
session record {"ts", "stream", "data", "ts_mono", "boot_id"}; one line per REPR.
"""
import ast
import gzip
import json
import math
import random
import struct
import sys
import types


def hx(s: str) -> str:
    return s.encode().hex() or "-"


# ── aeronode's own store gate, lifted out of collector.py ───────────────────────────────────────────────────────────
def load_gate(src_dir):
    path = f"{src_dir}/aeronode/collector.py"
    tree = ast.parse(open(path).read(), path)
    keep = []
    for node in tree.body:
        if isinstance(node, ast.Assign) and any(getattr(t, "id", "") == "_DEDUP_IGNORE" for t in node.targets):
            keep.append(node)
        if isinstance(node, ast.FunctionDef) and node.name == "_content":
            keep.append(node)
        if isinstance(node, ast.ClassDef) and node.name == "Collector":
            meths = [m for m in node.body if isinstance(m, ast.FunctionDef)
                     and m.name in ("_should_store", "_tally", "_base_stream")]
            assert len(meths) == 3, [m.name for m in meths]
            keep.append(ast.ClassDef(name="Gate", bases=[], keywords=[], body=meths, decorator_list=[]))
    mod = ast.Module(body=keep, type_ignores=[])
    ast.fix_missing_locations(mod)
    clock = types.SimpleNamespace(now=0.0)
    ns = {"time": types.SimpleNamespace(monotonic=lambda: clock.now)}
    exec(compile(mod, path, "exec"), ns)
    return ns["Gate"], clock


class Cfg:
    pass


def collector_cfg(ms, config_toml):
    """the gate's settings as the collector derives them from config.toml"""
    import tomllib
    conf = tomllib.load(open(config_toml, "rb"))
    cc = conf["collector"]
    mv = conf["mavlink"]
    cfg = Cfg()
    cfg.heartbeat = float(cc.get("store_heartbeat_s", 10.0))
    cfg.dedupe = float(cc.get("statustext_dedupe_s", 5.0))
    cfg.keep_sev = int(cc.get("statustext_keep_severity", 3))
    cfg.drop = list(cc.get("drop_streams", []))
    cfg.exempt = list(cc.get("dedupe_exempt_streams", []))
    store_rates = dict(cc.get("store_rates", {}))
    req = dict(mv.get("stream_rates", {}))
    # collector.py _build_mavlink_source: decimate_rates = {s: store_rates.get(s, request_rates.get(s, rate_hz))}
    cfg.rates = {s: float(store_rates.get(s, req.get(s, mv.get("rate_hz", 10)))) for s in ms._STREAM_TO_MTYPE}
    cfg.request = {s: req.get(s, mv.get("rate_hz", 10)) for s in ms._STREAM_TO_MTYPE}
    return cfg


def make_gate(Gate, cfg):
    g = Gate()
    g.aux_sources = []
    g._drop_streams = set(cfg.drop)
    g._dedupe_exempt = set(cfg.exempt)
    g._store_heartbeat_s = cfg.heartbeat
    g._st_dedupe_s = cfg.dedupe
    g._st_keep_sev = cfg.keep_sev
    g.decimate_rates = dict(cfg.rates)
    g._statustext_last = {}
    g._last_stored = {}
    g._last_data = {}
    g._stream_tally = {}
    return g


# ── records ────────────────────────────────────────────────────────────────────────────────────────────────────────
def enc_val(v, out):
    if v is None:
        out.append("n")
    elif isinstance(v, bool):
        out.append(f"b {int(v)}")
    elif isinstance(v, int):
        out.append(f"i {v}")
    elif isinstance(v, float):
        out.append(f"f {v.hex()}")
    elif isinstance(v, str):
        out.append(f"s {hx(v)}")
    elif isinstance(v, dict):
        out.append(f"o {len(v)}")
    else:
        raise TypeError(type(v))


def enc_fields(d, lines):
    for k, v in d.items():
        tail = []
        enc_val(v, tail)
        lines.append(f"F {hx(k)} {tail[0]}")
        if isinstance(v, dict):
            enc_fields(v, lines)


EPOCH_MS = 1765238400000          # 2025-12-09T00:00:00Z: the record times are offsets from it


def iso(now):
    """the collector's _now_iso (datetime.fromtimestamp(ms / 1000, tz=utc).isoformat(timespec="milliseconds")) for
    the whole millisecond the box's clock gives: EPOCH_MS + floor(now * 1000), the same double arithmetic as the C"""
    import datetime
    ms = EPOCH_MS + math.floor(now * 1000.0)
    return datetime.datetime.fromtimestamp(ms / 1000, tz=datetime.timezone.utc).isoformat(timespec="milliseconds")


class Msg(types.SimpleNamespace):
    """a logged message: the sample's harness logged only some fields of each, so a field it did not log reads 0
    (the decoders then run on every message; the values that were logged are the real ones)"""
    def __init__(self, fields):
        super().__init__(**fields)

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        return 0


def mav_records(src_dir, sample, limit):
    sys.path.insert(0, src_dir)
    import aeronode.sensors.mavlink_source as ms
    n = 0
    seq = 0
    with gzip.open(sample, "rt") as f:
        for line in f:
            try:
                r = json.loads(line)
            except ValueError:
                continue
            if r.get("rec") != "msg":
                continue
            ent = ms._DECODERS.get(r["mtype"])
            if ent is None:
                continue
            stream, dec = ent
            try:
                data = ms._sanitize(stream, dec(Msg(r["fields"])))
            except (AttributeError, ValueError, TypeError, KeyError):
                continue
            data["mav_seq"] = r.get("seq", seq)
            seq = (seq + 1) & 255
            yield r["t_mono"], stream, data
            n += 1
            if n >= limit:
                return


def synthetic(rng):
    """the gate's corners: statustext severities and the 512 table, data=None, int/float/bool equality, NaN, a
    counter-only change, the heartbeat, nested dicts, odd strings and a stream with no rate"""
    t = 1000.0
    out = []
    sev_values = [0, 1, 2, 3, 4, 5, 6, 7, None, "missing", 0.0, 3.7, True, False]
    for i in range(400):
        t += rng.choice([0.01, 0.5, 2.0, 4.99, 5.0, 5.01, 7.0])
        sev = rng.choice(sev_values)
        d = {"text": rng.choice(["EKF3 IMU0 is using GPS", "Arming checks", "PreArm: Compass not healthy", ""])}
        if sev != "missing":
            d["severity"] = sev
        out.append((t, "statustext", d))
    for i in range(700):                                   # more than 512 distinct texts: the table clears
        t += 0.001
        out.append((t, "statustext", {"severity": 6, "text": f"msg {i % 600}"}))
    for i in range(300, 600):                              # the same texts again, inside the 5 s window: which of
        t += 0.001                                         # them survived the clear decides stored vs dropped
        out.append((t, "statustext", {"severity": 6, "text": f"msg {i}"}))
    for i in range(300):
        t += rng.choice([0.001, 0.005, 0.0095, 0.0096, 0.01, 0.2, 9.99, 10.0, 10.01, 12.0])
        stream = rng.choice(["wind", "baro", "env", "aoa_ssa", "ekf_status", "custom_x"])
        v = rng.choice([1, 1.0, True, 2, 2.5, float("nan"), None, 0, -0.0, 0.0, 10 ** 18, float(10 ** 18)])
        d = {"a": v, "fc_boot_ms": rng.randrange(10 ** 6), "mav_seq": i & 255}
        if rng.random() < 0.3:
            d["b"] = "x"
        if rng.random() < 0.1:
            d["nest"] = {"k": rng.choice([1, 1.0, "q"])}
        if rng.random() < 0.05:
            out.append((t, stream, None))
        else:
            out.append((t, stream, d))
    # exact corners, on times that are exact in binary: the heartbeat boundary (now - last == 10.0), a None record
    # between two equal ones, and a new session between two equal ones
    t = 4096.0
    out += [(t, "custom_y", {"z": 1}), (t + 10.0, "custom_y", {"z": 1}), (t + 20.0, "custom_y", {"z": 1}),
            (t + 29.5, "custom_y", {"z": 1})]
    out += [(t + 30.0, "custom_z", {"z": 2}), (t + 31.0, "custom_z", None), (t + 32.0, "custom_z", {"z": 2}),
            (t + 33.0, "custom_z", {})]
    out += [(t + 40.0, "custom_w", {"z": 3}), (t + 40.5, "NEW", None), (t + 41.0, "custom_w", {"z": 3}),
            (t + 41.25, "wind", {"z": 4})]
    t += 50
    out.append((t, "NEW", None))
    for i in range(50):
        t += 0.003
        out.append((t, "attitude", {"roll": 1.0, "pitch": 2.0, "s": "é ü \u2603 \U0001F600 \"q\" \\ \n\t\x01\x1f\x7f\r\b\f"}))
    return out


def float_cases(rng):
    xs = [0.0, -0.0, 1.0, -1.0, 0.1, 0.2, 0.3, 1e16, 1e15, 9999999999999998.0, 1e17, 1.5e16, 0.0001, 1e-05,
          0.00012, 123456789.123, 5e-324, 2.2250738585072014e-308, 1.7976931348623157e308, float("inf"),
          float("-inf"), float("nan"), 100.0, 1e22, 1e21, 12345678901234567.0, 0.5, 2.5, 1 / 3, 2 / 3, math.pi]
    for _ in range(20000):
        k = rng.randrange(5)
        if k == 0:
            x = struct.unpack("<d", rng.randbytes(8))[0]
        elif k == 1:
            x = round(rng.uniform(-400, 400), rng.randrange(0, 8))
        elif k == 2:
            x = rng.uniform(-1, 1) * 10 ** rng.randrange(-30, 30)
        elif k == 3:
            x = float(rng.randrange(-10 ** 17, 10 ** 17))
        else:
            x = round(math.degrees(struct.unpack("<f", struct.pack("<f", rng.uniform(-3.2, 3.2)))[0]), 2)
        xs.append(x)
    return xs


# the box's streams: the MAVLink fields each decoder reads, in the order DEC lines carry them (ints marked i)
DEC_FIELDS = {
    "attitude": ("ATTITUDE", "i:time_boot_ms roll pitch yaw rollspeed pitchspeed yawspeed"),
    "attitude_q": ("ATTITUDE_QUATERNION", "i:time_boot_ms q1 q2 q3 q4 rollspeed pitchspeed yawspeed"),
    "ekf_status": ("EKF_STATUS_REPORT", "i:flags velocity_variance pos_horiz_variance pos_vert_variance "
                                        "compass_variance terrain_alt_variance airspeed_variance"),
    "wind": ("WIND", "direction speed speed_z"),
    "vfr_hud": ("VFR_HUD", "airspeed groundspeed i:heading i:throttle alt climb"),
    "global_position": ("GLOBAL_POSITION_INT", "i:time_boot_ms i:lat i:lon i:alt i:relative_alt i:vx i:vy i:vz i:hdg"),
}
INT_RANGE = {"time_boot_ms": (0, 2 ** 32 - 1), "flags": (0, 65535), "heading": (-32768, 32767), "throttle": (0, 65535),
             "lat": (-2 ** 31, 2 ** 31 - 1), "lon": (-2 ** 31, 2 ** 31 - 1), "alt": (-2 ** 31, 2 ** 31 - 1),
             "relative_alt": (-2 ** 31, 2 ** 31 - 1), "vx": (-32768, 32767), "vy": (-32768, 32767),
             "vz": (-32768, 32767), "hdg": (0, 65535)}


def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def dec_cases(ms, rng, n):
    """random MAVLink field values (float32), weighted to the corners: NaN/inf/-0, angles past +-pi, values whose
    rounding sits on a half, vfr_hud climb at its +-60 clamp, hdg 65535, integer extremes"""
    lines, expect = [], []
    specials = [0.0, -0.0, float("nan"), float("inf"), float("-inf"), 60.0, -60.0, 60.004, 60.005, -60.005, 60.01,
                math.pi, -math.pi, 2 * math.pi, 1e-9, 3.4e38]
    for i in range(n):
        stream = rng.choice(list(DEC_FIELDS))
        mtype, spec = DEC_FIELDS[stream]
        vals, toks = {}, []
        for f in spec.split():
            if f.startswith("i:"):
                f = f[2:]
                lo, hi = INT_RANGE[f]
                v = rng.choice([lo, hi, 0, 65535 if hi >= 65535 else hi, rng.randint(lo, hi), rng.randint(-1000, 1000)
                                if lo < 0 else rng.randint(0, 1000)])
                v = max(lo, min(hi, v))
                toks.append(str(v))
            else:
                k = rng.randrange(6)
                if k == 0:
                    v = rng.choice(specials)
                elif k == 1:
                    v = rng.uniform(-4, 4)
                elif k == 2:
                    v = rng.uniform(-80, 80)
                elif k == 3:
                    v = round(rng.uniform(-400, 400), rng.randrange(0, 4)) + rng.choice([0, 0.005, -0.005, 5e-5])
                elif k == 4:
                    v = rng.uniform(-1, 1) * 10 ** rng.randrange(-8, 6)
                else:
                    v = struct.unpack("<f", rng.randbytes(4))[0]
                v = f32(v)
                if math.isnan(v):
                    v = float("nan")       # the one NaN float.hex() can say ("nan"): C reads back the same bits
                toks.append(v.hex())
            vals[f] = v
        seq = rng.randrange(256)
        lines.append(f"DEC {stream} {seq} " + " ".join(toks))
        st, dec = ms._DECODERS[mtype]
        assert st == stream, (st, stream)
        data = ms._sanitize(stream, dec(Msg(vals)))
        data["mav_seq"] = seq
        expect.append(json.dumps(data))
        if stream in ENC_MSG:
            lines.append(f"ENC {stream} {seq} " + " ".join(toks))
            expect.append(pymav_frame(stream, vals, seq).hex())
    return lines, expect


# the box streams the vault rows come from, as pymavlink names their messages
ENC_MSG = {"attitude": "attitude", "global_position": "global_position_int", "vfr_hud": "vfr_hud",
           "ekf_status": "ekf_status_report"}
_PYMAV = {}


def pymav_frame(stream, vals, seq):
    if not _PYMAV:
        from pymavlink.dialects.v20 import ardupilotmega as mav
        _PYMAV["mod"] = mav
        _PYMAV["link"] = mav.MAVLink(None, srcSystem=1, srcComponent=1)
    mav, link = _PYMAV["mod"], _PYMAV["link"]
    msg = getattr(mav, f"MAVLink_{ENC_MSG[stream]}_message")(**vals)
    link.seq = seq
    return bytes(msg.pack(link))


def gen(src_dir, sample, config_toml, cases_path, expect_path):
    rng = random.Random(20261209)
    Gate, clock = load_gate(src_dir)
    sys.path.insert(0, src_dir)
    import aeronode.sensors.mavlink_source as ms

    cfg = collector_cfg(ms, config_toml)

    lines = [f"CFG {cfg.heartbeat.hex()} {cfg.dedupe.hex()} {cfg.keep_sev}"]
    lines += [f"DROP {hx(s)}" for s in cfg.drop]
    lines += [f"EXEMPT {hx(s)}" for s in cfg.exempt]
    lines += [f"RATE {hx(s)} {hz.hex()}" for s, hz in cfg.rates.items()]
    lines.append("END")

    g = make_gate(Gate, cfg)
    expect = []
    recs = list(mav_records(src_dir, sample, 60000))
    t0 = recs[0][0]
    recs = [(t - t0 + 10.0, s, d) for t, s, d in recs] + synthetic(rng)
    for now, stream, data in recs:
        if stream == "NEW":
            lines.append("NEW")
            g._last_stored = {}
            g._last_data = {}
            continue
        if data is None:
            lines.append(f"NONE {now.hex()} {hx(stream)}")
        else:
            lines.append(f"REC {now.hex()} {hx(stream)} {len(data)}")
            enc_fields(data, lines)
        clock.now = now
        seen = []
        g._tally = lambda st, outcome: seen.append(outcome)    # every path of _should_store tallies its outcome once
        stored = g._should_store(stream, data)
        assert len(seen) == 1 and (seen[0] == "stored") == stored, (seen, stored)
        expect.append(seen[0])
        # the session line, as collector.on_message writes it (BOOT_ID is None off Linux, as on the box)
        expect.append(json.dumps({"ts": iso(now), "stream": stream, "data": data, "ts_mono": now, "boot_id": None}))
    for x in float_cases(rng):
        lines.append(f"REPR {x.hex()}")
        expect.append(json.dumps(x))
    dl, de = dec_cases(ms, rng, 30000)
    lines += dl
    expect += de
    open(cases_path, "w").write("\n".join(lines) + "\n")
    open(expect_path, "w").write("\n".join(expect) + "\n")
    n_rec = sum(1 for l in lines if l.startswith(("REC", "NONE")))
    outs = expect[0:2 * n_rec:2]
    n_enc = sum(1 for l in dl if l.startswith("ENC"))
    print(f"parity gen: {n_rec} records, {len(expect) - 2 * n_rec - len(dl)} floats, {len(dl) - n_enc} decodes, "
          f"{n_enc} frames; outcomes "
          + ", ".join(f"{k} {outs.count(k)}" for k in ("stored", "dropped_dup", "dropped_cap", "dropped_list")))


def check(expect_path, got_path):
    e = open(expect_path).read().splitlines()
    g = open(got_path).read().splitlines()
    bad = [(i, a, b) for i, (a, b) in enumerate(zip(e, g)) if a != b]
    if len(e) != len(g):
        bad.append((min(len(e), len(g)), f"{len(e)} lines", f"{len(g)} lines"))
    for i, a, b in bad[:5]:
        print(f"  line {i + 1}:\n    python: {a[:300]}\n    C:      {b[:300]}")
    print(f"parity: {len(e)} lines, {len(bad)} differ -> {'PASS' if not bad else 'FAIL'}")
    return 0 if not bad else 1


if __name__ == "__main__":
    if sys.argv[1] == "gen":
        gen(*sys.argv[2:7])
    else:
        sys.exit(check(sys.argv[2], sys.argv[3]))
