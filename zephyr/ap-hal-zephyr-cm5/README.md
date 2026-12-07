# ArduPlane on Zephyr for the CM5 — the AP_HAL_Zephyr fork route

**Question (Peter, 2026-12-04):** there is a community port of ArduPilot to Zephyr. Can we use it for the CM5? Then
"build the fork for rpi_5", then "boot it in QEMU".

**Answer:** it builds, boots and runs. With LIMA's board files here plus the fork changes in `fork-fixes.patch`
(which applies clean to `8cd34889`) [measured]:

- a full ArduPlane links into a Zephyr image for `rpi_5/bcm2712/swd` (CM5 / Pi 5, Cortex-A76);
- the same code, built for QEMU's Cortex-A53 `virt` machine, **boots and runs**. It serves MAVLink, and once fed a
  GPS fix, EKF3 starts and becomes the active AHRS.

Then (2026-12-07, "lets go with 2"): **our drivers under it.** The CM5 image now uses the real IMU and BB2's own GPS
code instead of the mocks (§2a): ArduPilot's own ICM-45686 driver on our polled RP1 SPI driver, and f10.c reading
the F10 and handing every fix to ArduPlane as GPS_INPUT. The fork's UART driver gained a polled mode, without which
MAVLink on the CM5 could neither send nor receive. In QEMU, f10.c's fixes from a generated F10 become ArduPlane's
GPS and EKF3's position, with nothing fed from outside [measured].

Then ("It replaces the 6X", 2026-12-07): **the AeroVault in the image** (§2b). The CM5 records its own ArduPlane
onto the W25N01GV, as vault2_service recorded the 6X on the BB boxes. The ring format, the MAVLink rows, the
IMU, CLOCK and the landing lock are all ported, and each is parity-tested against aeronode's Python. In QEMU, on a
RAM chip, aeronode's own `vault2.read_ring` reads back what the image wrote [measured].

**It has not run on a CM5.** QEMU has no BCM2712 model. The A53 run tests the fork, the aarch64 build and ArduPlane
itself, not the CM5's peripherals (RP1 UART, its timers, its memory map).

| | |
|---|---|
| fork | `github.com/marcoantonio-ferrera/ardupilot`, `master` @ `8cd34889` (2026-06-17), branched from upstream 2026-06-05; 8 commits, one author |
| Zephyr | v4.5.0 (the fork pins `3c64b79ddb`, which is not in our Zephyr clone; v4.5.0 used instead) |
| toolchain | Zephyr SDK 1.0.1, GCC 14.3.0 `aarch64-zephyr-elf`, picolibc 1.8.10 |
| sensors, CM5 | ICM-45686 on RP1 SPI0 (ArduPilot's Invensensev3), BB2's own GPS (f10.c) as GPS1, BMP581 baro (the dummy if none answers) + MMC5983MA compass on RP1 I2C1 (ArduPilot's own drivers); CO, charger ADC and BME690 at 1 Hz (`src/env_feed.c`); the AeroMic on RP1 I2S0 (`src/mic_feed.c`) |
| recorder, CM5 | AeroVault (W25N01GV on RP1 SPI3) via cm5-firstlight's vault.c, written by `src/vault_feed.c` in the v2 ring format |
| sensors, QEMU | mock IMU, dummy baro, f10.c on a generated F10 (or a GPS fed over SERIAL0 by `mavgps.py`); a synthetic mic (1 kHz tone); an 8 MiB RAM chip for the vault |

## 1. It runs: ArduPlane in QEMU (`qemu_a53_zephyr` board) [measured]

`qemu/run.sh mavgps.py 60` builds, boots, and feeds a stationary 3D-fix GPS (`GPS_INPUT`, ArduPilot's SITL site)
at about 4 Hz over the serial port. Its output:

```
  0.3s STATUSTEXT ArduPilot Ready
  0.3s STATUSTEXT AHRS: DCM active
  0.3s STATUSTEXT GPS 1: detected MAV
  0.7s GPS_RAW_INT fix 3 sats 12
  2.3s STATUSTEXT EKF3 IMU0 initialised
  4.4s STATUSTEXT EKF3 IMU0 tilt alignment complete
 12.4s STATUSTEXT EKF3 IMU0 origin set
 12.4s STATUSTEXT AHRS: EKF3 active
 12.5s STATUSTEXT Field Elevation Set: 584m
position -35.363261 149.165230 alt 584.0 m (fed -35.363261 149.16523 584.0)
no FATAL in serial log
```

- **Alive:** `qemu/run.sh mavcheck.py 60` on the same code, before the GPS and TLS changes, gave 63 heartbeats in
  60 s, 941 parameters served (`PARAM_VALUE` count) and every telemetry stream at the requested 4 Hz.
  `SYS_STATUS` load was 20–24 %, but that is QEMU emulation on a Mac, not CM5 load.
- **Prearm** fails for the right reasons: no RC, no compass, the dummy baro is "not healthy", and accel calibration
  is needed. It was never armed.
- **Heap in use with EKF3 running: 45,320 B** for the whole of ArduPlane (`MEMINFO`: 33,509,112 free of a
  33,554,432 arena). That includes the EKF3 core, consistent with the 7.8 KB per core measured in
  `../ekf3-sizecheck/`. The fork's "EKF3 needs ~6–10 MB of heap" is wrong by two orders of magnitude for this
  build, so the 32 MiB arena can shrink a long way.
- At 59 s one `PreArm: GPS 1: not healthy` appeared while the feeder was still sending. Not investigated: the
  feeder's 4 Hz from a Python loop is the first suspect [open].

**Why a fixed-wing needs the GPS:** for a plane (`assume_zero_sideslip()`), EKF3's bootstrap refuses to start before
a 3D fix (`AP_NavEKF3_core.cpp:487`). Without one, ArduPlane runs on DCM with EKF3 flags `0x400` (uninitialised)
forever. Moving the EK3 sources off GPS doesn't help (tried). The QEMU board therefore defaults
`GPS1_TYPE` to 14 (MAVLink), and the test feeds it.

## 2. It builds for the CM5 (`cm5_zephyr` board) [measured]

With the real drivers and the AeroVault (2026-12-07; the drivers-only build of the same day, then the mock-sensor build
of 2026-12-04, in brackets):

| | bytes |
|---|---:|
| code (`text` + `rodata`) | 1,690,956 (1,644,524; 1,596,188) |
| static data (`bss`, excluding the heap) | 928,248 (660,851; 562,254): + the vault (IMU ring 128 KiB, loopback TX ring 16 KiB, page and block tables), f10.c's state and 16 KiB ring, the UART rings |
| malloc arena (`CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE`) | 33,554,432 set; 45,320 used in QEMU (§1) |
| main stack | 262,144 |
| `zephyr.bin` | 1,704,672 (1,659,616; 1,610,368), sha256 `d77fc1af…795e` |
| RAM region used | 35,816 KB (35,476; 35,304 KB) of the 64 MB the overlay gives it |

EKF3 is inside (158 `NavEKF3_core::` symbols). Mount and terrain are compiled out (0 symbols).

**It does not fit Zephyr's stock rpi_5 memory map.** That map is 512 KiB at `0x200000`; even with a small heap, the
code and static data alone are about 2.2 MB. The overlay widens the region to 64 MiB. The CM5 has gigabytes of DRAM
there, but the Pi firmware's reserved regions above the load address have **not** been checked [open].

## 2a. Our drivers under ArduPlane (2026-12-07)

What runs where on the CM5 image:

| function | how | proof so far |
|---|---|---|
| IMU (ICM-45686, RP1 SPI0, CS GPIO8) | ArduPilot's own `AP_InertialSensor_Invensensev3` (it knows the 45686), on the fork's `SPIDevice`, on LIMA's polled RP1 SPI driver (`cm5-firstlight/drivers/spi_rp1_poll.c`). hwdef: `{"icm45686", bus 0, cs 0, 1 MHz, 1 MHz, mode 0}`, `ROTATION_NONE`. cm5-firstlight's own `imu.c` is not used. | links; probe, driver and device-table entry are in the image; DT has `ardupilot-spi0` = the RP1 SPI0 node. **Not run**: QEMU has no RP1. |
| own GPS (DAN-F10N, RP1 UART4, GPIO12/13, 230400) | cm5-firstlight's `f10.c` + `gps.c` own the UART, as `f10_reader.py` does on BB2. `src/gps_feed.c` turns each fix into a MAVLink `GPS_INPUT` (`src/gps_input.c`) and writes it into the HAL's in-memory **loopback serial port** (SERIAL2, MAVLink2). ArduPilot's GCS reads it there on its own thread; `GPS1_TYPE` 14 (MAV). f10.c's own messages go the same way as `STATUSTEXT`. | encoder host test vs pymavlink; the whole chain in QEMU on a generated F10 (below) |
| MAVLink (SERIAL0, RP1 UART0) | the fork's UART driver, **polled**: RP1's UARTs have no interrupt in Zephyr's devicetree, so Zephyr gives them its no-IRQ API and every `uart_irq_*` call the fork made was a silent no-op. A thread at the top preemptible priority now moves bytes every 100 µs (10 kHz tick); TX is paced from the baud rate so `uart_poll_out` never spins on a full FIFO. | QEMU with SERIAL0 forced polled: same results as before (below) |
| I2C (RP1 I2C1, GPIO2/3, 400 kHz) | LIMA's polled DW I2C driver (`cm5-firstlight/drivers/i2c_rp1_poll.c`, protocol in `i2c_rp1_core.c`), DT alias `ardupilot-i2c0`. ArduPilot probes its BMP581 (0x46) and MMC5983MA (0x30) there; `src/env_feed.c` shares the bus for the ADS1115 (CO), BQ25798 and BME690 (cm5-firstlight `src/env_sensors.c`): one vault EVENT per reading and NAMED_VALUE_FLOAT to the GCS each second | driver vs a DW_apb_i2c register model (`cm5-firstlight/tests/i2c_rp1`, 11/11 mutants); env readers vs BB2's `co_logger.py` / `bq25798_logger.py` and Bosch's BME690 API (`tests/env`, 21/21 mutants). **Not run**: QEMU has no RP1, and env_feed is CM5-only. |
| mic (AeroMic DMM-4026, RP1 I2S0, GPIO18-20) | LIMA's polled DW I2S receiver + RP1 audio PLL setup (`cm5-firstlight/drivers/i2s_rp1_poll.c`, `i2s_rp1_core.c`), polled every 100 µs by `src/mic_feed.c` above every ArduPilot thread; 48 → 16 kHz and FLAC (`cm5-firstlight/src/mic_audio.c`) on a background thread; AUDIO records as `vault2_service.audio_feed` | core vs a register model of the RP1 clocks + DW I2S (`tests/i2s_rp1`, 21/21 mutants: 48 kHz from the registers, no lost frame when polled in time, every overrun counted); decimator + FLAC vs BB2's Decimator and libsndfile (`tests/mic`, 15/15); the record path in QEMU on a synthetic tone (§2b). **Not run**: the receiver, the clock, the FIFO depth and the poll's CPU cost are unmeasured. |
| NAND (AeroVault) | `src/vault_feed.c` (§2b): the 6X's recorder role, in the image. cm5-firstlight's `vault.c` brings the chip up (its shell is compiled out; its ladder lines go to the GCS as STATUSTEXT). | the whole record path in QEMU on a RAM chip, read by aeronode's reader (§2b). **Not run on the chip.** |

**Why a loopback port, not a direct call.** f10.c runs on its own thread; ArduPilot's GPS state belongs to its
scheduler. Handing the fix over as a MAVLink message keeps every write to ArduPilot's state on ArduPilot's own
thread. It is also the message and route BB2's aeronode already uses towards its flight controller. The frames come
from system 1, component 220 (GPS): never the vehicle's own pair, which ArduPilot's router drops as an echo.
ArduPilot forwards them to SERIAL0 as well, so a GCS sees the raw `GPS_INPUT`, about 5 per second.

**Results [measured, 2026-12-07]:**

- `tests/gps_input/run.sh`: the encoder against pymavlink. 2,000 random fixes (a quarter within 1.5 s of a GPS week
  boundary), each frame byte-identical to pymavlink's own `pack()` of an independently computed message; the
  generated F10's frames decode to its definition; 500 `STATUSTEXT` frames byte-identical. **12 of 12** mutants
  caught: CRC extra, truncation, week rounding and clamp, fix-type mapping, DOP fallback, lat rounding, field order,
  STATUSTEXT chunk and length. A first run had two grader bugs: Python's banker's `round` against C's `llround`, and
  no week-boundary cases. A wrong leap-second count is an equivalent mutant by design: the week is rounded from
  (GPS time − time of week), so a 1 s error cannot move it.
- QEMU, SERIAL0 forced into the polled path (`CONFIG_AP_HAL_UART_FORCE_POLL_MASK=1`): `mavcheck.py` 62 heartbeats in
  60 s, 939 parameters, every stream at 4 Hz; `mavgps.py` (GPS_INPUT sent in over the polled RX) ends with "EKF3 IMU0
  origin set" and "AHRS: EKF3 active".
- QEMU, `mavf10.py`: nothing fed from outside. gps.c built with `GPS_SYNTH` reads a generated F10 (3D fix,
  12 satellites, 12.3 N 45.6 E, 100 m); the rest is the CM5's code.

  ```
    0.4s STATUSTEXT GPS 1: detected MAV
    0.7s GPS_RAW_INT fix 3 sats 12 123000000 456000000 alt 100.0 m eph 120
    8.0s STATUSTEXT [f10] 5.0 fixes/s, bad frames 0; RF: no MON-RF yet
   12.5s STATUSTEXT EKF3 IMU0 origin set
   12.5s STATUSTEXT AHRS: EKF3 active
   12.6s STATUSTEXT Field Elevation Set: 100m
  last GPS_RAW_INT: 3 123000000 456000000; last GLOBAL_POSITION_INT: 123000000 456000000
  PASS
  ```

  Control: the same image before the feed (only the polled UART) reported `PreArm: GPS 1: Bad fix` and never
  detected a GPS. All five `[f10]` lines in the serial log sit inside `STATUSTEXT` frames, none as raw console text.
  f10.c's first lines (the reader starts before ArduPilot opens the port) are dropped.

**Open, for the bench:** the RP1 PL011 FIFO depth (16 assumed, as `CONFIG_AP_HAL_UART_POLL_FIFO_DEPTH`); whether
the polled TX pacing holds 115200 on the real UART; the IMU's mounting rotation; SPI above 1 MHz; RP1 SPI register
access per byte at ArduPilot's IMU rate (CPU cost unmeasured).

## 2b. The AeroVault: the CM5 replaces the 6X (2026-12-07)

On the BB boxes, `vault2_service.py` recorded the 6X's MAVLink, the IMU and the audio into one v2 ring on the
W25N01GV. It also locked the chip after a hard landing. The CM5 is now the flight controller, so the same job runs
inside the ArduPlane image, in `src/vault_feed.c` (one thread, every 10 ms). Its records are the same, in the same
format:

| record | where it comes from on the CM5 | the Python it matches, and the test |
|---|---|---|
| rows (attitude, gps_raw, baro, global_position, vfr_hud, vibration, sys_status, ekf_status) | ArduPlane's **own MAVLink output**. The loopback port (SERIAL2) now keeps a 16 KiB TX ring that the vault drains. The vault asks for each stream there with `SET_MESSAGE_INTERVAL`, every 30 s, at twice V2_RATES. ATTITUDE is asked at 40, because ArduPilot refuses faster than 1.25 loop periods. `cm5-firstlight/src/vault_mav.c` parses it: v1, v2 and signed frames, CRC from pymavlink's table, resync byte by byte after damage. | `mavlink_source` decode → `RateGate(V2_RATES)` → `pack_row`: byte-identical. `cm5-firstlight/tests/vault_mav` (5 seeds × 20,000 frames, 23/23 mutants) |
| events | ArduPlane's STATUSTEXT, `v2_start`, `imu_header`, the landing lock's; `src/env_feed.c`'s `co`, `bq25798`, `bme690`, `env_status`; `src/mic_feed.c`'s `audio_start`, `audio_status` (each 60 s), `audio_error` | the collector's statustext event: same JSON (same test) |
| IMU | ArduPilot's IMU instance 0, **every raw sample**. A hook was added to `AP_InertialSensor_Backend::_notify_new_{accel,gyro}_raw_sample` (`InsTap`, fork patch); `src/ins_tap.c` pairs and scales the samples and fills a lock-free ring. They are kept on a grid of `step = rint(rate / 400)`, the rate taken from the samples' own times. | `<IHH` + n × 6 int16, 2048 LSB/g, 16.4 LSB/dps, as vault2 |
| AUDIO | `src/mic_feed.c`: the left slot (the mic) → `S32 >> 16` → firwin(97, 7 kHz) every 3rd sample → round, clip → 1024-sample blocks → one FLAC stream each → `AHDR` + FLAC, at `offset + (3j − 48) / 48000`, the offset from vault2_service's `AudioClock` (min over 10 s). Channel 0 in the LAYOUT's `audio`. Records are queued whole to the vault thread (`vault_feed_record`). | `Decimator` + `emit_audio`: identical int16 samples, FLAC decoded by vault2's `decode_audio` (libsndfile), 0.94–1.00× libsndfile's size (`cm5-firstlight/tests/mic`) |
| CLOCK | 1 Hz: monotonic µs + UTC from f10.c's last fix | `<qq`, only once a UTC exists |
| health | 1 Hz: `cpu_pct` from Zephyr's thread runtime stats. `temp_c`, `ext5v_v` and `throttled` are 0 (absent): Zephyr has no VideoCore mailbox or PMIC driver | `pack_row("health")`, None → 0: 5000/5000 per seed, 2 mutants (`tests/vault_mav`) |
| LAYOUT | at start and every 600 s: vault2's `layout_payload` (generated header `aerovault_layout_apz.h`) + `run` + `clock` | `tests/aerovault_ring` checks the header is current |
| landing lock | `cm5-firstlight/src/landing.c`, fed with the gps_raw rows the gate kept and the full-rate IMU's 20 ms mean \|a\|. When it fires: SEAL + LOCK, flush, then nothing more is written | `landing.py` + `gps_gate.usable_fix`: `tests/landing` (3 × 400 flights, 18/18 mutants) |

It is always on and cyclic, like `vault2_service --append`:

- A chip holding earlier v2 runs is continued; one holding anything else is refused.
- **A chip whose newest record is LOCK stays locked:** that run writes nothing. On the CM5 the chip itself is the
  lock file.
- What the vault does goes to the GCS as STATUSTEXT from component 155 (`MAV_COMP_ID_LOG`).

Audio: the AeroMic on RP1 I2S0 (above), recorded always: the audio gate of aerovault_service.py (audio only while
recording or moving, its `audio_when "recording"`) is not ported. Neither is BB2's "one bit late" capture fix: it
needs the mic on a bench.

**QEMU, end to end** (`qemu/vault.sh 90`, [measured] 2026-12-07, rerun with the mic the same day). The QEMU image
writes to a 64-block (8 MiB) RAM chip (16 blocks until the mic: its 90 s now fill 2.3 MB)
(`src/vault_chip_ram.c`) instead of the NAND. The script boots ArduPlane with f10.c on the generated F10, dumps
`vault_ram` through the gdb stub, and reads it with **aeronode's own `vault2.read_ring` / `decode_records`** at the
pin (`qemu/vault_decode.py`). No LIMA C is used to decode:

```
chip: 64 blocks, 4576 sectors written; good 4576, bad 0, partial records dropped 0, seq 0..4575
records: 7321 over 89.3 s of the vault clock
  imu_header: {'rate_hz': 1013.0, 'step': 3, 'kept_hz': 337.667, ...}
  attitude          2221 rows   24.88 /s  (gate 25)
  gps_raw            447 rows    5.00 /s  (gate 5)   last lat 12.3 lon 45.6 fix 3 sats 12
  baro               893 rows   10.00 /s  (gate 10)
  global_position    447 rows    5.00 /s  (gate 5)
  vfr_hud            447 rows    5.00 /s  (gate 5)
  vibration          179 rows    2.00 /s  (gate 2)
  sys_status          89 rows    1.00 /s  (gate 1)
  ekf_status          89 rows    1.00 /s  (gate 1)
  health              89 rows    1.00 /s             cpu_pct 23.7
IMU: 903 records, 28896 samples, source index rate 1012.9/s, kept 337.6/s, 0 index holes; mean accel (0, 0, -1) g
last CLOCK: mono 92.041 s -> UTC 2026-01-01T00:01:31.83 (the synthetic F10's date); offset spread 50.2 ms
AUDIO: channels [0], 1395 blocks on channel 0; LAYOUT audio = vault2_service's audio_desc for channel 0
  audio_status: frames 2881747, overruns 0, ring_lost 0, blocks 938, refused 0, offset_spread_ms 3.52
  every block 1024 samples; first index steps by 1024 (no block lost)
  block spacing 64.000 ms mean, 63.916..64.084; first block -0.001 s after audio_start; 89.2 s of audio
  tone at 1000.00 Hz, -15.05 dBFS rms (a -12 dBFS peak sine is -15.05 dBFS rms)
seal 0, lock 0
PASS
```

The check also passes on LAYOUT (vault2's own row schemas and stream types), `v2_start` and `imu_header`. The audio is
decoded by vault2's own `decode_audio` (libsndfile's FLAC); the tone and its level prove the 48 → 16 kHz path end to
end, the spacing and first indices that no block was lost or mis-stamped.

Negative controls:

- One flipped byte in the dump: 1 bad sector, FAIL.
- The first run, before the fix below: an all-zero chip, 15 FAILs.

**Found on the way: the HAL busy-waited.** On the first run the vault thread never ran: it sat in Zephyr's ready
queue (`thread_state` 0x80, by gdb) while `main` sat in `arch_busy_wait`. The fork's
`Scheduler::delay_microseconds` called `k_busy_wait`, and ArduPilot's main loop waits for each IMU sample in that
call at `PRIORITY_MAIN` (8). So **every thread below priority 8 was starved**, Zephyr's idle thread included. The
ChibiOS and Linux HALs sleep there; the fork now does the same (`k_usleep`, at least one tick, as ChibiOS). The same
run's `mavf10.py` still passes (GPS1 and EKF3 position).

Two more fixes came out of the run:

- ATTITUDE came in at 1/s, because the 50 Hz ask was refused ("Requested rate for message ID 30 too fast"). It is
  now asked at 40 Hz.
- The IMU rate measured at start read 390/s. The ring's oldest samples date from INS calibration; the steady rate is
  1009/s. Mean20 runs on this rate, so a wrong one would stretch the landing lock's 20 ms window to about 50 ms. The
  rate is now taken from two 2 s windows that agree within 2%, and a later move of more than 5% resets it with a new
  `imu_header`.

**Open:**

- **Not run on the chip or a CM5.** The bring-up survey reads the first page of every block at 1 MHz SPI.
  Firstlight's ladder suggests about 16 s [estimated, not timed in this image]. Records before the survey ends are
  lost: ArduPlane's first seconds.
- **The lock has no release.** How a locked chip is pulled and cleared on the CM5 (a MAVLink command? a bench
  tool?) is Peter's call.
- CLOCK pairs the F10's last fix with the time the vault saw it; the fix's latency is not corrected (offset spread
  in QEMU: 52 ms).
- The health row is cpu_pct only.
- A vault STATUSTEXT longer than 50 characters goes out as chunks with an id. ArduPilot forwards them, but QEMU's
  console view splits them.

## 3. Files

- `hwdef/cm5_zephyr/`, `hwdef/qemu_a53_zephyr/`:
  - `hwdef.dat`: board name and Zephyr board target.
  - `hwdef.h`: CM5: the ICM-45686 SPI entry and probe, the loopback SERIAL2 and `GPS1_TYPE` 14, MAVLink on
    SERIAL0, no logging or filesystem. QEMU: the mock IMU instead, terrain kept on (§5).
- `boards/rpi/cm5_zephyr/`:
  - `CMakeLists.txt`: ABI flags `-mcpu=cortex-a76 -mabi=lp64`; builds LIMA's `spi_rp1_poll.c`, `f10.c`, `gps.c`,
    `gps_input.c`, `gps_feed.c` into the app (from `$LIMA_ZEPHYR`, see `lima.cmake`).
  - `dts_root.cmake`: adds `cm5-firstlight/` as a devicetree root (the RP1 SPI binding), before `find_package`.
  - `.overlay`: SERIAL0 = RP1 UART0 (the debug header), SPI0 + CS GPIO8 for the IMU, UART4 for the GPS, RAM
    widened to 64 MiB.
  - `.conf`: Kconfig — C++17, FPU, POSIX API, TLS, malloc arena, SPI + GPIO, 10 kHz tick (for the polled UART).
- `boards/qemu/qemu_a53_zephyr/`: the same for QEMU `virt`, with `gps_synth.c` and `GPS_SYNTH` instead of a UART and
  SERIAL0 forced polled. Its one PL011 carries both the console and MAVLink, over the board's 128 MiB.
  `CONFIG_QEMU_ICOUNT=n` gives real time.
- `src/gps_input.c`: an f10.c fix as a MAVLink 2 `GPS_INPUT`; `STATUSTEXT`; the framing. Pure C.
- `src/gps_feed.c`: the hooks gps.c calls (each fix, each message) into the loopback port; starts the reader at boot;
  hands each fix's UTC to the vault.
- `src/vault_feed.c`: the AeroVault writer thread (§2b).
- `src/env_feed.c`: the I2C-1 sensors (CO, charger ADC, BME690) once a second -> vault EVENTs + NAMED_VALUE_FLOAT.
- `src/mic_feed.c`: the AeroMic -> AUDIO records (capture + encode threads); `MIC_SYNTH` in QEMU.
- `src/ins_tap.c/.h`: ArduPilot's raw IMU samples (the fork's `ap_zephyr_ins_sample` hook) into a ring for the vault.
- `src/vault_chip.h`, `vault_chip_nand.c` (CM5: cm5-firstlight's vault.c bring-up, the bad-block table, the flash
  API), `vault_chip_ram.c` (QEMU: 64 blocks, 8 MiB, in RAM, erased to 0xFF, programmed by AND).
- `tests/gps_input/`: `run.sh` — the encoder against pymavlink, then the mutants.
- `fork-fixes.patch`: `git diff` against the fork at `8cd34889`.
- `qemu/run.sh`: build, link, boot, check.
- `qemu/mavcheck.py`: heartbeats, parameters, streams.
- `qemu/mavf10.py`: f10.c on the generated F10 as GPS1; passes on the fix and EKF3's position.
- `qemu/mavgps.py`: feeds a GPS over SERIAL0 and watches EKF3. In the current QEMU image it competes with the f10
  feed for GPS1.
- `qemu/vault.sh`: `run.sh mavf10.py`, then dumps the RAM chip through the gdb stub and runs `qemu/vault_decode.py`:
  aeronode's vault2 reader (fetched from `` at the pin) on what the image wrote.

## 4. Build and run

Copy `hwdef/*` and `boards/*` into the fork's `libraries/AP_HAL_Zephyr/` (same layout), then from the fork root:

```bash
git apply <lima>/zephyr/ap-hal-zephyr-cm5/fork-fixes.patch
```

```bash
. ~/zephyrproject/.venv/bin/activate && python3 -m pip install empy==3.3.4 pexpect future lxml pymavlink
```

```bash
export LIMA_ZEPHYR=<lima>/zephyr ZEPHYR_BASE=~/zephyrproject/zephyr PATH=$HOME/zephyr-sdk-1.0.1/gnu/aarch64-zephyr-elf/bin:$PATH CROSS_COMPILE=$HOME/zephyr-sdk-1.0.1/gnu/aarch64-zephyr-elf/bin/aarch64-zephyr-elf-
```

`LIMA_ZEPHYR` is read on the first configure and then kept in the CMake cache.

```bash
./waf configure --board cm5_zephyr --no-submodule-update && ./waf plane && cmake --build build/cm5_zephyr/zephyr_build --target all
```

The `cmake --build` is the final link. The fork's waf hook for it never fires for `./waf plane` (§5). The output is
`build/<board>/zephyr_build/zephyr/zephyr.elf` and `zephyr.bin`. The submodules needed are waf, mavlink, DroneCAN,
littlefs, lwip and Micro-XRCE-DDS-Client, at upstream's pins.

For QEMU, configure `--board qemu_a53_zephyr` once, then:

```bash
APZ=<fork checkout> <lima>/zephyr/ap-hal-zephyr-cm5/qemu/run.sh mavf10.py 60
```

QEMU's serial port is TCP `127.0.0.1:5760` (MAVLink; every byte is also logged to `qemu/out/serial.log`), and its
gdb stub is on `127.0.0.1:1234`.

## 5. What had to change, and why [measured: each was a build, link or run failure]

**Fork bugs and gaps.** Fixed in the patch except the first three, which are worked around.

| where | what | why |
|---|---|---|
| `README` | `./waf arduplane` is not a waf command; upstream's is `./waf plane` | |
| `zephyr.py` final-link hook | only fires when the waf command equals the program name (`arducopter`), so never for `./waf plane` | link run by hand |
| `CROSS_COMPILE` | must be the full path prefix **and** the SDK bin must be on PATH | Zephyr's cross-compile finds gcc only by the prefix; waf looks for `-ar` on PATH |
| `ap_hal_zephyr_compat.h` | `memmem` shim now only when picolibc lacks it | picolibc 1.8.10 declares it under `_GNU_SOURCE`, so the `static` shim clashes |
| `RCInput.cpp` | `uart_irq_update()` returns `void` in Zephyr v4.5.0 | the fork used it as `bool` |
| `MockINS.cpp` (build) | `AP_InertialSensor_Backend::` on the DEVTYPE constants; `const`, not `constexpr` | the mock path did not compile at `8cd34889` |
| `MockINS.cpp` (run) | `accumulate()` now emits raw samples at 1 kHz; `update()` publishes via `update_accel/gyro()` | the mock only published filtered values, so `wait_for_sample()` never saw data and boot **spun forever in gyro calibration** (gdb backtrace, 100 % CPU) |
| `Util.cpp` `available_memory()` | reads Zephyr's `malloc_runtime_stats_get()` | picolibc's `mallinfo()` drags in a second malloc, giving duplicate `malloc` and `free` at link |
| `UARTDriver.cpp/.h`, `Kconfig` | **polled mode**: a UART whose DT node has no `interrupts` (or one forced with `CONFIG_AP_HAL_UART_FORCE_POLL_MASK`) is serviced by one thread at `K_PRIO_PREEMPT(0)` every `CONFIG_AP_HAL_UART_POLL_PERIOD_US` (100). RX: `uart_poll_in` into the RX ring. TX: the ring into `uart_poll_out`, no faster than the FIFO drains at the baud rate | Zephyr gives a PL011 without IRQs its no-IRQ API (`uart_pl011.c` `pl011_driver_api_noirq`), so the fork's `uart_irq_*` calls did nothing: on the CM5 SERIAL0 would never have sent or received a byte. It only worked in QEMU, whose PL011 has an IRQ. |
| `LoopbackUART.cpp/.h`, `HAL_Zephyr_Class.cpp` | `HAL_ZEPHYR_LOOPBACK_SERIAL n` makes SERIALn an in-memory port; board C code writes into it with `ap_zephyr_loopback_inject()` | the GPS hand-off (§2a) |
| `app/CMakeLists.txt` | includes the board's `dts_root.cmake`, if any, before `find_package(Zephyr)` | the RP1 SPI binding lives in LIMA; `DTS_ROOT` must be set before Zephyr is found |
| `Scheduler.cpp` `delay_microseconds` | sleeps (`k_usleep`, at least one tick), as the ChibiOS and Linux HALs do | it busy-waited: ArduPilot's main loop waits for each IMU sample there at priority 8, so every thread below it never ran (§2b) |
| `InsTap.cpp/.h`, `AP_InertialSensor_Backend.cpp` | `ap_zephyr_ins_sample()` (weak no-op) called after AP_Module's raw-sample hooks, on Zephyr only | the vault's IMU record: every raw sample, as ArduPilot rotated and calibrated it |
| `LoopbackUART.cpp/.h` | a 16 KiB TX ring with `ap_zephyr_loopback_drain()`; `txspace()` reports it | ArduPlane's own MAVLink out of SERIAL2 is the vault's row source (§2b); before, the port discarded TX |

**64-bit ARM (aarch64) specific.** The fork ships one board, BeagleV-Fire (RISC-V U54, no MMU in Zephyr). Its README
walks through a Cortex-R5F example (BeagleBone AI-64) that is not in the tree. There is no 64-bit ARM target.

| where | what | why |
|---|---|---|
| board `.conf`: TLS | `CONFIG_TOOLCHAIN_CROSS_COMPILE_SUPPORTS_THREAD_LOCAL_STORAGE=y`, `CONFIG_THREAD_LOCAL_STORAGE=y` | picolibc keeps `errno` in TLS (read through `tpidr_el0`), but the cross-compile toolchain variant never declares TLS, so `tpidr_el0` = 0. **Data abort at 0x10** on the first `errno` read: `AP_Terrain::open_file()` on thread `ap_io`, right after the GPS gave a position. See the verification note below. |
| `AP_Filesystem*.cpp` (upstream ArduPilot code) | skip the `int errno;` / `extern int errno;` lines on Zephyr | they clash with picolibc's TLS `errno` declaration |
| board `.conf`: heap | `CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE` set explicitly | on MMU targets Zephyr's default arena is **16 KiB**; ArduPilot allocates everything through libc `calloc` |
| `hwdef.h` | every feature default goes **before** the AP includes | AP_Math / AP_Mission pull in `AP_HAL_Boards.h` and the `*_config.h` headers, which fix any default not yet defined. Measured: `GPS1_TYPE` stayed 1 and AP_Mount stayed in (49 symbols) while their defines sat lower down. BVF's hwdef.h has the same layout. |
| `hwdef.h` | mock-sensor includes go after `<zephyr/sys/cbprintf.h>` | AP_Common's template `MAX` breaks cbprintf's `BUILD_ASSERT`. BVF has the same order in its mock path. |
| `hwdef.h` | dummy baro via `_add_backend(...)` | AP_Baro has no `ADD_BACKEND` macro |
| board `CMakeLists.txt` | `set_source_files_properties(... TARGET_DIRECTORY app ...)` | the board file is a CMake subdirectory; without `TARGET_DIRECTORY` its source properties never reach the parent's `app` target. Measured: `GPS_SYNTH` was silently missing (link error: `gps_start` undefined) and `-ffp-contract=off` with it. |
| `spi_rp1_poll.c` (LIMA) | falls back to the controller's `cs-gpios[cfg->peripheral]` when the caller passes no CS GPIO | the fork's `SPIDevice` zeroes `spi_config.cs` and puts the CS index in `.slave` (= `.peripheral`); the driver would have called `gpio_pin_set_dt()` on a NULL port |

**TLS fix, verified where it's used.** The QEMU board keeps terrain **on** so the path that crashed still runs.
After the fix, gdb on the running image shows:

- `AP_Terrain::io_failure = true`;
- `file_path` holds `/ardupilot/terrain/<tile>.DAT` for the fed position.

So `mkdir` failed and `errno` was read without a fault. The CM5 board turns terrain off: it has no storage.

## 6. The two routes compared

| | EKF3 as a library (`../ekf3-sizecheck/`) | AP_HAL_Zephyr fork (this) |
|---|---|---|
| what runs | NavEKF3 + AP_DAL only; our code feeds it sensor frames | all of ArduPlane: scheduler, params, MAVLink, modes, EKF3 |
| code | 180 KB | 1.6 MB |
| RAM | 408 KB total; EKF3 itself 7.8 KB heap + 2 KB stack | 2.2 MB static + 45 KB heap in use (+ stacks, UART buffers) |
| fits stock rpi_5 (512 KiB) | yes | no; the RAM region must be widened (unverified on hardware) |
| sensors | ours, via DAL frames | ArduPilot's own drivers on Zephyr buses (the IMU), or ours handing data in over MAVLink (the GPS) |
| has run | QEMU A53: holds the fed tilt, negative control | QEMU A53: boots, MAVLink, EKF3 active with a fed GPS |
| changes to upstream | none (shims live in our app) | 19 files of a one-person fork (off upstream since 2026-06-05), plus board config |
| upkeep | follows upstream EKF3 directly | tied to the fork's merges, or we carry the patch |

**Reading** (an engineering view, not a ruling): if the CM5's job is the AeroNode functions (VGSA, vault,
callouts) with an attitude estimate, the library route gives EKF3 at about a tenth of the code and with no fork
dependency. If the CM5 should be an ArduPilot autopilot, the fork now demonstrably works on aarch64. Still to do:

- check the memory map on a real CM5 and boot it there (then the open bench items in §2a);
- the AeroVault on the real chip (§2b, in QEMU on a RAM chip so far), and how a locked chip is released;
- the I2C sensors and the mic on the real board: built, host- and QEMU-tested, never on RP1;
- carry the patch, or upstream it to the fork.

Peter's call.
