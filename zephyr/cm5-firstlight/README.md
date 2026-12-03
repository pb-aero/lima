# CM5 first light — Zephyr on a spare Compute Module 5

**Status: built, NOT yet run on hardware** (2026-12-03, LIMA). Zephyr v4.5.0, SDK 1.0.1, board
`rpi_5` (BCM2712 — the CM5's SoC). Purpose: the cheapest test of whether Zephyr is a usable base for
an AeroNode port — does it boot on a CM5, is RP1 (the I/O chip behind PCIe) reachable, which drivers
come up — and then the first AeroNode peripheral: the **ICM-45686 IMU on RP1 SPI0** (same bus, CS and
SPI mode as AeroNode's `spidev0.0` under Linux).

> **Use a spare CM5 on a CM5 IO board — not BB1/BB2.** Writing the boot partition replaces the
> module's OS. On the AeroNode carrier GPIO14/15 are the GPS UART, so this console would collide
> with the GPS.

## What's on the card

`./make-card.sh` builds and fills `card/` (gitignored). Copy the **contents** of `card/` to the root
of a FAT32 partition on an MBR-formatted card/eMMC:

| File | What |
|---|---|
| `config.txt` | `kernel=zephyr.bin`, `enable_uart=1`, `uart_2ndstage=1` (from Zephyr's rpi_5 docs) |
| `zephyr.bin` | first-light app, console on **RP1 UART0 = GPIO14/15** (board `rpi_5/bcm2712/swd`) |
| `zephyr-uart10.bin` | same app, console on the **BCM2712 debug UART** (board `rpi_5/bcm2712`) |
| `bcm2712-rpi-cm5-cm5io.dtb`, `-cm5l-cm5io.dtb`, `-rpi-5-b.dtb` | firmware device trees, pinned to raspberrypi/firmware `d86e09b`, hashes in `dtb.sha256` |

Zephyr ignores the `.dtb` (its devicetree is compiled in); they're there for the Pi firmware.

**Getting it onto the module:**
- **CM5 Lite** (no eMMC): put the files on a micro-SD card in the CM5 IO board's slot.
- **CM5 with eMMC**: put the module in USB-boot mode per the CM5 IO board docs, run `rpiboot` with
  the `mass-storage-gadget64` from raspberrypi/usbboot so the eMMC shows up as a disk, then format the
  first partition FAT32 and copy the files. `[assumed — follow the current usbboot README]`

## Wiring the console

3.3 V USB-UART adapter, 115200 8N1:

| Adapter | CM5 IO board 40-pin header |
|---|---|
| GND | pin 6 |
| RX | pin 8 (GPIO14, TXD) |
| TX | pin 10 (GPIO15, RXD) |

On the Mac: `screen /dev/tty.usbserial-* 115200` (quit: Ctrl-A then K).

## What to look for (pass/fail ladder)

1. **Banner on GPIO14/15:**
   ```
   *** Booting Zephyr OS build v4.5.0 ***
   === AeroNode CM5 first light ===
   board   : rpi_5/bcm2712/swd
   console : /soc/pcie@.../.../serial@1f00030000
   ```
   That alone proves: firmware loaded Zephyr, Zephyr brought up PCIe, and RP1's UART works.
   `[firstlight] up N s` repeats every 5 s.
2. **ACT LED blinks at 1 Hz** — BCM2712 AON GPIO 9 works. (Wired that way on the Pi 5; not checked on CM5.)
3. **`pcie ls`** at the `uart:~$` prompt — RP1 should be listed (Raspberry Pi vendor ID; exact IDs not checked).
4. **`device list`** — note which devices are READY. This is the real inventory for an AeroNode port.
5. `kernel threads`, `kernel uptime` — scheduler sanity.
6. **ICM-45686 on RP1 SPI0** — see the next section.

**If nothing appears on GPIO14/15:** the firmware's own `uart_2ndstage` messages go to the debug UART,
not GPIO14/15, so silence there before Zephyr starts is normal. If Zephyr's banner never comes, change
`kernel=` to `zephyr-uart10.bin` and try the BCM2712 debug UART — whether the CM5 brings that UART out
on the IO board is **not checked**.

## ICM-45686 on RP1 SPI0

Zephyr 4.5 has **no RP1 SPI support**. RP1's SPI blocks are Synopsys DW APB SSI, the same IP as
Zephyr's `snps,designware-spi` driver. But that driver is interrupt-driven and its binding requires
`interrupts`, and Zephyr's `bcm2712.dtsi` routes no RP1 interrupts at all (the RP1 UARTs run polled
for the same reason). So this app carries its own **polled** driver.

| File | What |
|---|---|
| `drivers/spi_rp1_poll.c` | Polled DW SSI driver, compatible `aerosense,rp1-spi-poll`. Controller mode, 8-bit, MSB-first, SPI modes 0–3, one byte in flight, GPIO chip-select, 2 ms timeout on every FIFO wait. |
| `dts/bindings/aerosense,rp1-spi-poll.yaml` | Its binding, plus `vendor-prefixes.txt` for `aerosense`. |
| `app.overlay` | Adds RP1 SPI0 at `0x1f_0005_0000`, pinmux for GPIO9/10/11, CS on GPIO8, and the ICM-45686 at CS0, 1 MHz. Applies to both images. |
| `src/imu.c` | Register-level probe ladder, plus an `imu` shell command. |

The SSI's own registers aren't touched during boot. The driver's init only sets the pads and CS. The
first SSI read happens after the app prints `spi0 : first read of SSI registers at 0x1f00050000 ...`.
So if that read stalls, the console stops on a line that says exactly what stalled, and everything
above it (banner, LED, PCIe) has already reported.

### Wiring an ICM-45686 breakout to the CM5 IO board header

| Signal | ICM-45686 | Header pin | GPIO |
|---|---|---|---|
| SCLK | SCLK/SCL | 23 | 11 |
| MOSI | SDI/SDA | 19 | 10 |
| MISO | SDO | 21 | 9 |
| CS | CS | 24 | 8 |
| 3.3 V | VDD + VDDIO | 1 or 17 | — |
| GND | GND | 20 or 25 | — |

Check the breakout's supply and logic levels before powering it — not checked here. Keep the wires
short; 1 MHz is forgiving. This is the AeroNode IMU's own bus, CS and mode (`hwdef.dat`:
`spidev0.0`, `SPI_MODE_0`). The console stays on GPIO14/15 (pins 8/10), which don't collide.

### What to look for

After the first-light banner:

```
--- ICM-45686 on RP1 SPI0 ---
spi0    : first read of SSI registers at 0x1f00050000 ...
spi0    : ready @ 0x1f00050000, IDR 0x........, SSI_VERSION 0x........
          CTRLR0 probe 0x........ -> frame size at bit N, TX FIFO depth N
whoami  : 0xe9 0xe9 0xe9 (want 0xe9) -> ICM-45686
          SCLK 1000000 Hz if RP1 clk_sys is 200000000 Hz
config  : ACCEL_CONFIG0 0x19 GYRO_CONFIG0 0x19 PWR_MGMT0 0x0f -> write/read-back ok
imu     : a[mg]    ...    ...    ... |a| ~1000  g[mdps] ...  T ~25-40 C
imu     : PASS
```

Then a fresh sample is printed with every 5-second heartbeat.

| Where it stops / what it says | Means |
|---|---|
| Console stops after `first read of SSI registers` | The SSI block didn't answer the CPU's read: wrong address, SPI0 not clocked, or SPI0 held in reset. Report it, it's the most informative failure. |
| IDR / SSI_VERSION / FIFO depth all `0xffffffff` / 0 | The read completed but nothing decodes at that address. Same suspects. |
| `transfer error -116`-style timeout | The SSI is visible but never shifts bits. Its clock is probably off. |
| `whoami 0xff` | MISO is idle high (the pull-up), so nothing is answering. Check power, CS on pin 24, MISO on pin 21. |
| `whoami 0x00` | MISO is stuck low. Check SCLK on pin 23, or a short. |
| Other WHO_AM_I value | A different InvenSense part, wrong SPI mode, or bit errors. Try `imu reg 0x72` several times. |
| `config ... FAIL` | Reads work but writes don't land. Check MOSI on pin 19. |
| `|a|` far from 1000 mg at rest | Scale or byte-order problem in the conversion. |

The shell is on the same console:

| Command | What it does |
|---|---|
| `imu probe` | Re-runs the ladder |
| `imu read 10` | Takes 10 samples, 100 ms apart |
| `imu reg 0x72` | Reads one register |
| `imu reg 0x1b 0x29` | Writes a register, then reads it back |
| `imu spi` | Shows controller ID, FIFO depth, transfer and timeout counters |

### Assumptions this rides on (not yet true until the board says so)

- `[fetched]` **SPI0 address.** RP1 SPI0 is at RP1 `0x40050000`, DW APB SSI, clock `RP1_CLK_SYS`
  (raspberrypi/linux `rpi-6.12.y` `arch/arm64/boot/dts/broadcom/rp1.dtsi`). Zephyr's PCIe window
  maps RP1 `0x400x_xxxx` to CPU `0x1f_000x_xxxx`, as it does for UART0. Applying the same offset to
  SPI0 is `[assumed]` by analogy.
- `[assumed]` **SSI clock.** `clk_sys` is 200 MHz (Linux assigns that), and the Pi firmware has it
  running with SPI0 out of reset when Zephyr starts. If it's slower, SCLK is slower than 1 MHz, which
  is harmless. If it's off, you get the timeout row above.
- `[repo]` **Registers and scaling.** Register addresses come from TDK `hal_tdk`
  `icm456xx/imu/inv_imu_regmap_le.h`. Data is little-endian (Zephyr's driver reads 0x00..0x0D
  straight into `int16_t`). FS/ODR codes come from Zephyr's `invensense,icm45686` binding.
  Temperature is 132.48 LSB/°C + 25 °C (Zephyr `icm45686_temp_c()`).
- Not used: **Zephyr's own ICM-45686 sensor driver.** The overlay gives the node the stock
  `invensense,icm45686` compatible, so turning it on later is `west update hal_tdk` plus
  `west build ... -- -DCONFIG_SENSOR=y`. It rides on SPI RTIO, which this driver serves through
  Zephyr's generic `spi_rtio_iodev_default_submit` fallback over the blocking `transceive()`.
  `[measured]` That trial build links (`CONFIG_ICM45686=y`, `SPI_RTIO=y`, no warnings). It hasn't
  been run. That's the next step once the raw ladder passes. Note that the stock driver soft-resets
  and checks the chip during boot, so with it on, the SSI is touched before `main()`.

What this driver doesn't do yet: interrupts, DMA, more than one byte in flight (each register access
is a PCIe round trip, so it's slow but fine at 1 MHz; AeroNode runs the IMU at 4/10 MHz under
Linux), or hardware CS.

## What this does NOT test

- More than one core (`CONFIG_MP_MAX_NUM_CPUS=1`) or more than 512 KiB RAM — the upstream board defaults.
- I2C, I2S, PWM, Ethernet, NVMe — **no Zephyr drivers listed for these on rpi_5**. SPI0 is covered
  below by an out-of-tree polled driver.
- Signed boot / A/B. MCUboot doesn't target Cortex-A; on the CM5 the equivalent is the Pi firmware's
  signed boot plus `autoboot.txt` `tryboot_a_b`. Not set up here.

## Rebuilding

Needs `~/zephyrproject` (Zephyr v4.5.0 via `west init --mr v4.5.0`, venv on **Python 3.12+** — 3.10 fails
with `relative_to() ... 'walk_up'`) and `~/zephyr-sdk-1.0.1` with the `aarch64-zephyr-elf` toolchain
(`./setup.sh -t aarch64-zephyr-elf -c`). Then `./make-card.sh`. No `west update` needed for this app.

Built images (2026-12-03, with the SPI0/IMU probe): `zephyr.bin` sha256 `3c81ac0a…`, `zephyr-uart10.bin`
`d6e07e0b…`. Both are AArch64, loaded at 0x200000, with zero compiler warnings from this app's code.
Static checks on the swd build:

- The generated `zephyr.dts` has the SPI0 node, pinmux `0x140/0x160/0x120` (GPIO10/11/9, ALT0), and
  `gpio0_0` okay.
- `west build -t initlevels` gives RP1 pinctrl → PCIe → `gpio_rp1_init` → `rp1_spi_init`.
- The compiled `rp1_spi_cfg_0` holds base `0x1f00050000`, size `0x130`, clock 200 000 000, and CS =
  gpio0_0 pin 8 active-low.
- The compiled `imu` spec holds 1 MHz, 8-bit, mode 0, GPIO CS.
