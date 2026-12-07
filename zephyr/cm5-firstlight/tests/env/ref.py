"""ref.py — checks tests/env/test.c's output, case by case, against:

  CO       co_logger.py's own read_ain0/read_auto (imported from the repo, smbus2 stubbed, time.sleep a no-op) and the
           data dict its main loop builds (those six lines transcribed below: main() itself loops forever);
  charger  bq25798_logger.py's own setup() and sample();
  BME690   (a) the calibration decoded from the register bytes by the DATASHEET's tables 13-16 addresses (the C uses
           the Bosch API's coefficient-array indices: two sources), (b) a Python transcription of the Bosch API's
           floating-point calc_* (numpy float32 wherever the API computes in float), bit for bit, and (c) the
           datasheet's INTEGER formulas, within their resolution, for plausible readings;
  MAVLink  pymavlink parses the NAMED_VALUE_FLOAT frame (CRC included) back to the same name, value, time and ids.

  python3 ref.py <scripts dir> <test binary> <seed> <cases> <max_read>
"""
import contextlib
import errno
import importlib.util
import io
import json
import subprocess
import sys
import types

import numpy as np

f32 = np.float32


def load(path, name):
    sys.modules.setdefault("smbus2", types.SimpleNamespace(SMBus=None))
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    m.time = types.SimpleNamespace(sleep=lambda s: None, time=lambda: 0.0, monotonic=lambda: 0.0)
    return m


ADS_FSR = [6.144, 4.096, 2.048, 1.024, 0.512, 0.256, 0.256, 0.256]


class Bus:
    """smbus2's three calls the loggers use, over the same device models test.c has."""

    def __init__(self, case):
        self.volts, self.busy = case["volts"], case["busy"]
        self.k = 0
        self.poll = 0
        self.conv = 0
        self.polls = 0
        self.bq = bytearray.fromhex(case["bq"])
        self.writes = []

    def write_i2c_block_data(self, addr, reg, data):
        self.writes.append([addr, reg, *data])
        if addr == 0x48 and reg == 0x01 and len(data) == 2:
            pga = (data[0] >> 1) & 7
            x = self.volts[self.k] if self.k < len(self.volts) else 0.0
            raw = int(x / ADS_FSR[pga] * 32768.0)
            self.conv = max(-32768, min(32767, raw))
            self.poll = self.busy[self.k] if self.k < len(self.busy) else 0
            self.k += 1
        elif addr == 0x6B:
            self.bq[reg:reg + len(data)] = bytes(data)

    def write_byte_data(self, addr, reg, v):
        self.write_i2c_block_data(addr, reg, [v])

    def read_i2c_block_data(self, addr, reg, n):
        if addr == 0x48:
            if reg == 0x01:
                self.polls += 1
                b = [0x05 if self.poll > 0 else 0x85, 0x83]
                self.poll = max(0, self.poll - 1)
                return b[:n]
            c = self.conv & 0xFFFF
            return [c >> 8, c & 0xFF][:n]
        if addr == 0x6B:
            return list(self.bq[reg:reg + n])
        raise OSError(errno.ENXIO, "no device")


# ── BME690 ──────────────────────────────────────────────────────────────────────────────────────────────────────
def s8(b): return b - 256 if b & 0x80 else b
def s16(v): return v - 65536 if v & 0x8000 else v
def s12(v): return v - 4096 if v > 2047 else v
def le(R, lo, hi): return R[lo] | R[hi] << 8


def calib_datasheet(R):
    """BST-BME690-DS001-04 tables 13-16 (register addresses), signedness from the API's bme69x_calib_data."""
    c = dict(
        t1=le(R, 0xE9, 0xEA), t2=le(R, 0x8A, 0x8B), t3=s8(R[0x8C]),
        p1=le(R, 0x94, 0x95), p2=le(R, 0x96, 0x97), p3=s8(R[0x98]), p4=s8(R[0x99]),
        p5=s16(le(R, 0x8E, 0x8F)), p6=s16(le(R, 0x90, 0x91)), p7=s8(R[0x92]), p8=s8(R[0x93]),
        p9=s16(le(R, 0x9C, 0x9D)), p10=s8(R[0x9E]), p11=s8(R[0x9F]),
        h1=s12(R[0xE3] << 4 | (R[0xE2] & 0x0F)), h2=s8(R[0xE4]), h3=R[0xE6], h4=s8(R[0xE5]),
        h5=s12(R[0xE1] << 4 | R[0xE2] >> 4), h6=R[0xE7],
        g1=s8(R[0xED]), g2=s16(le(R, 0xEB, 0xEC)), g3=s8(R[0xEE]),
        rhr=(R[0x02] & 0x30) >> 4, rhv=s8(R[0x00]), rse=int(s8(R[0x04] & 0xF0) / 16))
    return c


CAL_ORDER = ["t1", "t2", "t3", "p1", "p2", "p3", "p4", "p5", "p6", "p7", "p8", "p9", "p10", "p11",
             "h1", "h2", "h3", "h4", "h5", "h6", "g1", "g2", "g3", "rhr", "rhv", "rse"]


def api_temp(c, adc):
    do1 = c["t1"] << 8
    dtk1 = c["t2"] / float(1 << 30)
    dtk2 = c["t3"] / float(1 << 48)
    cf = float(adc) - float(do1)
    return f32((cf * dtk1) + cf * cf * dtk2)


def api_press(c, adc, t):
    t = float(t)
    o = c["p1"] * 8
    tk10, tk20, tk30 = c["p2"] / 2.0 ** 6, c["p3"] / 2.0 ** 8, c["p4"] / 2.0 ** 15
    s = (c["p5"] - 2.0 ** 14) / 2.0 ** 20
    tk1s, tk2s, tk3s = (c["p6"] - 2.0 ** 14) / 2.0 ** 29, c["p7"] / 2.0 ** 32, c["p8"] / 2.0 ** 37
    nls, tknls = c["p9"] / 2.0 ** 48, c["p10"] / 2.0 ** 48
    nls3 = c["p11"] / (2.0 ** 35 * 2.0 ** 30)
    a = float(adc)
    tmp1 = float(o) + (tk10 * t) + (tk20 * t * t) + (tk30 * t * t * t)
    tmp2 = a * (s + (tk1s * t) + (tk2s * t * t) + (tk3s * t * t * t))
    tmp3 = a * a * (nls + (tknls * t))
    tmp4 = a * a * a * nls3
    return f32(tmp1 + tmp2 + tmp3 + tmp4)


def api_hum(c, adc, t):
    x = float(f32(f32(t) * f32(5120)) - f32(76800))
    oh = c["h1"] * 64.0
    sh = c["h5"] / 65536.0
    tk10h = c["h2"] / 16384.0
    tk1sh, tk2sh = c["h4"] / 2.0 ** 26, c["h3"] / 2.0 ** 26
    hlin2 = c["h6"] / 2.0 ** 19
    hoff = float(adc) - (oh + tk10h * x)
    hsens = hoff * sh * (1 + (tk1sh * x) + (tk1sh * tk2sh * x * x))
    h = hsens * (1 - hlin2 * hsens)
    h = 0.0 if h < 0.0 else 100.0 if h >= 100.0 else h
    return f32(h)


def api_gas(adc, rng):
    var1 = 262144 >> rng
    var2 = 4096 + (adc - 512) * 3
    return f32(f32(1000000.0) * f32(var1)) / f32(var2)


def api_res_heat(c, temp, amb):
    temp = min(temp, 400)
    v1 = (f32(c["g1"]) / f32(16.0)) + f32(49.0)
    v2 = ((f32(c["g2"]) / f32(32768.0)) * f32(0.0005)) + f32(0.00235)
    v3 = f32(c["g3"]) / f32(1024.0)
    v4 = v1 * (f32(1.0) + (v2 * f32(temp)))
    v5 = v4 + (v3 * f32(amb))
    r = f32(3.4) * ((v5 * (f32(4) / (f32(4) + f32(c["rhr"]))) * (f32(1) / (f32(1) + (f32(c["rhv"]) * f32(0.002))))) - f32(25))
    return int(r), float(r)


def tdiv(a, b):
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b > 0) else -q


def ds_int(c, at, ap, ah):
    """The datasheet's integer formulas (§3.5): T in 0.01 C, P in 0.01 Pa, RH in 1/1024 %. Raw values are the API's
    24-bit ones, so the datasheet's '<< 4' of a 20-bit value is already done. Written as meant where the printed C
    has operator-precedence slips: (tem_comp << 8) - 128, and partial_data2 + (par_p9 << 16)."""
    pd1 = at - 256 * c["t1"]
    pd5 = pd1 * c["t2"] * 262144 + pd1 * pd1 * c["t3"]
    t_lin = tdiv(pd5, 4294967296)
    tc = tdiv(t_lin * 25, 16384)
    pd1 = t_lin * t_lin
    pd2 = pd1 >> 6
    pd3 = (pd2 * t_lin) >> 8
    offset = (c["p1"] << 47) + ((c["p4"] * pd3) >> 5) + ((c["p3"] * pd1) << 4) + ((c["p2"] * t_lin) << 22)
    sens = ((c["p5"] - 16384) << 46) + ((c["p8"] * pd3) >> 5) + ((c["p7"] * pd1) << 2) + (((c["p6"] - 16384) * t_lin) << 21)
    q1 = (sens >> 24) * ap
    q3 = c["p10"] * t_lin + (c["p9"] << 16)
    q4 = (q3 * ap) >> 13
    q5 = ((ap * tdiv(q4, 10)) >> 9) * 10
    q2 = (c["p11"] * ap * ap) >> 16
    q3 = (q2 * ap) >> 7
    p = tdiv(offset, 4) + q1 + q5 + q3
    pc = (p * 25) >> 40 if p >= 0 else None
    t_fine = tdiv((tc << 8) - 128, 5)
    x = t_fine - 76800
    v = ((((ah << 14) - (c["h1"] << 20) - (c["h2"] * x)) + 16384) >> 15) * \
        (((((((x * c["h4"]) >> 10) * (((x * c["h3"]) >> 11) + 32768)) >> 10) + 2097152) * c["h5"] + 8192) >> 14)
    v = v - (((((v >> 15) * (v >> 15)) >> 7) * c["h6"]) >> 4)
    v = min(max(v, 0), 419430400)
    return tc / 100.0, (pc / 100.0 if pc is not None else None), (v >> 12) / 1024.0


def same(got, want):
    """equal, keys in the same order, and each value of the same JSON type (2 is not 2.0)"""
    return got == want and list(got) == list(want) and all(type(got[x]) is type(want[x]) for x in want)


def main():
    scripts, binary, seed, cases, max_read = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5]
    co = load(f"{scripts}/co_logger.py", "co_logger")
    bq = load(f"{scripts}/bq25798_logger.py", "bq25798_logger")
    from pymavlink.dialects.v20 import common as mav
    out = subprocess.run([binary, seed, cases, max_read], capture_output=True, text=True, check=True).stdout
    bad = 0
    n = dict(co=0, co_ranged=0, bq=0, bq_writes=0, bme=0, bme_stale=0, bme_ds=0, bme_gasok=0, rh_skip=0, nvf=0)
    worst = dict(t=0.0, p=0.0, h=0.0)

    def fail(i, what, got, want):
        nonlocal bad
        bad += 1
        if bad <= 12:
            print(f"  seed {seed} case {i}: {what}: C {got!r} != reference {want!r}")

    for line in out.splitlines():
        k = json.loads(line)
        i = k["case"]
        if k["over"]:
            fail(i, "reads longer than max_read", k["over"], 0)
        # ── CO
        bus = Bus(k)
        v, fsr = co.read_auto(bus, 4)
        mv = v * 1e3
        railed = mv < 1.0
        ppm = max(0.0, (mv - 5.0) / 2.0)
        data = {"co_ppm": round(ppm, 1), "co_mv": round(mv, 2), "range_v": fsr, "railed": railed,
                "valid": not railed, "calibrated": False, "mv_per_ppm": 2.0, "zero_mv": 5.0}
        if k["co_err"]:
            fail(i, "co error", k["co_err"], 0)
        else:
            got = dict(k["co"])
            if got.pop("kind") != "co":
                fail(i, "co kind", k["co"]["kind"], "co")
            if not same(got, data):
                fail(i, "co event", got, data)
            if k["co_v"] != v:
                fail(i, "co volts", k["co_v"], v)
            if k["ads_writes"] != bus.writes:
                fail(i, "ADS1115 writes", k["ads_writes"], bus.writes)
            if k["ads_polls"] != bus.polls:
                fail(i, "ADS1115 status polls", k["ads_polls"], bus.polls)
            n["co"] += 1
            n["co_ranged"] += fsr != 0.256
        # ── BQ25798
        bus = Bus(k)
        with contextlib.redirect_stdout(io.StringIO()):
            bq.setup(bus)
        s = bq.sample(bus)
        if k["bq_err"]:
            fail(i, "bq error", k["bq_err"], 0)
        else:
            got = dict(k["bq_out"])
            if got.pop("kind") != "bq25798":
                fail(i, "bq kind", k["bq_out"]["kind"], "bq25798")
            if not same(got, s):
                fail(i, "bq sample", got, s)
            if k["bq_writes"] != bus.writes:
                fail(i, "BQ25798 writes", k["bq_writes"], bus.writes)
            n["bq"] += 1
            n["bq_writes"] += bool(bus.writes)
        # ── BME690
        R = bytes.fromhex(k["bme"])
        c = calib_datasheet(R)
        if k["bme_init"]:
            fail(i, "bme init", k["bme_init"], 0)
            continue
        rh, rhf = api_res_heat(c, 300, 25)
        want_w = [[0x77, 0xE0, 0xB6], [0x77, 0x72, 1], [0x77, 0x74, 0x54], [0x77, 0x75, 0], [0x77, 0x5A, rh],
                  [0x77, 0x64, 0x59], [0x77, 0x70, 0], [0x77, 0x71, 0x20], [0x77, 0x74, 0x55]]
        if not 0 <= rhf < 256:
            want_w[4] = k["bme_writes"][4] if len(k["bme_writes"]) > 4 else None  # a C cast out of range: no claim
        if k["bme_writes"] != want_w:
            fail(i, "BME690 writes", k["bme_writes"], want_w)
        if k["stale"] >= 5:
            if k["bme_err"] != -errno.EAGAIN:
                fail(i, "BME690 no new data", k["bme_err"], -errno.EAGAIN)
            n["bme_stale"] += 1
        elif k["bme_err"]:
            fail(i, "bme sample", k["bme_err"], 0)
        else:
            got_cal = dict(zip(CAL_ORDER, k["cal"]))
            if got_cal != c:
                fail(i, "calibration (API indices vs datasheet addresses)", got_cal, c)
            f = R[0x1D:0x1D + 17]
            at = f[5] << 16 | f[6] << 8 | f[7]
            ap = f[2] << 16 | f[3] << 8 | f[4]
            ah = f[8] << 8 | f[9]
            ag = f[15] << 2 | f[16] >> 6
            gr = f[16] & 0x0F
            status = (f[0] & 0x80) | (f[16] & 0x30)
            t = api_temp(c, at)
            p = api_press(c, ap, t)
            h = api_hum(c, ah, t)
            g = api_gas(ag, gr)
            gotf = [f32(x) for x in k["bme_f"]]
            for nm, a, b in zip(("T", "P", "RH", "gas"), gotf, (t, p, h, g)):
                if not (a == b or (np.isnan(a) and np.isnan(b))):
                    fail(i, f"BME690 {nm} (float32)", float(a), float(b))
            want = {"kind": "bme690", "t_c": round(float(t), 2), "p_pa": round(float(p), 1), "rh_pct": round(float(h), 2),
                    "gas_ohm": round(float(g), 0) if status & 0x30 == 0x30 else None,
                    "gas_valid": bool(status & 0x20), "heat_stab": bool(status & 0x10),
                    "heatr_c": 300, "heatr_ms": 100, "variant": R[0xF0]}
            if not same(k["bme_out"], want):
                fail(i, "BME690 event", k["bme_out"], want)
            n["bme"] += 1
            n["bme_gasok"] += want["gas_ohm"] is not None
            # the datasheet's integer formulas, where the reading is weather
            ti, pi, hi = ds_int(c, at, ap, ah)
            if -40 <= t <= 85 and 30000 <= p <= 125000:
                n["bme_ds"] += 1
                dt, dp = abs(ti - float(t)), abs(pi - float(p)) if pi is not None else 1e9
                worst["t"], worst["p"] = max(worst["t"], dt), max(worst["p"], dp)
                if dt > 0.011:
                    fail(i, "T vs datasheet integer", float(t), ti)
                if dp > 1.0:
                    fail(i, "P vs datasheet integer", float(p), pi)
                xq = ti * 5120 - 76800
                sens = 1 + c["h4"] / 2 ** 26 * xq + c["h4"] * c["h3"] / 2 ** 52 * xq * xq
                # judged only where the sensitivity factor is near 1, as a real part's: near 0 (random coefficients
                # can do that) the integer form's per-term truncation is amplified by 1/factor
                if 0.5 < h < 99.5 and 0.5 < sens < 1.5:
                    # at the integer path's own (0.01 C) temperature; its resolution: hoff is halved by '>> 15'
                    # (2 counts, each |h5|/65536 %RH) and the result is in 1/1024 %
                    hq = float(api_hum(c, ah, f32(ti)))
                    dh = abs(hi - hq)
                    worst["h"] = max(worst["h"], dh)
                    if dh > 3 * abs(c["h5"]) / 65536 + 2 / 1024:
                        fail(i, "RH vs datasheet integer", hq, hi)
                else:
                    n["rh_skip"] += 1
            gi = (10000 * (262144 >> gr)) // (4096 + (ag - 512) * 3) * 100
            if abs(gi - float(g)) > 100 + 1e-5 * gi:
                fail(i, "gas vs datasheet integer", float(g), gi)
        # ── NAMED_VALUE_FLOAT
        nv = k["nvf"]
        m = mav.MAVLink(None)
        msgs = m.parse_buffer(bytes.fromhex(nv["frame"])) or []
        if len(msgs) != 1 or msgs[0].get_type() != "NAMED_VALUE_FLOAT":
            fail(i, "NAMED_VALUE_FLOAT frame", [x.get_type() for x in msgs], ["NAMED_VALUE_FLOAT"])
        else:
            x = msgs[0]
            got = (x.name, f32(x.value), x.time_boot_ms, x.get_seq(), x.get_srcSystem(), x.get_srcComponent())
            want = (nv["name"], f32(nv["value"]), nv["t"], nv["seq"], 1, 155)
            if got != want:
                fail(i, "NAMED_VALUE_FLOAT fields", got, want)
            n["nvf"] += 1
    print(f"seed {seed} max_read {max_read}: {bad} mismatches; {n}; datasheet-integer worst |dT| {worst['t']:.4f} C "
          f"|dP| {worst['p']:.3f} Pa |dRH| {worst['h']:.4f} %")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
