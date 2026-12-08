# AeroNode rev 0.0.2 — GNSS signal-loss test kit

From Aerosense Aviation, for Blackbox Industries. December 2026.

## Why we're asking

On our AeroNode rev 0.0.2 (CM5, u-blox DAN-F10N on the internal antenna) GNSS reception is weak and gets
worse when the CPU is busy. We'd like you to repeat the measurement on our unit, BB1, at your site, and run a
few variations that each change only one thing, so we can find the source together.

What we measured on BB1, outdoors, 5 Dec 2026:

| Reading | Idle | All 4 cores loaded | Idle again |
|---|---|---|---|
| Strongest satellite C/N0 (dB-Hz) | 34 | 25 | 35 |
| L1 noisePerMS (MON-RF) | 80–86 | 107–116 | 82–87 |
| L1 front-end gain (PGA) | 24 dB | 19 dB | 24 dB |
| jamInd (narrowband, 0–255) | 15–23 | 9–10 | 16–17 |

- **Under load:** satellites drop about 8 dB on both L1 and L5 (median 8.5 dB on L1, 7 dB on L5). The loss
  is immediate and fully recovers when the load stops.
- **The receiver's spectrum:** MON-SPAN shows the whole band rising (about 6 dB on L1 once the PGA change is
  subtracted). That is broadband noise, not one interfering line.
- **Test conditions:** the CPU stayed at 1.5 GHz and never throttled. No Hailo card was fitted and Wi-Fi was
  off.
- **At idle:** both bands are already about 10–15 dB below what open sky usually gives.
- **Narrow spurs:** the board also shows a few narrow spurs (1187.75, 1199.75, 1174.75, 1215.75, 1565.75 and
  1599.75 MHz) at the same frequencies indoors and out. They don't change with load, so we don't think they
  cause the loss.

Our working guess, **not yet tested**: noise from the CM5 module itself (its on-module supplies, processor
and memory) reaching the on-board antenna. The tests below are designed to confirm or rule that out, and to
rule the board's own converters (BQ25798, the TPS564252s) in or out.

## What you need

- **The board:** our unit BB1, the same board the numbers above come from.
- **Your PC** on a direct Ethernet cable to BB1. See "Connecting to BB1" below.
- **Software:** pyserial is already installed on BB1. On another board you'd need
  `sudo apt install python3-serial`.
- **Time and place:** an outdoor spot with open sky, about 45–60 minutes, and a charged battery pack.
- **For test T6:** an active L1+L5 GNSS antenna (3.3 V) and a ~1 m u.FL cable for J13.

## Connecting to BB1

BB1's Ethernet port has a fixed address, **192.168.144.1**, and no DHCP server.
1. Give your PC's Ethernet a static address on the same subnet, for example **192.168.144.10 / 255.255.255.0**,
   with no gateway.
2. Then:
   ```bash
   ssh node@192.168.144.1
   ```
   The login itself is arranged separately with Peter.
3. Copy the kit across from your PC:
   ```bash
   scp -r blackbox-gnss-test-kit node@192.168.144.1:
   ```

**Before testing.** BB1 runs ArduPilot (ArduPlane), which holds the GNSS serial port. BB1 is also set up for
Wi-Fi it won't find where you are, so its radio keeps scanning. Turn both off:

```bash
sudo systemctl stop arduplane
sudo nmcli radio wifi off
```

**When you're finished**, put both back:

```bash
sudo systemctl start arduplane
sudo nmcli radio wifi on
```

A reboot also restores both. Please don't change any ArduPilot parameters or other services on BB1.

BB1 shuts itself down cleanly if the battery stays below 6.2 V for 60 s, so start with a charged pack.
Your Ethernet link stays up for T4 (USB-C unplugged), but **T5 unplugs Ethernet**, so run T5 with `--wait`
as described below.

## What the kit does and doesn't do

- **Read-only towards the receiver.** It sends only poll requests (MON-VER, MON-RF, MON-SPAN, NAV-SAT,
  NAV-SIG, NAV-PVT). It changes no receiver setting and **never reads or prints position**.
- **Changes on the board, all undone on exit (including Ctrl-C):**
  - CPU load from `sha256sum /dev/zero` processes.
  - A CPU frequency cap (T3).
  - GPS_AntSel on GPIO34 (T6).
- **Serial port:** it does not stop other programs. If something already holds the GNSS UART, it tells you
  which process and exits.
- **Port and baud:** it expects the DAN-F10N on `/dev/ttyAMA0`; set `GNSS_PORT=/dev/...` if yours differs. It
  finds the baud rate itself (230400, 38400, 115200, 9600 or 460800).

## Running it

On BB1, after the "Before testing" step:

```bash
cd ~/blackbox-gnss-test-kit
sudo ./run_tests.sh check
```

`check` confirms the port, the baud rate and the receiver firmware. Then take the board outdoors and give
the receiver at least 10 minutes with a fix. **Keep the board, battery, cables and laptop in the same
place for every test**, because moving them changes the readings more than the effects we're looking for.

Each test scans idle, then under load, then idle again, so every test carries its own baseline. A test
takes about 2 minutes.

| Test | Command | What changes | What it answers |
|---|---|---|---|
| T1 | `sudo ./run_tests.sh T1` | nothing (baseline, 4-core load) | Does your unit show the same ~8 dB loss? |
| T2 | `sudo ./run_tests.sh T2` | load on 1, 2 then 4 cores | Does the loss scale with how hard the CPU works? |
| T3 | `sudo ./run_tests.sh T3` | CPU capped at its lowest frequency | Is it tied to the CPU clock? (skipped if no lower frequency is available) |
| T4 | `sudo ./run_tests.sh T4` | USB-C unplugged, on battery | Is it the BQ25798? On battery its converter stops switching |
| T5 | `sudo ./run_tests.sh T5` | Ethernet unplugged | Are the ~25 MHz-family spurs from the Ethernet PHY? |
| T6 | `sudo ./run_tests.sh T6` | external active antenna on J13, ~1 m away, GPS_AntSel high | Is the noise radiated into the on-board antenna? |
| — | `sudo ./run_tests.sh custom NAME` | anything you set up yourself | e.g. heater on with the CPU idle, which loads U2 without loading the CPU |

**T5 cuts your connection, because it unplugs Ethernet.**
1. Start the test detached with a delay:
   ```bash
   sudo setsid ./run_tests.sh T5 --wait 90 </dev/null >/dev/null 2>&1 &
   ```
2. Unplug the Ethernet cable within the 90 s.
3. Wait about 3 minutes, then plug it back in and SSH in again.

The results are written to `results/` either way.

**When you're done:**

```bash
sudo ./run_tests.sh pack
```

This makes one `gnss_results_<host>_<time>.tar.gz`. Copy it to your PC:

```bash
scp node@192.168.144.1:blackbox-gnss-test-kit/gnss_results_*.tar.gz .
```

Please send it back with a few lines of notes:
- Sky view, for example "open field" or "rooftop, building to the north".
- Where the laptop and cables were.
- Which antenna you used for T6.
- Anything you changed by hand.

## Reading the results yourself

Each scan saves `*_summary.txt` (human-readable) and three CSVs: `*_spectrum.csv`, `*_signals.csv` and
`*_rf.csv`. In each test, compare the load scan with the two idle scans either side.

- **C/N0, in the NAV-SIG lines.** This is the number that matters. A real effect is a drop under load that
  comes back at idle, of several dB on most satellites.
- **noisePerMS up and agcCnt / PGA down under load.** More power is reaching the front end. That is
  broadband noise, not a jammer. jamInd only reacts to narrowband (CW) interference.
- **Spectrum.** The receiver changes its PGA between scans, so subtract the `pga_db` column before comparing
  two spectra. `python3 find_spurs.py <file>_spectrum.csv` lists narrow lines against their neighbours.
  - A comb about 0.6 MHz apart would point to the TPS564252s.
  - A comb about 1.5 MHz apart would point to the BQ25798.
  - A raised flat floor points to digital noise.
- **jammingState "unknown"** means the receiver's interference monitor is off. It does not mean "no
  jamming".

## Questions only you can answer

1. **GPS_AntSel.** Is it on CM5 GPIO34, with high selecting J13? We read that from the schematic. T6 relies
   on it.
2. **Layout distances.** How far are the on-board antenna's ground plane and GPS1 from:
   - the CM5's power area,
   - L2/U2 and L3/U3,
   - L1/U1 (the BQ25798)?
3. **Heater and fan.** Can the heater be switched on independently of CPU load, and is it PWM-driven? The
   same question for the fan.
4. **Shielding.** Have you seen this on other CM5 designs? Is a shield can over the CM5 supply area, or a
   default to an external antenna, an option for the next revision?

Thank you. Any result helps, even just T1 and T6.
