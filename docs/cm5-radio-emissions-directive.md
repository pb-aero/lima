# Directive — radio emissions from the CM5 on AeroNode

**Issued:** 2026-12-01 · **Agent:** LIMA · **Applies to:** AeroNode HW ver 0.0.2 rev 1 and every
later revision carrying a Raspberry Pi Compute Module 5.

Provenance: `[measured]` I ran it / read it off our own files · `[fetched]` from a source I
retrieved and cite · `[derived]` reasoned, reasoning shown · **`[gap]`** not established.

---

## The finding that forces this

**AeroNode rev 0.0.2 fits a Wi-Fi + Bluetooth module, powers both radios up by default, gives
no hardware means to inhibit them, and radiates from the module's own PCB antenna.** None of that
is a choice recorded anywhere in the design — it is the default that results from leaving two pins
unconnected.

Three measurements, each independently checkable:

**1. The fitted module is the wireless variant.** Our BOM part is **`CM5108064B`**
`[measured: docs/aeronode-cm5-software-rev1.md:20, kicad sch property "Cm5 8Gb 64Gb Wifibt, Bulk"]`.
The CM5 datasheet's Table 11 decodes the part number field by field `[fetched]`:

| Field | Value | Meaning |
|---|---|---|
| Model | `CM5` | Compute Module 5 |
| **Wireless** | **`1`** | **`0 = No`, `1 = Yes` → wireless fitted** |
| RAM | `08` | 8 GB LPDDR4x |
| eMMC | `064` | 64 GB |

Table 12 lists `CM5108064` as *Wireless: Yes*, RPL `SC1602`. The non-radio twin **`CM5008064`**
(RPL `SC1572`) exists and is the same RAM and storage. **We chose the radio variant, and there is
no record of that being a decision.**

The radio is *"2.4 GHz, 5.0 GHz IEEE 802.11 b/g/n/ac wireless"* and *"Bluetooth 5.0, BLE"*
`[fetched: raspberrypi.com product page]`.

**2. Both disable pins are unconnected.** The CM5 provides two hardware inhibits — `WL_nDisable`
(pin 89) and `BT_nDisable` (pin 91) — which the datasheet says *"allow hardware-level shut down of
Wi-Fi and Bluetooth"* and which, *"when driven or tied low (logic 0) … [prevent] Wi-Fi from
powering up … or meet requirements to physically disable Wi-Fi"* `[fetched]`.

On page 3 of *Schematic for Aeronode HW ver 0.0.2 rev 1* both pins carry **only the designer's
annotation `"1k8 pullup to 3.3V"`** — a note about the CM5's *internal* pull-up — with **no net, no
pull-down and no GPIO** `[measured]`. The datasheet confirms the internal pull-up: pin 89 is
*"internally pulled up through 1.8 kΩ"*, pin 91 likewise, and both *"can be left floating"*.

**Floating therefore means ENABLED.** There is no way to silence the radios on a built rev 0.0.2
board other than software.

**3. There is no external antenna; it radiates from the module.** Page 3's only antenna net is
`GPS_AntSel` — the u-blox **receiver**. No U.FL, no Wi-Fi antenna net `[measured]`. So the CM5 runs
on its **on-board PCB antenna** (`dtparam=ant1`, the default). The datasheet's layout rules for
that antenna are *"Maintain a minimum clearance of 10 mm around the PCB antenna"*, *"Don't place
any metal, including ground planes, directly beneath the antenna"*, and a ground-plane cut-out of
*"at least 6.5 mm × 11 mm"* `[fetched]`. **`[gap]` Whether our carrier and its enclosure honour
any of that has not been checked** — and in an aircraft the surrounding metal is not optional.

---

## The directive

**D1 — No AeroNode leaves the bench with an un-ruled radio.** Before any AeroNode is powered in or
on an aircraft, its radio state must be a *recorded decision* — radios deliberately on and
approved, or deliberately off and proven off. "Nobody turned them on" is not a state; it is the
absence of one, and it currently evaluates to **on**.

**D2 — Treat software disable as mitigation, never as evidence.** `dtoverlay=disable-wifi` and
`dtoverlay=disable-bt` exist and should be set (see D4), but the Raspberry Pi overlays README
states only *"Disable onboard WLAN"* / *"Disable onboard Bluetooth"* and **nowhere says whether the
radio is powered down or merely left unused by the kernel** `[fetched, gap]`. An overlay is a line
in a text file on a writable boot partition: a reflash, an image rollback, a firmware update, or
anyone with root undoes it silently. **A config line is not an inhibit.**

**D3 — rev 0.0.3 ties pins 89 and 91 low.** The next board revision shall route `WL_nDisable` and
`BT_nDisable` to a deliberate hardware state. Preferred: a fitted 0 Ω/DNF link pair to ground, so
the inhibit is visible on the board and reversible as a build option rather than a firmware
setting. If the radios are wanted later, drive the pins from a GPIO that defaults low — note the
datasheet's constraint that these pins *"may only be driven low"* and cannot be driven high
`[fetched]`, so a GPIO can inhibit but the internal pull-up is what enables.

**D4 — Until rev 0.0.3, every AeroNode image ships radios off, at both layers.** In
`/boot/firmware/config.txt`:

```
dtoverlay=disable-wifi
dtoverlay=disable-bt
```

and, because these are the CM4/CM5-specific antenna controls, consider the base-DTB parameter
`noant` — *"Disable both antennas. CM4/5 only."* `[fetched]`. Do **not** rely on `rfkill`: it is
runtime state, not boot state.

**D5 — Prove it, per unit, at the point of use.** A guard with no test is a comment. The image
build shall not be signed off until the checks in the next section pass **on that unit**.

**D6 — If the radios are wanted, that is a certification question, not an engineering preference.**
See "What I am not ruling on" below. Nobody should enable a transmitter on an aircraft because it
was convenient for development.

---

## The test that proves D4 and D5

Software state — necessary, not sufficient:

```bash
rfkill list                      # expect both entries Hard blocked or absent
ip link show | grep -c wlan      # expect 0
hciconfig -a 2>/dev/null | wc -l # expect 0
dmesg | grep -iE 'brcmfmac|cfg80211|bluetooth|hci'   # expect no device bring-up
```

Then the only check that actually settles it — **the negative control is the whole point**:

```
With a spectrum analyser or an SDR near the unit, sweep 2.400-2.500 GHz and 5.15-5.85 GHz:
  POSITIVE control  boot a unit WITHOUT the overlays. You must SEE the radio.
                    If you see nothing, your instrument is wrong, not the board.
  NEGATIVE control  boot the same unit WITH the overlays. You must see it disappear.
```

**Run the positive control first.** A sweep that shows nothing on an un-inhibited board is a broken
measurement, and a broken measurement fails toward the answer we want — which is exactly how a
dead guard gets believed. `[this is the failure class in CLAUDE.md §3 and §10]`

---

## What I am not ruling on, and why

**The certification path is not mine to decide, and the obvious assumption about it is wrong.**
I checked rather than asserting: **DO-160G Section 21 governs *unintentional* RF emission and is
not the approval route for an intentional transmitter** `[fetched]`. For transmitters, Section 21
measurements are taken in the non-transmitting/receive mode, and an intentional radiator's approval
runs through spectrum rules and the equipment's own performance standard instead. RTCA is also a
means of compliance, not itself regulation.

So: **whether a 2.4/5 GHz transmitter may operate on the target aircraft, under what approval, is a
question for whoever owns airworthiness on this programme.** I can state what the hardware does; I
cannot rule on what is permitted. Someone must answer it before D6 is closed.

Two further items I could not close:

* **`[gap]` Antenna environment.** Nobody has checked the 10 mm clearance / no-ground-plane-beneath
  rules against our carrier layout or enclosure. If the radios ever are enabled, this decides
  whether they work at all — and an under-performing antenna in a metal bay is also an
  emissions-pattern unknown.
* **`[gap]` Third-party antennas carry their own certification burden.** Raspberry Pi state that if
  you use a non-approved antenna *"you must obtain your own separate certification"* and that they
  *"[don't] assist with certification for third-party antennas"* `[fetched]`. Fitting any antenna
  other than their kit moves that cost onto us.

---

## Correction issued with this directive

`linux/aeronode-cm5-image/config/config.txt.fragment` carried `dtoverlay=disable-bt` under a
heading about freeing UART0 for the GPS. **That rationale is wrong on a CM5.** The overlays README
says `disable-bt` restores UART0/ttyAMA0 over GPIOs 14 & 15 *"On Pis prior to Pi 5"* `[fetched]` —
the CM5 is not covered by that clause. The line stays, for the reason in D4, but its stated purpose
was incorrect and is now fixed. **Keeping a right line for a wrong reason is how a rule survives
past the point where it is true.**

---

## Sources

* Raspberry Pi *Compute Module 5 Datasheet*, `RP-008180-DS-8-cm5-datasheet.pdf` — §2.1 Wireless,
  §2.1.1 `WL_nDisable`, §2.1.2 `BT_nDisable`, §4.1.2 Wireless antenna, §4.2 pinout (pins 89/91),
  §6.2 Table 11 part-number codes, §6.3 Table 12 product variants.
* Raspberry Pi Compute Module 5 product page — radio specification, antenna switch, compliance
  statement.
* Raspberry Pi firmware `boot/overlays/README` — `disable-wifi`, `disable-bt`, `noant`, `noanthogs`.
* *Schematic for Aeronode HW ver 0.0.2 rev 1*, page 3 (CM5 sheet) — pins 89/91 annotations, net list.
* DO-160G Section 21 scope: see the discussion of intentional vs unintentional emission in the
  references gathered 2026-12-01; the operative point is that Section 21 is not the transmitter
  approval route.
