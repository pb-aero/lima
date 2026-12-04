# ArduPlane on Zephyr for the CM5 — the AP_HAL_Zephyr fork route

**Question (Peter, 2026-12-04):** there is a community port of ArduPilot to Zephyr. Can we use it for the CM5?

**Answer:** it builds. A full ArduPlane links into a Zephyr `zephyr.elf` for `rpi_5/bcm2712/swd` (CM5 / Pi 5,
Cortex-A76) with LIMA's board files here, plus five small fixes across seven files of the fork (`fork-fixes.patch`, applies clean to `8cd34889`) [measured]. It
has **not booted anywhere**: there is no QEMU model of the BCM2712 and nothing was run on a CM5. Treat it as
"compiles and links", nothing more.

| | |
|---|---|
| fork | `github.com/marcoantonio-ferrera/ardupilot`, `master` @ `8cd34889` (2026-06-17), branched from upstream 2026-06-05 |
| Zephyr | v4.5.0 (the fork pins `3c64b79ddb`, which is not in our Zephyr clone; v4.5.0 used instead) |
| toolchain | Zephyr SDK 1.0.1, GCC 14.3.0 `aarch64-zephyr-elf`, picolibc 1.8.10 |
| sensors | mock IMU + dummy baro (`CONFIG_AP_HAL_ZEPHYR_MOCK_SENSORS`); no compass, no GPS driver on any port |

## The image [measured]

| | bytes |
|---|---:|
| code (`text` + `rodata`) | 1,674,740 (1.6 MB) |
| static data (`bss`, excluding the heap) | 564,686 |
| malloc arena (`CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE`) | 33,554,432 (set, not measured as needed) |
| main stack | 262,144 |
| `zephyr.bin` | 1,688,504 |
| RAM region used | 35,380 KB of the 64 MB the overlay gives it |

EKF3 is inside (159 `NavEKF3_core::` symbols), as is the mock IMU probe.

**It does not fit Zephyr's stock rpi_5 memory map.** That map is 512 KiB at `0x200000`, and even without the heap
the image is about 2.3 MB. The overlay widens the region to 64 MiB. The CM5 has gigabytes of DRAM there, but the
Pi firmware's reserved regions above the load address have **not** been checked [open]. The 32 MiB arena copies
the fork's BVF config, whose comment reads "EKF3 needs ~6–10 MB of heap". In our library build one EKF3 core
took 7.8 KB of heap (`../ekf3-sizecheck/`), so the arena is probably far larger than needed. Measure on a running
image before trimming it.

## Files

- `hwdef/cm5_zephyr/hwdef.dat`, `hwdef.h`: board name, the Zephyr board target, the mock sensors, MAVLink on
  SERIAL0, no logging and no filesystem (Zephyr's rpi_5 has no SD or eMMC driver).
- `boards/rpi/cm5_zephyr/`:
  - `CMakeLists.txt`: ABI flags `-mcpu=cortex-a76 -mabi=lp64`.
  - `.overlay`: SERIAL0 = RP1 UART0 (the debug header), RAM widened to 64 MiB.
  - `.conf`: Kconfig (C++17, FPU, POSIX API, malloc arena, mock sensors).
- `fork-fixes.patch`: `git diff` against the fork at `8cd34889`.

## Build

Copy `hwdef/cm5_zephyr` and `boards/rpi/cm5_zephyr` into the fork's `libraries/AP_HAL_Zephyr/`, then from the fork
root:

```bash
git apply <lima>/zephyr/ap-hal-zephyr-cm5/fork-fixes.patch
```

```bash
. ~/zephyrproject/.venv/bin/activate && python3 -m pip install empy==3.3.4 pexpect future lxml
```

```bash
export ZEPHYR_BASE=~/zephyrproject/zephyr PATH=$HOME/zephyr-sdk-1.0.1/gnu/aarch64-zephyr-elf/bin:$PATH CROSS_COMPILE=$HOME/zephyr-sdk-1.0.1/gnu/aarch64-zephyr-elf/bin/aarch64-zephyr-elf-
```

```bash
./waf configure --board cm5_zephyr --no-submodule-update && ./waf plane
```

```bash
cmake --build build/cm5_zephyr/zephyr_build --target all
```

The last step is the final link. The fork's waf hook for it never fires for `./waf plane` (see below). The output
is `build/cm5_zephyr/zephyr_build/zephyr/zephyr.elf` and `zephyr.bin`. The submodules need waf, mavlink, DroneCAN,
littlefs, lwip and Micro-XRCE-DDS-Client (the same pins as upstream).

## What had to change, and why [measured: each was a build or link error]

**Fork bugs and gaps.** Some are fixed in the patch; the build-command gaps are worked around.

| where | what | why |
|---|---|---|
| `README` | `./waf arduplane` is not a waf command; upstream's is `./waf plane` | |
| `zephyr.py` final-link hook | only fires when the waf command equals the program name (`arducopter`), so never for `./waf plane` | link run by hand |
| `CROSS_COMPILE` | must be the full path prefix **and** the SDK bin must be on PATH | Zephyr's cross-compile finds gcc only by the prefix; waf looks for `-ar` on PATH |
| `ap_hal_zephyr_compat.h` | `memmem` shim now only when picolibc lacks it | picolibc 1.8.10 declares it under `_GNU_SOURCE`, so the `static` shim clashes |
| `RCInput.cpp` | `uart_irq_update()` returns `void` in Zephyr v4.5.0 | the fork used it as `bool` |
| `MockINS.cpp` | `AP_InertialSensor_Backend::` on the DEVTYPE constants; `const`, not `constexpr` | the mock path did not compile at `8cd34889`; it looks unbuilt since the last refactor [assumed] |
| `Util.cpp` `available_memory()` | reads Zephyr's `malloc_runtime_stats_get()` | picolibc's `mallinfo()` drags in a second malloc, giving duplicate `malloc` and `free` at link |

**64-bit (aarch64) specific.** The fork ships one board, BeagleV-Fire (RISC-V U54, no MMU in Zephyr). Its README
walks through a Cortex-R5F example (BeagleBone AI-64) that is not in the tree. No 64-bit ARM target.

| where | what | why |
|---|---|---|
| `AP_Filesystem*.cpp` (upstream ArduPilot code) | skip the `int errno;` / `extern int errno;` lines on Zephyr | aarch64 picolibc's errno is thread-local |
| board `.conf` | `CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE` set explicitly | on MMU targets Zephyr's default arena is **16 KiB**; ArduPilot allocates everything through libc `calloc` |
| `hwdef.h` | mock-sensor includes go after `<zephyr/sys/cbprintf.h>` | AP_Common's template `MAX` breaks cbprintf's `BUILD_ASSERT`. BVF's hwdef.h has the same order in its mock path. |
| `hwdef.h` | dummy baro via `_add_backend(...)` | AP_Baro has no `ADD_BACKEND` macro |

## The two routes compared

| | EKF3 as a library (`../ekf3-sizecheck/`) | AP_HAL_Zephyr fork (this) |
|---|---|---|
| what runs | NavEKF3 + AP_DAL only; our code feeds it sensor frames | all of ArduPlane: scheduler, params, MAVLink, modes, EKF3 |
| code | 180 KB | 1.6 MB |
| RAM | 408 KB total; EKF3 itself 7.8 KB heap + 2 KB stack | 2.3 MB static + a heap (32 MB set) |
| fits stock rpi_5 (512 KiB) | yes | no; the RAM region must be widened (unverified on hardware) |
| sensors | ours, via DAL frames | needs Zephyr drivers per sensor (I2C/SPI through DT aliases) |
| has run | yes, in QEMU (attitude test + negative control) | no |
| changes to upstream | none (shims live in our app) | 5 fixes (7 files) to a one-person fork, off upstream since 2026-06-05 |
| upkeep | follows upstream EKF3 directly | tied to the fork's merges, or we carry the patch |

**Reading** (an engineering view, not a ruling): if the CM5's job is the AeroNode functions (VGSA, vault,
callouts) with an attitude estimate, the library route gives EKF3 at about 1 % of the cost and with no fork
dependency. If the CM5 should be an ArduPilot autopilot, the fork is the only route that exists. But it is
unbooted on this SoC, single-maintainer, and every sensor needs a Zephyr driver. Peter's call.
