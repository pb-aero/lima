# The ESP32-S3 box's RAM: build-only check, 2026-12-09

Peter, 2026-12-09: "Yes, build it". This follows his rulings that the ESP32-S3 is the whole box, that airspeed is
estimated from the wind (no pitot), and that the eMMC holds both the AeroVault ring and the JSONL session file
(`docs/esp32-collector-port-scope.md`). The question: do ArduPilot's AHRS, Wi-Fi, TLS, Bluetooth and a FAT file system
on eMMC fit together in the S3's internal RAM? **Built only, for `esp32s3_devkitc/esp32s3/procpu`: nothing here has
run.** Zephyr v4.5, SDK 1.0.1 (GCC 14.3.0), ArduPilot `fa6c8232d4`.

## 1. Answer

**Yes, with room, but LIMA's own buffers must go to PSRAM.** With everything in and the ArduPilot heap cut to a
48 KiB guess, internal RAM is **93 % used (27 KB free)**. With the N16R8's octal PSRAM switched on and the Wi-Fi
buffers moved there, it is **81 % used (76 KB free)**. Flash is not a concern: the image is 1.2 MB of 16 MB.

What is not in these builds is LIMA's own C (vault, GPS, mic, env sensors, landing lock, VGSA, and the collector port
still to write). On the CM5 those files hold **642 KB of static buffers** `[measured: CM5 image, 2026-12-07]`, more
than the S3's whole internal RAM. Most of it is streaming rings and queues sized for a 2 GB computer (IMU tap 128 KB,
mic ring 128 KB + 32 KB, GPS state 62 + 28 KB, vault queue 35 KB, landing history 33 KB, a 32 KB thread stack). On the
S3 the rings belong in PSRAM, which is what it is for, and the rest needs sizing to the S3. That is work in the port,
not a reason the box cannot be built.

## 2. The builds [measured: linker "Memory region" output and `size -A`]

Internal DRAM (`dram0_0_seg`, 399,108 B) is the budget. On the S3 the IRAM and DRAM regions are two views of the same
SRAM: the linker's `.dram0.dummy` reserves, in DRAM, the part IRAM code occupies, so the DRAM figure is the whole
internal use.

| Build | DRAM used | % of 399,108 | Code in flash (`.text`) |
|---|---|---|---|
| EKF3 trial as built 2026-12-09 (128 KiB arena, 32 KiB main stack) | 208,968 | 52.4 | 196,880 |
| EKF3, trimmed (`trim.conf`: 48 KiB arena, 8 KiB main stack) | 102,472 | 25.7 | 196,880 |
| + eMMC and FAT (`fat.conf`, `emmc.overlay`) | 108,208 | 27.1 | — |
| + Bluetooth LE (`bt.conf`) | 186,200 | 46.7 | — |
| + Wi-Fi, IPv4/TCP, HTTP client and server (`wifi.conf`) | 236,200 | 59.2 | — |
| + Wi-Fi and TLS (`wifi.conf`, `tls.conf`) | 308,128 | 77.2 | — |
| EKF3 + all of the above | 369,416 | 92.6 | 789,328 |
| EKF3 + all, Wi-Fi buffers in PSRAM (`psram.conf`) | 320,160 | 80.2 | 791,952 |
| **AP_AHRS** (`-DAHRS=ON`), trimmed | 105,128 | 26.3 | 334,288 |
| **AP_AHRS + all** | **372,040** | **93.2** | 927,136 |
| **AP_AHRS + all, Wi-Fi buffers in PSRAM** | **322,784** | **80.9** | 929,744 |

Each layer's cost in internal RAM, from the rows above: **eMMC and FAT 6 KB; Bluetooth 84 KB; Wi-Fi with HTTP 134 KB;
TLS 72 KB more; AP_AHRS and the sensor front-ends 3 KB static** over EKF3 alone. Most of the radios' share is
heap reserved for them at build time: Zephyr's system heap is 81,276 B with Wi-Fi and Bluetooth (51,200 for Wi-Fi,
25,600 for Bluetooth, from their drivers' Kconfig), and TLS adds a 60,000 B mbedTLS heap. With the Wi-Fi heap in
PSRAM the system heap drops to 55,468 B.

## 3. What the AP_AHRS build contains

`src/ahrs_main.cpp`, built with `-DAHRS=ON`: ArduPilot's AP_AHRS (EKF3 + DCM fallback) over AP_InertialSensor,
AP_Baro, Compass and AP_GPS (u-blox only, the F10's protocol), configured as an ArduPlane build with every feature
the box does not have switched off: no pitot (`AP_AIRSPEED_ENABLED=0`), no ArduPilot logging or GCS, no mission,
terrain, mount, rangefinder, optical flow, beacon, external AHRS, RC input, battery monitor, gyro FFT, compass motor
compensation or calibration. The symbols are present in the image `[measured: nm]`: `AP_AHRS::update`,
`AP_AHRS_DCM::update`, `NavEKF3::UpdateFilter`, `AP_AHRS::_airspeed_EAS` (the wind-synthetic airspeed),
`AP_InertialSensor::update`, `AP_Baro::update`, `Compass::read`, `AP_GPS_UBLOX::read`.

Static RAM of the ArduPilot objects is small (`ahrs` 1,680 B, `ins` 1,352, `gps` 992, `compass` 632, `baro` 420).
**Their real cost is heap allocated at start-up**: EKF3's cores, the sensor backends, the INS sample buffers. That
is not measured here: the 48 KiB arena is a guess `[assumed]`. Two data points: EKF3 alone took 8,888 B of heap
`[measured: QEMU, 2026-12-04]`; the whole CM5 ArduPlane image took 45,320 B `[measured: QEMU MEMINFO]`, on a 64-bit
CPU and with the vehicle code, GCS and logger the box does not have. **Measuring the heap needs a run with real
sensors**, on a board.

## 4. How the build was made, and what it is not

- **The HAL is a placeholder.** ArduPilot's own `AP_HAL_Empty` no longer compiles against this ArduPilot (abstract
  Scheduler and Util, an outdated HAL constructor), so the build uses the EKF3 check's HAL: every driver `nullptr` but a
  Util, with time and panic from Zephyr. That is enough for the linker to measure; it cannot run. A real box needs a
  real HAL: the APZ fork's Zephyr HAL is CM5-specific (RP1 SPI/I2C/UART), so the S3 needs its own SPI, I2C, UART,
  scheduler and storage drivers under it.
- **No sensor backends are linked.** With no probe list for this board, AP_InertialSensor, AP_Baro and Compass probe
  nothing, so Invensensev3, BMP581 and MMC5983 code is absent. Their cost is code (flash, plentiful) and heap.
- **The layers are linked, not exercised.** `esp32/layers.c` mounts the eMMC, brings Wi-Fi up, serves one HTTP
  resource, makes one TLS POST and advertises over Bluetooth, from `SYS_INIT`, so the linker keeps what a box would.
  It has not run.
- **Wi-Fi is station or access point, one at a time.** Both at once (`ESP32_WIFI_AP_STA_MODE`) needs Zephyr's Wi-Fi
  network manager, i.e. the wpa_supplicant (hostap) stack, which was not sized.
- **The TLS set is Zephyr's `samples/net/sockets/http_get/overlay-tls.conf`** (7 KB records, one ECDHE-RSA suite).
  AeroSync's real certificate and suite may need more.

## 5. What would free more internal RAM (not tried)

- **mbedTLS heap (60 KB) to PSRAM**: Zephyr has `CONFIG_MBEDTLS_HEAP_CUSTOM_SECTION` (section `.mbedtls_heap`); a
  linker snippet would have to put it into the S3's `.ext_ram.bss`. Or upload through the phone and drop TLS.
- **Bluetooth heap**: the ESP32 driver offers only the system heap (`ESP_BT_HEAP_SYSTEM`); 25.6 KB stays internal.
  Dropping Bluetooth (phone over Wi-Fi only) saves 84 KB.
- **Net buffer and context counts** are Zephyr's sample values (20 RX/TX buffers, 10 contexts) and could be cut.

## 6. Downloads for this check

From Zephyr's own west manifest, under "Yes, build it": the `fatfs`, `mbedtls` and `tf-psa-crypto` modules (`west
update`). Nothing else.

## 7. Reproduce

```bash
L="esp32/trim.conf;esp32/fat.conf;esp32/wifi.conf;esp32/tls.conf;esp32/bt.conf"
west build -p always -b esp32s3_devkitc/esp32s3/procpu -d build-s3-box . -- -DAHRS=ON "-DEXTRA_CONF_FILE=$L" -DEXTRA_DTC_OVERLAY_FILE=esp32/emmc.overlay
```

Add `;esp32/psram.conf` to the list for the PSRAM row. The default build (no `-DAHRS`, no layers) is unchanged: same
image size on the S3 (208,968 B DRAM), and the QEMU EKF3 check still gives 8,888 B heap, 2,032 B stack, roll 9.88°.
