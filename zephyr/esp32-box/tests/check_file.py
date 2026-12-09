#!/usr/bin/env python3
"""Check a session file the box wrote (tests/qemu.sh captures it from the QEMU console) with aeronode's own code.

    check_file.py <aeronode checkout> <console log> <box_config.c>

1. the capture is whole: its size and CRC-32 are the ones the box printed;
2. every line is what Python's json.dumps writes for it, byte for byte (json.dumps(json.loads(line)) == line);
3. the header is the collector's `_session` line, its keys in the collector's order; each row is
   {"ts", "stream", "data", "ts_mono", "boot_id"}, ts in _now_iso's form and never going back, ts_mono neither;
4. aeronode's own store gate (collector.py _should_store, lifted out as tests/parity.py does), fed the stored rows
   at their ts_mono, stores every one: the gate's state moves only on a stored row, so a row the box kept that the
   collector would have dropped shows here;
5. the stream_stats row adds up: per stream arrived = stored + drops, stored = that stream's rows in the file,
   lines_written = the lines before it;
6. the box's gate table (src/box_config.c) is what the collector derives from config.toml, and its streams are
   produced at the rates the collector requests;
7. aeronode's scripts/db_import.py imports the file into a fresh flights.db (aeronode.storage.db.init_db): every row
   in, and a row read back from SQLite carries the same data.
"""
import datetime
import importlib.util
import json
import os
import re
import shutil
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import parity  # noqa: E402

HEADER_KEYS = ["id", "start_ts", "aircraft", "device_id", "time_source", "label", "config_id", "airframe_model",
               "airframe_type", "nominal_rotor_rpm", "blade_count", "mount_location", "mount_pitch_deg",
               "mount_roll_deg", "mount_yaw_deg", "resume"]
ROW_KEYS = ["ts", "stream", "data", "ts_mono", "boot_id"]

fails = []


def ok(cond, what):
    print(f"  {'PASS' if cond else 'FAIL'}  {what}")
    if not cond:
        fails.append(what)


def extract(log):
    text = open(log, "rb").read().decode("ascii", "replace")
    m = re.search(r"=== BOX FILE BEGIN (\S+) ===\r?\n(.*?)=== BOX FILE END size=(\d+) crc32=([0-9a-f]{8}) ===",
                  text, re.S)
    if not m:
        sys.exit("no BOX FILE block in the log")
    body = m.group(2).replace("\r\n", "\n").encode("ascii")
    return m.group(1), body, int(m.group(3)), int(m.group(4), 16)


def c_table(path):
    src = open(path).read()
    lst = lambda name: re.findall(r'"([a-z_0-9]+)"', re.search(name + r"\[\] = \{(.*?)\};", src, re.S).group(1))
    rates = {k: float(v) for k, v in re.findall(r'\{"([a-z_]+)", ([0-9.]+)\}', re.search(
        r"struct cs_rate rates\[\] = \{(.*?)\};", src, re.S).group(1))}
    streams = {k: int(v) for k, v in re.findall(r'\{"([a-z_]+)", (\d+)\}', re.search(
        r"struct box_stream box_streams\[\] = \{(.*?)\};", src, re.S).group(1))}
    num = lambda k: float(re.search(r"\." + k + r" = ([0-9.]+)", src).group(1))
    return {"drop": lst("drop"), "exempt": lst("exempt"), "rates": rates, "streams": streams,
            "heartbeat": num("heartbeat_s"), "dedupe": num("st_dedupe_s"), "keep_sev": int(num("st_keep_sev"))}


def main(an, log, box_config_c):
    src = os.path.join(an, "src")
    sys.path.insert(0, src)
    import aeronode.sensors.mavlink_source as ms

    path, body, size, crc = extract(log)
    print(f"check_file: {path}, {len(body)} bytes")
    ok(len(body) == size and zlib.crc32(body) == crc, f"capture whole: size {size}, crc32 {crc:08x}")
    lines = body.decode("ascii").split("\n")
    ok(lines[-1] == "", "the file ends with a newline")
    lines = lines[:-1]
    recs = [json.loads(l) for l in lines]
    same = sum(json.dumps(r) == l for r, l in zip(recs, lines))
    ok(same == len(lines), f"json.dumps(json.loads(line)) == line: {same}/{len(lines)}")

    h = recs[0]
    ok(list(h) == ["ts", "stream", "data"] and h["stream"] == "_session" and list(h["data"]) == HEADER_KEYS,
       "header: the collector's _session line and keys")
    ok(os.path.basename(path) == f"session_{h['data']['id']}.jsonl"
       and re.fullmatch(r"\d{8}T\d{6}Z", h["data"]["id"]) is not None, f"file name session_<id>.jsonl, id {h['data']['id']}")
    rows = recs[1:]
    ok(all(list(r) == ROW_KEYS for r in rows), "rows: {ts, stream, data, ts_mono, boot_id}")
    iso_ok = all(datetime.datetime.fromisoformat(r["ts"]).isoformat(timespec="milliseconds") == r["ts"]
                 and r["ts"].endswith("+00:00") for r in recs)
    ok(iso_ok, "ts in _now_iso's form (UTC, milliseconds)")
    ts = [datetime.datetime.fromisoformat(r["ts"]) for r in recs]
    ok(all(a <= b for a, b in zip(ts, ts[1:])), "ts never goes back")
    mono = [r["ts_mono"] for r in rows]
    ok(all(a <= b for a, b in zip(mono, mono[1:])), "ts_mono never goes back")

    # 4. the collector's gate over the stored rows
    Gate, clock = parity.load_gate(src)
    cfg = parity.collector_cfg(ms, os.path.join(an, "config.toml"))
    g = parity.make_gate(Gate, cfg)
    g._tally = lambda st, o: None
    data_rows = [r for r in rows if r["stream"] != "stream_stats"]
    kept = 0
    for r in data_rows:
        clock.now = r["ts_mono"]
        kept += bool(g._should_store(r["stream"], r["data"]))
    ok(kept == len(data_rows), f"aeronode's _should_store keeps every stored row: {kept}/{len(data_rows)}")

    # 5. stream_stats
    st = rows[-1]
    ok(st["stream"] == "stream_stats", "the last row is stream_stats")
    per = st["data"]["per_stream"]
    counts = {}
    for r in data_rows:
        counts[r["stream"]] = counts.get(r["stream"], 0) + 1
    adds = all(v["arrived"] == v["stored"] + v["dropped_cap"] + v["dropped_dup"] + v["dropped_list"] for v in per.values())
    ok(adds, "stream_stats: arrived = stored + the three drops, per stream")
    ok({k: v["stored"] for k, v in per.items() if v["stored"]} == counts,
       f"stream_stats: stored = the rows in the file ({sum(counts.values())})")
    tot = st["data"]["totals"]
    ok(all(tot[k] == sum(v[k] for v in per.values()) for k in tot), "stream_stats: totals are the sums")
    ok(st["data"]["jsonl_mirror"]["lines_written"] == len(lines) - 1, "stream_stats: lines_written = lines before it")
    print("    per stream (arrived -> stored): " + ", ".join(f"{k} {v['arrived']}->{v['stored']}" for k, v in per.items()))

    # 6. the box's table vs config.toml
    t = c_table(box_config_c)
    ok(t["drop"] == cfg.drop and t["exempt"] == cfg.exempt and t["heartbeat"] == cfg.heartbeat
       and t["dedupe"] == cfg.dedupe and t["keep_sev"] == cfg.keep_sev, "box_config.c gate settings = config.toml's")
    ok(all(t["rates"][s] == cfg.rates[s] for s in t["rates"]), f"box_config.c decimate rates = the collector's ({len(t['rates'])} streams)")
    ok(all(t["streams"][s] == cfg.request[s] for s in t["streams"]), "box streams produced at [mavlink.stream_rates]")

    # 7. db_import
    tmp = tempfile.mkdtemp()
    try:
        from aeronode.storage.db import init_db
        db = os.path.join(tmp, "flights.db")
        init_db(db).close()
        logs = os.path.join(tmp, "logs")
        os.makedirs(logs)
        sid = h["data"]["id"]
        open(os.path.join(logs, f"session_{sid}.jsonl"), "wb").write(body)
        spec = importlib.util.spec_from_file_location("db_import_script", os.path.join(an, "scripts", "db_import.py"))
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        res = mod.import_session(db, logs, sid, device="esp32-box-test")
        print(f"    db_import: {res}")
        ok(res.get("ok") and res["rows"] == len(rows) and res["in_db"] == len(rows) and res["torn"] == 0,
           f"db_import: {res.get('in_db')} rows in flights.db of {len(rows)}")
        import sqlite3
        c = sqlite3.connect(db)
        cols = [r[1] for r in c.execute("PRAGMA table_info(sensor_data)")]
        got = c.execute("SELECT sensor, data FROM sensor_data WHERE flight_id = ? AND sensor = 'attitude' "
                        "ORDER BY ts_mono LIMIT 1" if "ts_mono" in cols else
                        "SELECT sensor, data FROM sensor_data WHERE flight_id = ? AND sensor = 'attitude' LIMIT 1",
                        (sid,)).fetchone()
        first = next(r for r in rows if r["stream"] == "attitude")
        ok(got is not None and json.loads(got[1]) == first["data"], "a row read back from flights.db has the file's data")
        c.close()
    finally:
        shutil.rmtree(tmp)

    print(f"check_file: {'ALL PASS' if not fails else str(len(fails)) + ' FAIL'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:4]))
