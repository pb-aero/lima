# Porting aeronode's collector to an ESP32-S3 box: scope, 2026-12-09

Peter, 2026-12-09: "Yes, scope it", after being told the ESP32-S3 EKF3 trial build
(`zephyr/ekf3-sizecheck/RESULTS-ESP32S3-2026-12-09.md`) contains none of the collector. **This is a scope only: nothing
here is built.** Sources: aeronode @450cc88 (ChrisAerosense/aeronode, read-only), ArduPilot @fa6c8232d4, Zephyr v4.5.
Tags: `[repo]` read in that code, `[measured]` run here, `[assumed]` my estimate, to be proven.

## 1. In one paragraph

The collector is BB2's one ingest service: it takes the 6X's MAVLink and the box's own sensors, gates what gets stored,
and writes each record to SQLite, a JSONL file, MQTT (which every other program on the Pi listens to) and in-process
hooks. Around that it runs the recording lifecycle, manages the flight controller (arming, parameters, log
download) and, with `uploader.py`, sends finished flights to AeroSync. On an ESP32-S3 box that runs EKF3 itself, **about
half of it disappears** (everything that talks to a flight controller, SQLite, the localhost MQTT hub, the file
imports at stop) and the rest becomes **C on Zephyr**: a store gate, a session file on eMMC, a recording lifecycle, a
phone link and an uploader. LIMA already has a good share of the sensor side in C (GPS, environment sensors, mic,
vault, VGSA, landing lock). The largest new piece is not from the collector at all: **turning EKF3's outputs into the
streams the collector used to decode from MAVLink**, with the same names, fields and units, so AeroSync, DSMA and the
debriefs read them unchanged.

## 2. What the collector does today [repo]

`src/aeronode/collector.py` is 5,854 lines; `sensors/mavlink_source.py` 2,615; storage, sync and web modules sit behind
them. Its jobs, and what each becomes on an ESP32-S3 box that runs EKF3 itself:

| Job | Where (aeronode) | On the ESP32-S3 box |
|---|---|---|
| MAVLink ingest: 31 message decoders (attitude, VFR_HUD, RAW_IMU, GPS, EKF status, wind, ...), a second "aux" FC | `mavlink_source.py`, `_build_*mavlink_source` | **Gone.** Replaced by EKF3 output → streams (section 4) |
| FC management: auto-arm/disarm, `LOG_DISARMED`, mode, airframe, parameter fetch/set, DataFlash log list/pull/analysis | `Collector._auto_arm*`, `_on_param_cmd`, `_on_log_cmd`, `_auto_pull_worker` | **Gone.** No flight controller. EKF3's parameters become the box's own settings |
| Device sensor loops: GNSS (u-blox), I2C (CO2/env), AltIMU (bench), HR/SpO2 (UART), SPL meter (UART) | `_gnss_loop`, `_i2c_loop`, `_altimu_loop`, `_hr_loop`, `_spl_loop` | GNSS and env **already C in LIMA** (`f10.c`, `env_sensors.c`). HR, SPL, AltIMU: **ask** (section 7) |
| Clock: chrony + PPS, FC-vs-Pi offset (`clock_offsets`) | `_discipline_clock_mavlink`, `clock_offsets_payload` | F10 UTC + the box's uptime counter (LIMA's vault already does this); no chrony |
| Store gate: drop list, STATUSTEXT dedupe, per-stream rate cap, on-change + 10 s heartbeat | `_should_store` (65 lines) | **Port as is** (small, pure logic, testable against the Python) |
| Sinks: SQLite (`flights.db`), JSONL mirror, live MQTT, in-process hooks | `on_message` | SQLite **gone** (rebuilt on the ground from the file, `db_import.py` already does it); JSONL **port** to eMMC; MQTT **replaced** (section 5); hooks become direct C calls |
| Recording lifecycle: start/stop (crew, phone, auto), intent file + resume after a restart, disk-full abort, orphan finalise, JSONL/DB reconcile | `begin_recording` … `finalize_orphans` (~2,500 lines) | **Port, trimmed**: no DB to reconcile, one writer instead of four services |
| Status: `lite_status`, `record_status`, `fc_sources`, `mode_status` | `tick_lite_status`, `_publish_record_status_locked` | `lite_status` and `record_status` **port** (the phone reads them); the FC ones go |
| At stop, import file streams (power, events, health, audio-quality sidecars) | `_ingest_session_files` | **Gone**: on one MCU those are written into the session as they happen |
| Upload finished flights to AeroSync (gzipped JSONL, `X-Device-Token`) | `sync/uploader.py` (412) | **Port** over Wi-Fi, or hand to the phone (section 5) |

The store rates BB2 runs with (`config.toml [collector.store_rates]`, caps in Hz, `[repo]`): attitude, attitude_q,
vfr_hud, imu, global_position 100; ekf_status, baro, ahrs2, vibration 50; local_position_ned, gps_raw, wind 10;
env 1; gnss 1; clock_offsets 0.5. BB2's own box config drops imu2/imu3/baro2/gps2_raw and others.

## 3. Who depends on the collector's outputs [repo]

- **`flights.db`**: the box's web pages (`web/server.py`), the phone app's API (`web/app_api.py`: start/stop,
  status, recordings and signed manifests), `storage/portable.py` export, `sync/uploader.py`, and housekeeping scripts
  (`retain.py`, `backup_flightdata.sh`, `record_test.py`, ...).
- **MQTT `aeronode/<device>/<stream>`**, the box's internal bus: `vault2/vault2_service.py` (the AeroVault writer,
  subscribes to everything), `stall_cue.py`, `dsma/dsma3_runner.py`, `led_status.py`, `auto_record.py`, and the web
  and phone status pages. Commands come back on it: `cmd/record`, `cmd/cues`, mode, airframe, parameter, log.
- **AeroSync**: gzipped JSONL, one `{"ts","stream","data"}` line per stored record plus a `_session` header
  (`storage/portable.py`), POSTed to `/api/upload`.

On the ESP32 box every one of those consumers is either already C in LIMA (AeroVault writer `vault_feed.c`, VGSA
`vgsa.c`, landing lock `landing.c`), would be ported beside the collector (stall cue, DSMA margin, LED status,
auto-record: each is a decision of its own), or lives off the box (phone, AeroSync).

## 4. The new piece: EKF3 outputs → the collector's streams

Today the stream contents are ArduPlane's MAVLink, decoded by `mavlink_source.py`. With EKF3 in the box there is no
MAVLink: each stream must be filled from the estimator and the sensor drivers, with **the same field names, units,
rounding and validity rules**, or every downstream reader (AeroSync debrief, DSMA, F-series analysis scripts) breaks
quietly. Notes:

- **Attitude, position, velocity, EKF status, wind** come from NavEKF3 directly (`getEulerAngles`,
  `getPosNE/D`, `getVelNED`, `getWind`, `getFilterStatus`, variances).
- **Airspeed is not EKF3's.** ArduPilot's airspeed value comes from `AP_AHRS::airspeed_EAS`, which picks a pitot
  sensor (`AIRSPEED_SENSOR`) or a synthetic estimate from the wind (`DCM_SYNTHETIC`, `EKF3_SYNTHETIC`)
  (`libraries/AP_AHRS/AP_AHRS.h:166`). The trial build has no AP_AHRS. Either the box gains AP_AHRS (and its DCM
  fallback, which is also ArduPlane's safety net when EKF3 is unhealthy) or we reimplement the synthetic estimate.
  **The trial's sizes do not include AP_AHRS** (section 8).
- **Test: ArduPilot SITL as the oracle** `[assumed: not tried]`. Feed the same sensor data to SITL ArduPlane and to the
  box code, decode SITL's MAVLink with the existing `mavlink_source.py`, and require the box's records to match. That
  proves both the EKF3 wiring and the field mapping, the way `vault_mav` was proven against the Python.

## 5. The port, piece by piece

| # | Piece | LIMA has | Work on the ESP32-S3 | Test | Size `[assumed]` |
|---|---|---|---|---|---|
| 1 | Sensor drivers feeding EKF3 (IMU, baro, mag, GPS) | CM5: ArduPilot's own drivers on our RP1 SPI/I2C; `f10.c` | No ArduPilot HAL on the S3: Zephyr drivers that call EKF3 through AP_DAL (as the trial does), or an AP_HAL for Zephyr-on-ESP32 (the APZ fork is CM5-only) | bench data replayed vs SITL | **L** |
| 2 | EKF3 (+ AP_AHRS?) → streams | `vault_mav.c` (the reverse: MAVLink → rows) | section 4 | SITL oracle | **L** |
| 3 | Store gate | — | `_should_store` in C | same records through Python and C, same keep/drop | S |
| 4 | Session file on eMMC | vault ring (binary, crash-proof) | JSONL as the collector writes it; FAT so a phone/PC reads it; its own writer thread like `JsonlMirror` | byte-compare with the collector on the same records | M |
| 5 | Recording lifecycle | vault SEAL/LOCK, landing lock | start/stop from button/phone/auto; intent in NVS; resume after reset; stop on a full card; seal the file | fault injection: reset mid-record, full card | M |
| 6 | Phone link + status | — | `app_api.py`'s calls (record, status, recordings, manifests, files) over the S3's Wi-Fi (HTTP, as phase 1) and/or BLE (as phase 2 plans); `lite_status`/`record_status` JSON | the BRAVO test app against the box | M–L |
| 7 | Upload | — | gzip + HTTP POST to AeroSync with the device token, over Wi-Fi station; or leave upload to the phone | AeroSync accepts it and renders it | S–M |
| 8 | Mic | RP1 I2S driver, decimator, FLAC (CM5) | the S3's I2S peripheral (Zephyr has `i2s_esp32.c` `[repo]`); decimator + FLAC reused | `tests/mic` + a tone | S |
| 9 | Env, CO, charger | `env_sensors.c`, `env_feed.c` | I2C on the S3; code reused | `tests/env` | S |

**Exactness trap (pieces 3, 4):** the collector writes JSON with Python's `json.dumps`, whose floats are the
shortest text that reads back to the same double (`repr`). C's `printf` does not do that; byte-identical lines need a
shortest-round-trip formatter (Ryu or similar, a few KB). Without it the files are equivalent but not identical, and
"same bytes as the collector" stops being a usable test.

## 6. What it does not need

SQLite; the MQTT broker and every program that hung off it as a separate process; the aux FC; parameter and DataFlash
log handling; chrony; the file imports at stop; the `.bin` log analysis. Those are most of the collector's 5,854
lines: what remains is perhaps a quarter of it `[assumed]`.

## 7. Decisions for Peter

1. **What is the ESP32?** (a) The whole box, no Linux: this scope. (b) A sensor + estimator head that sends MAVLink like
   the 6X did, with the Python collector kept on a Pi or CM5: almost no port, but the Linux computer stays.
   **Ruled 2026-12-09, Peter: "the whole box" — (a).**
2. **What is recorded on the eMMC?** The AeroVault ring only (already C, crash-proof, compact), the collector's JSONL
   (what AeroSync takes today), or both.
   **Ruled 2026-12-09, Peter: "Both vault and JSONL"**: the AeroVault ring as the crash-proof record, plus the
   collector's JSONL session file for AeroSync.
3. **Phone link**: Wi-Fi HTTP as the phone app's phase 1, BLE as its phase 2, or both.
4. **Upload**: box → AeroSync over Wi-Fi, or through the phone. (At the pin AeroSync's URL is plain `http://`, so the
   device token travels unencrypted; TLS on the S3 costs RAM, section 8.)
5. **Which extra sensors stay**: HR/SpO2, SPL meter, AltIMU.
6. **Airspeed**: a pitot sensor, or synthetic from the wind (both mean AP_AHRS or a rewrite of its estimate).
   **Ruled 2026-12-09, Peter: "estimate from the wind"** (no pitot). How is still open: AP_AHRS's own
   `EKF3_SYNTHETIC` path (ArduPilot's proven code, plus the DCM fallback; costs code and RAM) or our own rewrite from
   EKF3's wind. The RAM build (section 9, step 2) settles whether AP_AHRS fits.
7. **Cues**: which of stall cue, DSMA, LED status and auto-record move onto the box.

## 8. Risks and unknowns

- **RAM.** The trial used 209 KB of 399 KB internal DRAM, 160 KiB of it a generous arena and stack; EKF3 itself needs
  about 11 KB `[measured: QEMU, 12-04]`. Wi-Fi, TLS, BLE, a FAT file system, FLAC and AP_AHRS all want internal RAM;
  the 8 MB PSRAM helps for buffers but not for everything (Wi-Fi/DMA buffers must be internal `[assumed]`). **Measure
  with a build** before committing to Wi-Fi + BLE + TLS together.
  **Measured 2026-12-09 (build only, `zephyr/ekf3-sizecheck/RESULTS-ESP32S3-RAM-2026-12-09.md`):** AP_AHRS + EKF3 +
  sensor front-ends + Wi-Fi/HTTP + TLS + BLE + FAT on eMMC = 93 % of internal DRAM (27 KB free), 81 % (76 KB free)
  with the Wi-Fi buffers in PSRAM. Not yet in: LIMA's own C, 642 KB of static buffers as sized for the CM5, so its
  rings go to PSRAM. ArduPilot's start-up heap is unmeasured (48 KiB guessed).
- **eMMC.** Zephyr v4.5's `sdhc_esp32.c` does 1- and 4-bit buses only `[repo]`; the eMMC layer (`subsys/sd/mmc.c`) is
  untested with that driver. 4-bit is enough for these rates `[assumed]`, but eMMC init through it needs a board.
- **Power loss.** FAT on eMMC can lose the file's tail on a cut; the vault ring is the crash-proof copy. Decide whether
  that is enough (decision 2).
- **No board here.** Everything in this scope can be built and host-tested; timing, RAM headroom with Wi-Fi up, eMMC
  and the I2S/I2C pins need an ESP32-S3 board.

## 9. Suggested order `[assumed]`

1. Decisions 1, 2 and 6 (they set the size of everything else).
2. Build-only RAM check: trial app + Wi-Fi + BLE + FAT + AP_AHRS, to see what fits before writing features.
3. Pieces 2–4 with the SITL oracle and the Python store gate as tests (host + QEMU, no hardware).
4. Pieces 5–7, then 1, 8, 9 once a board is here.

## 10. Progress

- **2026-12-09, phase 1 test image** (Peter: "yes please"): `zephyr/esp32-box/`, see its README. Pieces 2–4 in C:
  the decoders for the six EKF3 streams, the store gate, the session JSONL. Parity with aeronode @450cc88's own Python
  on 30,622 real MAVLink messages + edge cases (0 differ, 33/33 mutants caught) `[measured]`; a 20 s QEMU session that
  aeronode's `db_import` takes in whole (4,474/4,474 rows) `[measured]`; the S3 image (SD card standing in for the
  eMMC, Wi-Fi AP + `/api/app/record`, `/api/app/status`) builds at 79 % of internal DRAM `[measured: build only]`.
  Not yet: the vault ring, sensors, AP_AHRS, any run on an S3.
- **2026-12-09, the vault ring** (Peter: "Yes, port the vault"): `zephyr/esp32-box` `box_vault.c`, always on beside
  the JSONL. The box's messages go out as MAVLink 2 frames (20,128 frames byte-identical to pymavlink's `[measured]`)
  through cm5-firstlight's tested `vault_mav.c` and `aerovault_ring.c`, unchanged, into a chip file on FAT in
  aeronode's `vault2_nand.FileNand` format. In QEMU, aeronode's `vault2.read_ring` reads it whole: 344 sectors valid,
  rows at `V2_RATES`, IMU at 400 Hz, a reopen that appends exactly where `vault2.find_head` says, and 501 attitude rows
  equal to the session JSONL's `[measured]`. S3 DRAM 86.75 % `[measured: build only]`. Not yet: CLOCK, the landing
  lock, audio, health values (they need a GPS, gps_raw and real sensors).
- Found while porting `_should_store` `[repo]`: `int(data.get("severity", 7) or 7)` turns severity 0 (EMERGENCY) into
  7, so an EMERGENCY statustext is deduplicated like an INFO one instead of always kept. The box copies it (parity);
  the fix belongs in aeronode's collector first.
