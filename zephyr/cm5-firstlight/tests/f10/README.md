# Own GPS on Zephyr: the F10 reader in C and its parity test (LIMA, 2026-12-04)

`src/f10.c` / `src/f10.h` are a pure-C port of BB2's own-GPS service, aeronode `scripts/sensors/f10_reader.py` at
**450cc88**. That service is systemd's `aeronode-own-gps` (`--port /dev/ttyAMA0 --baud 230400 --db data/gps/f10_dbd.ubx`).
It reads the u-blox DAN-F10N's UBX output and publishes `own_gps` and `own_gps_rf` rows to MQTT. `src/gps.c` runs the
port on the CM5 under Zephyr.

## What's ported

All of `f10_reader.py`'s `main()`, in the same order. One `f10_loop_once()` is one pass of its `while True:` loop.

| Python | C | What it does |
|---|---|---|
| `UbxStream` | `f10_stream_feed` | Sync on `b5 62`. A length over 1024 or a bad checksum counts a bad frame and skips 2 bytes. With no sync in sight, the last byte is kept. |
| `nav_pvt`, `nav_dop`, `DopJoin` | `f10_nav_pvt`, `loop_frame` | The `own_gps` row: units, `fix_type` 0 without gnssFixOK, UTC only when `valid & 7 == 7`. Each NAV-PVT is held until its NAV-DOP arrives (same iTOW) or 0.15 s passes. A NAV-DOP that comes first is joined straight away. |
| `mon_rf`, `nav_sat` | `f10_mon_rf`, `f10_nav_sat` | `own_gps_rf` every 2 s: AGC/noise/jamming/antenna per RF block, plus the C/N0 summary from the NAV-SAT polled with it |
| `StuckWatch`, `cold_restart_frame` | `stuck_check` | A receiver tracking nothing for 180 s gets a UBX-CFG-RST GNSS cold restart, at most once every 600 s |
| `restore`, `mga_time_utc`, `mga_pos_llh`, `valset_ram` | `restore` | Warm start: CFG-NAVSPG-ACKAIDING on, MGA-INI time, then the last position, then the saved MGA-DBD entries, paced. Acknowledgements are counted. ACKAIDING goes off again at the end. |
| `DbdDump`, `Keeper`, `save_db` | `dump_state`, `keeper_due` | The database is dumped 5 min after the first valid fix, then every 15 min, and at stop. A dump is whole after 2 s quiet with at least 20 entries. Only a run that had a valid fix may replace the saved one. |
| `save_coarse_pos` | `coarse_pos` | The 0.1° position for AssistNow, at most every 10 min, from a fix better than 50 m |
| every `print` | `say` | Byte for byte the same lines: the banner, first fix and first usable fix, the 10 s stats line, the database and stop lines |

Two places differ from the Python on purpose. Both are in `f10.c`'s header.

- **A NAV-PVT stamped second 60 (a leap second) with `valid = 0x07`.** The Python's `datetime()` raises
  `ValueError: second must be in 0..59` [measured, 450cc88]. Nothing in `main()` catches it, so the reader dies and
  systemd restarts it 3 s later (`Restart=always`, `RestartSec=3`). The C gives that row no UTC and carries on. The
  same goes for any impossible calendar date. This is a finding for aeronode's owner. LIMA does not write there.
- **The dump buffer is 48 KiB.** A bigger dump is reported "overflow" and not saved. The Python keeps any size. The
  scenarios' dumps are 20–40 entries (1–4 KB). The real F10 database size on BB2 is not measured here.

## The test

```bash
AERONODE=<clone of aeronode> ./run.sh       # SEEDS=20 → 80 scenarios, host C library
AERONODE=<clone of aeronode> ./negctl.sh    # 19 mutants of f10.c, each must make run.sh MISMATCH
AERONODE=<clone of aeronode> ./qemu.sh      # 6 scenarios on qemu_cortex_a53: Zephyr, picolibc, aarch64
```

**The reference is the deployed code, not a re-implementation.** `ref.py py` imports `f10_reader.py`, taken with
`git show 450cc88:` from a read-only clone, and calls its own `main()`. It fakes only the outside world:

- `serial`: a fake DAN-F10N;
- `paho.mqtt`: records every publish;
- the clock: `time.monotonic`, `time.time` and `time.sleep` run on scripted time;
- `signal`: the scenario sends SIGTERM;
- `chronyc`, `/proc/uptime` and the file paths.

`test_f10.c` runs `f10.c` against the same fake F10, written again in C. Both sides write one trace: every serial
write (hex), every printed line, every published row (keys sorted, floats `%.17g`), every saved database and its
`.json`, every coarse-position write, and how the run ended. The traces must be byte-identical.

**The fake F10.** Its stream is laid on the wire at 230400 baud (43.4 µs a byte), one frame after another. It is cut
into pieces of up to 32 bytes, so frames split across reads as they do on BB2. A read takes 50 ms of fake time
(pyserial's timeout on BB2) plus a deterministic jitter below 0.1 ms. The fake answers what the reader writes:

- NAV-SAT and MON-RF polls, with the scenario's next payloads;
- an MGA-DBD poll, with the scenario's next dump: whole, too few, empty, or never quiet (timeout);
- every MGA frame, with an MGA-ACK, refused at the indices the scenario names.

**Scenarios** (`ref.py gen <kind> <seed>`):

| kind | length | what it is for |
|---|---|---|
| `flight` | 330–380 s | A clean 5 Hz stream. A fix comes after 15–25 s and hAcc tightens from 90 m to under 1 m. The 300 s dump runs, then SIGTERM and the shutdown dump. |
| `edges` | 40–90 s | 15 % corruption: garbage bytes, flipped bits, a length field over 1024, half a sync, MGA-DBD outside a dump. Also: NAV-DOP before its PVT, a lost DOP, a DOP for another iTOW, short PVTs, odd RF block ids, short MON-RF, truncated NAV-SAT, no NAV-SAT, no MON-RF at all. |
| `stuck` | 800–1000 s | 240 s of a receiver hearing nothing, 80 s alive, then nothing again: cold restarts and their 600 s spacing |
| `warm` | 15–25 s (+45 s after stop) | Restores from a saved database (0, 3, 25 or 60 entries, sometimes truncated), with or without a position, refusals, and every time source (chrony, RTC, none). Then a stop, with or without a fix. |

### Results, 2026-12-04 [measured]

`run.sh`, SEEDS=20: **80 identical, 0 mismatched.** The Python traces reach every path below:

| path | trace lines |
|---|---:|
| own_gps rows: all / with their DOP / with no UTC / without gnssFixOK | 134,053 / 126,836 / 38,239 / 70,429 |
| own_gps_rf rows: all / with a NAV-SAT summary / with an RF block other than L1/L5 | 12,705 / 12,530 / 63 |
| stats lines counting bad frames / before any MON-RF | 2,275 / 21 |
| first-fix / first-usable lines / coarse positions written | 54 / 53 / 54 |
| databases saved / dumps too few / empty / timed out | 37 / 4 / 2 / 2 |
| warm starts that sent a database / with refusals | 14 / 9 |
| MGA-INI position accepted / refused; time refused; no time source | 17 / 10; 5; 30 |
| cold restarts sent | 24 |
| stops with no fix this run / runs stopped by SIGTERM / runs to the scenario's end | 20 / 56 / 24 |

`negctl.sh`: **19 of 19 mutants caught.** These include the framer's resync and its length limit; gnssFixOK;
fullyResolved; hDOP/vDOP swapped; the DOP hold; the C/N0 summary; the dump schedule and timeout; the shutdown dump
with no fix; the cold-restart delay; the restore pacing; the MGA-INI time/position acknowledgement; `iso()`'s
millisecond truncation; `round(m, 6)`; the coarse-position interval; and the RF poll period.

Three are caught by only one scenario of the 20 (no-sync resync, the 30 s dump timeout, the MGA-INI acknowledgement key), so those paths are thinly covered.

Three mutants first passed, each pointing at a gap in the generator, now closed:

- lengths 1025–2000: the oversize lengths were almost all larger;
- an acknowledgement taken for the wrong key: few warm starts sent both time and position;
- rounding to 5 places: the fake clock stepped in round 50 ms, so 5 and 6 places agreed.

`qemu.sh`: **6 of 6 identical** on `qemu_cortex_a53` (Zephyr v4.5.0, picolibc, Cortex-A53). The scenarios are edges
1 and 2, warm 1 and 3, stuck 3 and flight 1. They include cold restarts, saved databases, a warm start with a
refusal, and corrupted frames. Every serial write and printed line is byte-identical; that includes `%.1f` / `%.0f`
rounding and Python's `round()` done through picolibc's `snprintf` + `strtod`. Row floats are compared by their bits,
because picolibc's `%.17g` prints the shortest digits that read back to the same double (`24.4`), while macOS libc and
Python print 17 (`24.399999999999999`). All 7,653 row lines differed only that way.

**FMA:** `f10.c` is built with `-ffp-contract=off` (CMakeLists.txt, run.sh). With `-ffp-contract=fast`, clang on
arm64 fuses one multiply-add in `f10.c`, and `run.sh` still passed at 5 seeds. So "off" is a precaution, not a
proven need.

## What this does not show

- **No real DAN-F10N bytes.** aeronode holds no raw UBX recording, and LIMA does not touch BB2. The UBX layouts are
  the ones `f10_reader.py` decodes, which its owner checked against BB2 (25–27 Nov 2026 notes in its docstrings).
  The parity says the C does what the Python does to the same bytes. It does not say a real F10's bytes look like
  these. A capture from BB2's ttyAMA0 would close that.
- **Nothing has run on a CM5.** The RP1 UART at 230400, the polled reader keeping up (16-byte FIFO [assumed]), and
  the pinmux on GPIO12/13 and GPIO14/15 are all unverified on hardware.
- **Real-time behaviour is not tested.** The fake clock makes the runs deterministic. On the board, reads wait 50 ms
  of real time and the poller runs every ~0.2 ms; nothing here measures either.
