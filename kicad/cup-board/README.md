# Cup board — one schematic for both earcups

**Status (measured 2026-11-09):** preliminary. One A2 sheet, 102 parts, 112 nets. Netlist matches `doc/design_nets.py`;
ERC 0 errors (6 intended strap warnings). All 102 parts have footprints. The PCB is routed: 0 unconnected pads, 2 parity
warnings (U8 value, J12 BOM flag). **Schematic and layout are not reviewed, and no board is recorded as built.** Published to
the shelf as `reports/peter/LIMA_cup_board.html`. Sheet notes corrected 2026-11-09, text only: netlist identical before and
after. The title block is still empty because Konnect has no tool for it; a text note above it identifies the sheet. Set it in
Eeschema's Page Settings.

**⚠ Fab outputs exist (2026-12-09) but the board is not ready to order** — see "Fab outputs" at the end. (The old U8 warning
here is closed: the PCB's U8 became `ADP7118AUJZ-2.5-R7` on 2026-12-09.) The J9–J11 pinouts are placeholders.

**How to read this file:** the status, "What's on it" and "Open items" are current. The dated sections below are the record of
how the design got here, and earlier ones are overtaken by later ones; they carry a note where that matters.

Replaces the separate `cup-a-board` / `cup-b-board` first passes (commits `891d746`, `7ffb480`): per Peter, 2026-10-16, both
cups are now **identical**, so there is one board, fitted twice. Cup R is an assembly variant with J11 not fitted (2026-10-30).

This departs from John's Rev G per-cup map (`docs/two-adau1860-channel-allocation.md` §2),
where cup A carried the boom-mic uplink on ADC2 and cup B carried the DVNC accelerometer there.
Here the accelerometer moves off the analog inputs onto TDM, which frees ADC2 on *both* cups,
and the boom mic is replaced by a third MEMS mic. `[gap]` Rev G's upstream slot map has not
been updated to match — see open items.

## What's on it

| Ref | Part | Connection |
|---|---|---|
| U1 | ADAU1861 | Codec, 3 ADC + 1 DAC (ruled 2026-09-22). REG_EN (pin 28) on 1V8, so the internal regulator makes DVDD (pin 54, net `U1_DVDD`, C47 1 µF + C48 100 nF) |
| J9, J10 | 6-pin 0.5 mm ZIF | MK1 feed-forward and MK2 feedback IM73A135 on Infineon flex: 1 `2V5_MIC` (2.5 V; was `3V3_MIC` until 2026-12-09), 2–3 output → AINP0/AINN0 and AINP1/AINN1, 4 NC, 5–6/MP GND. **Pinout is a placeholder** |
| J11 | 6-pin 0.5 mm ZIF | MK3 IM72D128 PDM voice mic on flex, cup L only: 1 `1V8`, 2 `DMIC_DATA` → U1 DMIC01, 3 `DMIC_CLK` ← U1, 4–6/MP GND. **Pinout is a placeholder** |
| C11 | 1 µF | 1V8 decoupling, kept on both cups |
| J7 | 6-pin JST GH | In: 1–2 `A_LINE_P/N` (A2B), 3–4 `XF_SEC_A/B` (this cup's SP-74 secondary, from the audio board), 5–6 `ELEC_HI/LO` (boom electret) |
| J8 | 2-pin JST GH | A2B out to the next cup, unused on the last cup |
| J2 | 2-pin JST GH | Earcup driver, 32 Ω: `SPKR_1/2` from the U4/U5 switch commons |
| J12 | 2 solder pads | Boom electret, to J7.5–6 only |
| U4, U5 | Panasonic AQW612S ×2 | Speaker switch K2, one per leg. **Unpowered (N.C., 7–8 closed): speaker ← SP-74 secondary. Driven (N.O., 5–6 closed): speaker ← HPOUTN/HPOUTP** |
| R7, R8, Q2, R17, R18 | 680 Ω ×2, MMBT3904, 2.2 kΩ, 100 kΩ | K2 drive: U6 IO7 → `K2_CTL` → R17 → Q2 (R18 pull-down) switches the LED returns; LEDs fed from `VIN_CUP` |
| C9/C10, R4/R5, R6 | 1 µF ×2, 10 kΩ ×2, 22 kΩ | ADC2 tap off the SP-74 secondary → AINP2/AINN2 |
| U2 | LSM6DSV16BX | DVNC reference, TDM slave into U1's SPT1 (`TDM_DATA/BCLK/WCLK`); I²C for config |
| U3 | MAXM86161 | In-ear optical HR/SpO₂ module. I²C on the local bus, `PPG_INT` → U6 IO0, LED supply from U9 |
| U6 | AD2428 | Bus-powered A2B sub-node. I²S master to U1's SPT0, I²C master on SDA/SCL. See "A2B sub-node" |
| U7, U8, U9 | TPS62161, ADP7118-2.5, ADP7118-3.3 | From `VIN_CUP`: `1V8`; `2V5_MIC` (2.5 V); `VLED` |
| R1/R2, R3 | 10 kΩ | I²C pull-ups to 1V8; U3 INTB pull-up to 1V8 |
| H1, H2 | M2 | Mounting holes |

Everything else is decoupling and the A2B bus networks in "A2B sub-node". **Removed:** MK1–MK3 (now on flex, 2026-10-27),
J3, J4, J6 (2026-10-23), J5 (2026-10-26), T1 (moved to the audio board, 2026-10-20), H3 (2026-10-27).

### MAXM86161 (U3) — how it's wired and why

`[fetched]` from ADI's MAXM86161 datasheet: 14-pin OLGA 2.9 × 4.3 × 1.4 mm; VLED 3.0–5.5 V;
VLDO (internal 1.8 V LDO output) and VREF (1.21 V) are outputs needing only a 1 µF bypass each;
LED drive full-scale up to 124 mA; I²C address fixed at 0x62; INTB open-drain; GPIO open-drain
or sync input; pins 6/7/8 are internally tied to the LED cathodes and must be left unconnected
(solder only).

*Note 2026-11-09: VLED now comes from U9 on this board, J4 is gone, and `PPG_INT` goes to U6 IO0. The reasoning below stands.*

- **VLED has its own rail and connector (J4), deliberately not the mic rail (`2V5_MIC`, formerly `3V3_MIC`).** 3.3 V would
  just meet the 3.0 V minimum, but the LED driver pulses up to 124 mA, and putting that on the
  bias supply of all three ANC/voice mics would inject LED-rate noise into the audio path.
- **I²C shares SDA/SCL with U1 and U2, no address clash:** U3 0x62 `[fetched]`, U1 0x64
  (`1100 1 ADDR1 ADDR0` with both straps low — `[repo]` `linux/adau1860-pi5/REGISTER_CONFIG.md`,
  Table 22), U2 0x6A with SA0 low `[assumed — ST's standard LSM6 address; not re-read from the
  LSM6DSV16BX datasheet]`. The existing 10 kΩ pull-ups (R1/R2) serve all three.
- **LDO_EN tied to 1V8** — the module is always on whenever both rails are up. Shutdown is still
  available by register.
- **INTB → `PPG_INT`**, pulled up by R3, brought out as a label for whatever host reads the sensor.
- **GPIO no-connect** (power-on default is tristate).

Because all three mic inputs are now differential, U1's `CM` pin is unused and no-connected
(it was only needed to bias the single-ended boom input in the old cup A).

U1 strap pins as on `audio-board`: ADDR0/ADDR1/SELFBOOT/ROM_BOOT_MODE/REG_EN low, PD high.
U2: CS high (I²C), SA0 low, Qvar electrodes to GND, INT1/INT2 no-connect.
SPT0 (`I2S0_*`) connects to U6, the A2B sub-node (2026-10-23).

## 2026-10-26 — brought in line with the redone audio board, per Peter

Three changes, each checked: netlist == `doc/design_nets.py`, ERC 0 errors (6 strap warnings, unchanged) `[measured]`.

1. **U1 DVDD overvoltage fixed.** Pin 54 (DVDD) had been on 1V8 against a **1.21 V absolute maximum**, with pin 28
   REG_EN grounded `[fetched]` ADAU1861 DS (DVDD 0.85–1.21 V; abs max −0.3 to +1.21 V). Now, per the DS pin table:
   **REG_EN → AVDD (1V8)** so the internal regulator makes DVDD; DVDD on its own net `U1_DVDD` with **C47 1 µF + C48
   100 nF** to ground (*"decouple DVDD to DGND with a 1 uF and 0.1 μF capacitor"*); `#FLG10` PWR_FLAG marks the rail
   as internally driven. Commit `f502399`.
2. **Connectors match the audio board, JST GH 1.25 mm** (J7 became 6-pin on 2026-10-29, see "Boom electret pass-through"). J5 is gone. **J7 (4-pin, SM04B):** 1 `A_LINE_P`,
   2 `A_LINE_N`, 3 `XF_SEC_A`, 4 `XF_SEC_B` — the same order as the audio board's J3 (A2B+, A2B−, speaker pair), so a
   straight 1:1 GH cable joins audio J3 → cup L J7. **J8 (2-pin, SM02B):** A2B out to the next cup. **J2 (2-pin, SM02B):**
   speaker driver. **Cup R needs a split harness into its J7:** pins 1–2 from cup L's J8, pins 3–4 from the audio
   board's J4 — the cost of one board for both cups. (Alternative if that harness is unwelcome: a 6-pin chain that
   carries cup R's speaker pair through cup L — changes the audio board's J3/J4 too. Not done.)
3. **`PPG_INT` → U6 IRQ/IO0 (pin 6).** `[fetched]` AD242x DS Table 15: in slave mode, when not used for mailbox
   interrupts, IRQ/IO0 *"serves as a general-purpose I/O pin with interrupt request input capability"*. MAXM86161 INTB
   is open-drain, pulled up to 1V8 by R3; U6 IOVDD is 1V8, so levels match. Software: configure IO0 as an input with
   falling-edge interrupt; the CM5 already polls `A2B_INTSTAT` (audio-board ruling 11). Not yet checked against the TRM
   register list.

## A2B sub-node — 2026-10-23, per Peter

Peter: *"lets try io7 and add a2b to the cup board"*. The cup is now a **bus-powered AD2428 sub-node** (U6): no power wires
in the cup cable, so everything on the board runs from the A2B bias. Intended connectivity is `doc/design_nets.py` —
the netlist at `b641179` plus these edits — and `python3 -I doc/design_nets.py check <netlist.xml>` diffs it against
the kicad-cli netlist. **Result: OK** (every pre-existing net unchanged, every new net complete) `[measured]`.
ERC 0 errors; 6 warnings, all strap pins tied to rails (the 4 old ones plus U6 ADR1/ADR2). The two single-pin
`I2S0_*` warnings are gone — U6 terminates them.

| Block | Parts | Source |
|---|---|---|
| A side (upstream, J7) | FB1/FB2→ACM (+C12 330 nF), C13 12 pF, L1/L2 180 nH, C14/C15 27 pF, FL1 CMC, R9/R10 120R + C16/C17 33 nF, C18/C19 10 nF series, C20/C21 33 nF, C22 470 nF across | EVAL-AD2428WD1BZ sheet 2, A side, read from a rendered image `[fetched]` |
| Bus power in | L3 (line+ → V_NODE), L4 (line− → GND), D1 ZLLS400 → VIN_CUP, C23/C24 | AD242x DS Fig. 36 (bus-powered sub-node) `[fetched]` |
| B side (downstream, J8) | Q1 AO3401A switched by SWP (R11–R14, C25/C26), L5/L6, same coupling as the audio board's main node | DS Fig. 36 + eval B side |
| U6 | I²S master: DTX0 → `I2S0_SDATAI`, DRX0 ← `I2S0_SDATAO`, BCLK/SYNC → `I2S0_BCLK`/`I2S0_FSYNC`; I²C master on SDA/SCL; IOVDD on 1V8; VOUT1/VOUT2 decoupled | AD242x TRM |
| K2 drive | U6 IO7 → R17 2.2k → Q2 MMBT3904 (R18 100k pull-down) switches U4/U5 LED returns; R7/R8 **680R** from VIN_CUP (220R until the 8 V bus) | audio-board rulings 11, 12 |
| Power | U7 TPS62161 → 1V8, U8 ADP7118-**2.5** → 2V5_MIC (**2.5 V since 2026-10-30**; the 3.3 V part exceeded the IM73A135's 3.0 V abs max; net renamed from 3V3_MIC 2026-12-09), U9 ADP7118-3.3 → VLED (separate, as before, to keep PPG pulses off the mic rail) | TPS6216x DS, ADP7118 |

**Removed:** J3 (1V8/3V3_MIC in), J4 (VLED in), J6 (`SW_DRV` in), and the PWR_FLAGs on 3V3_MIC/VLED (the LDOs drive
them now). **Why a BJT for K2:** U6's IO is 1.8 V, too low to turn a 2N7002 on reliably. **Why 680R:** with the AeroNode's 8 V bus (ruling 12) VIN_CUP is 6.4–7.2 V, giving 5.1–7.2 mA per string
(220R would have pushed ~20 mA and wasted ~0.27 W per cup).

**Ground rule `[fetched]` EE-419:** *"the ground of a bus-powered node is not at the same potential as the ground of a
locally-powered node ... only floating signals ... should be connected."* J5 (SP-74 secondary) is transformer-isolated
and reaches U1 only through C9/C10; the speaker reaches it only through K2. The IO7 route also avoided a wired K2 drive
that would have DC-tied the grounds.

### Open — A2B sub-node

- ~~**VIN_CUP margin at low battery.**~~ **Closed 2026-10-23:** `docs/a2b-bus-power-budget.md` → 8 V boost on the audio
  board (ruling 12); cup R VIN 6.44 V worst case.
- ~~**Cup power budget not run**~~ **Run 2026-10-30** — see "Power budget — 2026-10-30": ≈ 41–45 mA per cup normal,
  149 mA for both cups worst case, inside the 300 mA VSSN limit. (Original item:) (U1's HiFi 3z, three mics, LSM6, MAXM86161 LED pulses) against the main node's 300 mA
  VSSN limit for both cups.
- **Sub-node IO7 state on data-link loss with bus power still up** — not in the TRM section read.
- **Cup R's speaker pair** arrives on its J7.3–4 from the audio board's J4; A2B comes from cup L's J8 on J7.1–2.
- ~~**Still unfixed, needs Peter's go-ahead:** U1 DVDD (pin 54) on 1V8 against a 1.21 V abs max (REG_EN low).~~
  **Fixed 2026-10-26** (internal regulator, see above).

## Aircraft audio in — 2026-10-20, per Peter

*Note 2026-11-09: this section's J5 is now J7.3–4, its `SW_DRV`/J6 is now the K2 drive from U6 IO7, and its "T1" is this cup's
SP-74 on the audio board. Its 330 Ω and 5 V drive figures are replaced by 680 Ω from `VIN_CUP`, 5.1–7.2 mA per string.*

Peter ruled: aircraft audio goes into **ADC2 on each cup** (MK3 dropped), the speaker is
**32 Ω**, and the cup must **still be heard unpowered** (fail-passive). Peter proposed the
SP-74 for the bypass path.

```
   audio board                    cable    cup board
 Ring ──┐                 ┌─ J6/J7 ─────── J5 XF_SEC_A ──┬── U4/U5 N.C. ─┐
        SP-74 (pri)   SP-74 (2 sec ∥)                   │               ├─ SPKR_1/2 ── J2 speaker 32 Ω
 Sleeve ┘  T2 / T3        └─ J6/J7 ─────── J5 XF_SEC_B ──┼── U4/U5 N.C. ─┘   U4/U5 N.O. ── HPOUTN / HPOUTP
                                             └── C9/R4, C10/R5, R6 ── AINP2 / AINN2
```

- **Unpowered, or `SW_DRV` dropped:** U4/U5's N.C. switches are closed and T1 drives the speaker. `[derived]` With
  the full primary and the two secondaries in parallel, the turns ratio is 3.143:1, so the
  impedance ratio is 9.88:1 and a 32 Ω speaker looks like **≈ 316 Ω** to the panel. Two cups
  on a mono panel come to ≈ 158 Ω, which is inside the ≥ 150 Ω the panel is rated for.
  `[fetched]` The Garmin GMA 340 is specified at 100 mW per channel into 150 Ω. Against the
  120 Ω series resistor considered first, the transformer is ≈ 3.6 dB louder at the same panel
  voltage and halves the panel loading. Triad's own rating is 80 Ω : **32 Ω with the secondaries
  in series**, or 8 Ω in parallel. We deliberately use the parallel connection with a 32 Ω load,
  so the panel sees 316 Ω and not 80 Ω.
  **Correction, 2026-10-21:** the SP-74 has **no primary centre tap.** DigiKey's "80 CT"
  description is wrong, and Triad's drawing shows pins 1–2 only. My 2026-10-20 note that "the
  centre tap would give 79 Ω" was built on that listing and is withdrawn. The conclusion stands,
  because the full primary was the connection used anyway.

### SP-74 pinout — `[fetched]` Triad datasheet, publish date 2024-05-30 (`docs/datasheets/Triad_SP-74.pdf`)

| Pin | Winding | Dot | Net here |
|---|---|---|---|
| 1 | Primary, 80 Ω, 12.5 Ω DCR | ● | `RX_RING` (audio board; was `AC_AUDIO` here) |
| 2 | Primary | | `AC_GND` (audio board) |
| 3 | Secondary 1 | ● | `XF_SEC_A` |
| 4 | Secondary 1 | | `XF_SEC_B` |
| 5 | Secondary 2 | ● | `XF_SEC_A` |
| 6 | Secondary 2 | | `XF_SEC_B` |

- **Parallel (8 Ω, this design):** 3∥5 and 4∥6, dot to dot. **Series (32 Ω):** link 4–5 and
  take the output across 3–6.
- **Package:** six gold-plated 0.020″ pins, with a tab at pin 1. The body is
  0.410 × 0.310 × 0.465″ max and the leads are 0.750″ min.
  `[derived]` **Two rows of three: 1-3-5 and 2-4-6, with 2 opposite 1, 4 opposite 3 and 6
  opposite 5.** Pitch is 0.100″ along each row and the rows are 0.300″ apart. The face marked PRI
  reads 1 3 5 and the opposite face, marked SEC, reads 6 4 2; seen from the same side that reverses
  to 2 4 6. The plan view's .100/.200/.300 dimensions agree. **So it is a DIP-6 grid, but not
  DIP-6 numbering** (DIP runs 1-2-3 / 6-5-4). A stock DIP-6 footprint would put the wrong pins
  on the primary, so draw a custom one. `[gap]` The plan view itself is an embedded low-resolution
  bitmap and stays unreadable even at 600 dpi. Check one physical part before releasing the
  footprint.
- **Max DC unbalance in the primary: 3.0 mA.** `[derived]` Across 12.5 Ω that is only 37 mV. If
  a panel's earphone output carries any DC offset, it could exceed that and push the core toward
  saturation. `[gap]` Whether panel outputs are capacitor-coupled isn't established. A series
  blocking capacitor on the primary would remove the question.
- Rated 50 mW, ±2 dB from 300 Hz to 100 kHz, 1000 V rms hipot, 150 V DC working voltage,
  −40 to +85 °C, MIL-T-27E "Red Spec".
- **Powered, `SW_DRV` on:** the speaker moves to HPOUTN/HPOUTP and T1's secondary is left
  driving only the ADC tap. That tap is galvanically isolated from the aircraft, so it breaks the
  aircraft-ground loop, and the 1861 datasheet gives no CMRR figure to lean on otherwise.
  `[derived]` The tap loads the secondary with ≈ 34 kΩ, which reflects to ≈ 330 kΩ on the
  primary, so it bridges the line.
- **Level.** The secondary is the line voltage ÷ 3.143. `[fetched]` R6 sits in parallel with the
  1861's 36 kΩ differential line input (Table 1, no PGA), so the divider is 13.65 / 33.65 = 0.41.
  The aircraft line reaches **0 dBFS (0.98 V rms) at ≈ 7.6 V rms**, and 3.9 V rms (100 mW into
  150 Ω) lands at about −6 dBFS. If the PGA is enabled, the input resistance changes and so does
  this gain. C9/C10 give a corner near 10 Hz; T1's 300 Hz is the corner that actually limits.
- **The switch drive (`SW_DRV`) comes in on J6 from upstream.** It is applied only while the
  digital path is healthy, so losing power, the cable, or the host drops the cup into bypass.
  That is the fail-passive property.

### Speaker switch: AQW612S pair (U4/U5), 2026-10-20, per Peter

Relay K1 is replaced by two Panasonic AQW612S PhotoMOS parts, one per speaker leg, keeping K1's
pairing: U4 switches `SPKR_1` between `XF_SEC_A` (N.C.) and `HPOUTN` (N.O.); U5 switches `SPKR_2`
between `XF_SEC_B` (N.C.) and `HPOUTP` (N.O.). Source: `[fetched]` Panasonic catalogue ASCTB137E
202601, `docs/datasheets/Panasonic_AQW61xS_GU-SOP8-1a1b.pdf` (pinned in
`scripts/fetch-datasheets.sh`). The symbol `Panasonic:AQW612S` (`kicad/lib/Panasonic.kicad_sym`)
was drawn from the datasheet's p. 6 schematic: LED 1–2 (anode 1) drives N.C. 7–8, and LED 3–4
(anode 3) drives N.O. 5–6.

- **Fail-passive by construction:** the N.C. switch's on-resistance is specified at IF = 0 mA. It
  is closed with no power at all, like K1's NC contacts. Both legs are switched, so the
  transformer is never connected to an unpowered U1.
- **Drive:** each part's two LEDs are in series (pins 2–3 linked, the datasheet's "1 Form A &
  1 Form B use"), one string per part, from `SW_DRV` through 330 Ω. `[derived]` Assuming
  `SW_DRV` is 5 V ± 5 %, with V_F ≈ 1.14 V typ at 5 mA (and ≤ 1.5 V): ≈ 8.2 mA typical, ≥ 5.3 mA
  worst case, inside Panasonic's recommended 5–30 mA and well above the 3 mA maximum operate
  current. **J6 must be able to source ≈ 16.5 mA (≈ 20 mA worst case).**
- **On-resistance:** 1 Ω typ, 2.5 Ω max per switch, so 2 Ω typ / 5 Ω max in series with the 32 Ω
  speaker. That is ≈ 0.5 dB loss typical, ≈ 1.3 dB worst case, in both modes. K1's contacts were
  ≈ 0.1 Ω.
- **Ratings:** 60 V abs max (48 V recommended), 0.45 A, 1 µA off-state leakage, −40 to +85 °C.
  Our signals peak below 2 V.
- **Timing:** on power-up, N.O. closes in ≈ 0.65 ms while N.C. takes up to 3 ms to open, so for a
  few ms HPOUT can be connected to the T1 secondary. **Firmware must keep U1's headphone output
  muted for ≥ 5 ms after `SW_DRV` comes up.** On power loss, N.O. opens in 0.08 ms and N.C. closes
  in 0.2–1 ms: a sub-ms gap, no overlap.

### Open — speaker switch

- `[gap]` **Distortion is not specified.** Panasonic calls the part suitable for low-level analog
  signals but gives no THD figure. The powered ANC path runs through two of these switches, so
  measure THD and ANC performance on the bench.
- **Drive power is ≈ 82 mW per cup, not a large saving.** `[derived]` 2 × 8.2 mA from 5 V,
  against K1's 100 mW. (An earlier estimate of ≈ 50 mW assumed exactly 5 mA, with no tolerance
  margin.) The gains are no contacts, no click, no wear and a smaller footprint, not power.
- **"Not for automotive use"** per the datasheet. The ADAU1861 is AEC-Q100; this part is not.
  Relevant to any qualification effort.
- ~~**No footprint assigned.**~~ **Done 2026-10-26** (`Panasonic:Panasonic_GU-SOP8_…`). The package is SOP8 at 2.54 mm
  pitch (4.4 × 9.37 mm), not a standard SOIC.

### Open — introduced by this change

- ~~**T1's symbol is wrong and must be swapped before layout.**~~ **Done 2026-10-20.** T1 was
  KiCad's `Device:Transformer_SP_2S` (7 pins, with a centre tap the SP-74 doesn't have, and pin
  numbers that didn't match the part). It is now `Device:Transformer_1P_2S`, whose 1–2 / 3–4 / 5–6
  numbering matches Triad's, wired per the pinout table above. `[measured]` kicad-cli netlist:
  `AC_AUDIO` = J5.1, T1.1; `AC_GND` = J5.2, T1.2; `XF_SEC_A` = C9.1, K1.2, T1.3, T1.5;
  `XF_SEC_B` = C10.1, K1.7, T1.4, T1.6. ERC: 0 errors and the same 8 pre-existing warnings.
  No shorted nets, no overlaps.
- **SP-74 core level.** `[fetched]` DigiKey: 50 mW, 300 Hz–100 kHz ±2 dB, 1000 V isolation,
  −40 to +85 °C, THT 10.4 × 7.9 mm, $19.48, **24-week lead time**. 50 mW at its 80 Ω rating is
  ≈ 2 V rms. `[assumed]` 3.9 V rms at 300 Hz is about twice the rated flux, so expect distortion
  at full panel volume. This needs a bench measurement.
- **Everything goes through T1, so the digital path is band-limited too:** ≥ 300 Hz in normal
  use. That's fine for comms and alerts, but music input would lose its bass.
- ~~**The coil costs 100 mW per cup.**~~ K1 replaced by U4/U5 (see "Speaker switch"). Their LED
  drive is ≈ 82 mW per cup, still more than the rest of the cup in normal use.
- ~~**What drives J6 (`SW_DRV`) is undecided.**~~ **Closed 2026-10-23:** U6 IO7 through Q2, by A2B GPIO-over-distance.
- **The unpowered ADC sees signal.** In bypass, ≈ 1.2 V rms is applied through 10 kΩ into an
  unpowered U1. `[assumed]` The ESD-diode current is about 0.1 mA, which should be harmless.
  Not checked against an abs-max input-current figure.
- ~~**Voice pickup is gone from the cups.**~~ **Restored 2026-10-20:** MK3 is now a PDM mic
  (IM72D128V) on U1's DMIC input, which leaves ADC2 for the aircraft audio. See "Voice mic" below.
- **DSP:** ADC2 → DAC mixing, and the feedback-ANC loop must treat ADC2 content as wanted
  signal and not cancel it. Firmware, not on this sheet.

## Voice mic (MK3, PDM) — 2026-10-20, per Peter

Peter asked for one IM72D128V for voice pickup. It uses U1's digital-mic port, which was
otherwise unused, so the three analog inputs are unchanged: ADC0/ADC1 for the ANC mics and ADC2
for the aircraft audio. Wiring copies the audio board's IM72D128V (commit `4f1c7a8`), with the
same net names.

- `[fetched]` IM72D128V datasheet v01.00, Table 9: 1 DATA, 2 VDD, 3 CLOCK, 4 LR, 5 GND. That
  matches `kicad/lib/Infineon.kicad_sym`. The library is now registered in this project's
  `sym-lib-table`.
- **VDD on 1V8**, inside the mic's 1.62–3.6 V range. U1's IOVDD is also 1V8, so the PDM logic
  levels match with no shifter. C11 (1 µF) is the bypass the datasheet asks for at the VDD pad.
- **LR → GND** `[fetched]` (Table 8) makes the mic DATA1: data driven on the falling clock edge,
  high-Z on the rising edge. This was a free choice on the audio board too. `[gap]` Which of
  U1's DMIC channel numbers that edge maps to has to be confirmed when the DSP is configured.
- **DMIC23/MP2 keeps its no-connect.** DMIC01 has room for a second mic (LR → 1V8) if one is
  ever wanted.
- **Clock: run DMIC_CLK at 3.072 MHz.** `[fetched]` The mic's high-performance mode is
  2.9–3.4 MHz, so U1's other DMIC rate, 6.144 MHz (ADAU1861 Figures 41–45), is out of its range.
- **Headroom** `[repo]` (`docs/mic-comparison-im73-vs-im72.md`): the IM72D128V's AOP is
  128 dBSPL, so in a loud cockpit the mic clips before the codec does. Worth checking against
  in-cup levels.
- **Cosmetic:** the library symbol anchors its Reference and Value text on the GND and VDD pin
  ends, so "MK3" and "IM72D128VV01" overlap those stubs on the drawing. Konnect has no tool to
  move individual field text. A fix belongs in the library symbol, and it would also change the
  audio board.

## How it was drawn, and why differently from the earlier two

I²C and TDM are joined by **net labels at each end**, not long wires. On `cup-b-board` the
long-haul routes kept causing trouble — wires through symbol bodies, and one real short when two
bend heights snapped to the same 1.27 mm grid line. Labels remove that whole failure class.
The remaining direct wires (mics → U1, U1 → J2) use grid-exact lane coordinates.

## Verification

*Note 2026-11-09: the record of checks at each step up to 2026-10-20. Current results are in the status at the top.*

- ERC: **0 errors**, 8 warnings — the same benign set as before (strap pins tied to a power
  net; single-pin `I2S0_*` labels held open for A2B).
- `find_shorted_nets`: 0.
- Because that check only compares *labeled* nets, every unnamed net was also checked in the
  `kicad-cli` netlist: each is exactly two pins — MKn OUT+ → AINPn, MKn OUT− → AINNn (n = 0,1,2),
  J2.1 → HPOUTN, J2.2 → HPOUTP.
- After adding U3, re-checked the same way: VLED = J4.1, C6.1, U3.5 only; PPG_VLDO = C7.1, U3.4;
  PPG_VREF = C8.1, U3.12; PPG_INT = R3.2, U3.14; SDA/SCL each = U1, U2, U3 + one pull-up;
  U3 pins 6/7/8 and GPIO unconnected. ERC still 0 errors, same 8 warnings.
- After adding MK3 (2026-10-20) `[measured]`: kicad-cli netlist `DMIC_DATA` = MK3.1, U1.1;
  `DMIC_CLK` = MK3.3, U1.7; MK3.2 and C11.1 on 1V8; MK3.4, MK3.5 and C11.2 on GND; U1.8
  unconnected. Compared with the netlist before MK3, those are the only changes. ERC 0 errors,
  same 8 warnings; `find_shorted_nets` 0; overlaps 0.
- After swapping K1 for U4/U5 (2026-10-20) `[measured]`: compared with the netlist before, the
  only changes are K1/D1 removed, `RLY_COIL` renamed `SW_DRV` (J6.1, R7.1, R8.1), and
  `SPKR_1` = U4.6, U4.8; `XF_SEC_A` = U4.7; `HPOUTN` = U4.5; `SPKR_2` = U5.6, U5.8;
  `XF_SEC_B` = U5.7; `HPOUTP` = U5.5; U4.4 and U5.4 on GND; R7.2–U4.1, U4.2–U4.3, R8.2–U5.1 and
  U5.2–U5.3 each a two-pin net. ERC 0 errors, same 8 warnings; `find_shorted_nets` 0; overlaps 0.
  Checked visually in a render.
- After moving T1 to the audio board (2026-10-20) `[measured]`: compared with the netlist before,
  the only changes are T1 removed, `AC_AUDIO`/`AC_GND` gone, and J5.1 → `XF_SEC_A` (with C9.1,
  U4.7), J5.2 → `XF_SEC_B` (with C10.1, U5.7). ERC 0 errors, same 8 warnings;
  `find_shorted_nets` 0; overlaps 0. The audio-board side is described in the note on its
  AIRCRAFT AUDIO I/O sheet.

## Power budget — 2026-10-30, the board as built (supersedes the 2026-10-19 budget below)

Model and every input: `scripts/cup_power_budget_by_mode.py` (`python3 -I scripts/cup_power_budget_by_mode.py`). It
complements **`docs/cup-power-budget.md` (2026-10-23, `scripts/cup_power_budget.py`)**, which compared 32 Ω and 150 Ω
drivers on the 8 V bus model and found **≈ 294 mW / 42.8 mA per cup** typical with 32 Ω. This re-run builds the AD2428
current from its datasheet components, splits cup L from cup R, adds a bypass mode and the D1 loss, and **agrees with
it to within ~5 %**. Datasheet figures `[fetched]` from the pinned PDFs in `docs/datasheets/`; nothing measured. Everything is drawn from `VIN_CUP`
(A2B bus bias after D1), **6.8 V nominal** on the 8 V bus (6.44 V worst case at cup R, ~7.2 V light load
`[repo]` `docs/a2b-bus-power-budget.md`).

**Normal use — K2 on, ANC running, speech at 1 mW into a 32 Ω speaker, HiFi 3z off:**

| Block | Cup R | Cup L | Basis |
|---|---|---|---|
| U6 AD2428 sub-node (internal linear regs from VIN) | 135 mW | 165 mW | `[fetched]` IVIN = IVOUT1 + IVOUT2 + IVINQ; IDVDD 10.5 + IPLL 1.1 mA typ; transceivers TX 12 / RX 2.8 mA at 100 % duty, **6 mA average each `[assumed]`**; cup L runs both A and B sides, cup R only A |
| K2 PhotoMOS LEDs (U4/U5, two strings, R7/R8 680 Ω) | 90 mW | 90 mW | `[derived]` 2 × (6.8 − 2 × 1.14 V) / 680 Ω = 13.3 mA from VIN; VF `[fetched]` AQW61xS |
| 1V8 rail via U7 TPS62161 (18.3 mA at 1.8 V, η 75.5 %) | 44 mW | 44 mW | U1 11.25 mA `[fetched]` T7 HP amp on + speaker 5.0 mA `[derived]` + LSM6 0.6 + PDM mic 0.43 `[fetched]` + U6 IOVDD 0.5 `[assumed]` + Q2 base 0.5; η `[fetched]` TPS62160 Fig. 15 |
| VLED via U9 ADP7118 (PPG running, SpO₂) | 7 mW | 7 mW | `[fetched]` MAXM86161 0.97 mA at 100 sps + LDO IGND 50 µA |
| 3V3_MIC (2.5 V) via U8 ADP7118-2.5 (two IM73A135) | 3 mW | 3 mW | `[fetched]` 2 × 170 µA + IGND; LDO draws from VIN, so unchanged by the 2.5 V swap |
| D1 bus diode | 16 mW | 17 mW | 0.38 V `[assumed]` × VIN current |
| **Total per cup** | **≈ 295 mW (41 mA)** | **≈ 325 mW (45 mA)** | |

**Whole H1 (both cups) ≈ 620 mW, 86 mA at VIN_CUP** in normal use. Other modes, same script:

| Mode | Cup R | Cup L | H1 |
|---|---|---|---|
| Bypass — K2 off, aircraft audio passes through, HP amp off | 173 mW | 204 mW | **≈ 380 mW** (53 mA) |
| Normal use (above) | 295 mW | 325 mW | **≈ 620 mW** (86 mA) |
| Normal use + HiFi 3z running (+5 mA DVDD `[assumed]`) | 307 mW | 338 mW | ≈ 645 mW (90 mA) |
| Worst — 30 mW speaker, HiFi 3z +30 mA, every max, VIN 7.2 V | 526 mW | 606 mW | **≈ 1.13 W** (149 mA) |

At the battery, add the bus cable and inductor losses (≈ 26 mW in normal use, `[derived]` from the Table 16 resistances in
`scripts/a2b_bus_budget.py`), the main node's D3 drop (≈ 33 mW), and the 8 V boost's efficiency: **≈ 0.75–0.8 W in
normal use** `[assumed]` ~88 % boost. The worst-case 149 mA is inside the main node's 300 mA VSSN limit.
**Whole headset including the audio board: `docs/h1-power-budget.md` — ≈ 1.7 W / 271 mA from a 6.4 V battery in
normal use** (the cups are 45 % of it).

**What changed since 2026-10-19 (≈ 34–40 mW per cup then):** the codec, sensors, mics and speaker are still only
≈ 55 mW per cup at VIN. **The A2B sub-node (≈ 50 %) and the K2 LED drive (≈ 30 %) — both added since — are most of the
budget**, and both are linear losses off a 6.8 V rail.

### Levers, largest first — design changes, none made

1. **AD2428 VIN from a pre-regulator.** Its internal regulators drop 6.8 V to 1.9 V / 3.3 V linearly. VIN accepts
   3.7–9.0 V `[fetched]`; a ~4 V buck feeding VIN (and the two ADP7118s) would cut ≈ 135–165 mW to ≈ 95–115 mW per cup
   `[derived]` at an assumed 85 %. Costs a second buck per cup.
2. **K2 drive: one 4-LED series string on a constant-current sink instead of two 680 Ω strings.** The LEDs themselves
   use ≈ 30 mW of the 90 mW; the rest is resistor heat. One string at 5 mA ≈ 34 mW per cup, saving ≈ 55 mW. Headroom
   is tight: 4 × 1.5 V VF max = 6.0 V against 6.44 V worst-case VIN, so check before committing to it.
3. **Lower bus voltage.** AD2428 and K2 power both scale with VIN, but the 8 V bus was chosen for brownout margin
   (`docs/a2b-bus-power-budget.md`); trading that back is Peter's call.

### Assumptions that move the answer most

- **AD2428 transceiver duty** (6 mA average per side): the range is 1.7–13 mA per side, worth ±50 mW per cup. Depends on
  the slot map, which is still unfrozen. Measure on the bench.
- **HiFi 3z current** — unknown; ADI's Table 7 was measured with it bypassed.
- **Speaker sensitivity** — sets which speaker row applies (1 mW assumed for speech + ANC).

## Power budget (estimate, per cup) — 2026-10-19 — SUPERSEDED, predates the A2B sub-node, regulators and PhotoMOS switch

Datasheet typicals only, `[fetched]` unless marked. Nothing measured. Excludes the speaker's
output power (signal-dependent) and the A2B subnode, which isn't on this sheet yet.

| Part | Rail | Current | Power | Basis |
|---|---|---|---|---|
| U1 ADAU1861, ANC config | 1V8 | 6.4 mA (HP amp idle) – 11.3 mA (HP amp on, no load) | 11.5 – 20.3 mW | Table 7, "High performance, normal voltage": 3 ADCs + DAC + FastDSP @192 kHz, HiFi 3z bypassed. AVDD 3.04 / 7.87 mA + DVDD 3.06 mA + IOVDD 0.32 mA. `[assumed]` DVDD current is drawn from the 1V8 rail by the internal regulator — the datasheet doesn't name the regulator's input |
| U2 LSM6DSV16BX | 1V8 | 0.60 (accel + TDM) – 0.95 mA (+ gyro) | 1.1 – 1.7 mW | Table 4, LA_IddHPT / IddHPT |
| MK1–MK3 IM73A135 ×3 | mic rail, 2.75 V | 0.51 mA typ, 0.69 mA max | 1.4 – 1.9 mW | Table 7: 170 µA typ / 230 µA max each, normal mode. **2026-10-20: MK3 removed, now ×2 (≈ 0.34–0.46 mA); K1 coil adds 100 mW (since replaced by U4/U5 LED drive, ≈ 82 mW) — budget below not yet re-run** |
| MK3 IM72D128V (PDM voice), added 2026-10-20 | 1V8 | 0.43 mA typ, 0.525 mA max | 0.77 – 0.95 mW | Table 6, Fclock = 3.072 MHz. **Not yet in the totals below** |
| U3 MAXM86161 LEDs + readout | VLED, 5 V `[assumed]` | 0.4 – 1.3 mA | 2.0 – 6.5 mW | Table: VLED = 5 V, 117 µs pulses, 100 sps; 0.4–0.6 mA at zero LED drive up to 1.3 mA with 3 LEDs at full scale. SpO₂ (red + IR, 2 LEDs, full scale) ≈ 0.97 mA |
| R1–R3 pull-ups | 1V8 | ≈ 0 average | ≈ 0 | 0.18 mA each only while a line is held low |
| **Total, per cup** | | **1V8 ≈ 7–12 mA · mic ≈ 0.5–0.7 mA · VLED ≈ 0.4–1.3 mA** | **≈ 16 – 30 mW** | |
| **Total, two cups** | | | **≈ 32 – 61 mW** | |

Upstream losses aren't included. If 1V8 and the mic rail are linear regulators from a ~3.7 V
cell and VLED is taken straight from the cell (inside the 3.0–5.5 V range, but see the VLED open
item) `[assumed]`, the cell current is the sum of the rail currents, ≈ 8–14 mA per cup ≈ 30–53 mW
per cup at the cell. The real totals will be set by three things not budgeted here: the A2B
subnode, earphone output power (ANC anti-noise included), and whether the HiFi 3z core runs.

### With a 32 Ω over-ear speaker

`[fetched]` ADAU1861 Table 1: the headphone driver delivers **30 mW into 32 Ω** (50 mW into 16 Ω)
at <0.1 % THD+N from 1.8 V. Table 7 — which is itself measured into 32 Ω — suggests the amp's
quiescent draw is about 4.8 mA (AVDD 7.87 mA with the HP amp on vs 3.04 mA off), so the "HP amp on"
figure above is the right base. `[derived]` On top of that, a differential class-AB stage draws the
rectified average of the load current: for a sine, I = (2/π)·√(2·P/R), taken from the 1V8 rail.

| Speaker output (32 Ω) | Extra 1V8 current | Extra supply power | Per cup | Two cups |
|---|---|---|---|---|
| 0.1 mW | 1.6 mA | 3 mW | ≈ 28 – 33 mW | ≈ 55 – 67 mW |
| 1 mW | 5.0 mA | 9 mW | ≈ 34 – 40 mW | ≈ 68 – 79 mW |
| 10 mW | 15.9 mA | 29 mW | ≈ 53 – 59 mW | ≈ 107 – 118 mW |
| 30 mW (datasheet maximum) | 27.6 mA | 50 mW | ≈ 74 – 80 mW | ≈ 149 – 160 mW |

"Per cup" = the fixed load with the HP amp on (≈ 25–30 mW: 1V8 ≈ 11.9–12.2 mA, mics, VLED)
plus the speaker column. A 16 Ω speaker would draw ≈ 1.4× the current for the same electrical
power (7.1 mA vs 5.0 mA at 1 mW).

Which row applies depends on speaker sensitivity, which isn't established. `[assumed]` A typical
32 Ω over-ear driver of ~95–100 dB SPL/mW needs ≈ 0.1–0.3 mW for 90 dB SPL and ≈ 1–3 mW for
100 dB SPL at the ear, so speech plus ANC anti-noise most likely sits around the 0.1–1 mW rows,
occasionally a few mW. The maximum row sets the supply: **the 1V8 rail must deliver ≈ 40 mA per
cup** (≈ 80 mA for two) at full scale.

### Whole H1 headset: two cup boards + two 32 Ω speakers

| Speaker level (each) | 1V8 rail | Mic rail (2.75 V) | VLED (5 V) | Load power |
|---|---|---|---|---|
| 0.1 mW | 27 – 28 mA | 1.0 – 1.4 mA | 0.8 – 2.6 mA | ≈ 55 – 67 mW |
| 1 mW (expected normal use) | 34 – 35 mA | 1.0 – 1.4 mA | 0.8 – 2.6 mA | ≈ 68 – 79 mW |
| 10 mW | 56 mA | 1.0 – 1.4 mA | 0.8 – 2.6 mA | ≈ 107 – 118 mW |
| 30 mW (amp maximum) | 79 – 80 mA | 1.0 – 1.4 mA | 0.8 – 2.6 mA | ≈ 149 – 160 mW |

**What the source sees depends on the regulators, and the choice roughly triples the draw.**
`[assumed]` If the headset is fed from AeroNode's VBAT (`[repo]` 2S LiFePO4, 5.0–7.3 V, ≈ 6.4 V
nominal) through linear regulators, as `audio-board` does today, every rail current is drawn at
≈ 6.4 V: ≈ 36–39 mA ≈ **230–250 mW in normal use** (≈ 520–530 mW at full volume), about two thirds
of it lost as heat in the regulators. A buck converter to 1V8 at ≈ 85 % `[assumed]` would bring
normal use to ≈ 80–95 mW at the source. At ≈ 37 mA linear, each 1000 mAh of 2S pack is ≈ 25 h.

Not included: two A2B subnodes, the audio board, and AeroNode itself.

`[inferred, not stated]` Table 7 implies the amp runs from HPVDD_L in low-voltage mode. HPVDD_L is
tied to 1V8 here; feeding it from a lower rail (allowed range 1.2 V to AVDD) would cut the speaker
term by roughly HPVDD_L/1.8, at the cost of output swing.

## Found while budgeting — two supply errors on this sheet

- ~~**DVDD is tied to 1V8 with REG_EN low.**~~ **Fixed 2026-10-26** (`f502399`), and the redrawn audio board has no ADAU1861. Original finding: **That exceeds the absolute maximum.** `[fetched]` ADAU1861
  Table 10: DVDD abs max is **1.21 V** (operating 0.85–1.21 V, 0.9 V typ). Pin 28: *"Tie to AVDD
  to enable the internal regulator, and tie to ground to disable."* Pin 54: DVDD is either the
  regulator output or an external supply, *"decouple DVDD to DGND with a 1 uF and 0.1 μF
  capacitor."* As drawn the regulator is off and 1.8 V goes straight onto the 0.9 V core. Fix:
  REG_EN → 1V8, DVDD on its own net with 1 µF + 100 nF to GND. **`kicad/audio-board` has the same
  wiring** (U1 pin 54 on 1V8, pin 28 on AGND) — it was copied from there.
- **The mic rail is named `3V3_MIC` but the IM73A135 maximum is 3.0 V** `[fetched]` (Table 6: normal
  mode 2.3 / 2.75 / 3.0 V). `[repo]` The audio-board decision record already says the mic supply is
  2.75 V, so the name is misleading rather than the design. It should be renamed (e.g. `2V75_MIC`)
  so nobody feeds 3.3 V into J3.
  - **2026-10-30 — this is now a real overvoltage, not a naming problem.** Since the A2B change, U8 is an
    **ADP7118AUJZ-3.3**, so `3V3_MIC` really is 3.3 V, into MK1/MK2 via J9/J10 pin 1. `[fetched]` IM73A135 DS v1.20
    **Table 5, absolute maximum supply voltage 3.0 V**. Unless the KIT_IM73A135V01_FLEX boards regulate (not
    established — the flex pinout is still a placeholder), this exceeds the mic's absolute maximum. **Fix: U8 →
    ADP7118AUJZ-2.5-R7** — `[fetched]` an orderable fixed option in the same TSOT-23-5 package, 2.5 V inside the 2.3–3.0 V
    normal-mode range — and rename the net.
  - **Attempted and rolled back 2026-10-30.** U8 → ADP7118AUJZ-2.5-R7 with the net renamed to `2V5_MIC` passed
    `design_nets.py check` and ERC in the schematic, but Update PCB from Schematic upset the routed board (Peter), so
    the schematic was restored to the committed version and the PCB was never saved.
  - **Fixed 2026-10-30, value only (Peter: "use the 2.5v regulator without changing the net so we dont upset the
    routing"):** U8 value → **`ADP7118AUJZ-2.5-R7 (mic rail 2.5 V)`**. Same symbol, same TSOT-23-5 footprint, same
    nets, so the routing is untouched. **The net keeps the name `3V3_MIC` but now carries 2.5 V** — read it as "mic
    rail". `[measured]` `design_nets.py check`: **OK**; ERC: **0 errors**; PCB DRC with schematic parity: **0 errors,
    0 unconnected**. The one new item is a parity *warning* that the PCB's U8 still shows the old value text: set it
    in pcbnew (double-click U8 → Value), no Update-from-Schematic needed. The sheet's A2B text note still says
    "U8 ADP7118 -> 3V3_MIC", which is now right about the net name.
  - **2026-12-09: net renamed `3V3_MIC` → `2V5_MIC`, and the PCB brought up to date** (Peter: "Yes, do it").
    The PCB had never been updated after the 2.5 V swap: its U8 still read ADP7118AUJZ-**3.3**, so a BOM/CPL taken
    from the board would have fitted the part that exceeds the mic's 3.0 V max. Schematic: the 5 labels renamed
    in place through Konnect; netlist `[measured]` identical pin-for-pin apart from the name (112 nets, the same 5
    pins); ERC unchanged (6 pre-existing pin-type warnings). Power netclass pattern `/2V5_MIC` added (the stale
    `/3V3_MIC` pattern, which matched nothing, was then deleted in Board Setup).
    PCB: KiCad Update PCB from Schematic with re-link by reference — J7, J9, J10, J11, J12 had **no symbol link**
    since the 2026-10-29 footprint swap; J12's symbol now carries exclude-from-BOM / exclude-from-position-files
    so the update keeps the solder pads out of the fab files. Result `[measured]`: 34 segments + 6 vias + 5 pads
    on `/2V5_MIC`, none left on `/3V3_MIC`; U8 value = ADP7118AUJZ-2.5-R7; DRC 0 unconnected and the same
    304 warnings as before (silk/lib-mismatch only, 0 errors). KiCad 10 re-saved both files in its own format.

## Open items — real gaps, not decisions

- **Rev G slot map needs updating, and the A2B TDM map is unfrozen.** Each cup sends FF and FB mics plus IMU data arriving on
  SPT1, and cup L a voice mic (2026-10-30). Where the IMU data goes on A2B is undecided, and the coefficient channel needs a
  downstream slot (audio-board ruling 8).
- ~~**Identical cups share an I²C address.**~~ **Closed by design:** each cup's I²C is local to its U6, and neither J7 nor J8
  carries I²C `[measured]` netlist, 2026-11-09.
- **SPT1 must master BCLK/WCLK for the IMU** (it is a TDM slave). Register configuration,
  unverified against the ADAU1861 manual.
- **Aircraft-audio items** — see "Aircraft audio in" above: SP-74 polarity dots and core
  saturation.
- **VLED is 3.3 V from U9, not proven sufficient.** The datasheet gives only the 3.0–5.5 V range and says to set it
  for the LEDs' forward voltage plus driver headroom. The green LED is the one most likely to need
  more than 3.3 V, and nothing here establishes that it doesn't.
- ~~**`PPG_INT` goes nowhere yet.**~~ **Closed 2026-10-26:** → U6 IRQ/IO0, see above.
- **MAXM86161 power-up sequencing** (VLED vs 1V8 / LDO_EN) wasn't in the extracted datasheet
  text — not checked.
- **Optical placement.** The module has to sit against skin in the ear canal / concha through a
  window; where that is on the cup, and whether both cups need one, isn't established.
- **The MAXM86161 symbol is hand-entered** from the datasheet's pin table into
  `kicad/lib/AnalogDevices.kicad_sym`; worth a second check against a hand-downloaded PDF.
- **Before fab:** see the status at the top, "PCB — 72/38 ring" (ZIF pinouts, FH12 part, MK1 pair, silkscreen, enclosure fit),
  "Boom electret pass-through" (J12 BOM flag) and "Voice mic on cup L only" (the `CUP_R` variant). FL1/FL2 parts are unchosen.

## Footprints — 2026-10-26, per Peter

**All 99 parts have footprints** (U3 added the same day, below). Checked `[measured]`: netlist == `doc/design_nets.py`,
ERC 0 errors, every symbol pin has a pad in its footprint (read from the .kicad_mod files, not Konnect's read-back).
*Correction:* commit `d93b17f` said "116 of 117" — that was the audio board's part count; the cup board has 99.

| Part | Footprint | Source |
|---|---|---|
| U1 ADAU1861 | `AnalogDevices:AD_LFCSP-SS-64-1EP_9x9mm_P0.5mm_EP6.3x6.3mm_CS-64-2` (new) | DS Rev A p.28 recommended pad layout: 9.50/8.00 SQ, 0.75×0.25 pads, EP 6.30 SQ = pin 65; 3×3 paste, 16 thermal vias |
| MK1/MK2 IM73A135V01, MK3 IM72D128VV01 | `Infineon:Infineon_PG-LLGA-5_4x3mm_IM73A135_IM72D128` (new, shared) | IM73A135 DS v1.20 Fig. 12/13, IM72D128 DS 1.2 Fig. 13/14 — same land pattern and numbering. GND ring = plated 0.8 mm port (Infineon's recommended port) in a 2.08 mm annulus; paste dots stand in for the C-ring stencil. **Port must open to the acoustic path** — enclosure work |
| U2 LSM6DSV16BX | stock `Package_LGA:LGA-14_3x2.5mm_P0.5mm_LayoutBorder3x4y` | matches DS13771 Rev 4 Fig. 31 (LGA-14L 2.5×3.0); DS defers land pattern to ST TN0018 (not read) |
| U4/U5 AQW612S | `Panasonic:Panasonic_GU-SOP8_…` (from the audio board) | Panasonic ASCTB137E |
| U6 AD2428 | stock QFN-32 5×5 EP3.6 | AD242x Rev C CP-32-12 |
| U7 / U8, U9 / Q1, Q2 / D1 | stock WSON-8 2×2 / TSOT-23-5 / SOT-23 / SOD-323 | |
| FL1, FL2 | ~~stock ACM3216~~ → `TDK:L_CommonModeChoke_TDK_ACT1210` (2026-12-09) | TDK ACT1210 datasheet; see Fab outputs below |
| L, FB, C, R | 0603 (10/22 µF 0805, R12 1206, 3.3 µH 1210, L9 1008) | packages by value, not chosen parts |
| J2, J7, J8 | JST GH | see 2026-10-26 above |

| U3 MAXM86161 | `AnalogDevices:Maxim_OLGA-14_2.9x4.3mm_P0.6mm_F142A4_MAXM86161` (new) | see below |

**U3 MAXM86161.** The datasheet (19-100523 Rev 1, saved by Peter to ~/Downloads, sha256 `c512ea35…24da`) gives only
the pin order and points to Maxim drawings, fetched 2026-10-26 from `mds.analog.com/api/public/content/` `[fetched]`:
**land pattern 90-100106 rev A** (IPC-7351A) — pads 0.660 × 0.400, pitch 0.600, D1 3.600, columns 1.900 apart;
**outline 21-100309 rev B** — body 2.9 × 4.3 × 1.4, leads L 0.6 × W 0.4, D1 3.6 / E1 1.9 BSC, pin 1 top-left, 1–7 down the
left, 8–14 up the right (top view). Pins 6/7/8 (LED cathodes) are soldered but left unconnected, as the DS requires.
**Optical side faces up:** the module needs a window to the skin, and placement on the cup is still open.

## PCB — outline, stackup, placement (2026-10-26, per Peter)

- **Outline:** ring, **68 mm OD / 38 mm ID**, centre (150, 100). 62/38 was tried first: 57 % courtyard fill on one side,
  too tight; Peter chose 68/38 (single-sided, ~43 %). ~~Fits a 40 mm driver with 1 mm clearance~~ **Correction 2026-11-09: that note
  had no source and cannot be right as written, since a 38 mm opening is smaller than a 40 mm driver. The driver size and how the
  ring mounts relative to it are not established. Check the opening against the real driver and the cup CAD.**
- **Stackup:** 4 layers — F.Cu / In1 (power) / In2 (mixed) / B.Cu. JLC 4-layer rules; Default 0.2/0.127, Power 0.4/0.127.
  **2026-12-09:** stackup set to JLCPCB's standard **JLC04161H-7628** (1 oz outer, 0.5 oz inner), values from JLC's own
  impedance-calculator data (jlcpcb.com/pcb-impedance-calculator, read 2026-12-09) `[fetched]`:
  F.Cu 0.035 / **7628 RC49% prepreg 0.2104 mm, εr 4.4** / In1 0.0152 / **NP-155F core 1.065 mm, εr 4.38** / In2 0.0152 /
  **7628 prepreg 0.2104 mm, εr 4.4** / B.Cu 0.035; masks 0.0152 mm (JLC: 0.6 mil over copper). Copper + dielectric
  = 1.586 mm; KiCad's total with both masks = 1.6166 mm (JLC tolerance ±10 %). Mask εr 3.8 (JLC) is not saved: KiCad
  writes it only with a named mask material. Loss tangent is still KiCad's default (0.02) — JLC doesn't publish a Df.
  Copper finish **ENIG**; solder mask **black** and silkscreen **white**, both sides (Peter, 2026-12-09).
  **On the JLC order**, choose all four again — Layer Stackup → JLC04161H-7628, Surface Finish → ENIG, Solder Mask →
  Black, Silkscreen → White — the board file doesn't place the order, and JLC may otherwise build a different stack. DRC unchanged:
  0 unconnected, 304 warnings.
- **Holes:** H1–H3 M2 on the 26.5 mm mid-radius, as schematic symbols (no board-only footprints to trip the sync).
- **Placement:** `doc/ring_placement.py` packs parts round the ring in signal order, each turned to follow the circle,
  and checks exact courtyard corners against the ring and every pair for overlap (359.9° used — tight). Clockwise from
  upper right: codec U1 · IMU, FB mic (inner edge) and FF mic · K2 PhotoMOS pair · J2 speaker, J7 in · A2B U6 + both bus
  filters · J8 out · power (U7/U8/U9), PPG U3, voice mic MK3. Connector openings face outward. Render:
  `doc/placement-2026-10-26.png`.
- **How it was applied:** schematic sync through Konnect (one KiCad undo step); then positions **and non-90° angles**
  set with KiCad's pcbnew API with KiCad closed (`doc/apply_placement.py`) — Konnect's IPC refuses non-90° rotation of
  footprints with rounded-rect pads. Outline circles likewise (`doc/ring_outline.py`, `doc/ring_resize.py`; Konnect has
  no circular Edge.Cuts tool). Connectors then pulled inward 0.16–0.29 mm so their MP tabs clear the curved edge by
  0.5 mm (`doc/pull_in_connectors.py`). Every step on a committed board; read-back error 0.
- **Checked `[measured]`** with `kicad-cli pcb drc` on the saved file: **0 errors** (250 unconnected = unrouted;
  schematic parity 0). Warnings only: silkscreen overlaps, `lib_footprint_mismatch`, 2 silk-at-edge.
- **Open:** mic/PPG positions vs the enclosure (all on top, ports through the board); routing will be tight (little
  angular slack); "REF\*\*" silk on custom footprints (shared Konnect footprint-writer quirk, fix before fab).

## PCB — 72/38 ring, flex mics, ROUTED (2026-10-27, per Peter)

- **Ring widened to 72 mm OD / 38 mm ID** (Peter, after 68/38 proved over-constrained round U6). **H3 removed** — two
  M2 holes (H1, H2) are enough (Peter); H3 was blocking the top routing corridor.
- **Mics moved off-board onto Infineon's flex evaluation boards** (Peter): KIT_IM73A135V01_FLEX for MK1 (FF) and MK2 (FB),
  KIT_IM72D128V01_FLEX for MK3 (PDM voice). On the cup board each is a 6-pin 0.5 mm ZIF: **J9 (MK1), J10 (MK2), J11 (MK3)**,
  footprint Hirose FH12-6S-0.5SH. **Pinout is a PLACEHOLDER** (Peter: "verify later") — Infineon does not publish the
  flex-tail contact order and its adapter tables differ between 2020 and 2022. Current assignment: J9/J10 1 = 2V5_MIC,
  2 = OUT+, 3 = OUT−, 4 = NC, 5/6/MP = GND; J11 1 = 1V8, 2 = DATA, 3 = CLK, 4/5/6/MP = GND. **Check against a real kit
  (continuity) before fab**; the JLC/LCSC part for the FH12 is not chosen yet.
- **Routed `[measured]`:** `kicad-cli pcb drc --refill-zones --schematic-parity` on the saved file: **0 unconnected,
  0 errors, schematic parity 0**. Warnings only: 96 lib_footprint_mismatch, 135 silk-over-copper, 71 silk overlaps,
  3 silk at edge. In1 = GND plane, In2 = 1V8 plane (a few short signal slots, no islands). Renders:
  `doc/route/routed-2026-10-27.png` (F+B copper), `doc/route/in2-plane-2026-10-27.png`, `doc/route/render-top-2026-10-27.png`.
- **How:** `doc/route/build.sh` (placement + planes + fanout + DSN) → Freerouting → `finish.sh` (A2B B trio first, locked;
  DRC repair; rip-up loop) → `finish2.sh` → `finish3.sh` (rip every net near U1 and the ZIFs, re-route mic pairs first;
  In2 at 3× cost so the 1V8 plane stops being carved up) → last two links by hand-driven `ripnets.py --local`, `fanout.py`
  with `FANOUT_PADS`, and `maze.py` with `MAZE_BUDGET=15e6` (the 60 mm I2S0_BCLK run round the ring exceeded the old
  fixed 3 M-cell A* budget, which had been reporting "no path" silently).
- **Hand-check `[measured]`** (track length, vias):

  | Net(s) | Length | Note |
  |---|---|---|
  | A_AP / A_AN | 9.7 / 14.9 mm, 2 / 3 vias | 5 mm skew — ~30 ps, harmless at A2B rates |
  | B_BP / B_BN / B_BCM | 8.1 / 6.3 / 3.1 mm | the one forced crossing taken by BCM's vias |
  | SW1V8 (buck switch node) | 7.4 mm, F.Cu, 0 vias | longer than ideal (aim < 5 mm); acceptable, tighten if EMI shows |
  | MK2_OUTP / N | 20.2 / 21.8 mm, both mainly B.Cu | pair stays together |
  | MK1_OUTP / N | 22.2 mm F.Cu / 19.9 mm mostly B.Cu | **pair split across layers** — B.Cu references the 1V8 plane, F.Cu the GND plane; works, but worth re-pairing |
  | DMIC_CLK / DATA | 22.0 / 21.7 mm | fine for 3 MHz PDM |
  | I2S0 BCLK / FSYNC / SDATAI / SDATAO | 86 / 68 / 68 / 90 mm, 8 / 10 / 8 / 3 vias | long way round U6 → U1; fine at I2S rates, but the via counts are ugly |
  | HPOUTP / N | 58 / 48 mm | to the U4/U5 speaker switch |
- **Open (before fab):** ZIF pinout check against a kit; FH12 LCSC part; MK1 pair onto one layer; silkscreen tidy (the
  "REF\*\*" part closed 2026-12-09, see "Fab outputs"); enclosure fit of the 72/38 ring and the flex tails.

## Boom electret pass-through — 2026-10-29, per Peter

Peter chose to bring the headset's boom electret in through a cup rather than straight to the audio board's J6.
- **J12 = two solder pads** (`Connector_Wire:SolderWire-0.15sqmm_1x02_P4mm_D0.5mm_OD1.5mm`): 1 `ELEC_HI`, 2 `ELEC_LO`.
  Peter chose pads over a connector: the outer band of the ring had no room for a 2-pin JST GH next to the wider J7.
  Placed at 311° on the outer edge, just past J2. The boom wires are soldered on (strain-relieve them in the cup).
- **J7 is now 6-pin (SM06B):** 1 `A_LINE_P`, 2 `A_LINE_N`, 3 `XF_SEC_A`, 4 `XF_SEC_B`, **5 `ELEC_HI`, 6 `ELEC_LO`**.
  The new pins mate audio J3.5/J3.6 (cup L) or J4.3/J4.4 (cup R). **Cup R's split harness becomes:** J7 pins 1–2 from
  cup L's J8; pins 3–6 from the audio board's J4 pins 1–4.
- `ELEC_HI`/`ELEC_LO` are an **aircraft circuit** (console-biased, isolated from our GND). On this board they touch only
  J12 and J7, in a new **Aircraft netclass (0.5 mm clearance)**. They run on B.Cu over the In2 1V8 plane, so the
  isolation is the 0.5 mm clearance; there is no galvanic contact. Both cups carry the pads; only the cup on the boom's
  side gets wires.
- **Checked `[measured]`:** cup DRC 0 unconnected, 0 errors (`916fef4`). One parity *warning*: J12's footprint is
  exclude-from-BOM and the symbol is not (Konnect can't set the symbol flag). Untick "In BOM" on J12 in eeschema,
  or drop J12 from the JLC BOM by hand.

## Voice mic on cup L only — 2026-10-30, per Peter

Only cup L needs the voice mic (J11, IM72D128 PDM flex). The two cups stay **one PCB design**; cup R is an
**assembly variant with J11 not fitted** (no flex kit either). C11 (1 µF on 1V8) stays fitted on both. It is now
just extra 1V8 decoupling on cup R.
- **To do before fab outputs:** define the variant in eeschema (KiCad 10 design variants: `CUP_R`, J11 = DNP) and
  export the BOM/CPL per variant (`kicad-cli … --variant CUP_R`). Konnect has no variant tool, so this is an eeschema step.
- **Firmware:** cup R's U1 DMIC input is unused (leave DMIC_CLK off). Only cup L sends a voice slot upstream, which
  frees one slot in the A2B TDM map.

## Fab outputs — 2026-12-09, per Peter ("do the fab outputs") — NOT YET ORDERABLE

Generated by `scripts/jlc_fab.py` (kicad-cli only; rerun it after any board change — the files are not edited by hand):
`fab/gerbers/` (11 layers, Protel extensions, no X2, mask subtracted from silk; Excellon mm, PTH/NPTH separate),
`fab/*-BOM-JLC.csv` (Comment / Designator / Footprint / LCSC Part #), `fab/*-CPL-JLC.csv` (mm, absolute origin — the
same origin as the gerbers), top/bottom renders, and `fab/<board>-gerbers.zip` for upload (gitignored: rebuild it).
Mounting holes are left out of the BOM/CPL. Order settings (not in any file): **JLC04161H-7628, ENIG, black mask,
white silk**, 1.6 mm, 1 oz outer / 0.5 oz inner.
Cup L uses `cup-board-*`; **cup R uses `cup-board-CUP_R-*`** = the same minus J11 (the voice-mic ZIF), made by the script's
`--drop J11` because the eeschema `CUP_R` variant is still not defined. Same gerbers for both cups. Counts `[measured]`:
BOM 49 lines / 99 parts (J12 excluded, H1–H2 holes left out), CUP_R 98; CPL 99 / 98. DRC (saved file, zones as filled)
**4 errors — the accepted FL1/FL2 courtyard overlaps below** — 0 unconnected, schematic parity 0, 294 warnings (silk/lib
only); ERC 0 errors.

**Still open before ordering** (from the sections above, none fixed by generating files):
- ~~**No LCSC part numbers**~~ **2026-12-09: 97 of 99 parts carry an LCSC number (48 of 49 BOM lines; only U4/U5
  AQW612S lack one).** FH12 = C202118
  (FH12-6S-0.5SH(55), the MPN field).
  Picked from JLC's parts database (bouni kicad-jlcpcb-tools cache, 2026-12-09) `[fetched]`: exact MPN where the value names
  a part; otherwise value + package with the voltage set by the highest rail the part touches (8 V A2B bus / 7.3 V VBAT →
  50 V for 0603 ≤100 nF, ≥16–25 V for bulk), stated ratings and dielectrics kept, Basic parts preferred. The field is
  `LCSC` on each symbol (hidden), carried to the PCB by Update PCB from Schematic; `scripts/jlc_fab.py` puts it in the BOM.
  **AD2428: "AD2428WBCPZ" is not an orderable part** — the datasheet ordering guide (`docs/datasheets/AD242x_RevC.pdf` p.37)
  has automotive AD2428 only as **WCCSZ (CS-32-3, side-solderable)**; BCPZ/KCPZ are non-automotive CP-32-12. Set to
  **AD2428WCCSZ-RL, C649112** (Peter, 2026-12-09) after checking CS-32-3 (p.36) and ADI's land pattern (p.35, Fig. 38) against
  `QFN-32-1EP_5x5mm_P0.5mm_EP3.6x3.6mm_ThermalVias`: same 0.5 mm pitch, 5.70 mm outer pad span, 3.6 mm EP, one pin map for
  both packages `[measured]`. Our pads are 0.25 × 0.80 vs ADI's 0.304 × 0.889 (same outer edge); our EP vias are 0.2 mm
  open where ADI asks for 0.254 mm tented/plugged — **order with via plugging or accept wicking.**
  ~~**A2B bus magnetics not assigned**~~ **2026-12-09, Peter "Match ADI's parts": set to ADI's EVAL-AD2428WD1BZ parts
  `[fetched]`, with two deviations:**

  | Ref | Part | LCSC | Package | Note |
  |---|---|---|---|---|
  | FL1, FL2 | TDK ACT1210-510-2P-TL00, 2.6 kΩ CM @ 10 MHz | C95572 | ACT1210 4-pad | new footprint `kicad/lib/TDK.pretty/L_CommonModeChoke_TDK_ACT1210` (pads 1=T1, 2=T4, 3=T2, 4=T3; windings T1–T4 and T2–T3; simplified 3D model `lib/3d/TDK_ACT1210.wrl` + `.step` body) |
  | L3–L6 | TDK MLZ2012M3R3HT000, 3.3 µH | C383407 | 0805 | as ADI (was 1210) |
  | L1, L2 | TDK MLG1005SR18JTD25, 180 nH | C694570 | 0402 | as ADI (was 0603) |
  | L7, L8 | **Sunlord SDCL1608CR18JTDF**, 180 nH ±5 %, 200 mA, 1.9 Ω | C21430 | **0603** | **deviation (Peter, "Use 0603 for L7/L8"):** at 0402 the B_BN track that runs between L7's pads no longer fits; no TDK 0603 180 nH is stocked at LCSC |
  | FB1–FB4 | **TDK MPZ1608S102ATA00**, 1 kΩ @ 100 MHz | C76814 | **0603** | **deviation (Peter, "0603 MPZ1608"):** ADI uses 0805 MPZ2012S102A; same family and impedance, footprints kept |

  Re-routed around the 4.6 × 3.0 mm choke courtyards. **On FL1 and FL2 the P and N lines swap windings** compared with
  the schematic before (P now on pins 3/4, N on 1/2): it keeps each winding's direction, so the choke works the same,
  and it was what let the routes fit. Netlist checked against the schematic (parity 0). **Accepted DRC errors:** the
  courtyards of R10/C16 (FL1) and C28/C29 (FL2) overlap the choke's by 0.25 mm. The bodies are ~0.33 mm apart (choke body
  ±1.25 mm, 0603 body 0.33 mm inside its courtyard) and the pads are well clear. Moving the four parts 0.27 mm outward was
  tried and undone: it shorted them to V_NODE and B_TCT and hit R9, C17 and R15 `[measured]`.
  **Asymmetry noted, not changed:** the B side has one 27 pF cap to GND (C28, B_BPF), the A side two (C14/C15). The B side
  matches ADI's B-side circuit, which also has one (C66, line+ to AGND; `docs/a2b-bus-coupling-note.md`) `[repo]`. Whether
  C14 and C15 both match ADI's A side was not re-checked.
  **Still without one:** U4/U5 AQW612S (not at JLC — consign).
  **Stock flags:** J2/J8 SM02B-GHS-TB C189893 = 3 in stock (5 per set); U1 ADAU1861 C20047603 = 16; U3 MAXM86161 C3178309 = 9.
- **J9–J11 flex pinouts are placeholders** — check against a kit.
- ~~**`REF**` silkscreen**~~ **fixed 2026-12-09:** the stray `REF**` user texts on U1, U3, U4, U5 (a placement quirk — the library
  footprints are fine) were moved F.SilkS → F.Fab with Edit Text & Graphics Properties (footprint text items on F.SilkS:
  only those existed). The real reference designators were already on silk. Tracks/vias/zones unchanged `[measured]`.
  Silk overlaps DRC reports (71 overlap, 135 over-copper — JLC clips silk off pads) remain.
- MK1 pair onto one layer; enclosure fit of the ring and flex tails; VLED 3.3 V sufficiency; CPL rotations unchecked against
  JLC's part previews (check them in JLC's placement viewer before paying).
