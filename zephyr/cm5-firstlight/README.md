# CM5 first light — Zephyr on a spare Compute Module 5

**Status: built, NOT yet run on hardware** (2026-12-03; AeroVault NAND and the v2 ring writer added
2026-12-04, LIMA). Zephyr v4.5.0, SDK 1.0.1, board
`rpi_5` (BCM2712 — the CM5's SoC). Purpose: the cheapest test of whether Zephyr is a usable base for
an AeroNode port — does it boot on a CM5, is RP1 (the I/O chip behind PCIe) reachable, which drivers
come up — and then the first AeroNode peripherals: the **ICM-45686 IMU on RP1 SPI0** (AeroNode's
`spidev0.0`) and the **W25N01GV AeroVault NAND on RP1 SPI3** (AeroNode's `spidev3.0`).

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
7. **W25N01GV AeroVault on RP1 SPI3** — see the section after that.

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
| `drivers/spi_rp1_poll.c` | Polled DW SSI driver, compatible `aerosense,rp1-spi-poll`. Controller mode, 8-bit, MSB-first, SPI modes 0–3, up to FIFO-depth bytes in flight, GPIO chip-select, optional CS-high gap between transfers, 2 ms no-progress timeout. |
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

What this driver doesn't do yet: interrupts, DMA, or hardware CS. Each register access is a PCIe
round trip, so the transfer loop keeps up to FIFO-depth bytes in flight and does one write and one
read per byte, plus one FIFO-level read per batch. Throughput hasn't been measured. AeroNode runs the
IMU at 4/10 MHz under Linux.

Chip select (2026-12-07): when the caller passes no CS GPIO in its `spi_config`, the driver uses its own
`cs-gpios[cfg->peripheral]`. ArduPilot's AP_HAL_Zephyr builds its `spi_config` that way (zeroed `cs`, the index
in `.slave`), so the ArduPlane image (`../ap-hal-zephyr-cm5/`) runs its ICM-45686 through this driver unchanged.
Callers that pass a CS (`spi_dt_spec`, as `imu.c` and the NAND do) behave as before.

## W25N01GV AeroVault on RP1 SPI3

**There's no new NAND driver here.** Zephyr v4.5 ships one: `drivers/flash/spi_nand.c`, compatible
`jedec,spi-nand`. It handles reset, JEDEC ID, the ONFI parameter page, block unlock, ECC status on
every read, and a bad-block table. Its `mikroe_flash_5_click` shield describes this exact part. This
app runs that driver over the polled RP1 SPI driver, on SPI3: the bus AeroNode's vault uses
(`hwdef.dat`: `spidev3.0`, `dtoverlay=spi3-1cs`).

> Correction (2026-12-04): an earlier LIMA memory note said Zephyr had *no* SPI NAND driver. That
> was wrong for v4.5, and the note has been corrected.

`src/vault.c` adds three things around the driver:

1. **A raw-SPI preflight**, so a dead or wrong part is named precisely: JEDEC ID, then the three
   status registers, then the `BUF` read-mode bit.
2. **Deferred init.** The node carries `zephyr,deferred-init`, so the driver doesn't run at boot. It
   runs when the probe calls `device_init()`, after the banner and after the preflight. Its init
   scans all 1024 blocks for bad-block markers, and a dead part can't stall boot.
3. **Read-only reporting, plus one opt-in destructive self-test.** The self-test refuses any block
   that isn't completely erased, so it can't overwrite AeroVault flight data.

### Settings carried over from the 2026-09-16 Linux session (`linux/aerovault-spi/RESULTS-2026-09-16.md`)

**1 MHz SCLK, a 300 µs minimum CS-high gap between transfers, and 1 µs CS setup/hold.** On the Pi 5
with this part on flying leads, that was the only setting that survived a full 16 MiB
write/verify without consuming spare blocks:

| Setting | What happened |
|---|---|
| 25 MHz / 20 µs | Corrupted data |
| 10 MHz / 100 µs | Passed the checksum while marking 9 of the 18 spare blocks bad |
| 1 MHz / 300 µs | Survived, no spare blocks consumed |

Zephyr's `spi-device` binding has setup/hold delays but no inactive gap, so the gap is a property
of this app's SPI controller binding (`cs-inactive-delay-us`, SPI3 only; the IMU bus has none). The
driver timestamps each CS release and waits only for whatever is left of the gap at the next
assert. On a real carrier PCB the numbers can probably come up, but only after an acceptance run.
Every write test passed 64 pages, including the settings that turned out to be destructive.

### Wiring a W25N01GV (e.g. Flash 5 Click, the `IG` part measured on 2026-09-16) to the CM5 IO board

| Signal | W25N01GV | Header pin | GPIO | RP1 function (ALT8) |
|---|---|---|---|---|
| CS | /CS | 7 | 4 | SPI3_CSn[0] (driven as GPIO) |
| MISO | DO | 29 | 5 | SPI3_SIO[1] |
| MOSI | DI | 31 | 6 | SPI3_SIO[0] |
| SCLK | CLK | 26 | 7 | SPI3_SCLK |
| 3.3 V | VCC | 1 or 17 | — | |
| GND | GND | 30 or 34 | — | |

`/WP` and `/HOLD` need no wiring in single-bit SPI with WP-E=0 (the power-up default). Use short
leads with a ground beside the signals: on 2026-09-16 the harness itself was the first fault.

### What to look for

```
--- W25N01GV AeroVault on RP1 SPI3 ---
spi3    : first read of SSI registers at 0x1f0005c000 ...
spi3    : ready @ 0x1f0005c000, IDR ..., SSI_VERSION ...
jedec   : ef aa 21 (want ef aa 21) -> Winbond W25N01GV
status  : boot  SR-1(A0) 0x7c (all locked)  SR-2(B0) 0x18 [BUF=1 ECC-E=1 OTP-E=0] ...
nand    : device_init (reset, ONFI page, unlock, bad-block scan of 1024 blocks) ...
nand    : ready in N ms, 128 MiB, 2048-byte pages, 128-KiB blocks
status  : after SR-1(A0) 0x00 (unlocked)  SR-2(B0) 0x18 [BUF=1 ...] ...
bad     : N of 1024 blocks ...
read    : block B page 0 in N us (N KiB/s); block is erased; sectors: erased erased erased erased
vault   : PASS
```

The `boot` status line matches what Linux read from the Flash 5 Click on 2026-09-16: SR-1 0x7C,
SR-2 0x18. The `read` line judges page 0 of the first good block the way the boxes do
(format: [docs/aerovault-v2-format.md](../../docs/aerovault-v2-format.md)).

- **The block** is called `erased`, `v2` or `other`, by `vault2_service.survey()`'s rule.
- **Each of the four sectors** is called:
  - `v2-ok` (sync `EB 90` and the CRC32 at byte 508 both hold);
  - `v2-BAD-CRC` (sync but the CRC fails: torn or damaged);
  - `erased`;
  - `other`.
- **If a sector is valid**, a second line gives its `seq`, `base` (µs, the box's monotonic clock) and
  first-record offset.

| Where it stops / what it says | Means |
|---|---|
| Stops after `first read of SSI registers` | SPI3 didn't answer the CPU: address, clock or reset. Same reading as SPI0's. |
| `jedec ff ff ff` | MISO is idle high (the pull-up), so nothing is answering. Check power, CS on pin 7, MISO on pin 29. |
| `jedec 00 00 00` | MISO is stuck low. Check SCLK on pin 26. On 2026-09-16 this was a broken harness wire. |
| `BUF=0` at boot | IT-type part (continuous-read mode). The probe sets BUF=1, because Zephyr's driver sends column addresses. |
| `device_init -28` (`-ENOSPC`) | The driver found no valid ONFI parameter page. |
| `BUF=0 or OTP-E=1 after init` | Reads and the bad-block table are suspect. Stop. |
| `read ... -77` (`-EBADMSG`) | Uncorrectable ECC on that page. |

Shell commands:

| Command | What it does |
|---|---|
| `vault info` | Controller ID, transfer/byte/timeout counters, live status registers, bad-block list |
| `vault scan` | Read-only. Runs the boxes' `survey` (v2 / erased / other / bad blocks), then `find_head`: CRC-checks every first-page sector, finds the newest block, reads it to its first erased page for the top `seq`, and prints where a v2 writer would resume (`seq` top + 2) |
| `vault dump <page> [offset] [len]` | Hexdumps part of a page |
| `vault selftest <block> [count] yes` | **Destructive.** See below. |

The self-test works block by block. It refuses any block that's bad or not erased in every page,
then for each remaining block:

1. erases it, and checks every page reads 0xFF (09-16 scar: an erase that reported success but left
   data behind);
2. programs all 64 pages with a pattern unique to each page and block;
3. reads them back, counting wrong pages and how many are odd-numbered (09-16 scar: every odd page
   silently skipped);
4. erases the block again.

It prints erase time, program and read KiB/s, and the bad-block count before and after. It's a smoke
test. The acceptance test is thousands of pages with bad-block accounting either side, and Zephyr's
driver doesn't mark blocks bad by itself, so watch for `-EIO`.

### Assumptions (open until the board answers)

- `[fetched]` **SPI3 address and pins.** RP1 SPI3 is at RP1 `0x4005c000` (Linux `rp1.dtsi`), mapped
  to CPU `0x1f0005c000` by the same `[assumed]` mapping as SPI0. The pin functions come from the RP1
  peripherals datasheet's GPIO function table (ALT8: GPIO4 CSn0, 5 SIO1, 6 SIO0, 7 SCLK). Linux
  `pinctrl-rp1.c` agrees on ALT8. Zephyr's `rp1-pinctrl.h` has no SPI3 macros, so the overlay uses
  raw `RP1_PINMUX(n, RP1_FUNC_ALT8)`.
- `[assumed]` **AeroNode carrier CS.** The AeroNode carrier uses GPIO4 for the vault's CS, as the
  datasheet's CSn0 does. Not read off its schematic. Irrelevant on a CM5 IO board.
- `[assumed]` **ONFI parameter page.** The W25N01GV answers Zephyr's ONFI parameter-page read (OTP
  page 1). The upstream Flash 5 Click shield implies it does. If not, init fails with `-ENOSPC` and
  says so.
- `[assumed]` **BUF across the driver's reset.** `BUF` survives the driver's `FFh` reset. It's the
  default on IG parts anyway. The probe re-reads it after init rather than trusting it.
- **AeroVault format: parsed, not yet checked on a real dump.** The sector header and CRC32 come
  from `vault2.py` in `ChrisAerosense/aeronode`, read at `450cc88` (unchanged since `614d0a7`,
  28 Nov, so it's what F06 flew). They're distilled in
  [docs/aerovault-v2-format.md](../../docs/aerovault-v2-format.md) and coded in the pure-C
  `src/aerovault_fmt.h`.
  - **Host test:** `tests/aerovault_fmt/run.sh`. `[measured]` ALL PASS: 17 sectors, 6 survey
    pages, and Zephyr's `crc32_ieee` equal to `zlib.crc32` on 12 lengths.
  - **Negative controls:** a CRC over 507 bytes, and a `base` assembled with the wrong shift. Both
    were caught.
  - **The vectors** are built with `vault2.py`'s own packing lines, not by running `vault2.py`. Not
    yet run against a sector a box wrote.

## AeroVault v2 ring writer (`ring`)

**Status: host-tested byte-for-byte against `vault2.py`; built; not yet run on a CM5** (2026-12-04).

[src/aerovault_ring.c](src/aerovault_ring.c) is a pure-C port of `vault2.py`'s `page_mode` ring,
from `ChrisAerosense/aeronode` at `450cc88`. That's the only mode the boxes run, and the only one
Zephyr's whole-page `jedec,spi-nand` driver allows. It covers:

- **`Writer.add`:** the record header never straddles two sectors; the payload may continue into
  the next sector; a `dt` outside the `i16` range forces a "time" flush.
- **`_program`:** erase the block on entry, and the block after it.
- **`flush`:** pad the part-built page, then move the head to the next page.
- **`open_age`:** the service's 250 ms age rule.
- **`find_head`** (resume at the next good block, `seq` top + 2).
- **`read_ring`'s record walk.**

[src/vault_ring.c](src/vault_ring.c) puts it on the NAND driver and adds the `ring` shell command.
`vault scan` now runs the same code over the whole chip.

| Command | What it does |
|---|---|
| `ring head [lo:hi]` | Read-only. `survey` + `find_head` for a region (default: the whole chip): where a writer would resume |
| `ring rec <lo:hi> <seconds> [append] yes` | **Writes the region** (details below) |
| `ring read [lo:hi]` | Read-only. Walks the ring in order from the block after the head, decodes every record, and prints counts per type, seq holes, records cut by a hole, IMU sample-index gaps, the time span, and the first 12 EVENTs |

**What `ring rec` records.** It drives the writer the way `vault2_service`'s `writer_loop` does:
- a LAYOUT record (built by `vault2.layout_payload()` itself; see below);
- a `v2_start` EVENT that says whether the IMU is live or synthetic;
- IMU at 100 Hz, in 20 ms records of `<IHH>` + 6 × `int16` (from the ICM-45686 if `imu probe`
  passed, otherwise a synthetic 1 g + wiggle);
- the 250 ms age flush;
- a `v2_stop` EVENT and a flush at the end.

At this low data rate the age rule closes a part-filled page every 250 ms, so a 4-block region
wraps in about a minute. That's useful for testing the wrap.

**What `ring rec` refuses** (`vault2_service.cmd_run`'s refusals):
- a region with fewer than 4 good blocks;
- any read error during the survey;
- any block that is neither erased nor v2 (a `vault selftest` pattern counts as "other");
- an earlier v2 run, unless `append` is given.

**Write guard.** Every program goes through `av_guard`, which copies `MtdNand`'s two refusals: no
program into a block this run didn't erase, and no page programmed twice.

**Not recorded:** CLOCK records. The boxes tie the monotonic clock to UTC once a second; the CM5
here has no UTC source.

**Time arithmetic.** `vault2.py` keeps time in float seconds. The port takes integer µs but does
the same double arithmetic for `dt`, the sector base and the age rule, so it writes the same bytes.
An integer half-to-even `dt` would disagree with `vault2.py` on about half of all exact 50 µs half
ticks (`[measured]`: 50,446 of 101,025). This needs the FPU (`CONFIG_FPU=y`, the rpi_5 default).
In the swd build, `py_dt` compiles to `scvtf`/`fdiv`/`fsub`/`fdiv`/`frintx`: no fused
multiply-add, and round-to-nearest-even.

### Host tests (Mac)

Run the parity test with `AERONODE=<read-only clone of ChrisAerosense/aeronode>`. It takes
`vault2.py` from the clone at the pinned commit with `git show`, and writes nothing there.

```bash
AERONODE=~/path/to/aeronode-clone ./tests/aerovault_ring/run.sh
```

[tests/aerovault_ring/run.sh](tests/aerovault_ring/run.sh) runs the same scenario through
`vault2.py`'s own `Writer` on its `SimNand` and through the C port on a RAM chip. Both chips enforce
`SimNand`/`MtdNand`'s rules. A scenario is what `writer_loop` does to a writer:
- IMU, audio-sized, row, EVENT and LAYOUT records with realistic arrival lags;
- late rows (the "time" flush) and future-stamped events;
- the 250 ms age rule, and SEAL flushes;
- restarts that lose the RAM tail, and a torn page.

There are 6 scenarios: `clean` (no wrap; every record must come back), `torn` (restarts and a tear
left on the chip) and `full` (wraps round a 25-good-block region with bad blocks), each with
2 seeds. `[measured]` 2026-12-04: **ALL PASS**. In every scenario these are identical:
1. the chip image, byte for byte (2–6 MiB);
2. the chip operations in order (up to 4,923 erases and page programs);
3. every restart head;
4. `vault2.read_ring` of both images;
5. the C reader, sorted by seq, against `read_ring`;
6. the on-target ring walk (address order from the head) against `read_ring`.

In `clean`, all ~2,430 records come back in order with equal payloads, and times within 50 µs.
In `torn`, the CRC-failing sector, 3 seq holes and 3 records cut by a hole are reported the same
way by `vault2.py` and by both C readers. The same run also checks that the compiled
[src/aerovault_layout.h](src/aerovault_layout.h) equals `vault2.layout_payload()` today
(1,756 bytes), so a change to `SCHEMAS` upstream fails the test. It checks the ArduPlane image's LAYOUT head
([src/aerovault_layout_apz.h](src/aerovault_layout_apz.h), `gen_layout.py <vault2> apz`) the same way.

[tests/aerovault_ring/negctl.sh](tests/aerovault_ring/negctl.sh) breaks the port one rule at a
time. `[measured]` 6 of 6 caught:
- no erase-ahead (the operations differ);
- a header allowed to straddle (the image differs);
- resume at top + 1 (the image differs);
- an integer `dt` (the image differs);
- a flush that leaves the head mid-page (the guard refuses a page programmed twice);
- a walk that starts at the newest block (the walk differs).

**Real box data** ([tests/aerovault_ring/RESULTS-F06-2026-12-04.md](tests/aerovault_ring/RESULTS-F06-2026-12-04.md)).
[decode_dump.sh](tests/aerovault_ring/decode_dump.sh) reads a `vault2_service.py dump` file
through this C reader on the Mac. `[measured]` on the F06 flight-2 dumps from DEV-B and BB2:
- 238,282 and 302,675 records, identical record for record to `vault2.read_ring`, both seq-sorted
  and by the `ring read` walk;
- 0 CRC failures;
- the skipped sequence numbers, CLOCK offsets and ring use all match the GOLF F06 aerovault paper.

What this doesn't show: the C writer reproducing the boxes' bytes from their inputs. Those inputs
aren't in a dump.

## Used by the ArduPlane image (2026-12-07)

`../ap-hal-zephyr-cm5` (ArduPlane under Zephyr: the CM5 replaces the 6X) builds four of these sources into its
image for its AeroVault (its README, section 2b):

- `aerovault_ring.c`, the v2 ring writer;
- `vault.c`, the chip bring-up;
- `landing.c`, the landing lock: parity with aeronode's `landing.py` + `gps_gate.usable_fix` in `tests/landing`;
- `vault_mav.c`, MAVLink to v2 rows: parity with aeronode's collector, router, gate and `pack_row` in
  `tests/vault_mav`.

For that image `vault.c` gained two things that change nothing here:

- The shell commands sit under `CONFIG_SHELL`; ArduPlane's console carries MAVLink.
- The ladder's lines go through a weak `vault_print_hook()`. Here its default is `printk`; there, it is a
  STATUSTEXT to the GCS.

### The I2C sensors and the mic (2026-12-07; host-tested, not run on RP1)

Also built only into that image (not into this app), each with a host test and negative controls:

| source | what | test |
|---|---|---|
| `drivers/i2c_rp1_poll.c`, `i2c_rp1_core.c` | polled RP1 I2C (DW_apb_i2c), binding `aerosense,rp1-i2c-poll` | `tests/i2c_rp1`: a DW_apb_i2c register model; Linux's SCL counts; 11/11 mutants |
| `src/env_sensors.c` | ADS1115 CO, BQ25798 ADC, BME690 readers; NAMED_VALUE_FLOAT frames | `tests/env`: BB2's `co_logger.py` and `bq25798_logger.py` run on the same fake bus; BME690 vs Bosch's API and the datasheet's integer formulas; pymavlink decodes the frames; 21/21 mutants |
| `drivers/i2s_rp1_poll.c`, `i2s_rp1_core.c` | polled RP1 I2S0 receiver + the RP1 audio PLL and clk_i2s (Linux rp1.dtsi rates: PLL 1536 MHz, sec /10, clk_i2s /50 = 3.072 MHz), binding `aerosense,rp1-i2s-rx-poll` | `tests/i2s_rp1`: a register model of rp1_clocks + DW I2S; 48 kHz from the registers, the order rules, no lost frame when polled in time, every overrun counted; 21/21 mutants |
| `src/mic_audio.c`, `src/mic_fir.h` | 48 → 16 kHz (BB2's firwin(97) Decimator), FLAC per 1024-sample block, AUDIO payloads | `tests/mic`: BB2's own Decimator + emit_audio loop; every block decoded by vault2's `decode_audio` (libsndfile); 15/15 mutants. `mic_fir.h` is generated by `tests/mic/gen_fir.py` (scipy) and checked for staleness |

The register models are our reading of Linux rpi-6.12.y (`i2c-designware`, `clk-rp1.c`, `dwc-i2s.c`), not RP1
silicon: they prove the drivers keep their own rules, not that RP1 behaves so. The I2S FIFO depth is read from
`COMP_PARAM_1` at run time; the reader takes a quarter of it per batch (Linux takes half, for DMA), which leaves 13 of
16 frames (270 µs at 48 kHz) of slack before an overrun.

## VGSA callouts (`src/vgsa.c`) — ported, host-tested, not yet wired

[src/vgsa.c](src/vgsa.c) is a pure-C port of the cue box's VGSA layer: aeronode `scripts/cues/vgsa_callouts.py` +
`stall_recovery.py` @ `9cb11b7`. It covers:
- the ±5° law and its repeat gap;
- the 20 ms attitude smoother;
- the one-voice arbiter, with DSMA first;
- the NO_DATA / SIGNAL_LOST / GROUND gates;
- the stall-recovery hold;
- DSMA's ABOUT TO STALL beep and its ladder plumbing.

`[measured]` 40 of 40 scenarios give byte-identical traces to the Python, smoothed attitude bit for bit, and
10 of 10 negative controls are caught. Details and how to run it are in [tests/vgsa/README.md](tests/vgsa/README.md).

It's compiled into the app but nothing calls it yet. There's no attitude source and no audio path on `rpi_5`.
DELTA's DSMA ladder and margin maths aren't here, because aerosim isn't readable to pb-aero.

`vgsa.c` is built with `-ffp-contract=off -fno-builtin-sin -fno-builtin-cos` (see `CMakeLists.txt`). Without
them, GCC's fused multiply-add and clang's `sincos` merge both change the smoothed attitude's last bits.

## Own GPS (`gps`) — BB2's DAN-F10N reader, ported and host-tested; not run on a CM5

[src/f10.c](src/f10.c) is a pure-C port of BB2's own-GPS service, aeronode `scripts/sensors/f10_reader.py` @
`450cc88`: the u-blox DAN-F10N's UBX at 230400 baud in, `own_gps` and `own_gps_rf` rows out. It covers:
- the framer and its resync;
- NAV-PVT joined with its NAV-DOP;
- the MON-RF + NAV-SAT poll every 2 s;
- the cold restart of a receiver that hears nothing;
- the MGA warm start and the MGA-DBD database dumps;
- every printed line.

[src/gps.c](src/gps.c) runs it on the RP1 UART chosen as `aerosense,gps-uart`.

`[measured]` On the Mac, the C and aeronode's own `main()` (imported, with a fake serial port, clock, MQTT and
SIGTERM) give byte-identical traces in 80 of 80 scenarios. 19 of 19 mutants are caught. On `qemu_cortex_a53`
(picolibc, aarch64) 6 of 6 scenarios match: every line byte for byte, the row floats bit for bit. Details:
[tests/f10/README.md](tests/f10/README.md). No real F10 bytes have been through it: aeronode holds no UBX recording.

**Wiring.** RP1's UARTs have no interrupts in Zephyr's `bcm2712.dtsi`, so a thread at the top preemptible priority
polls the FIFO every ~0.2 ms into a 16 KiB ring. A second thread runs the reader on the ring, with 50 ms reads as
on BB2.

| image | console | own GPS |
|---|---|---|
| `zephyr.bin` (`rpi_5/bcm2712/swd`) | RP1 UART0, GPIO14/15 | RP1 UART4, **GPIO12 (pin 32) TX → F10 RX, GPIO13 (pin 33) RX ← F10 TX**, for a bench F10 on a CM5 IO board (`app.overlay`) |
| `zephyr-uart10.bin` (`rpi_5/bcm2712`) | BCM2712 debug UART | RP1 UART0, **GPIO14 (pin 8) TX / GPIO15 (pin 10) RX**, as the AeroNode carrier wires it (`gps-on-gpio14.overlay`) |

Shell: `gps start` (the reader with `--db ''`), `gps stop` (as SIGTERM), `gps stat`, `gps last`, `gps watch on|off`.

**Other images (2026-12-07).** [src/gps.h](src/gps.h) gives `gps_start()` and two hooks with weak defaults:
`gps_on_fix_hook()` (each fix) and `gps_print_hook()` (each of f10.c's lines; the default prints it). The shell is
built only with `CONFIG_SHELL`. The ArduPlane image (`../ap-hal-zephyr-cm5/`) builds these files without the shell
and turns the hooks into MAVLink `GPS_INPUT` and `STATUSTEXT`. Built with `GPS_SYNTH`, gps.c has no UART and reads
[src/gps_synth.c](src/gps_synth.c), a generated F10 (NAV-PVT at 5 Hz, NAV-SAT at 1 Hz, a fixed 3D fix at 12.3 N
45.6 E): that is how QEMU runs the chain past the UART. This app's own images are unchanged in behaviour (rebuilt:
same 3 upstream warnings).

Not here yet:
- The warm-start database. There's no store for it on Zephyr, so this runs as `f10_reader.py --db ''` does: no
  restore and no dumps.
- A time source. Until the first fix with a fully resolved UTC, wall time is uptime. After it, wall time is uptime
  plus that fix's UTC minus its arrival time [assumed: good to the PVT's output latency; not measured].
- Anything in this app that reads the rows. They only print (`gps watch`) and stay in `gps last`. (The ArduPlane
  image reads the fixes through the hook.)

All of the following is unverified on hardware:
- the PL011 FIFO depth (16 bytes [assumed]);
- the poller keeping up at 230400;
- the 50 MHz RP1 UART clock giving 230,326 baud (−0.03 %, by arithmetic);
- the pinmux.

## What this does NOT test

- More than one core (`CONFIG_MP_MAX_NUM_CPUS=1`) or more than 512 KiB RAM — the upstream board defaults.
- I2C, I2S, PWM, Ethernet, NVMe — **no Zephyr drivers listed for these on rpi_5**. SPI0 and SPI3
  are covered above by an out-of-tree polled driver.
- The ring on real silicon. `ring rec` and `ring read` have only been built; the parity tests run on
  the Mac. Program and erase times at 1 MHz (about 17 ms per 2 KiB page, by arithmetic) make the
  100 Hz loop sample late during chip operations; `ring rec` prints how late.
- The landing lock, SEAL on a power-fail warning, audio, MAVLink rows and CLOCK: the feeds around
  the writer, not the writer itself. Runtime bad-block handling: like `vault2.py`, an erase or
  program error stops the writer rather than retiring the block.
- Signed boot / A/B. MCUboot doesn't target Cortex-A; on the CM5 the equivalent is the Pi firmware's
  signed boot plus `autoboot.txt` `tryboot_a_b`. Not set up here.

## Rebuilding

Needs `~/zephyrproject` (Zephyr v4.5.0 via `west init --mr v4.5.0`, venv on **Python 3.12+** — 3.10 fails
with `relative_to() ... 'walk_up'`) and `~/zephyr-sdk-1.0.1` with the `aarch64-zephyr-elf` toolchain
(`./setup.sh -t aarch64-zephyr-elf -c`). Then `./make-card.sh`. No `west update` needed for this app
(the NAND driver is in the Zephyr tree; `hal_tdk` only matters for the stock IMU driver trial).

Built images (2026-12-04, with the SPI0/IMU and SPI3/AeroVault probes, the v2 ring writer, VGSA and the own-GPS
reader): `zephyr.bin` sha256 `2477912…`, `zephyr-uart10.bin` `2bba6da…`. Both are AArch64, loaded at 0x200000,
using 416 of 512 KiB RAM. The GPS reader's share is about 125 KiB: the reader state (62 KiB, 48 KiB of it the dump
buffer), the row formatter's key table (27 KiB), the ring (16 KiB) and its two stacks (10 KiB). There are zero
compiler warnings from this app's code. The warnings that remain are upstream:
- `spi_nand.c:970` passes a `size_t` to `%d` in a log message;
- `drivers/pcie/host/shell.c:222,235` discard a `const`.

Static checks on the swd build:

- The generated `zephyr.dts` has:
  - the SPI0 node, with pinmux `0x140/0x160/0x120` (GPIO10/11/9, ALT0);
  - the SPI3 node, with pinmux `0xc8/0xe8/0xa8` (GPIO6/7/5, ALT8) and `cs-inactive-delay-us = 300`;
  - the vault node, with `zephyr,deferred-init`;
  - `gpio0_0` okay.
- `west build -t initlevels` gives RP1 pinctrl → PCIe → `gpio_rp1_init` → `rp1_spi_init` ×2 →
  `spi_nand_init`. The last one is skipped at run time: its device struct carries
  `DEVICE_FLAG_INIT_DEFERRED` (flags = 0x01 in the image), which `kernel/init.c` checks.
- The compiled `rp1_spi_cfg_0` (SPI0) holds base `0x1f00050000`, CS = gpio0_0 pin 8, gap 0.
- The compiled `rp1_spi_cfg_1` (SPI3) holds base `0x1f0005c000`, CS = gpio0_0 pin 4, gap 300 µs.
  Both use clock 200 000 000.
- The compiled `imu`, `raw` (vault) and `spi_nand_0_config` SPI specs hold 1 MHz, 8-bit and mode 0,
  on the right controller. The vault's specs also carry a 1 µs CS delay.
- Trial build with `-DCONFIG_SENSOR=y`: the stock ICM-45686 driver links with SPI RTIO alongside the
  NAND driver, with no app warnings.
