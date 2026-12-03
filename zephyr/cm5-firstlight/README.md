# CM5 first light — Zephyr on a spare Compute Module 5

**Status: built, NOT yet run on hardware** (2026-12-03, LIMA). Zephyr v4.5.0, SDK 1.0.1, board
`rpi_5` (BCM2712 — the CM5's SoC). Purpose: the cheapest test of whether Zephyr is a usable base for
an AeroNode port — does it boot on a CM5, is RP1 (the I/O chip behind PCIe) reachable, which drivers
come up. Nothing AeroNode-specific runs yet.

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

**If nothing appears on GPIO14/15:** the firmware's own `uart_2ndstage` messages go to the debug UART,
not GPIO14/15, so silence there before Zephyr starts is normal. If Zephyr's banner never comes, change
`kernel=` to `zephyr-uart10.bin` and try the BCM2712 debug UART — whether the CM5 brings that UART out
on the IO board is **not checked**.

## What this does NOT test

- More than one core (`CONFIG_MP_MAX_NUM_CPUS=1`) or more than 512 KiB RAM — the upstream board defaults.
- SPI, I2C, I2S, PWM, Ethernet, NVMe — **no Zephyr drivers listed for these on rpi_5**. They're the
  next bring-up steps (first: RP1 SPI reading the ICM-45686 WHO_AM_I).
- Signed boot / A/B. MCUboot doesn't target Cortex-A; on the CM5 the equivalent is the Pi firmware's
  signed boot plus `autoboot.txt` `tryboot_a_b`. Not set up here.

## Rebuilding

Needs `~/zephyrproject` (Zephyr v4.5.0 via `west init --mr v4.5.0`, venv on **Python 3.12+** — 3.10 fails
with `relative_to() ... 'walk_up'`) and `~/zephyr-sdk-1.0.1` with the `aarch64-zephyr-elf` toolchain
(`./setup.sh -t aarch64-zephyr-elf -c`). Then `./make-card.sh`. No `west update` needed for this app.

Built images (2026-12-03): `zephyr.bin` sha256 `281982e8…`, `zephyr-uart10.bin` `85d091bd…`; both AArch64,
entry 0x201084, loaded at 0x200000.
