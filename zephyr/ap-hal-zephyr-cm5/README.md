# ArduPlane on Zephyr for the CM5 — the AP_HAL_Zephyr fork route

**Question (Peter, 2026-12-04):** there is a community port of ArduPilot to Zephyr. Can we use it for the CM5? Then
"build the fork for rpi_5", then "boot it in QEMU".

**Answer:** it builds, boots and runs. With LIMA's board files here plus six fixes across eight files of the fork
(`fork-fixes.patch`, which applies clean to `8cd34889`) [measured]:

- a full ArduPlane links into a Zephyr image for `rpi_5/bcm2712/swd` (CM5 / Pi 5, Cortex-A76);
- the same code, built for QEMU's Cortex-A53 `virt` machine, **boots and runs**. It serves MAVLink, and once fed a
  GPS fix, EKF3 starts and becomes the active AHRS.

**It has not run on a CM5.** QEMU has no BCM2712 model. The A53 run tests the fork, the aarch64 build and ArduPlane
itself, not the CM5's peripherals (RP1 UART, its timers, its memory map).

| | |
|---|---|
| fork | `github.com/marcoantonio-ferrera/ardupilot`, `master` @ `8cd34889` (2026-06-17), branched from upstream 2026-06-05; 8 commits, one author |
| Zephyr | v4.5.0 (the fork pins `3c64b79ddb`, which is not in our Zephyr clone; v4.5.0 used instead) |
| toolchain | Zephyr SDK 1.0.1, GCC 14.3.0 `aarch64-zephyr-elf`, picolibc 1.8.10 |
| sensors | mock IMU + dummy baro (`CONFIG_AP_HAL_ZEPHYR_MOCK_SENSORS`), no compass. QEMU only: a GPS fed over MAVLink. |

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

| | bytes |
|---|---:|
| code (`text` + `rodata`) | 1,596,188 (1.6 MB) |
| static data (`bss`, excluding the heap) | 562,254 |
| malloc arena (`CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE`) | 33,554,432 set; 45,320 used in QEMU (§1) |
| main stack | 262,144 |
| `zephyr.bin` | 1,610,368 |
| RAM region used | 35,304 KB of the 64 MB the overlay gives it |

EKF3 is inside (158 `NavEKF3_core::` symbols). Mount and terrain are compiled out (0 symbols).

**It does not fit Zephyr's stock rpi_5 memory map.** That map is 512 KiB at `0x200000`; even with a small heap, the
code and static data alone are about 2.2 MB. The overlay widens the region to 64 MiB. The CM5 has gigabytes of DRAM
there, but the Pi firmware's reserved regions above the load address have **not** been checked [open].

## 3. Files

- `hwdef/cm5_zephyr/`, `hwdef/qemu_a53_zephyr/`:
  - `hwdef.dat`: board name and Zephyr board target.
  - `hwdef.h`: the mock sensors, MAVLink on SERIAL0, no logging or filesystem. The QEMU board adds the MAVLink
    GPS and keeps terrain on, see §5.
- `boards/rpi/cm5_zephyr/`:
  - `CMakeLists.txt`: ABI flags `-mcpu=cortex-a76 -mabi=lp64`.
  - `.overlay`: SERIAL0 = RP1 UART0 (the debug header), RAM widened to 64 MiB.
  - `.conf`: Kconfig — C++17, FPU, POSIX API, TLS, malloc arena, mock sensors.
- `boards/qemu/qemu_a53_zephyr/`: the same for QEMU `virt`. Its one PL011 UART carries both the console and MAVLink,
  over the board's 128 MiB. `CONFIG_QEMU_ICOUNT=n` gives real time.
- `fork-fixes.patch`: `git diff` against the fork at `8cd34889`.
- `qemu/run.sh`: build, link, boot, check.
- `qemu/mavcheck.py`: heartbeats, parameters, streams.
- `qemu/mavgps.py`: feeds a GPS and watches EKF3.

## 4. Build and run

Copy `hwdef/*` and `boards/*` into the fork's `libraries/AP_HAL_Zephyr/` (same layout), then from the fork root:

```bash
git apply <lima>/zephyr/ap-hal-zephyr-cm5/fork-fixes.patch
```

```bash
. ~/zephyrproject/.venv/bin/activate && python3 -m pip install empy==3.3.4 pexpect future lxml pymavlink
```

```bash
export ZEPHYR_BASE=~/zephyrproject/zephyr PATH=$HOME/zephyr-sdk-1.0.1/gnu/aarch64-zephyr-elf/bin:$PATH CROSS_COMPILE=$HOME/zephyr-sdk-1.0.1/gnu/aarch64-zephyr-elf/bin/aarch64-zephyr-elf-
```

```bash
./waf configure --board cm5_zephyr --no-submodule-update && ./waf plane && cmake --build build/cm5_zephyr/zephyr_build --target all
```

The `cmake --build` is the final link. The fork's waf hook for it never fires for `./waf plane` (§5). The output is
`build/<board>/zephyr_build/zephyr/zephyr.elf` and `zephyr.bin`. The submodules needed are waf, mavlink, DroneCAN,
littlefs, lwip and Micro-XRCE-DDS-Client, at upstream's pins.

For QEMU, configure `--board qemu_a53_zephyr` once, then:

```bash
APZ=<fork checkout> <lima>/zephyr/ap-hal-zephyr-cm5/qemu/run.sh mavgps.py 60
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
| sensors | ours, via DAL frames | needs a Zephyr driver per sensor (I2C/SPI through DT aliases) |
| has run | QEMU A53: holds the fed tilt, negative control | QEMU A53: boots, MAVLink, EKF3 active with a fed GPS |
| changes to upstream | none (shims live in our app) | 6 fixes (8 files) to a one-person fork, off upstream since 2026-06-05, plus board config |
| upkeep | follows upstream EKF3 directly | tied to the fork's merges, or we carry the patch |

**Reading** (an engineering view, not a ruling): if the CM5's job is the AeroNode functions (VGSA, vault,
callouts) with an attitude estimate, the library route gives EKF3 at about a tenth of the code and with no fork
dependency. If the CM5 should be an ArduPilot autopilot, the fork now demonstrably works on aarch64. Still to do:

- check the memory map on a real CM5 and boot it there;
- write Zephyr drivers for the real IMU, baro, compass and GPS;
- carry the patch, or upstream it to the fork.

Peter's call.
