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
   ─► and, always on, the AeroVault ring (box_vault.c): the same messages as MAVLink 2 frames (box_mavlink.c) through
      cm5-firstlight's vault_mav.c (V2_RATES gate, vault2.pack_row) and aerovault_ring.c, plus the IMU at 400 Hz,
      health, LAYOUT and events, into vault/chip.bin on FAT: a chip file in vault2_nand.FileNand's format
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
| MAVLink frames = pymavlink's | 20,128 frames, 0 differ | `tests/run.sh`: the same random fields as the decoder cases, packed by `box_mavlink.c` and by pymavlink 2.4.50's own `MAVLink_*_message.pack` (ardupilotmega dialect), compared as hex; 4 more mutants (VFR_HUD field order, the EKF_STATUS extension, the zero-byte trim, CRC_EXTRA) caught: 37/37 |
| The vault on the target, read by aeronode | all pass, 3/3 damaged copies fail | `tests/qemu.sh`: the vault records from boot, is closed after the session and reopened (it appends) for 2 s, then its chip file is printed (programmed pages + the file's CRC). `tests/check_vault.py` rebuilds the file (CRC equal), opens it with aeronode's `vault2_nand.FileNand`, reads it with `vault2.read_ring`/`decode_records`: 344 sectors all valid, no record cut, one seq chain whose one hole is the restart's; the second run starts exactly where `vault2.find_head` says on the first run's sectors (sector 512, seq 312); both LAYOUTs carry `layout_payload()`'s rows and stream types; attitude 25.0/s, global_position, vfr_hud 5.0/s, ekf_status 1.0/s (`V2_RATES`), health 1/s; 501 vault attitude rows equal the session JSONL's at the same instants; 9,602 IMU samples, step 1, no hole across the reopen, ‖mean accel‖ 0.995 g. Two runs give the same bytes (JSONL crc32 `3c5ce468`, vault `d072fad1`) |
| ESP32-S3 build | 346,240 of 399,108 B internal DRAM (86.75 %; 79 % before the vault), 949 KB image | `esp32s3_devkitc/esp32s3/procpu` with EKF3, SD card + FAT, Wi-Fi access point + HTTP, the vault (1024 blocks, 128 MiB chip file) |

Not checked: **nothing here has run on an ESP32-S3**. The S3 image builds; its SD card, Wi-Fi access point and
HTTP routes have not been powered up. That is the next test (below).

## Running it

Environment as `zephyr/ekf3-sizecheck` (Zephyr v4.5, SDK 1.0.1, an ArduPilot checkout with its SITL MAVLink headers
generated; see that README):

```bash
export ZEPHYR_BASE=~/zephyrproject/zephyr ARDUPILOT=~/dev/ardupilot ZEPHYR_SDK_INSTALL_DIR=~/zephyr-sdk-1.0.1
```

Host parity (seconds; needs an aeronode checkout at 450cc88 and its fan-sweep MAVLink sample; Python 3.11+ with
pymavlink, as in the Zephyr venv):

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
aeronode's `db_import`. Its `vault/chip.bin` is a chip file aeronode's `vault2_nand.FileNand(path, blocks=1024,
create=False)` opens as it is; the first boot on a new card creates it (128 MiB of 0xFF: some seconds of card writes).

## The vault, and what it does not do yet

`box_vault.c` is `vault2_service` as the CM5 image runs it (`zephyr/ap-hal-zephyr-cm5` `vault_feed.c`): it records
from boot whether or not a session is open, surveys the chip at start and appends after what is there (a chip with
data that is not v2 is refused), writes a LAYOUT at the start and every 600 s, `v2_start` and `imu_header` events,
the row streams through `V2_RATES`, IMU records of 32 samples, health each second, and keeps no part-built page longer
than 250 ms. The chip is a file, so erase is writing 0xFF over a block and each programmed page is `fs_sync`ed; the
NAND rules are kept anyway (`av_guard`: program only blocks this boot erased, each page once). The box sends its
streams at the collector's rates, above `V2_RATES`, and the gate picks, so there is no rate request as on the CM5.

Not yet: CLOCK records (no UTC without a GPS), the landing lock (it needs gps_raw rows), audio, and health values
(temp, CPU, supply: all 0 here). The ring has not wrapped in a test here (the run writes 2 of 16 blocks); wrapping
is `aerovault_ring.c`'s, tested in `zephyr/cm5-firstlight/tests/aerovault_ring`. On the S3 the vault costs 31 KB of
DRAM, 16.6 KB of it `av_guard`'s bitmap, fixed at 2048 blocks.

## What the session holds, and why

From the QEMU run: attitude and attitude_q store every sample (the roll swings, so each one differs); vfr_hud
63 of 2,000 and global_position 406 of 2,000 (the collector stores a row only when its rounded values change); wind 2
of 200 and ekf_status 2 of 1,000 (constant: one at the start, one at the 10 s heartbeat). Those are ArduPilot's real
answers for this feed: with no compass and no GPS fix EKF3 never aligns yaw, so it does not call itself healthy
(flags 0), has no wind states (wind 0, direction −180°, ArduPlane's `atan2f(-0, -0)`), and its variance fields,
which are innovation test ratios, stay 0 with nothing aiding it. Airspeed is 0 by ArduPlane's rule for no estimate
("lying is worst"); with a GPS fix it becomes AP_AHRS's EKF3-synthetic |velocity − wind|.

## What is not here (phase 2)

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
`box_main.c` the loop; `box_http.c` the S3's control; `box_selftest.c` the on-target check; `box_mavlink.c` the
MAVLink 2 frames; `box_vault.c` the vault and its chip file; `aerovault_layout_box.h` the LAYOUT, generated by
`tests/gen_layout.py` from `vault2.layout_payload()` (`tests/run.sh` fails if it drifts).
