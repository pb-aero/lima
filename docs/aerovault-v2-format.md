# AeroVault v2 — the on-chip format

**What this is:** the byte-level format AeroVault v2 writes to the W25N01GV, distilled so a non-Python
reader or writer (the Zephyr port in `zephyr/cm5-firstlight/`) can match it exactly. Distilled by LIMA on
2026-12-04.

**Source of truth:** `ChrisAerosense/aeronode` (Chris's private lane repo), files under `scripts/vault2/`:

| File | What it gives |
|---|---|
| `vault2.py` | Docstring, `HDR`/`RHDR`/`AHDR` structs, `Writer.add`/`_program`, `sector_header`, `find_head`, `read_ring`, `decode_records` |
| `vault2_nand.py` | The `MtdNand` back-end the boxes use |
| `vault2_service.py` | `survey` and the safety rules |

Read **read-only** at `450cc88` (HEAD on 2026-12-04). `vault2.py` and `vault2_nand.py` were last changed
in `614d0a7` (28 Nov 2026), so this is byte-for-byte what the F06 boxes ran on 2 Dec. It's also what
the F06 aerovault paper read at `ee6ab23`: there's no diff in either file between `ee6ab23` and HEAD.

Every line below is `[repo: aeronode@450cc88]` unless tagged otherwise. If `vault2.py` changes, this
file is stale. Re-check with:

```bash
git -C <aeronode clone> log --oneline 614d0a7..origin/HEAD -- scripts/vault2/
```

The org repo `Aerosense-Aviation/aeronode` was proposed on 25 Nov as the company copy
(`Aerosense-Dev-Team-Sync/record/chris/2026-11-25_aeronode-prod-repo.md`). It returned "Repository not
found" to `pb-aero` on 2026-12-04 `[measured]`, so the lane repo is the only readable source today.

## Geometry

W25N01GV: 1,024 blocks × 64 pages × 2,048 bytes. **A page is four 512-byte sectors.** The writer
assumes a 2 KiB page and 64 pages per block, and refuses any other geometry. It's also written to
accept the W25N02KV.

## The sector (512 bytes, little-endian throughout)

| Offset | Size | Field | Notes |
|---:|---:|---|---|
| 0 | 2 | sync | `EB 90` (ARINC 767's frame sync) |
| 2 | 4 | seq | `u32`, a global sector sequence. The reader orders the ring by it, not by address. |
| 6 | 8 | base | `i64`, microseconds on **the box's monotonic clock**: the capture time of the sector's first record (`round(t × 1e6)`) |
| 14 | 2 | first | `u16`, offset in the body of the first record that *starts* in this sector. `0xFFFF` = none (the whole body continues an earlier record). Lets a reader resync after a damaged sector. |
| 16 | 492 | body | Records packed back to back. Unused tail = `0xFF`. |
| 508 | 4 | crc | `u32`, `zlib.crc32(bytes 0..507)`: CRC-32/IEEE 802.3, the same function as Zephyr's `crc32_ieee()` |

The struct is `HDR = struct.Struct("<2sIqH")` (16 bytes); `BODY = 492`.

**A sector is valid only if the sync and the CRC both hold** (`sector_header`). A torn program (power
cut mid-program) or a damaged sector fails the CRC. It's skipped, and only its records are lost.

## Records

Each record has a header `RHDR = "<BHh"`: type `u8`, length `u16` (of the payload), `dt` `i16`. The
record's time is `base + dt × 100 µs`, and the payload follows.

- **A record header never straddles two sectors.** If fewer than 5 bytes are left, the sector is
  closed and the record starts in the next one.
- **The payload may straddle.** A record continues into the next sector, which starts with its tail.
  That sector's `first` points past the tail, or is `0xFFFF` if no record starts there.
- **`dt` must fit `i16`, so ±3.2767 s from the sector's base.** Otherwise the open sector is flushed
  and the record starts a new one with `dt = 0`.
- **Padding:** type byte `0xFF`. The rest of the sector body is empty.

| Type | Name | Payload |
|---:|---|---|
| 1 | LAYOUT | JSON: the decoder description. Written at start and every 10 min. Carries `"format": "aerovault-v2-proto"`, `sector`, `dt_unit_s`, the row schemas, `stream_type`, audio and IMU layouts. |
| 2 | CLOCK | `"<qq"`: (monotonic µs, UTC µs), both `int(t × 1e6)`, once a second (`vault2_service.clock_feed`) |
| 3 | EVENT | JSON |
| 4 | SEAL | JSON |
| 5 | LOCK | JSON (the landing lock) |
| 6 | IMU | `"<IHH"`: first sample index `u32`, step `u16`, n `u16`; then n × 6 `int16` (ax ay az gx gy gz) |
| 7 | AUDIO | `AHDR = "<BBHIH"`: channel, codec (0 pcm16, 1 µ-law, 2 IMA-ADPCM, 3 FLAC), sample-rate / 10, first sample index `u32`, n samples; then one self-contained coded block |
| 16+ | ROWS | One fixed struct per stream, as scaled integers (the ARINC 717 idea). See the table below. |

The ROWS streams take types 16, 17, 18 … in this order, each a fixed little-endian struct of scaled
integers:

| Type | Stream |
|---:|---|
| 16 | attitude |
| 17 | gps_raw |
| 18 | baro |
| 19 | global_position |
| 20 | vfr_hud |
| 21 | vibration |
| 22 | sys_status |
| 23 | ekf_status |
| 24 | health |

The field lists and scales are in `SCHEMAS`, and travel in every LAYOUT record, so a reader needs
nothing else.

## The ring

1. **Sectors go in order through the region's good blocks** (bad blocks per the driver's markers),
   wrapping by modulo.
2. **On entering a block, the writer erases that block *and the next one*** (erase ahead; after a
   wrap, the block ahead holds the oldest data).
3. **The boxes write in `page_mode`.** On a real chip the back-end is `MtdNand`, Linux's SPI-NAND
   driver on `/dev/mtd0`. That driver always programs a full 2 KiB page, so the writer holds sectors
   until a page's four are ready (or a flush pads it), then programs **one page, once per erase**.
   `MtdNand` refuses a second program of a page and a program into a block this process didn't
   erase. Sector-at-a-time programs (NoP 4) would need a custom SPI driver and aren't used.
4. **Flush** (power-fail warning, SEAL, stop, or the age rule): the open sector is padded with
   `0xFF` and programmed. In `page_mode` this means the whole page.

## Starting up on a chip that already holds data

- **`survey()`** reads each good block's **first page**. It calls the block:
  - **erased** if all 2,048 bytes are `0xFF`;
  - **v2** if any of its four sectors *starts with the sync* (CRC not checked here);
  - otherwise **other**.
- **`find_head()`** finds where to resume:
  1. It parses every sector of those first pages with `sector_header` (sync and CRC), and takes the
     block holding the highest `seq`.
  2. It reads that block's remaining pages until the first all-`0xFF` page, for the top `seq`.
  3. **It resumes at the next good block with `seq = top + 2`.** The skipped number makes the reader
     see a hole, so a record cut by the restart is never joined onto the new run.
  4. An empty region gives `(0, 0)`.

  The 28 Nov change (`614d0a7`) reuses the survey's first pages instead of reading them twice. On BB2
  that saved 6.4 s of a 17 s start.

## The service's safety rules (`vault2_service.py`)

The service refuses to start:

- if `/proc/mtd` doesn't give the device the expected name (DEV-B: `"spi3.0"`);
- while v1's `aeronode-vault.service` is active, because that would be two writers on one chip;
- on a region holding anything but erased blocks and earlier v2 runs.

## Box facts relevant to a port

- **SPI clocks.** DEV-B runs the vault at 20 MHz, BB2 at 5 MHz (service comment, 27 Nov rehearsal).
  Both are on real carrier boards. The 1 MHz / 300 µs setting in `zephyr/cm5-firstlight` comes from
  the Pi 5 *flying-lead* rig (`linux/aerovault-spi/RESULTS-2026-09-16.md`), not from the boxes.
- **Start-up delay.** v2 joined a recording 4 s (DEV-B) to 13 s (BB2) after Record, because the
  survey reads every block's first page (27 Nov). It was 12–17 s before the 28 Nov fix.
- **The bus is SPI3:** `spi3.0` in `/proc/mtd`, matching AeroNode's `hwdef.dat` `spidev3.0`.

## What the Zephyr side does with this (zephyr/cm5-firstlight)

- `src/aerovault_fmt.h` is a pure-C reader for this format: `av_parse` (sync, CRC, header fields) and
  `av_survey_page` (`survey`'s rule).
- `tests/aerovault_fmt/run.sh` tests it on the Mac. It covers 17 sectors (valid, padded, bit-flipped
  body/header/CRC, torn at 2/16/300/511 bytes, erased, foreign) and 6 survey pages. The test
  generator builds sectors with the same `HDR.pack` and `zlib.crc32` lines `vault2.py` uses, and the
  test compiles Zephyr's own `crc32_ieee` source and checks it against `zlib.crc32` on 12 lengths.
  `[measured]` ALL PASS. Two negative controls were each caught: CRC over 507 bytes, and a wrong
  shift in `base`.
- `vault scan` on the CM5 does `survey` + `find_head` read-only and prints the head a v2 writer would
  resume at.
- Zephyr's `jedec,spi-nand` driver also writes **whole pages only**, the same constraint as Linux's.
  So a Zephyr writer can use `page_mode` unchanged.
- **The ring writer itself**, added 2026-12-04, is `src/aerovault_ring.c`: a C port of the
  `page_mode` `Writer` (`add`/`_program`/`flush`/`open_age`), `find_head` and `read_ring`'s record
  walk. It's on the CM5 as the `ring head|rec|read` shell commands.
  - **Parity test** (`tests/aerovault_ring/run.sh`): it runs the same writer-loop scenarios through
    `vault2.py`'s own `Writer`/`SimNand`. `[measured]` the chip images, operation order, restart
    heads and decoded records are identical in all 6 scenarios (wraps, bad blocks, restarts, a torn
    page, late rows). 6 of 6 negative controls were caught.
  - **One finding from the port:** where `vault2.py` computes `dt` from float seconds, the result on
    an exact 50 µs half tick is float noise. An integer half-to-even rule disagrees on about half of
    them `[measured]`. So the port does the same double arithmetic to write identical bytes. The
    reader is unaffected: the disagreement is one 100 µs tick on one record's time.

- **Real dumps, 2026-12-04.** The F06 flight-2 dumps from DEV-B and BB2 decode through the C reader
  record for record identically to `vault2.read_ring`: 238,282 and 302,675 records, 0 CRC failures.
  The sector counts, skipped seq numbers, CLOCK offsets and ring use match the GOLF paper
  `[measured]` (`zephyr/cm5-firstlight/tests/aerovault_ring/RESULTS-F06-2026-12-04.md`).

**Residual.** The writer's byte parity is against `vault2.py` driven by test scenarios; the boxes'
inputs aren't in a dump. Nothing has run on CM5 silicon yet. `ring rec` and `ring read` on a spare
CM5 would close that.
