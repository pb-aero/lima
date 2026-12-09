# EKF3 build check — ArduPilot's NavEKF3 on Zephyr, as a library

**Question:** can ArduPilot's EKF3 run inside a Zephyr image on the CM5 (BCM2712, Cortex-A76) without porting
ArduPilot, and what does it cost in code, RAM and time?

**Answer (2026-12-04):** yes. NavEKF3 + AP_DAL, with no vehicle code and no HAL port, compiles and links for
`rpi_5/bcm2712/swd` and fits in that board's 512 KiB RAM image. The same app boots on `qemu_cortex_a53`, where
the filter initialises, runs 30 s of IMU at 400 Hz, and settles to the tilt it was fed (both signs). Numbers in
[RESULTS-2026-12-04.md](RESULTS-2026-12-04.md). It has not run on a real CM5.

## How it works

This is the library set of ArduPilot's own `libraries/AP_DAL/examples/AP_DAL_Standalone` example (minus EKF2),
compiled from an ArduPilot checkout named by `$ARDUPILOT` into a Zephyr app. **No ArduPilot source is copied
into this repo.** The board is ArduPilot's `HAL_BOARD_EMPTY`; every HAL driver is `nullptr` except a `Util`
(EKF3 allocates its cores through `hal.util->malloc_type()`).

The data path is ArduPilot's Replay path: EKF3 reads only the DAL (data abstraction layer), and the DAL is fed
the same log frames Replay feeds it, through `AP_DAL::handle_message()`. A box would build these frames from its
own sensors (IMU delta-velocity/delta-angle, GPS, baro, compass), which keeps the EKF identical to upstream with
no AP_InertialSensor/AP_GPS ports.

`src/main.cpp` sends:

| frame | what it says |
|---|---|
| `RFRN` | vehicle state: fixed wing, EKF type 3, free heap |
| `RISH` | IMU header: 400 Hz, one accel, one gyro |
| `RGPH` / `RGPI` | one GPS, connected, **no fix**, 0.2 s lag (EKF3's default sources need a GPS lag before a core starts) |
| per frame: `RFRH` + `RISI` | time, then one IMU sample: a stationary IMU at a fixed roll/pitch |

It then calls `InitialiseFilter()` until true and `UpdateFilter()` on every frame, as the vehicle loop does.

### Shims (each one says why in its header)

- `src/shim/AP_HAL/board/empty.h`: upstream's `empty.h` names `Empty::Semaphore` without declaring it.
- `src/shim/empty_semaphore.cpp`: that class's give/take, with AP_HAL_Empty's logic.
- `src/ap_config.h`: what waf's generated `ap_config.h` would hold.
- `main.cpp`: a real `AP_Param::setup_object_defaults` (the upstream example stubs it out, so `EK3_ENABLE` is 0
  and the filter never starts), plus stubs for the logger, `AP::ins()` and `AP_HAL::init()`.

## Build and run

You need an ArduPilot checkout (tested at `fa6c8232d4`, 2026-06-30) with its generated MAVLink headers. A
baseline SITL configure + build of the standalone example writes them:

```bash
cd $ARDUPILOT && ./waf configure --board sitl --debug --disable-scripting --no-gcs --no-submodule-update && ./waf --target tool/AP_DAL_Standalone
```

Then, from this directory (Zephyr v4.5.0, SDK 1.0.1):

```bash
. ~/zephyrproject/.venv/bin/activate && export ZEPHYR_BASE=~/zephyrproject/zephyr ARDUPILOT=<checkout>
```

```bash
west build -p always -b qemu_cortex_a53 -d build-qemu . && west build -d build-qemu -t run
```

```bash
west build -p always -b rpi_5/bcm2712/swd -d build-rpi5 .
```

ESP32-S3 (build only, `RESULTS-ESP32S3-2026-12-09.md`; needs `pip install "esptool>=5.0.2"`, `west update
hal_espressif`, `west blobs fetch hal_espressif` and the SDK's `xtensa-espressif_esp32s3_zephyr-elf` toolchain):

```bash
west build -p always -b esp32s3_devkitc/esp32s3/procpu -d build-s3 .
```

The ESP32-S3 box's RAM check (`RESULTS-ESP32S3-RAM-2026-12-09.md`): `-DAHRS=ON` builds `src/ahrs_main.cpp` (AP_AHRS +
sensor front-ends) instead of the EKF3 check, and `esp32/*.conf` + `esp32/emmc.overlay` add eMMC/FAT, Wi-Fi + HTTP,
TLS, Bluetooth LE, PSRAM and a trimmed heap; needs `west update fatfs mbedtls tf-psa-crypto`:

```bash
L="esp32/trim.conf;esp32/fat.conf;esp32/wifi.conf;esp32/tls.conf;esp32/bt.conf"
west build -p always -b esp32s3_devkitc/esp32s3/procpu -d build-s3-box . -- -DAHRS=ON "-DEXTRA_CONF_FILE=$L" -DEXTRA_DTC_OVERLAY_FILE=esp32/emmc.overlay
```

The QEMU run prints sizes, heap, stack, `UpdateFilter()` timing and the attitude, then `EKF3 CHECK DONE`.

**Negative control:** feed a different tilt and check the filter follows it:

```bash
west build -p always -b qemu_cortex_a53 -d build-neg . -- '-DEXTRA_CXXFLAGS=-DROLL_DEG=-20.0f -DPITCH_DEG=-12.0f'
```

## What this is not

- Not flight code. No real sensors, no GPS fix, no yaw source (so EKF3 aligns tilt only).
- The QEMU timing is not CM5 timing. QEMU runs with `-icount shift=4`, a synthetic clock.
- Nothing here has run on a CM5. The rpi_5 image is only built and size-checked.

The other route, a full ArduPilot on Zephyr through the community AP_HAL_Zephyr fork, and the two compared side by
side: [`../ap-hal-zephyr-cm5/README.md`](../ap-hal-zephyr-cm5/README.md).
