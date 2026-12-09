# The collector box, phase 1 test image (ESP32-S3, and QEMU)

aeronode's collector, the part that decides what is stored and writes the session file, ported to C and run on
Zephyr beside ArduPilot's EKF3. It is phase 1 of [the port's scope](../../docs/esp32-collector-port-scope.md): the
record path, proven against aeronode's own Python, with no sensors yet. EKF3 is fed a synthetic IMU; everything after
it is the real thing.

```
synthetic IMU, 400 Hz ─► EKF3 (ArduPilot @fa6c8232d4, through AP_DAL)
   ─► the MAVLink messages ArduPilot would send from it (box_ekf.cpp: ATTITUDE, ATTITUDE_QUATERNION, VFR_HUD,
      GLOBAL_POSITION_INT, EKF_STATUS_REPORT, WIND), at the rates aeronode requests ([mavlink.stream_rates])
   ─► aeronode's decoders (cs_decode.c)  ─► its store gate, _should_store (cs_store.c)
   ─► its session JSONL, byte for byte json.dumps (cs_json.c, box_session.c): logs/session_<id>.jsonl on FAT
```

## What was checked, and how

| Check | Result | How |
|---|---|---|
| Store gate = `collector._should_store` | 32,383 records, 0 differ | `tests/run.sh`: aeronode's own method, lifted out of `collector.py` with `ast`, against the C on the same records: 30,622 real MAVLink messages from aeronode's `fan_sweep_20260731T100540Z/mav.jsonl.gz` through aeronode's own decoders, plus the gate's corners (statustext severities and its 512-entry table, `data=None`, `1 == 1.0 == True`, NaN, the heartbeat and rate-cap boundaries, a new session) |
| Lines = `json.dumps` | 0 differ | the same run: every record's session line, and 20,031 floats' `repr()` |
| Decoders = `mavlink_source._decode_*` | 30,000 messages, 0 differ | the same run: random float32 fields (NaN, ±inf, −0, half-way roundings, the ±60 climb clamp, hdg 65535, integer extremes) through both |
| The tests can fail | 33/33 mutants caught | `tests/run.sh` plants one bug at a time in the C (0.95 → 1.0 in the cap, `<` → `<=` at each boundary, severity `or 7`, the dedup ignore list, `repr` exponent limits, separators, `\u007f`, round-half-even, `-0.0`…) and requires the parity check to fail on each |
| The firmware's C library | 1,500/1,500 `repr`, 1,500/1,500 `round` | `box_selftest.c` at boot, on CPython's own answers (`tests/gen_vectors.py`, run by the build): the floats rest on picolibc's `printf`/`strtod` on the target |
| A session on the target, read by aeronode | all pass | `tests/qemu.sh`: a 20 s session in QEMU (4,473 rows, 1.1 MB), dumped with its CRC, then `tests/check_file.py`: every line byte-identical to `json.dumps`; aeronode's gate keeps every stored row; `stream_stats` adds up; the gate table = what the collector derives from `config.toml`; **aeronode's `scripts/db_import.py` imports it into a fresh `flights.db`, 4,474/4,474 rows** |
| The checker can fail | 4/4 | a damaged capture, a `json.dumps`-different line, a lost row, a duplicate the gate would drop: each fails its check |
| ESP32-S3 build | 315,424 of 399,108 B internal DRAM (79 %), 944 KB image | `esp32s3_devkitc/esp32s3/procpu` with EKF3, SD card + FAT, Wi-Fi access point + HTTP |

Not checked: **nothing here has run on an ESP32-S3**. The S3 image builds; its SD card, Wi-Fi access point and
HTTP routes have not been powered up. That is the next test (below).

## Running it

Environment as `zephyr/ekf3-sizecheck` (Zephyr v4.5, SDK 1.0.1, an ArduPilot checkout with its SITL MAVLink headers
generated; see that README):

```bash
export ZEPHYR_BASE=~/zephyrproject/zephyr ARDUPILOT=~/dev/ardupilot ZEPHYR_SDK_INSTALL_DIR=~/zephyr-sdk-1.0.1
```

Host parity (seconds; needs an aeronode checkout at 450cc88 and its fan-sweep MAVLink sample; Python 3.11+):

```bash
tests/run.sh <aeronode> <aeronode>/v1_gate_evidence/fan_sweep_20260731T100540Z/mav.jsonl.gz
```

QEMU, end to end (a few seconds after the build):

```bash
tests/qemu.sh <aeronode>
```

ESP32-S3-DevKitC-1 (N16R8) with a micro-SD breakout that has SDIO pins (not SPI-only), wired as
`boards/esp32s3_devkitc_esp32s3_procpu.overlay` says (CMD 38, CLK 39, D0-D3 40/41/42/4):

```bash
west build -b esp32s3_devkitc/esp32s3/procpu -d build-s3 . && west flash -d build-s3 && west espressif monitor -d build-s3
```

It records one 20 s session at boot (`CONFIG_BOX_AUTOSTART_S`), then waits for requests on its own access point
`aerobox-test` (open by default: set `CONFIG_BOX_AP_PSK` for WPA2):

```bash
curl http://192.168.4.1/api/app/status
curl -X POST http://192.168.4.1/api/app/record -d '{"action": "start", "label": "bench"}'
curl -X POST http://192.168.4.1/api/app/record -d '{"action": "stop"}'
```

The card's `logs/session_<id>.jsonl` then goes through `tests/check_file.py`'s checks by hand, or straight into
aeronode's `db_import`.

## What the session holds, and why

From the QEMU run: attitude and attitude_q store every sample (the roll swings, so each one differs); vfr_hud
63 of 2,000 and global_position 406 of 2,000 (the collector stores a row only when its rounded values change); wind 2
of 200 and ekf_status 2 of 1,000 (constant: one at the start, one at the 10 s heartbeat). Those are ArduPilot's real
answers for this feed: with no compass and no GPS fix EKF3 never aligns yaw, so it does not call itself healthy
(flags 0), has no wind states (wind 0, direction −180°, ArduPlane's `atan2f(-0, -0)`), and its variance fields,
which are innovation test ratios, stay 0 with nothing aiding it. Airspeed is 0 by ArduPlane's rule for no estimate
("lying is worst"); with a GPS fix it becomes AP_AHRS's EKF3-synthetic |velocity − wind|.

## What is not here (phase 2)

- **The AeroVault ring.** Peter's ruling is both the ring and the JSONL. The ring's writer (`zephyr/cm5-firstlight`
  `vault_mav.c`) packs from raw MAVLink frames; the box needs it fed from these records instead. Not ported yet.
- **Sensors**: the I2C IMU/baro/compass and the GPS (`gps_synth.c` exists, not wired); with a fix, global_position,
  wind and airspeed come alive. AP_AHRS (its DCM fallback, home, the `ekf3-sizecheck -DAHRS=ON` build) instead of
  bare EKF3.
- **Real time**: `time_source` is `"uptime"` and ts is a fixed epoch plus sensor time, until GPS time.
- **The airframe profile**: the header's airframe/mount fields are `null` (the collector's `None`).
- **The rest of the app API** (recordings, manifests, cues, Bluetooth) and the AeroSync upload.

## Files

`src/cs_*.c` are pure C (host-built by `tests/run.sh`); `src/box_*.c[pp]` are the firmware. `cs_rec` is a record
(Python dict) with Python's `==`; `cs_json` is `json.dumps`; `cs_store` is `_should_store`; `cs_decode` the decoders
plus `round()` and `% 360`; `box_ekf.cpp` EKF3 and ArduPilot's message filling; `box_session.c` the session file;
`box_main.c` the loop; `box_http.c` the S3's control; `box_selftest.c` the on-target check.
