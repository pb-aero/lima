#!/usr/bin/env python3
"""Grade src/vault_mav.c against aeronode's own Python, end to end.

  ref.py <refdir> <test binary> <seed> <n_frames>        exit 0 = every byte agrees

<refdir> holds aeronode's files at the pinned commit (run.sh fetches them with git show):
  ms/mavlink_source.py ms/protocol.py   the collector's decode + its MQTT message
  scripts/aerovault_service.py ...      Router + RateGate (the vault's rate gate)
  scripts/vault2/vault2*.py landing.py  pack_row, V2_RATES, EVENT_STREAMS, is_fc_gps

The Python side is the path a row took on BB2 (6X -> collector -> MQTT -> vault2_service.mqtt_feed), run for real:
pymavlink parses the same byte chunks the C parser is fed; each message goes through mavlink_source's decoder and
_sanitize, plus mav_seq, as the collector does; protocol.make_msg JSON-encodes it as the MQTT payload; Router.route
(with the RateGate on V2_RATES) gates it; then mqtt_feed's row branch: pack_row for a row stream, the EVENT JSON for
statustext. The C side is one call per chunk. Each record is compared: type, time, bytes; and what the landing lock is
handed for every gps_raw the gate kept.

Also: vm_pyround against Python's round(x, n), and vm_interval_frame against pymavlink's COMMAND_LONG.
"""
from __future__ import annotations

import json
import math
import os
import random
import struct
import subprocess
import sys

REF, BIN, SEED, N = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
sys.path[:0] = [os.path.join(REF, "scripts", "vault2"), os.path.join(REF, "scripts"), os.path.join(REF, "ms")]
import mavlink_source as MS  # noqa: E402
import protocol as P  # noqa: E402
import aerovault_service as S1  # noqa: E402
import vault2 as V  # noqa: E402
import vault2_service as VS  # noqa: E402
import landing as L  # noqa: E402
from pymavlink.dialects.v20 import ardupilotmega as M2  # noqa: E402
from pymavlink.dialects.v10 import ardupilotmega as M1  # noqa: E402

rng = random.Random(SEED)
NAN, INF = float("nan"), float("inf")
fails = 0
DAMAGE = float(os.environ.get("VM_DAMAGE", "0.02"))


def f32(x: float) -> float:
    return struct.unpack("<f", struct.pack("<f", x))[0]


def fl(lo: float, hi: float) -> float:
    """A float32 field: mostly ordinary, often dyadic (exact ties for round(x, n)), sometimes NaN / inf / huge."""
    r = rng.random()
    if r < 0.04:
        return rng.choice([NAN, INF, -INF, 0.0, -0.0, 1e30, -1e30, 3.0e38, 1e-30])
    if r < 0.30:
        return rng.randint(int(lo * 64), int(hi * 64)) / 64.0
    if r < 0.36:   # near a rounding or clamp edge
        return f32(rng.choice([59.995, 60.004, 60.005, -60.005, 60.0, -60.0, 2.675, 0.0005, 655.355, 655.36, 65.5355]))
    return f32(rng.uniform(lo, hi))


def ang() -> float:
    r = rng.random()
    if r < 0.04:
        return rng.choice([NAN, INF, -INF, -0.0, 1e30])
    if r < 0.10:   # just under 2 pi / just below 0: yaw % 360 then round(., 2) can give 360.0
        return f32(rng.choice([2 * math.pi - 1e-6, -1e-7, -1e-9, math.pi, -math.pi, 6.28318]))
    return f32(rng.uniform(-3.3, 3.3))


def iv(bits: int, signed: bool) -> int:
    lo, hi = (-(1 << (bits - 1)), (1 << (bits - 1)) - 1) if signed else (0, (1 << bits) - 1)
    r = rng.random()
    if r < 0.15:
        return rng.choice([lo, hi, 0, 1, -1 if signed else 2])
    if r < 0.6:
        return rng.randint(max(lo, -100000), min(hi, 100000))
    return rng.randint(lo, hi)


def text() -> bytes:
    pool = [b" ", b"\t", b"\n", b"\r", b"\x0b", b"\x0c", b"\x1c", b"\x1f", b'"', b"\\", b"\x01", b"\x08", b"\x7f",
            b"\x80", b"\xff", b"\xc3\xa9", b"a", b"Z", b"0", b"EKF3 IMU0 is using GPS", b"PreArm: ", b"\x00"]
    t = b"".join(rng.choice(pool) for _ in range(rng.randint(0, 30)))
    return t[:50]


def message():
    k = rng.choices(["att", "gps", "baro", "gpos", "vfr", "vib", "sys", "ekf", "text", "hb", "rawimu"],
                    [25, 8, 10, 6, 6, 4, 3, 3, 4, 2, 3])[0]
    if k == "att":
        return "attitude", dict(time_boot_ms=iv(32, False), roll=ang(), pitch=ang(), yaw=ang(), rollspeed=ang(),
                                pitchspeed=ang(), yawspeed=ang())
    if k == "gps":
        return "gps_raw_int", dict(time_usec=rng.randrange(1 << 40), fix_type=rng.randint(0, 6),
                                   lat=iv(32, True), lon=iv(32, True), alt=iv(32, True), eph=iv(16, False),
                                   epv=iv(16, False), vel=rng.choice([65535, iv(16, False), rng.randint(0, 9000)]),
                                   cog=rng.choice([65535, iv(16, False), rng.randint(0, 35999)]),
                                   satellites_visible=rng.choice([rng.randint(0, 30), iv(8, False)]),
                                   alt_ellipsoid=iv(32, True), h_acc=rng.choice([0, iv(32, False), rng.randint(0, 20000)]),
                                   v_acc=rng.choice([0, iv(32, False)]), vel_acc=iv(32, False), hdg_acc=iv(32, False),
                                   yaw=iv(16, False))
    if k == "baro":
        return "scaled_pressure", dict(time_boot_ms=iv(32, False), press_abs=fl(200, 1100), press_diff=fl(-5, 5),
                                       temperature=iv(16, True), temperature_press_diff=iv(16, True))
    if k == "gpos":
        return "global_position_int", dict(time_boot_ms=iv(32, False), lat=iv(32, True), lon=iv(32, True),
                                           alt=iv(32, True), relative_alt=iv(32, True), vx=iv(16, True),
                                           vy=iv(16, True), vz=iv(16, True), hdg=iv(16, False))
    if k == "vfr":
        return "vfr_hud", dict(airspeed=fl(0, 120), groundspeed=fl(-1, 120), alt=fl(-500, 9000), climb=fl(-70, 70),
                               heading=iv(16, True), throttle=rng.choice([rng.randint(0, 100), iv(16, False)]))
    if k == "vib":
        return "vibration", dict(time_usec=rng.randrange(1 << 40), vibration_x=fl(-1, 80), vibration_y=fl(0, 80),
                                 vibration_z=fl(0, 80), clipping_0=iv(32, False), clipping_1=iv(32, False),
                                 clipping_2=iv(32, False))
    if k == "sys":
        return "sys_status", dict(onboard_control_sensors_present=iv(32, False),
                                  onboard_control_sensors_enabled=iv(32, False),
                                  onboard_control_sensors_health=iv(32, False), load=iv(16, False),
                                  voltage_battery=iv(16, False), current_battery=iv(16, True), drop_rate_comm=0,
                                  errors_comm=0, errors_count1=0, errors_count2=0, errors_count3=0, errors_count4=0,
                                  battery_remaining=rng.randint(-1, 100))
    if k == "ekf":
        return "ekf_status_report", dict(flags=iv(16, False), velocity_variance=fl(-1, 70),
                                         pos_horiz_variance=fl(0, 70), pos_vert_variance=fl(0, 70),
                                         compass_variance=fl(0, 2), terrain_alt_variance=fl(0, 2),
                                         airspeed_variance=fl(0, 2))
    if k == "text":
        return "statustext", dict(severity=rng.randint(0, 255), text=text(), id=iv(16, False),
                                  chunk_seq=rng.randint(0, 255))
    if k == "hb":
        return "heartbeat", dict(type=1, autopilot=3, base_mode=81, custom_mode=0, system_status=4,
                                 mavlink_version=3)
    return "raw_imu", dict(time_usec=1, xacc=1, yacc=2, zacc=3, xgyro=4, ygyro=5, zgyro=6, xmag=7, ymag=8, zmag=9)


def frames():
    """[(t_us, bytes, damaged)] one per message."""
    m2 = M2.MAVLink(None, srcSystem=1, srcComponent=1)
    m1 = M1.MAVLink(None, srcSystem=1, srcComponent=1)
    ms = M2.MAVLink(None, srcSystem=1, srcComponent=1)    # signed MAVLink 2: 13 more bytes after the CRC
    ms.signing.secret_key, ms.signing.link_id, ms.signing.sign_outgoing = bytes(range(32)), 3, True
    ms.signing.timestamp = 1_000_000
    t, out, corrupt, v1 = 1_000_000, [], 0, 0
    for _ in range(N):
        name, kw = message()
        r = rng.random()
        t += rng.choice([0, rng.randint(0, 2000), rng.randint(0, 60000), rng.randint(0, 400)]) if r < 0.995 \
            else rng.randint(1_000_000, 5_000_000)          # a pause: the gate restarts its schedule
        r = rng.random()
        if r < 0.08:                                         # a MAVLink 1 frame (no extension fields)
            mod, mav = M1, m1
            v1 += 1
        else:
            mod, mav = M2, (ms if r < 0.12 else m2)
        mav.seq = rng.randrange(256)
        cls = getattr(mod, f"MAVLink_{name}_message")
        b = bytearray(cls(**{k: v for k, v in kw.items() if k in cls.fieldnames}).pack(mav))
        dmg = rng.random() < DAMAGE
        if dmg:   # one bit flipped after the start byte; often the length or flags, which move where the frame ends
            end = len(b) - (13 if b[0] == 0xFD and b[2] & 1 else 0)   # a signature is not under the CRC: no key, no check
            i = rng.choice([1, 1, 1, 2, rng.randrange(1, end), rng.randrange(1, end), rng.randrange(1, end)])
            b[i] ^= 1 << rng.randrange(8)
            corrupt += 1
        out.append((t, bytes(b), dmg))
    return out, corrupt, v1


PAD = bytes(280)   # longer than any frame a damaged header can claim: the C settles it inside the same chunk


def chunks(fr):
    """[(t_us, bytes for C, bytes for Python)]: the frames grouped / split the way a serial ring hands them over.
    A damaged frame comes with 1-3 frames right behind it and PAD: the C must resync byte by byte and still hand on
    those frames (a parser that skips a bad frame's claimed length loses them); the Python is given the good frames
    only (pymavlink skips the claimed length, so it cannot be the reference here). Junk between frames: C only."""
    out, i = [], 0
    while i < len(fr):
        r = rng.random()
        if fr[i][2]:
            k = min(len(fr) - i, rng.randint(2, 4))
            g = fr[i:i + k]
            out.append((g[-1][0], b"".join(b for _, b, _ in g) + PAD, b"".join(b for _, b, d in g if not d)))
            i += k
        elif r < 0.01:
            out.append((fr[i][0], bytes(rng.randrange(256) for _ in range(rng.randint(1, 40))) + PAD, b""))
        elif r < 0.15 and i + 3 < len(fr) and not any(d for _, _, d in fr[i:i + 4]):
            k = rng.randint(2, 4)
            b = b"".join(b for _, b, _ in fr[i:i + k])
            out.append((fr[i + k - 1][0], b, b))
            i += k
        elif r < 0.30 and len(fr[i][1]) > 2:
            t, b, _ = fr[i]
            c = rng.randrange(1, len(b))
            t0 = max(0, t - rng.randint(0, 900))
            out += [(t0, b[:c], b[:c]), (t, b[c:], b[c:])]
            i += 1
        else:
            out.append((fr[i][0], fr[i][1], fr[i][1]))
            i += 1
    return out


def python_side(ch):
    """aeronode's path, chunk by chunk."""
    mav = M2.MAVLink(None)
    mav.robust_parsing = True
    router = S1.Router(S1.RateGate({**VS.V2_RATES}, default=VS.OTHER_RATE))
    recs, gps, raised = [], [], {}
    for t_us, _c, b in ch:
        now = t_us / 1e6
        for msg in mav.parse_buffer(b) or []:
            mtype = msg.get_type()
            entry = MS._DECODERS.get(mtype)
            if mtype == "BAD_DATA" or entry is None:
                continue
            sensor, decoder = entry
            try:                                          # MAVLinkSource._recv_loop
                data = MS._sanitize(sensor, decoder(msg))
                data["mav_seq"] = msg.get_seq()
            except (AttributeError, ValueError):
                continue
            payload = P.make_msg(sensor, data).encode()   # collector -> MQTT
            for kind, x in router.route(sensor, payload, now):   # vault2_service.mqtt_feed.on_message
                if kind != "row":
                    continue
                s, d = x["s"], x["d"]
                if L.is_fc_gps(s):
                    gps.append((t_us, d))
                if s in V.STREAM_TYPE and s != "health" and isinstance(d, dict):
                    try:
                        recs.append((t_us, V.STREAM_TYPE[s], V.pack_row(s, d)))
                    except (ValueError, OverflowError):   # int(round(nan)), round(inf): the row is lost
                        raised[s] = raised.get(s, 0) + 1
                elif s in VS.EVENT_STREAMS:
                    recs.append((t_us, V.T_EVENT, json.dumps({"kind": s, **(d if isinstance(d, dict) else {"d": d})},
                                                             separators=(",", ":"), default=str)[:4000].encode()))
    return recs, gps, raised


def same(what, a, b, show=3):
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
    fr, corrupt, v1 = frames()
    ch = chunks(fr)
    blob = b"".join(struct.pack("<qI", t, len(b)) + b for t, b, _p in ch)
    res = subprocess.run([BIN, "feed"], input=blob, capture_output=True, check=True)
    c_rec, c_gps, c_stat = [], [], {}
    for line in res.stdout.decode().splitlines():
        p = line.split()
        if p[0] == "R":
            c_rec.append((int(p[1]), int(p[2]), bytes.fromhex(p[3]) if len(p) > 3 else b""))
        elif p[0] == "G":
            o = [None if v == "-" else float.fromhex(v) for v in p[4:7]]
            c_gps.append((int(p[1]), int(p[2]), int(p[3]), *o))
        elif p[0] == "S":
            c_stat[p[1]] = p[2:]
    py_rec, py_gps, raised = python_side(ch)
    py_g = [(t, d.get("fix_type"), d.get("satellites"), d.get("alt_msl_m"), d.get("gps_groundspeed_kt"),
             d.get("h_acc_m")) for t, d in py_gps]
    print(f"vault_mav seed {SEED}: {len(fr)} frames ({v1} MAVLink 1, {corrupt} damaged) in {len(ch)} chunks")
    same("records (type, time, bytes)", py_rec, c_rec)
    same("landing-lock gps rows", py_g, c_gps)
    by = {}
    for _, ty, _b in py_rec:
        by[ty] = by.get(ty, 0) + 1
    names = {V.STREAM_TYPE[s]: s for s in V.STREAM_TYPE}
    print("  kept: " + ", ".join(f"{names.get(k, 'event')} {v}" for k, v in sorted(by.items())))
    c_raised = {s: int(v[2]) for s, v in c_stat.items() if len(v) == 3 and int(v[2])}
    print(f"  lost at pack_row (NaN/inf): python {raised}  C {c_raised}")
    if raised != c_raised:
        global fails
        fails += 1
        print("  lost-row counts DIFFER")
    print(f"  C parser: frames {c_stat['frames'][0]} bad_crc {c_stat['bad_crc'][0]} unknown {c_stat['unknown'][0]} "
          f"junk {c_stat['junk'][0]}")

    # round(x, n)
    xs = []
    for _ in range(max(2000, N)):
        nd = rng.randint(0, 8)
        r = rng.random()
        if r < 0.3:
            x = rng.randint(-10**6, 10**6) / 2 ** rng.randint(1, 12)            # exact binary: real ties
        elif r < 0.5:
            x = (rng.randint(-10**7, 10**7) + 0.5) / 10 ** nd                   # a decimal tie, not exact in binary
        elif r < 0.55:
            x = rng.choice([NAN, INF, -INF, 0.0, -0.0, 1e300, -1e16, 4.5e13, 2.675, 0.125, 0.375, 1.0000000000000002])
        else:
            x = rng.uniform(-1e6, 1e6) * 10 ** rng.randint(-8, 3)
        xs.append((x, nd))
    res = subprocess.run([BIN, "round"], input="".join(f"{x!r} {nd}\n" for x, nd in xs).encode(),
                         capture_output=True, check=True)
    got = [float.fromhex(v) for v in res.stdout.decode().split()]
    want = [round(x, nd) for x, nd in xs]
    bad = [(x, nd, w, g) for (x, nd), w, g in zip(xs, want, got)
           if not (w == g and math.copysign(1, w) == math.copysign(1, g)) and not (math.isnan(w) and math.isnan(g))
           and not (abs(x) * 10 ** nd >= 2 ** 52)]
    big = sum(1 for x, nd in xs if math.isfinite(x) and abs(x) * 10 ** nd >= 2 ** 52)
    print(f"  vm_pyround vs round(x, n): {len(xs) - len(bad)}/{len(xs)} agree "
          f"({big} past 2^52 returned unrounded: they clamp in every row field)")
    for b in bad[:3]:
        print(f"    x={b[0]!r} n={b[1]} python {b[2]!r} C {b[3]!r}")
    if bad:
        fails += 1

    # SET_MESSAGE_INTERVAL
    ok = 0
    for _ in range(200):
        msgid, iv_us, seq = rng.choice([30, 24, 29, 33, 74, 241, 1, 193, 253]), rng.choice([40000, 200000, 1e6, -1, 0]), \
            rng.randrange(256)
        sysid, comp, ts, tc = rng.randrange(256), rng.randrange(256), rng.randrange(256), rng.randrange(256)
        mav = M2.MAVLink(None, srcSystem=sysid, srcComponent=comp)
        mav.seq = seq
        want = M2.MAVLink_command_long_message(ts, tc, 511, 0, float(msgid), float(iv_us), 0, 0, 0, 0, 0).pack(mav)
        got = subprocess.run([BIN, "interval", str(msgid), repr(float(iv_us)), str(seq), str(sysid), str(comp), str(ts),
                              str(tc)], capture_output=True, check=True).stdout.decode().strip()
        ok += bytes.fromhex(got) == bytes(want)
    print(f"  SET_MESSAGE_INTERVAL frames vs pymavlink: {ok}/200 agree")
    if ok != 200:
        fails += 1

    # the health row (the CM5 fills it from Zephyr's own counters; None -> 0, as vault2_service.health_feed's dict)
    def hv(lo, hi):
        r = rng.random()
        if r < 0.15:
            return None
        if r < 0.2:
            return rng.choice([NAN, INF, -INF, -0.0, 1e300, -1e300])
        if r < 0.4:
            return rng.randint(int(lo * 100), int(hi * 100)) / 100 + rng.choice([0, 0.005, -0.005, 0.0005, 0.05])
        return rng.uniform(lo, hi)
    cases = [(hv(-400, 400), hv(-10, 7000), hv(-70, 70), rng.choice([0, 1, 0x50005, 2**32 - 1, rng.randrange(2**32)]))
             for _ in range(5000)]
    lines = "".join(f"{int(t is not None)} {0.0 if t is None else t!r} {int(c is not None)} {0.0 if c is None else c!r} "
                    f"{int(e is not None)} {0.0 if e is None else e!r} {thr}\n" for t, c, e, thr in cases)
    got = subprocess.run([BIN, "health"], input=lines.encode(), capture_output=True, check=True).stdout.decode().split()
    ok = 0
    for (t, c, e, thr), g in zip(cases, got):
        try:
            want = V.pack_row("health", {"temp_c": t, "cpu_pct": c, "ext5v_v": e, "throttled": thr}).hex()
        except (ValueError, OverflowError):
            want = "ERR"                       # a NaN or inf: pack_row raises, so the row is lost
        ok += g == want
    print(f"  health rows vs vault2.pack_row: {ok}/{len(cases)} agree")
    if ok != len(cases) or len(got) != len(cases):
        fails += 1
    print("PASS" if not fails else f"FAIL ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
