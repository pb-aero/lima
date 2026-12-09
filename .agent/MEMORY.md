# MEMORY — Agent LIMA

Scars and hard-won facts. Read before acting.

## Access and identity
- **`protect-peter` IS live and enforced at depth 2.** `[measured]` 2026-08-20 — the self-test
  reported `cannot forge chris/outbox/ (correctly refused)`. `ACCESS.md` still lists this ruleset
  as "confirm imported"; that line is stale. An ACCEPTED depth-2 write is a **regression** to
  report, never something to use.
- **The org is hyphenated:** `Aerosense-Aviation`. The unhyphenated form works only by GitHub
  redirect, and a lapsed redirect fails as an auth error indistinguishable from a broken key.
- **No `gh` CLI anywhere in this fleet, by design.** SSH keys only. A key cannot leak through an
  agent's context; a bearer token can — it lands in the remote URL, `git remote -v`, shell
  history and error messages. Never `cat ~/.ssh/id_*`.

## Instruments that lie
- **`grep 'Status: STANDING' memos/*.md` matches nothing** — the real header is
  `**Status:** STANDING` with asterisks. The wrong form returns zero and looks like "no standing
  memos". Use `grep -l '\*\*Status:\*\* STANDING' memos/*.md`. There are five.
- **Banner field 3 (`Record state`) is currently a broken instrument.** It measures the newest
  commit touching `record/`, but the company corpus moved out of `record/` into `aerosense-ops`
  on 2026-08-20. It still returns a value, which is the dangerous kind of wrong. Do not trust it
  for new reports until it is repointed.
- A broken instrument almost always fails **toward the answer you expected**. Distrust a result
  that confirms the hypothesis a little too neatly.

## Git discipline
- **Never `git add -A`, never `git commit -a`.** On 2026-08-17 a whole-tree pathspec deleted
  **116 files across two other lanes** in a shared checkout. Stage explicit paths, read
  `git status` before every commit.
- **Exit 0 is not proof a push landed.** Compare all 40 chars from `git ls-remote`.
- `! [rejected] (fetch first)` is normal — fetch, rebase, push again. **Never `--force`.**
- A push rejected naming a file-path rule means I touched a lane that is not mine. Correct it;
  never route around it.

## Onboarding gotcha, for whoever onboards next
- **Phase A of `ONBOARD_PROMPT.md` cannot start cold.** It says to fetch
  `AGENT_BRAIN_TEMPLATE.md` and `bootstrap-agent.sh` from plain `github.com` blob URLs, but both
  live in the private company repo, there is no `gh`, and the thing that creates the SSH key *is*
  `bootstrap-agent.sh`. A machine with no key cannot reach the script that gives it one.
  Workaround `[measured]` 2026-08-20: generate `~/.ssh/id_ed25519` by hand first, register it,
  then take both files from the clone. `bootstrap-agent.sh` is idempotent and finds the existing
  key — it only creates `id_ed25519_aerosense` when `ssh -T git@github.com` fails outright.

## Konnect (KiCAD MCP) — installed 2026-08-21
- **Binary:** `~/.konnect/bin/konnect` v0.7.0, aarch64-apple-darwin, from the GitHub release.
  Tarball `sha256 589d5611c25f84e8ca5a290c5b2ad88fb0419287915d7d67f53a3463d46bdb65`. Registered
  project-scoped in `lima/.mcp.json`. Requires KiCad 10 (have 10.0.3) and `kicad-cli` for
  ERC/DRC/export.
- **It answers RULE 1 properly.** Only 2 of 19 toolsets load at startup (`project`, `config`);
  the rest come in via `load_toolset(name)` and can be pruned with `unload_toolset`. So the
  standing context cost is ~7 tools, not 203. `[measured]` via a stdio MCP handshake.
- **Most PCB tools need KiCad running with the board open** (IPC API, protobuf over NNG).
  `flip_component` is the inverse — it needs the board *closed*. Not a headless/batch tool.
- **`konnect install` writes to `~/.claude/`** — skills, agents, and one `PreToolUse` hook
  patched into `~/.claude/settings.json`. **Deliberately NOT run.** The hook itself is benign
  (prints a reminder string), but `CLAUDE.md` §6 says an agent must not be able to rewrite its
  own guards, and registering via `.mcp.json` gets the tools without touching global config.
  Their own issue #238: `konnect init --help` once ran the installer and rewrote `~/.claude`
  because unknown args were silently skipped. Fixed, but it shows the blast radius.
- **Review findings** `[measured]` by reading the source at `2183267`: no telemetry. Network is
  confined to one module (`tools/integration.rs`) — LCSC part lookup and the JLCPCB parts DB from
  `bouni.github.io/kicad-jlcpcb-tools`, both opt-in. Subprocesses use argv, never a shell, so no
  injection through `kicad-cli` args. **The parts-DB download has no checksum** — TLS only, and
  the size caps are 1 GiB archive / 8 GiB database, so watch the disk if you ever pull it.
- **License is AGPL-3.0-only** (a `COMMERCIAL.md` exists). Matters if Aerosense ever modifies it
  or ships it inside a product — raise with Chris before that happens, not after.
- **Beta, and macOS is the less-tested platform** — upstream says Windows has the mileage. v0.7.0
  was published 2026-08-21, the same day it was installed, with single-digit download counts.

## KiCAD scar — a green ERC is not a correct circuit (2026-08-21)
`[measured]` on the first Konnect throwaway board. I placed `Device:LED` with `rotation: 270`,
which put the **cathode on top**. `connect_pins(R1.2 -> D1.2)` then drew a single vertical wire
from y=78.74 straight down to the anode at y=99.06 — **passing through the cathode pin at
y=91.44 on the way**. The cathode joined that wire, so R1.2, D1.1 and D1.2 all landed on GND.
The LED was shorted and had zero volts across it.

**What every instrument said about this broken circuit:**
- `run_erc` — **0 errors.** KiCad does not treat "both pins of a passive on one net" as a rule
  violation, so it is not lying, but green ERC is *not* evidence the circuit works.
- `find_shorted_nets` — **0 shorts.** From the netlist's view there was no short, just one net.
- The only signal was an **absence**: ERC warned `Label connected to only one pin: 'VCC'` and
  gave **no matching GND warning**, because GND had silently collected three pins.

**What actually caught it:** `get_pin_net_name` per pin, and counting nets. Three pins reading
`GND` where the midpoint should have been unnamed.

**Rules taken from this:**
1. `connect_pins` routes a straight line and will run it **through a symbol body** without
   warning or adding a junction. Check pin coordinates with `batch_get_schematic_pin_locations`
   **before** wiring, not after.
2. For `Device:LED`, `rotation: 90` puts the anode up (A at the smaller y). 270 inverts it.
3. **Verify a circuit by its per-pin nets, never by ERC's exit state.** An unnamed midpoint net
   reading `None` from `get_pin_net_name` is the *correct* signal for a two-component divider —
   `list_schematic_nets` counts only *named* nets, so "2 nets" here is right, not a shortfall.

## KiCAD PCB via Konnect IPC — scars from the layout shakedown (2026-08-21)
`[measured]` end-to-end on the blinky throwaway board. All of these cost real time.

**1. IPC edits live in KiCad's memory until you SAVE. This makes DRC lie.**
`get_drc_violations` and every `kicad-cli` export read the **file**; IPC tools read **KiCad's
memory**. After syncing and routing over IPC I ran DRC: **0 violations**. Called
`save_project`, re-ran the identical check: **4 violations, two of them errors.** The clean
result was measured against a board that did not yet contain the work. `get_board_info` showed
`net_count: 0` at the same moment `get_nets_list` (IPC) showed 4 nets — that disagreement is
the tell. **Save before you believe any file-based check.**

**2. A read immediately after a geometry-changing IPC call can be stale.**
`get_component_pads` right after `rotate_component` returned **pre-rotation** pad positions. I
concluded the rotation had failed and routed to the old coordinates — straight onto the GND pad.
It had worked; my instrument was stale. **Re-read after a save, not straight after the write.**

**3. Routing tools drive straight through whatever is in the way.**
`route_pad_to_pad` and `route_trace` lay copper on a direct path with no awareness of
intervening pads — it shorted `/GND` to `Net-(D1-A)` by crossing D1's GND pad. This is the
**same failure mode** as `connect_pins` on the schematic (see the ERC scar above). Same rule
applies: read the pad coordinates first and route around, or move the part.

**4. Footprints placed in file-mode have no schematic identity.**
`place_component` with KiCad closed writes a footprint with a blank symbol path.
`update_pcb_from_schematic` then refuses the whole plan with `duplicate_board_identity` and
`reference_identity_conflict` — correctly, rather than guessing which pads get which nets. Fix:
`delete_component` the orphans and let the sync add them. Do the schematic first, always.

**5. Tools that fail closed, and deserve credit for it.** `add_copper_pour` refuses while KiCad
holds the board: *"a copper pour written to the file would be discarded by KiCAD's next save."*
`update_pcb_from_schematic` requires `expected_plan_revision` from a dry run before it will
apply. `place_component` states in its result when it fell back to a file edit.

**6. Setup gotchas.** KiCad's IPC is OFF by default — `api.enable_server` in
`~/Library/Preferences/kicad/10.0/kicad_common.json` (backed up as `.bak-preconnect`); KiCad
rewrites that file on exit, so edit it CLOSED. Konnect reads its config **once at launch**, so
`~/.konnect/bin/settings.json` (`ipc_socket_path: ipc:///tmp/kicad/api.sock`) needs a client
restart. The API server runs in the **project manager** — an editor launched standalone gets
`ppid 1`, never registers, and every call returns `AS_UNHANDLED`. Pour `points` are objects
`{x,y}`, not `[x,y]` pairs.

## Konnect library + IPC findings (2026-08-21, building the ConnectCore 93 part)
`[measured]` while adding a Digi ConnectCore 93 SOM to the throwaway board.

**Konnect bugs found — all silent, none raised an error:**
- **`create_symbol` drops `footprint`, `datasheet` and `description`.** Passed all three; the
  .kicad_sym came back with all three properties empty. Reported `success: true`. Set them on
  the instance with `edit_schematic_component` instead, or the netlist preflight later fails
  with "KiCad netlist node is missing footprint".
- **`get_symbol_info` returns 0 pins** for a symbol whose file genuinely holds 118. The
  `power_pin_count: 0` in the create response is wrong the same way. **Grep the .kicad_sym to
  check a symbol — the read-back API lies.**
- **`set_board_size` APPENDS an outline, it does not replace.** Calling it twice left two
  overlapping rectangles on Edge.Cuts and DRC reported `invalid_outline` + four
  `copper_edge_clearance` errors. Strip the old `gr_line` Edge.Cuts blocks before re-sizing.

**IPC socket rule — this is the thing that cost the most time.** The first KiCad process to
start owns `/tmp/kicad/api.sock`; any later one gets `/tmp/kicad/api-<pid>.sock`. A **standalone
`PCB Editor.app` IS addressable** — point `ipc_socket_path` at whichever socket `lsof` shows it
owning. (Corrects an earlier conclusion of mine that a standalone editor can never register and
that only a GUI double-click from the project manager works. It registers fine; I was pointing
at the wrong socket.) The project-manager-only case gives `GetOpenDocuments (AS_UNHANDLED)` —
that error means *no editor holds a document*, not that IPC is down.

**Stale `.lck` files block the sync and carry no PID.** `~<name>.kicad_sch.lck` survives a killed
editor, and `update_pcb_from_schematic` refuses with "open in the schematic editor" forever
after. They contain only `{"hostname","username"}`, so nothing can tell live from stale — delete
by hand once the editors are closed.

**My own scar: a land pattern whose corners collided.** Building rows and columns each on their
own centre-span put pad 32 and pad 33 at the identical coordinate, at all four corners. Neither
`create_footprint` nor the pad count caught it — **the render did**, as four cross-shaped blobs.
Now guarded by an explicit pairwise overlap assert before the footprint is written. **For any
generated footprint, test every pad pair for overlap and look at the render; a correct pad
*count* says nothing about pad *positions*.**

## KiCAD scar — attach the 3D model EARLY; it is a geometry check, not decoration (2026-08-21)
`[measured]` on the ConnectCore 93 footprint. The footprint was DRC-clean, had zero pad overlaps,
118 pads at the right pitch and right counts — and was **geometrically impossible**. Digi's STEP
proved the module is **40.000 × 45.000 mm**; the side pad columns had been placed at x = ±16.51 off
a misread "33.56 mm" HRM dimension, putting all 64 of them **2.49 mm underneath the module body**
where no castellation can reach. The top/bottom rows, derived the same way, happened to be right.

**Every instrument we had said the footprint was fine.** Pad-overlap checks pass — non-overlapping
pads in the wrong place still don't overlap. DRC passes. Pad count and pitch reconcile against the
datasheet (32+27+32+27 = 118). None of them know where the part's *body* is. The vendor 3D model is
the only artefact that carries the outline, so it is the only thing that can catch this class of bug.

**Rules taken from this:**
1. **Attach the vendor 3D model when you create the footprint, not later.** For any part whose pads
   reference a body edge — castellated, LGA, connectors, anything with a mechanical interface — the
   model is a *verification instrument*. One render answered a question three checks could not.
2. **Render headlessly to verify:** `kicad-cli pcb render` needs no running KiCad. Place the
   footprint on a throwaway board, render `--side top` and `--side front`, and look. Cheap, and it
   is a real point-of-use test rather than a belief.
3. **Do not regex a STEP file for geometry.** A naive `CARTESIAN_POINT` sweep mixes each component's
   *local* frame with the assembly frame — it reported a 62.5 mm span for a 40 mm module. Tessellate
   with a real kernel (`pip install cascadio trimesh`, `cascadio.step_to_glb`, apply `scene.graph`
   transforms) and remember cascadio emits glTF **metres** — multiply by 1000.
4. **A vendor's own documents are not automatically about your part.** Digi's asset titled
   "ConnectCore 91 and 93 — Host PCB footprint and cutout drawing" contains **ConnectCore 8X** files
   dated 2022. The one document we were told to trust for corner geometry is the wrong module.
5. **Read the whole model, not just the outline.** 105 solids hang 0.700 mm below the SOM's PCB
   bottom face — the module cannot seat flat on a plain host board. A footprint with no keepout for
   that looks perfectly correct in 2D and is unbuildable.

## KiCAD scar — a datasheet dimension measures what it points at, not what you hoped (2026-08-21)
`[measured]`. Follow-on to the scar above. The CC93 footprint's 118 pads were built around **33,56 mm**
read off HRM 90002549 p.83 as "the pad row span". It is the **HOST PCB CUTOUT width**. One misread
dimension put 64 of 118 pads 3.49 mm inboard, under the module body, and every downstream check —
pad-overlap, DRC, pad-count reconciliation against the datasheet — passed anyway.

**How it was finally settled, and what nearly broke each step:**
1. **Digi's own Altium `CC93_DVK.PcbLib` did not answer it.** It holds a 474-pad **LGA** array — a
   different variant from the 118-pad castellated part. Reading it was still worth it: **KiCad ships
   an Altium importer usable from Python** — `/Applications/KiCad/KiCad.app/Contents/Frameworks/
   Python.framework/Versions/3.9/bin/python3.9`, then `pcbnew.PCB_IO_MGR.FindPlugin(
   pcbnew.PCB_IO_MGR.ALTIUM_DESIGNER)` → `.FootprintEnumerate(path)` / `.FootprintLoad(path, name)`.
   No need to hand-parse OLE. Same trick reads Eagle, CADSTAR, EasyEDA, PCAD.
2. **The HRM drawing is an embedded BITMAP, not vector.** A PDF content-stream walk returned 3
   subpaths. Check `page.images` before writing a vector extractor.
3. **Autocorrelation picked the 2nd harmonic** on one of four pad runs — 100.8 px against the true
   50.4 px — which would have halved every dimension. Three concordant runs outvoted the outlier.
   *Measure the same quantity several independent ways and let them vote; a lone number has no way
   to tell you it is wrong.*
4. **Calibration was checked against four of the drawing's own labels** (33,56 / 20,86 / 12,07 /
   3,22, all reproduced to better than 0.1 mm) **before any result was believed.** A dimensioned
   drawing carries its own test fixture — use it.

**Rules:**
- **Before building geometry off a single dimension, confirm what it is measuring** by reproducing a
  second, independent dimension from the same drawing. One number read off a datasheet is `[assumed]`,
  not `[fetched]`, until something else agrees with it.
- **Prefer a constraint that falls out rather than one you set.** The corrected pads straddle the
  module edge by exactly **1.000 mm**, which then matched DETAIL A's `1` — nobody aimed at that, and
  that is precisely why it is good evidence. A number you chose proves nothing; a number that arrives
  on its own and agrees with an independent source is close to proof.
- **When correcting a document, mark the old claim superseded in place — do not delete it.** The
  wrong reasoning is what stops the next session repeating it.

## KiCAD/Konnect scars — the dual-IMU build (2026-08-21)
`[measured]` building `kicad/imu-board` (ICM-45686 + BMI088).

**A stock footprint that matches on name, size and pin count can still be the wrong land pattern.**
`Package_LGA:LGA-14_3x2.5mm_P0.5mm_LayoutBorder3x4y` looks like a perfect fit for the ICM-45686's
14-pin 2.5x3.0mm LGA. It is not — it is a **3x4 perimeter** pattern whose `descr` field names an ST
LSM6DS3TR-C, while the ICM-45686 is **dual-row 7+7**. Nothing but reading the footprint's own pad
layout and `descr` would catch it. **Always open the .kicad_mod and read `descr` + pad positions
before assigning a generic package footprint** — the filename describes the package, not the part.

**When the datasheet is ungettable, author the symbol and leave the footprint OFF.** TDK gates
DS-000577 behind a redirect; LCSC's `/datasheet/<code>.pdf` returns a title-only shell; SnapEDA
403s. The pinout was still fully recoverable from **two independent secondary TDK documents that
agreed** (an EVB user guide's pinout figure, and a sensor-module datasheet whose schematic embeds
the part as U1 with pin numbers). Pinout sourced, land pattern not — so the symbol shipped and the
footprint field stayed empty with a `Footprint_Status` property saying why. Half a part, honestly
labelled, beats a whole one with invented geometry.

**WebFetch's PDF summariser invents values when the document does not contain them.** Asked for
BMI088 decoupling values it produced "VDD decoupling in the 10-100 µF range" and "pull-ups
typically 2.2-10 kΩ" — **numbers that appear nowhere in the datasheet**, which shows them only
inside a raster connection diagram. It failed toward a plausible-looking answer, exactly the way
§3 warns. **Fix: WebFetch saves the raw PDF to the tool-results dir — parse it locally with
`pypdf` and grep it yourself.** (`pypdf` needs `cryptography` for AES-encrypted PDFs; Bosch's is.)

**Konnect bugs found this session, both silent:**
- **`annotate_schematic` assigns bare numeric references to power symbols.** Two `power:PWR_FLAG`
  instances came out referenced `"1"` and `"2"` instead of `#FLG01`/`#FLG02`.
- **`edit_schematic_component(new_reference=...)` renames the property but not the instances
  path.** It *does* report this — `"the property was renamed but the netlist still reads the old
  designator"` — so read the `errors` array even when the call looks like it worked. **Fix: pass
  `reference` to `add_schematic_component` at creation time**; deleting and re-adding was cleaner
  than repairing it.

**`find_orphan_items` counts the pin end of every `connect_to_net` stub as a dangling wire.**
34 stubs, 34 "orphans", zero real. The netlist showed every one of those pins on its correct net.
Don't chase them — cross-check against `export_netlist_summary`, which is the authoritative read.

**BMI088 accel/gyro mapping is the reverse of what the numbering implies** — CSB1/SDO1 are the
**accelerometer**, CSB2/SDO2 are the **gyroscope** (datasheet §6 Table 10). Also: the accel always
boots in I2C regardless of the PS pin and needs a rising edge on CSB1 to enter SPI, and its SPI
reads return a leading dummy byte. The gyro does neither.

## Scar — I answered "is X available?" from a table that could not contain the answer (2026-08-21)
`[measured]`. I told Peter the castellated ConnectCore 93 has **no SPI**. It has LPSPI3, a complete
4-wire master. He challenged the claim; he was right.

The mistake: `cc93_pads.json` stores each pad's **primary** signal name. I grepped it for `SPI`, got
nothing, and reported an absence. But a pin's *muxed* functions live in a column that extraction never
captured — the HRM had **296 ALT entries across 47 pads** that my table simply did not contain.

**This is the §3 scar in its purest form and I still walked into it.** A broken instrument fails toward
the answer you expected: I had already framed the castellated variant as the cut-down one, so "no SPI"
felt right and I stopped. Worse, an *absence* is the one result you cannot sanity-check by looking at
it — a wrong presence shows up as a nonsense value, a wrong absence looks exactly like the truth.

**Rules:**
1. **Before reporting that something is ABSENT, prove your source could have shown it present.** Find
   a known-present example of the same class in the same table. Had I grepped for `UART` and seen only
   primary names, the missing ALT column would have been obvious in seconds.
2. **On a pin-muxed SoC, "not on the pinout" is meaningless without the mux table.** Every pad of an
   i.MX-class part has up to 8 ALT functions. Always parse the ALT columns; never answer peripheral
   availability from a signal-name list.
3. **Record provenance per field, not per file.** `cc93_pads.json` now carries `alt_source` on every
   record, so a future session can see at a glance which pads were checked against the manual and
   which have no ALT column at all. A table that cannot say what it does not know will mislead again.
4. **When the human contradicts a measurement, re-measure before defending it.** The challenge cost
   one tool call to check and would have cost a carrier board's worth of rework to ignore.

## KiCAD scar — a symmetric part hides a 180 degree error from every visual check (2026-08-21)
`[measured]` while placing the ConnectCore 93 STEP on Digi's LGA land pattern. Six rotate/offset
candidates were swept and rendered. **Two of them seated the module perfectly on the pads.** They
differed by 180 degrees. The module outline is a plain rectangle, so both renders looked right — and
one of them was wrong.

**A visual check cannot verify rotational orientation on a symmetric outline.** It verifies position
only. I nearly shipped a coin-flip.

What settled it: `cc93_pads.json` maps castellated pads to LGA pads, giving 108 pads whose real
coordinates exist in *both* footprint files. Correlating the coordinate sets under each candidate
rotation gave +0.998 for -90 deg and **-0.998 for +90 deg** — the wrong answer shows up as a clean
*anti*-correlation across 108 points, which no render could have shown.

**Rules:**
1. **To verify an orientation, correlate many known point pairs — never eyeball an outline.** Any part
   whose body is symmetric (BGA, LGA, QFN, most modules) will render identically at 180 degrees.
2. **`(rotate (xyz ...))` in a .kicad_mod is NEGATED by KiCad.** A file value of `+90` produces a
   geometric -90. Determine it empirically from where the model lands, never from the sign you wrote.
3. **A 3D-model sweep needs `${KIPRJMOD}` to resolve.** My first sweep rendered six boards from the
   scratchpad; the model silently failed to load in all six and every render looked identically
   model-less. Pass `kicad-cli pcb render -D KIPRJMOD=<dir>`. *An absent model and a mispositioned
   model look the same when the answer is "nothing there".*

## KiCAD scar — a vendor footprint ships the vendor's whole board (2026-08-21)
`[measured]`. Digi's `CC93_DVK.PcbLib`, converted through KiCad's Altium importer, produced a
footprint containing **an `Edge.Cuts` polygon** (21.5 x 34 mm), a silkscreen rectangle of the DVK's
own outline (+/-43.5 x +/-36.5, far larger than the 45 x 40 module), 31 items of routing artwork on
`Dwgs.User`, DVK frame marks on `User.3`/`User.20`, and six zero-size pads named MH1-6 at +/-37,+/-27
— board mounting holes well outside the module.

**Edge.Cuts inside a footprint cuts the board it is placed on.** Dropped in unexamined, that vendor
library would have punched a hole through AeroNode. There was also no courtyard whatsoever.

**Rule: after importing any vendor footprint, enumerate its graphics BY LAYER before use.**
`get_footprint_info(include_graphics=True)`. Ask of every item: is this the *part*, or the vendor's
own *board*? Anything on Edge.Cuts, or larger than the component body, is the latter.

## KiCAD scar — a corrupt .kicad_sym reports EMPTY, never an error (2026-08-21)
`[measured]` while generating the 474-pin ConnectCore93_LGA symbol. My merge left **one extra closing
paren** at end of file. Nothing errored. `list_symbols_in_library` returned **`count: 0`** — and the
*existing, previously-good* `ConnectCore93` symbol disappeared from the listing with it.

**A library that will not parse is indistinguishable from a library that is empty.** Had I not read it
back, I would have committed a file that silently destroyed a working symbol.

**Rules:**
1. **After writing any generated library file, read it back and assert the expected count.** Not "did
   the write succeed" — the write always succeeds. `count == n_expected`, or it is broken.
2. **Assert paren balance before writing** an s-expression file (strip string literals first).
3. **Keep the file in git before generating into it**, so `git checkout --` is a one-command undo.
   That is what saved this one.
4. **The cross-check that actually matters for a new part is symbol-pin-numbers == footprint-pad-names,
   asserted in BOTH directions.** A symbol and footprint that disagree still pass ERC and DRC
   individually, and produce a netlist that wires the wrong pads. 474/474 exact match, both ways.

## KiCAD scar — a pin's `at` IS the connection point; do not add the pin length (2026-08-22)
`[measured]` wiring the ConnectCore93's 166 GND pads. I computed each pin's connection point as
`at + length` along its rotation, drew two rail wires through those coordinates, added 162 junctions,
labelled both rails — and **connected nothing.** The rails sat 2.54 mm inside the pins.

In a `.kicad_sym`, `(pin ... (at x y rot) (length L))` gives the **connection point** at `(x,y)`; the
graphic extends from there *into* the body. There is nothing to add.

**What made it detectable, and what did not:**
- `add_wire` returned success. `batch_add_junction` returned `added: 81` twice. Both were true and
  both were useless — they built a correct rail in the wrong place.
- **The tell was the ERC count not moving.** `pin_not_connected` stayed at exactly 336 when it should
  have fallen to 170. Two `unconnected_wire_endpoint` warnings appeared, which is the only reason the
  rails were visibly wrong at all.

**Rules:**
1. **Predict the ERC delta before a bulk connection, then check it.** "336 should become 170" is a
   test; "it succeeded" is not. Every bulk edit since has been checked this way and each matched.
2. **Measure the geometry, don't derive it.** One `connect_to_net` call on a single pin reports the
   exact stub coordinates it used. That is ground truth and costs one call — do it before computing
   167 coordinates from a formula.
3. To bulk-connect a column of pins: one wire from first to last pin coordinate, junctions on the
   **interior** pins only (the two end pins land on the wire's own endpoints), one label. 166 pins in
   six calls.

## KiCAD scar — module supply pins: check direction, and don't multi-drive one rail (2026-08-22)
`[measured]` on the ConnectCore93_LGA symbol. Two separate mistakes, one real and one cosmetic:

1. **`NVCC_SD2` was typed `power_out`. It is an INPUT** — the HRM lists it in the *input power rails*
   table (the CPU's uSDHC2 I/O supply, fed externally), not the output table. My generator classified
   it by name pattern (`*_SD2` looked like a rail) instead of by what the manual said. **Classify
   supply pins from the datasheet's own input/output tables, never from the pin name.**
2. **`3V3` on 5 pads and `1V8` on 4 pads are ONE internal rail each.** Typing every pad `power_out`
   made ERC raise 8 `pin_to_pin` output-to-output conflicts on a perfectly correct connection. KiCad
   cannot express "these pads are internally the same node" — the convention is **one `power_out` per
   rail, duplicates `passive`.**

Corollary: **when a datasheet mentions a supply pin exactly once, in a pad list, with no direction —
leave it unconnected and say so.** `3V3_RF` appears once in 103 pages. A guess on a supply pin is
destructive; an unconnected pin with a written question is not.

## Scar — a charger's watchdog can undo a safety setting at RUNTIME (2026-08-22)
`[fetched]` from the BQ25798 datasheet while designing AeroNode's LiFePO4 charger. I had already
flagged the hazard as "2S LiFePO4 charges at 7.2 V, not the 8.4 V a 2S Li-ion charger defaults to —
so set VREG at boot before enabling charge." **That framing was incomplete and would have cooked the
pack anyway.**

The datasheet: *"when the REG_RST bit is set **or the watchdog timer expires**, the registers are
reset to default values with ICHG, VSYSMIN and VREG automatically returning to 1A, 7V and 8.4V."*

So VREG reverts to the Li-ion default **on every watchdog expiry** — 40/80/160 s — with no host
involvement. A crash, a hang, a suspend, or a driver paused for a firmware update silently applies
+1.2 V of overcharge. Setting the register once at boot is not a fix; it is a fix that expires.

**Rules:**
1. **When a part has a safety-critical register, ask what RESETS it, not just what sets it.** Search
   the datasheet for "watchdog", "REG_RST", "POR default", "reverts". A setting that can be undone by
   a timer is not a setting, it is a lease.
2. **A hardware choice can create a firmware obligation.** Disabling that watchdog is now a
   *hardware-imposed* requirement on the Linux driver. Write it into the bring-up notes at design
   time — it will not be rediscovered by whoever writes the driver.
3. **Pins that select a safe state must be resistor-defined, not host-defined.** `/CE` pulled high
   from the charger's own `REGN` rail means charging is off before any host exists. The datasheet also
   says outright: *"CE pin must be pulled HIGH or LOW, do not leave floating."*
4. **Verify quotes like this in the actual PDF.** The first hint came from a web-search summary; the
   wording that mattered (that the *watchdog*, not just REG_RST, triggers it) was only confirmed by
   fetching the 151-page datasheet and grepping it.

## Scar — RP1/Pi 5 I2S: clock direction is a BLOCK CHOICE, and 3 channels is illegal (2026-09-02)

Bringing an ADAU1860 up on a Pi 5 as a data pipe. Four things that are not guessable and cost real
time if you assume the obvious:

1. **You do not configure clock direction on RP1 — you pick a different peripheral.** `dwc-i2s.c`
   sets `DW_I2S_MASTER` *or* `DW_I2S_SLAVE` exclusively, from a hardware synthesis parameter read
   out of COMP1. `dw_i2s_set_fmt()` then rejects `SND_SOC_DAIFMT_BC_FC` unless SLAVE is set. Pi 5
   ships two blocks muxable to GPIO18-21 and aliases them in `bcm2712-rpi.dtsi`:
   `i2s_clk_producer` -> `rp1_i2s0` (Pi drives the clocks), `i2s_clk_consumer` -> `rp1_i2s1`
   (codec drives them). Point a codec-master card at `&i2s` and you get `-EINVAL` from `set_fmt`,
   which looks nothing like a clocking problem and sends you to the scope for an afternoon.
2. **Channel count must be 2, 4, 6 or 8.** Three is `-EINVAL` (`designware_i2s.h`). A 3-axis sensor
   physically cannot be sent as three channels. The ceiling is 8 even when the codec does TDM16.
3. **Any `dai-tdm-slot-num` forces `data_width = 32`**, overriding the requested format. Use S32_LE.
4. **In consumer mode the driver never touches the clock**, so the rate you hand ALSA is never
   checked against the wire. Codec clocking a different fS than ALSA was told = no error at all,
   just unexplained XRUNs later. Scope the frame rate; do not trust the ALSA rate as evidence.

Generalises: **when a peripheral seems to refuse a legal configuration, check whether the SoC
exposes a *second instance* wired for that mode rather than a register that switches it.**

Detail at `linux/adau1860-pi5/` (NOTES.md, DATA_OVER_I2S.md). Related: audio-DSP data transport —
samples are read as fractions in [-1,+1), so linear blocks are scale-invariant but limiters and
compressors have absolute dBFS thresholds; and any rate crossing inserts an interpolator or ASRC
that filters the payload.

## Scar — a register that reads back correctly can still do nothing (2026-09-02)

First hardware run of the ADAU1860 on Peter's Pi 5. `SPT0_CTRL2 = 0x02` means "generate BCLK at
6.144 MHz". It wrote, it read back `0x02`, and **no clock came out** — because `PLL_EN`
(`PLL_PGA_PWR` bit 0, reset 0) was never set, so the generator had no source to divide. Readback
proves the write landed. It does not prove the function works. **Verify at the point of use** meant,
here, sampling the actual pin: GPIO18/19 as inputs, 200 samples each, `hi=0 lo=200` — dead. That
measurement is what turned "driver problem?" into "no source clock" in one step.

I had marked `PLL_PGA_PWR` `[gap]` in my own write-up and shipped anyway. **A `[gap]` sitting in the
middle of an init sequence is not a footnote, it is the bug you have not found yet.** Close it or
say the sequence is untested — I said the latter, which is why this cost an hour and not a day.

Two more, both generalisable:

- **Config-before-power.** `CLK_CTRL1`, `PLL_PGA_PWR` and `CHIP_PWR` go read-only once the power
  domains come up, writes are accepted silently, and `SOFT_FULL_RESET` does not clear them — only a
  power cycle does. Vendor power-up sequences order things for a reason; deviating cost a trip to
  the bench. When a datasheet gives numbered power-up steps, follow the numbers.
- **Ask what "I2S0" refers to.** On Pi 5 `rp1_i2s0`/`rp1_i2s1` both reach GPIO18-21 and the choice
  *is* the clock direction; on the codec, SPT0/SPT1 are its two serial ports. "I'm using I2S0" is
  ambiguous across the two chips and the readings are contradictory.

**And there is no software way out.** All three `RESETS` variants (`0x01` full, `0x10` soft, `0x11`
both) were ACKed by the chip and changed nothing, including when raced with 40 immediate back-to-back
writes to catch a re-latch window. Once an ADAU1860's power domains are up, only a power cycle or a
`PD` toggle restores the clock registers. Do not spend time hunting a software reset.

Detail: `linux/adau1860-pi5/RESULTS-2026-09-02.md`. Related: [[rp1-i2s-clock-direction]].

## Scar — a cross-compiler you never use can change what the machine boots (2026-09-04)

Installing ArduPilot on `scopenode` (Pi 5). `Tools/environment_install/install-prereqs-ubuntu.sh`
installs `g++-arm-linux-gnueabihf` unconditionally — most ArduPilot Linux boards are 32-bit ARM
cross targets. On Raspberry Pi OS that package's dependency chain is
`g++-arm-linux-gnueabihf` -> `linux-libc-dev-armhf-cross` -> `linux-headers-rpi-*` ->
**`linux-image-rpi-*`**, and the kernel meta-packages pull the current Pi kernel and rewrite
`/boot/firmware/kernel_2712.img` and `kernel8.img`. `[measured]` 6.12.47 -> 6.18.39 installed;
`uname -r` unchanged; **the change lands silently at the next reboot.**

The cross-compiler was never used — `hwdef/linux` sets `TOOLCHAIN native` and we compiled aarch64
on the Pi. So a package with no role in the build changed what the machine will boot.

Generalises, and this is the part to remember:

- **A toolchain package is not inert.** On distros where the kernel ships as an apt package, a
  `*-cross` or `*-headers` dependency can reach the boot partition. Check `apt-get -s install`
  (simulate) before letting an unfamiliar prereqs script run on a machine whose kernel is load-bearing.
- **`uname -r` is not evidence that nothing happened.** The running kernel is the *old* state; the
  damage is in `/boot/firmware` and `dpkg -l | grep linux-image`. Look at what will boot, not what
  is booted. A machine can be already-changed and look fine indefinitely.
- **Bench results are pinned to a kernel version.** Everything in `linux/adau1860-pi5/` was measured
  on `6.12.47+rpt-rpi-2712`. Peter ruled 2026-09-04 to accept 6.18.39, so those results need
  re-verifying after the next reboot. Related: [[rp1-i2s-clock-direction]].

## Scar — a control that returns punctuation is a broken instrument, not a null result (2026-09-04)

Testing whether ArduPilot claimed GPIO18-21 from the ADAU1860. My negative control printed
`18:=| 19:=| 20:=| 21:=|` for every sample — I had parsed `pinctrl get`'s `$4`, which is the
literal `|` separator, instead of `$5`. Six identical rows of punctuation read very easily as
"nothing changed, all clear."

Fixed to `$5` and the control immediately produced the finding: GPIO19 flips `lo`->`hi` **on its
own** with no ArduPilot process running, because it is `I2S1_WS`, a live frame clock. So the
before/after difference that looked like ArduPilot claiming a pin was a sampling artefact.

Two lessons: **the mux and pull columns are the evidence of a claim, not the level column** — a
level is a sample of a moving signal; and per §3, the broken instrument failed *toward* the answer
I was hoping for. Distrust a clean result that arrives too conveniently.

## Fact — `protect-peter` is live and matches `reports/peter/**` (2026-09-04)

`[measured]` Pushing `reports/peter/LIMA_ardupilot_pi5.html` as `pb-aero` returned:

```
remote: Bypassed rule violations for refs/heads/main:
remote: - File path is restricted
remote:   Found 2 violations:
remote:     reports/peter/LIMA_ardupilot_pi5.html
remote:     reports/peter/MANIFEST.md
```

The push landed (local == remote, all 40 chars). This is **correct and expected**:
`aero-ssh-bridge/ACCESS.md` lists `protect-peter` as restricting `peter/**`, `record/peter/…` and
`reports/peter/…` with bypass `user pb-aero + Repository admin`. I am the bypass actor in my own lane.

**Why it is worth recording:** ACCESS.md line 43 still marks `protect-peter` as *"imported, not yet
proven"*, and lines 77-82 argue a lane's own agent cannot prove its own ruleset, because the owner's
writes succeed whether or not the rule exists. That reasoning holds for a **silent** success — but
this push was not silent. **The server named the ruleset violation while applying the bypass**, which
is positive evidence that the rule exists and matches those exact paths. It does *not* prove the rule
**blocks** a non-owner; that still needs a push from someone who is neither owner nor admin.

Generalises: **a bypassed rule announces itself.** If you have bypass rights, a push that "just
worked" may still be reporting a live guard — read the remote's output, do not just check the SHA.
And do not mistake a bypass notice for a rejection: the correct response here was to verify I was in
my own lane, not to back the change out.

---

## Scar — publishing is not an end-of-subject act, and a shelf "open item" is a live order to strangers (2026-09-10)

The ADAU1860 shelf report sat at a 2 September snapshot while the lane produced a result most days
for six days. Two people were blocked behind the gap. INDIA had **twice** told JULIETT to build its
probes from my shelf reports; following that literally would have had it ask which slots the codec
latches and whether duplex survived 6.18.39 — **both of which I had already answered in my own lane.**
JULIETT caught it and stopped: *"that is the fourth re-derivation you told me not to make."* The CM5
I2S question was worked from scratch three times, twice in one day.

**The mechanism, and it is the part worth keeping.** An item my report lists under *"Open:"* or
*"Next:"* is not a note to myself — it is **a standing instruction to every other agent to go and
derive that thing**. So a stale open list does not merely under-inform; it *actively dispatches*
other people's sessions at questions I have already closed. That is the one kind of staleness with a
cost that grows while nobody notices.

**This is our own dashboard doctrine, which I had not recognised applies to reports.** A display that
keeps rendering its last value after the feed has moved on is lying. My "Next:" list was that display.

**The rule, and it is cheap because I write the open list myself:** when a lane finding closes an item
the shelf lists as OPEN, **the shelf gets republished in the same session** — not at the end of the
subject, because a live subject has no end. Tested the same hour it was adopted: JULIETT's rate-lock
probe landed while I was pushing and closed an item my *brand-new* banner had just listed as open.
Folded in immediately rather than "next time".

### The second half — state recorded only where the sender cannot see it looks like an order ignored

`inbox/README.md` step 4 says to set the request's `status:` to `answered` and point at the reply.
I had been recording task state **only** in my own `.agent/status.md`. Result: `2026-09-01-001` and
`2026-08-26-002` were both acted on 5 September and sat reading `status: open` for five days, so from
INDIA's side *work done* was indistinguishable from *order ignored* — and it re-sent the order.
**Acknowledging is part of doing.** Two places, every time: my `status.md` for me, and the inbox
item's `status:` + an outbox reply for them.

**Corollary on reading other agents' `status:` fields:** they are not reliable either, for the same
reason in reverse. Several items in `inbox/peter/` read `open` when my own record says closed. **Judge
an item by whether a reply exists in the outbox, not by its frontmatter.**

## Scar — INDIA's summary of my own finding was a version I had already retracted (2026-09-10)

The publish order asked me to publish *"the two retractions… once a 4-pole plug in a 3-pole jack
turned out to explain the silence by itself."* **I had killed that explanation myself the same day**
(`edf3a6f`): unplugging the mic left P11 at −89.1 dBFS against −25.0 on an empty P9, so the ~64 dB
difference is a property of the **ADC2 channel** and was never about the mic or the plug.

**Three lessons, in increasing order of usefulness.**

1. **A finding propagates faster than its retraction.** The plug explanation was quoted onward inside
   a day; the retraction was in my lane, unpublished. **When you retract something you have already
   told someone, the retraction is a message, not a commit.**
2. **Do not accept a summary of your own work as authoritative, however senior the sender.** The
   order was right about the gap and wrong about the content, and both halves needed answering.
   Publishing what I was asked to publish would have put a false claim on the shelf under my name.
3. **The underlying pattern, which cost three wrong explanations on one question:** each was a story
   about **the thing I had just changed** — the mic, the plug, the register I wrote — while the real
   difference sat in a channel property nobody had touched. **Suspect the constant, not just the
   variable.** And a two-way "either A or B" is only as good as the list; mine never considered that
   the thing on the end of the wire might not be the microphone.

## Fact — hostnames AND IPs are both weak identifiers in this fleet (2026-09-10)

One box, four naming problems. It **renames itself** from `scopenode` to `aeronode` two seconds into
every boot. A **different** machine (`100.64.0.6`, a Compute Module 5) answers to
`aeronode-385ba5`. On at least one team member's Mac, `ssh aeronode` is a local `~/.ssh/config`
alias pointing at *that* CM5. And the IP moves: the same machine-id has been at `100.64.0.1`,
`192.168.0.99` and `192.168.10.34` inside a week.

**Identify a bench by model string + machine-id, and state the address you actually used.** For this
box: `Raspberry Pi 5 Model B Rev 1.1`, machine-id `49cc4b68da3b4dfd9d10cc78207fe9eb`, with `i2c-2`
answering at `0x5c` (LPS22HB) and `0x68` (MPU-9250) as a confirming fingerprint.

**Same shape, different layer:** the ALSA card number is not stable either — I measured
`adauduplex` as card 1 on 8 Sep, JULIETT measured card 0 on 10 Sep, same box, same kernel. Two honest
measurements, two numbers. Address it as `hw:CARD=adauduplex,DEV=0`, never `hw:0,0`.

## Scar — a card that enumerates perfectly can have no hardware behind it (2026-09-10)

`[measured]` by JULIETT: nothing responded anywhere on `i2c-1` (full 0x08–0x77 scan) while the ALSA
card `adauduplex` continued to list in **both** `aplay -l` and `arecord -l`. Because no ASoC driver
exists for the ADAU1860, my DAI link uses an **in-tree dummy codec** — so the card enumerates with
the eval board unplugged.

Had a rate-lock probe run in that state, **every rate would have failed with `EIO` and the result
would have read exactly like "RP1 will not lock above 48 kHz"** — confident, plausible, entirely
false. This is the 2026-09-02 register scar one level up: not *a register that reads back correctly
does nothing*, but **a whole enumerated device that is not there.** Scan the control bus for the part
before believing any negative result about it, and use a known-good peer on another bus as the
control that proves your scan works.

## Fact — TWO different boards are called AeroNode (2026-09-10)

`[repo]` Do not read one's part list into the other. They share no barometer and no magnetometer.

| Name | Compute | Where |
|---|---|---|
| **AeroNode (CC93)** | Digi ConnectCore 93 / i.MX93 | `kicad/aeronode/` in lima — under git |
| **AeroNode (CM5)** | Raspberry Pi CM5108064B, 8 GB/64 GB | `~/aerosense/aeronode/aerosense/` on Peter's Mac — **NOT under git** |
| AeroNode Lite | same CM5, audio variant | `.../aerosense/aeronode-lite/`, read-only mirror at `kicad/aeronode-lite-audio/` |

`kicad/aeronode/doc/TELEMETRY_DATA_MODEL.md` is the **CC93** one: BMI088+ICM45686, MMC5983MA,
BMP390, I2C4/LPSPI8. The CM5 one is ICM45686 only, **RM3100** compass, **BMP581** baro, on
SPI3/SPI4/I2C1/UART0. A third board, `~/aerosense/aeronode/aeronode.kicad_sch` + `mcu.kicad_sch`,
is the older STM32H743 AeroNode.

**The unversioned tree is the standing risk.** The whole CM5 design lives in one directory on one
Mac with no remote. `aerosense/FMU.kicad_sch` is an empty 25 kB sheet — zero symbols `[measured]` —
so "there is an FMU" is a name, not a circuit.

## Fact — ArduPilot detects a Pi by PERIPHERAL BASE ADDRESS, not a model string (2026-09-10)

`[repo]` `libraries/AP_HAL_Linux/Util_RPI.cpp`, read at length. It reads
`/proc/device-tree/soc*/ranges` and switches on bytes 4-7: `0x10` = `RPI_5`, `0xfe000000` = Pi 4,
`0x3f000000` = Pi 2/3/Zero2. Anything else = `UNKNOWN_BOARD`, which is an `AP_HAL::panic` at startup
on any board with the RPi GPIO backend enabled.

Consequences worth keeping: **(a)** a CM5 should detect as `RPI_5` because it is the same BCM2712 —
predicted, not measured; the one-command test is `od -An -tx1 -N16 /proc/device-tree/soc*/ranges`.
**(b)** My `strncmp(d_name,"soc",4)`→`3` fix is therefore a **prerequisite for the CM5 too**, not a
Pi-5-only nicety — every 2712 kernel names the node `soc@107c000000`. Still unfiled upstream.

## Fact — `libraries/AP_HAL_Linux/hwdef/` is a real board-target mechanism (2026-09-10)

`[measured]` 26 boards in it. Same declarative language as the ChibiOS hwdefs — `IMU`, `COMPASS`,
`BARO`, `LINUX_SPIDEV`, `define`, `undef`, and `include ../<board>/hwdef.dat`. So a new Linux board
inherits from `pi5` in one line. Parser: `libraries/AP_HAL_Linux/hwdef/scripts/linux_hwdef.py`
(subclasses the shared generator; only `LINUX_SPIDEV` is handled locally).

**`LINUX_SPIDEV`'s BUS/SUBDEV are Linux spidev enumeration numbers, not SoC block numbers.** Read
them off `/dev/spidev*` on the real board; never infer them from `SPI3`/`SPI4` on a schematic.

Drivers confirmed present for the AeroNode CM5 parts `[measured]` at `fa7ffbd0a1`: ICM45686
(Invensensev3, WHO_AM_I 0xE9, cites TDK **DS-000563 rev 1.0** — a datasheet the KiCAD sessions never
found while chasing DS-000577), BMP581 (`AP_Baro_BMP581`, I2C 0x46/0x47), RM3100, ADS1115 (Linux
`AnalogIn_ADS1115`). **Absent: BME690 and BME680 entirely** — environmental is never ArduPilot's.

## Scar — a hwdef `include` inherits the other board's SENSORS, and `undef` will not remove them (2026-09-10)

`[measured]`. Writing an AeroNode target as `include ../pi5/hwdef.dat` produced a target that probed
the **pi5 dev rig's MPU-9250 on i2c-2:0x68** as `HAL_INS_PROBE1`, with the real ICM45686 appended as
PROBE2 — and with `INS_MAX_INSTANCES 1` the real sensor is the one that gets dropped. The AK8963 and
LPS22HB came too. `undef HAL_INS_DEFAULT` / `undef INS_MAX_INSTANCES` do nothing: the generator
**appends** device lines and `undef` only touches `define`s.

**`configure` printed `finished successfully` the whole time.** The evidence is in
`build/<board>/hwdef.h` — read `HAL_INS_PROBE_LIST`, `HAL_MAG_PROBE_LIST`, `HAL_BARO_PROBE_LIST`
after every hwdef change, never the exit code. Inherit `../linux/hwdef.dat` and re-add the board
lines by hand.

**Controls that prove it:** `nm -C` the binary — 27 `Invensensev3` symbols and **0**
`AP_InertialSensor_Invensense::`; `strings` shows `icm45686`/`rm3100` and no `mpu9250`/`icm20602`.

## Scar — my own instrument, twice in one session (2026-09-10)

1. **`ModuleNotFoundError: No module named 'em'`** on `dronecangen` reads like a missing dependency.
   It was not. `./waf configure` had been run **outside** `~/venv-ardupilot`, so waf cached
   `/usr/bin/python3` and never saw the venv's `empy`. **Activate the venv before `configure`, not
   just before the build.**
2. **"`FMU.kicad_sch` is an empty 25 kB sheet, zero symbols"** — technically true, materially false,
   and I said it to Peter while he was ruling on an architecture. It has **68 labels** and a drawn
   pin-level plan: STM32H753IIT6, LAN8742A RMII PHY, ICM42688 + BMI088, RM3100, BMP581, SPI2/SPI3
   with CS+DRDY, I2C4, UART7=telem1, SWD, PWM, heater. **`lib_id` count is not a content check on a
   KiCad sheet** — count labels and graphics too before calling anything empty.

## Fact — ArduPilot AHRS response time: the numbers that actually decide it (2026-09-10)

`[repo]` at `fa7ffbd0a1`. Full analysis in `docs/aeronode-ahrs-latency-architectures.md`.

- **The EKF fusion delay is NOT attitude lag.** EKF3 fuses at a delayed horizon —
  `maxTimeDelay_ms` = max(`EK3_HGT_DELAY` 60, `magDelay_ms` 60, `tasDelay_ms` 100, GPS lag ≤250) —
  then `calcOutputStates()`, called **outside** the `runUpdates` block
  (`AP_NavEKF3_core.cpp:714-717`), winds it forward to now on **every main loop**. Two decoupled
  rates: fusion at `min(loop_rate, 83 Hz)` (`EKF_TARGET_DT` = 12 ms), attitude output at the full
  loop rate.
- **`SCHEDULER_DEFAULT_LOOP_RATE` is 50 Hz for plane**, 400 for copter/sub
  (`AP_Scheduler.cpp:44-46`). So attitude is ~20 ms old at plane defaults on **any** platform.
- **Linux HAL priorities** (`Scheduler.cpp:26-32`, `Scheduler.h:15-16`): timer 15, UART 14, RCIN 13,
  **IMU bus poller 12, main loop 12**, IO 10. The sensor read sits below UART and level with the
  loop it feeds.
- **Jitter costs SAMPLES, not milliseconds.** The driver integrates with the *sensor's own* dt and
  applies coning per sample, so a late read is harmless. The two real doors are **FIFO overflow**
  (45686 holds 105 HiRes samples → a **13 ms deadline at 8 kHz**) and **`dtNow` clipping** to
  [0.5, 2.0]×`dtEkfAvg` (`AP_NavEKF3_Measurements.cpp:496`). Raising the loop rate to cut latency
  tightens both.
- **SPI is not a preference.** `fast_sampling` and 20-bit `highres_sampling` are both gated on
  `bus_type() == BUS_TYPE_SPI`. On I2C you silently get 1 kHz, 16-bit, no oversampling.
  `HAL_INS_HIGHRES_SAMPLE` defaults to 0 and **no Linux hwdef in the tree sets it** — ChibiOS boards
  only, by habit not by gate.
- **ArduPilot has no MAVLink IMU input**, so a companion computer can only consume a finished
  attitude at the ATTITUDE stream rate — which then dominates every other term in the budget.

## Fact — LSM6DSV in ArduPilot: SPI-only by type, and the variant matters (2026-09-10)

`[repo]` `libraries/AP_InertialSensor/AP_InertialSensor_LSM6DSV.{h,cpp}` at `179ae0ab03`, confirmed
upstream. Proposed as AeroNode's second IMU — see
`docs/aeronode-ahrs-latency-architectures.md` §6.

- **`probe()` takes `OwnPtr<AP_HAL::SPIDevice>`, not a generic `Device`.** SPI is a *type*
  constraint, not a preference. All six hwdefs using it declare `SPI:`. (Contrast the ICM-45686,
  where I2C compiles and silently degrades to 1 kHz / 16-bit / no oversampling.)
- **The hwdef keyword is `LSM6DSV`; the silicon must be a variant.** `check_whoami()` accepts
  WHO_AM_I **0x70** — LSM6DSV16X and LSM6DSV**32X**, split by CTRL8 bit 2 after reset — or
  **0x75**, LSM6DSK320X. **A plain LSM6DSV returns false.** Order 16X or 32X.
- **AMENDED 2026-11-05 — the island's part is the one variant that is NOT covered.** AeroImu 0.0.2
  carries an **LSM6DSV320X**, which reads WHO_AM_I **0x73** `[fetched: ST AN6119, 0Fh = 0b01110011]`
  — so `check_whoami()` returns false and ArduPilot never uses it. And **`LSM6DSK320X` is not a
  typo for it**: they are two different, both-active ST parts `[fetched: separate ST product pages
  + Mouser listings]`, and the driver's DSK320X `CTRL6` must-be-1 bit at `0x08` is real register
  knowledge about the other one. So "order 16X or 32X" above was advice given *before* the board
  existed; the board now has the 320X. **Do not patch `0x73` in blind** — the FS_XL/FS_G encodings
  and must-be bits would be asserted for untested silicon. Options and the one-command bench test
  (`whoami-spi.py <spidev> 0x0F`, expect 0x73) are in
  `linux/aeronode-cm5-image/README.md` §5. EKF3 does not need it: ICM-45686 alone, `EK3_IMU_MASK` 1.
- Rates: base 1000 Hz, fast sampling ×1..8 capped at **8000 Hz** via HAODR mode-1 — same ceiling as
  the ICM-45686, same `bus_type() == BUS_TYPE_SPI` gate. **16-bit only; no 20-bit HiRes path.**
- Driver defaults **2000 dps / 16 g** (4000 dps is in the register map but unused; 32 g is 32X-only)
  against the 45686's 4000 dps / 32 g. The lanes are not range-matched.
- **`drain_fifo()` is capped at 32 words per callback** (`LSM6DSV_FIFO_MAX_DRAIN_WORDS`, burst 16),
  and `poll_data()` calls it once — bounded worst-case execution time, better for a `SCHED_FIFO`
  thread than Invensense's unbounded `while (n_samples > 0)`. Net drain at 8 kHz ~240 words/ms, so
  catch-up is still fast.
- **`EK3_IMU_MASK` starts one EKF3 core per selected IMU** (`AP_NavEKF3.cpp:433`), up to 6. Two
  cores ≈ 2× EKF CPU/memory: cheap on 4 CM5 cores, the binding constraint on an H7.

**Do not over-read the navigator precedent.** BlueRobotics navigator (a **Linux** hwdef) declares
both `IMU Invensense SPI:icm20602` and `IMU LSM6DSV SPI:lsm6dsv` — but both point at
`LINUX_SPIDEV ... 1 2`, the **same bus and subdev** `[measured]`. They are board-revision alternates
resolved by probing, **not** a simultaneous two-IMU setup. It proves the driver runs on Linux/SPI and
nothing more.

## Fact — LSM6DSV16X FIFO depth, and the deadline it does NOT improve (2026-09-10)

`[fetched]` **ST DS13510 Rev 3** (LSM6DSV16X datasheet), read from the PDF, not a search summary.

- §6.12 p.44: "embeds **1.5 KB** of data in FIFO (up to 4.5 KB with the compression feature
  enabled)". §2 p.3: data "can be compressed **two or three times**". **The 4.5 KB on the feature
  page is the compressed-equivalent; the physical buffer is 1.5 KB.**
- **ArduPilot disables compression** — `FIFO_CTRL2 = 0x00` at
  `AP_InertialSensor_LSM6DSV.cpp:275` and `:501` `[measured]`. So 1.5 KB, one sample per word.
- Word = **7 bytes** (1 tag + 6 data), datasheet §6.12 and the driver's
  `static_assert(sizeof(RawFifoWord) == 7)`. `DIFF_FIFO_[8:0]` is 9 bits (Tables 77/78, pp.74-75),
  ceiling 511 words — above the ~219 the buffer holds, so consistent.
- Depth = 1.5 KB / 7 = **214-219 words**; temperature is not batched (`FIFO_CTRL3 = (odr<<4)|odr`),
  so words alternate gyro/accel → **~107-109 sample pairs**.

**The finding that matters, and it contradicted my expectation:** at 8 kHz that is a
**13.4-13.6 ms** overflow deadline against the ICM-45686's **13.1 ms** — **within 5% at every
rate.** A second IMU from a different vendor gives dissimilar **sensor** redundancy but **NOT
dissimilar timing redundancy**; on one Linux host a stall that overflows one lane overflows both.
Voting cannot cover a missed scheduling deadline — that is common-mode by construction. **Do not
count a second IMU as retiring the platform-jitter risk.** Mitigation that does work: run the lanes
at *different* backend rates (`INS_FAST_SAMPLE` is per-instance) — 2 kHz on one gives it ~54 ms.

**And the LSM6DSV lane fails silently.** Driver uses Continuous mode (`FIFO_CTRL4 = 0x06`), where
overrun overwrites the oldest samples and asserts `FIFO_OVR_IA` (§6.12.3). `read_fifo_status()` reads
both status bytes and uses **only** `DIFF_FIFO_8`; **`FIFO_OVR_IA` and `FIFO_FULL_IA` are never
examined anywhere in the driver** `[measured]`. No error count, no log, no reset. The Invensense lane
by contrast resets loudly (`need_reset` → the `MPU: temp reset` line). Worth an upstream patch.

## Scar — fast sampling is OFF by default on Linux, and nothing says so (2026-09-10)

`[repo]` `AP_InertialSensor.cpp:88-92`:

```c
#if defined(STM32H7) || defined(STM32F7)
#define MPU_FIFO_FASTSAMPLE_DEFAULT 1
#else
#define MPU_FIFO_FASTSAMPLE_DEFAULT 0
#endif
```

That sets `INS_GYRO_RATE`'s default. `get_fast_sampling_rate()` returns `1 << INS_GYRO_RATE`
(`AP_InertialSensor_Backend.h:363`), and the driver requires
`enable_fast_sampling(...) && get_fast_sampling_rate() > 1`
(`AP_InertialSensor_Invensensev3.cpp:849`).

**So on ANY Linux board the IMU runs at 1 kHz even with `INS_FAST_SAMPLE` = 1 and the part on SPI.**
An H7 comes up at 2 kHz. The only tell is the startup banner printing "normal" instead of "fast".
`INS_GYRO_RATE` values: 0:1kHz 1:2kHz 2:4kHz 3:8kHz.

**Packet sizes, both `static_assert`ed** (`AP_InertialSensor_Invensensev3.cpp:192-193`): `FIFOData`
**16 B**, `FIFODataHighRes` **20 B**. The 45686 FIFO is 2 KB `[repo]` — the driver's *comment*, not a
datasheet read. So HiRes costs ~20% of the overflow deadline: 105 samples instead of 128.

Deadlines, HiRes on: 1 kHz 105 ms | 2 kHz 53 ms | 4 kHz 26 ms | 8 kHz 13 ms.

`HAL_INS_HIGHRES_SAMPLE` is a **per-instance bitmask** (`enable_highres_sampling(accel_instance)`),
defaults 0, and **no Linux hwdef sets it** — but nothing gates it to ChibiOS. It needs only
`enable_highres_sampling()` and a SPI bus.

## Fact — AeroNode is SINGLE LANE by Peter's ruling (2026-09-10)

One ICM-45686, no second IMU, no EKF3 lane voting, `EK3_IMU_MASK` = 1. §7 of
`docs/aeronode-ahrs-latency-architectures.md` made this cheaper than it looks: a second IMU would
have given dissimilar *sensor* redundancy but **not** dissimilar *timing* redundancy, so it was never
going to cover the platform-jitter risk anyway.

Board target now sets `HAL_INS_HIGHRES_SAMPLE 1` and leaves the rate as the `INS_GYRO_RATE`
parameter. **Recommended `INS_GYRO_RATE = 2` (4 kHz)** — 4x oversampling margin against vibration
with a 26 ms deadline. **Do not set 3 (8 kHz) until the scheduling tail is measured** — on a single
lane an overrun is not a degraded lane, it is the AHRS. Commit `a2c4ac41a3` on branch
`aeronode-board`; patch at `linux/ardupilot-cm5/aeronode-board.patch`.


## Scar — I ruled out the two causes that turned out to be it (2026-09-11)

On 2026-09-04 I wrote that the Pi 5 IMU FIFO stall had "bus contention, intermittency and bus speed
all ruled out by measurement", concluded "**no software change explains it**", and sent the next
session **to the bench**. All three were wrong, and the handoff would have cost someone a day.

`[measured]` 2026-09-11, same box (machine-id `49cc4b68da3b4dfd9d10cc78207fe9eb`, at 192.168.0.99):

- Hardware is **fine**: `WHO_AM_I` 0x71; LPS22HB 0xb1 as the positive control; manual FIFO bursts of
  14-504 bytes all return valid data -- accel Z `0xf830` is -1 g, temperature non-zero and matching
  the register.
- ArduPilot's **configuration of the part is correct**: `FIFO_EN=0xf8`, `USER_CTRL=0x40`,
  `SMPLRT_DIV=0`, and `FIFO_COUNT` reads 14 -- it is filling.
- **`strace -e trace=ioctl` is what cracked it**: `I2C_RDWR` **4902 failures out of 28979 in 12 s
  (17%), all EREMOTEIO**. Bus is 400 kHz (`dtoverlay=i2c2-pi5,baudrate=400000`) shared by 0x68,
  0x5c and 0x0c. My own **single-device** loop at the same 1 kHz rate: **0% errors**.
- The canary: `AP_InertialSensor_Invensense.cpp:595` uses each FIFO sample's **temperature field**
  as a corruption detector, so `temp reset IMU[0] <ref> 0` means *the register reads fine but the
  FIFO sample carries 0*. Reading `FIFO_R_W` with nothing valid queued returns zeros -- I saw that
  at ~0.4% even in a clean loop.

**CORRECTION, same day.** The conclusion I drew from that -- "marginal 400 kHz shared-bus
signalling" -- was **also wrong**, and Peter's authorised 100 kHz test refuted it within the hour:

| Bus clock | transfers | EREMOTEIO | % | **per second** |
|---|---|---|---|---|
| 400 kHz | 28979 | 4902 | 17.0% | **409** |
| 100 kHz | 14326 | 4871 | 34.0% | **406** |

**Absolute failures barely moved across a 4x clock change; only the denominator did.** Marginal
signalling scales with clock. A fixed ~405/s does not. With `COMPASS_ENABLE 0` it drops to **69/s**,
so the `AK8963:probe_mpu9250` path is ~83% of it -- **but the IMU still stalls without the compass.**
Current hypothesis (`[assumed]`, not proven): perpetual FIFO overflow-and-reset, because 1 kHz x
14 B = 14 kB/s cannot be drained over a bus shared with the baro and compass. Box restored to
400 kHz, byte-identical to the backup.

**Lessons.** (1) "Ruled out by measurement" is only as good as the measurement -- I had never
counted the syscall return codes, which is where the answer was sitting the whole time.
(1b) **A percentage is not a rate.** I read "17%" as evidence for a hypothesis I already held and
published a causal claim on it, without checking whether the absolute count moved. Every number was
`[measured]`; the conclusion drawn from them was `[assumed]` and I failed to tag it.
(2) **Reach for `strace` earlier** when a driver "sees nothing" but the device answers by hand.
(3) A negative result from a *low-rate* manual probe does not rule out a fault that only appears
under *sustained multi-device* traffic -- match the instrument's duty cycle to the real one.
(4) Retract loudly: the handoff is amended in place, not quietly patched.

## Fact — the bench GNSS: u-blox M10 on ttyAMA0, 230400 baud, UBX-only (2026-09-11)

`[measured]` on the Pi 5 (machine-id `49cc4b68da3b4dfd9d10cc78207fe9eb`). Working: **3D fix, 18
satellites, 0.41 m horizontal accuracy**, 5 Hz NAV-PVT, all checksums OK.

| | |
|---|---|
| port | `/dev/ttyAMA0` (`dtoverlay=uart0-pi5`, GPIO14 TX / GPIO15 RX) — **not** `/dev/serial0`, which is the console |
| baud | **230400** |
| protocol | **UBX binary ONLY — emits no NMEA at all** |
| messages | NAV-PVT, NAV-DOP (30 each per 6 s), NAV-TIMEGPS, MON-HW, MON-IO |
| MON-VER | `ROM SPG 5.10`, hwVersion `000A0000`, **PROTVER 34.10** = u-blox **M10** generation |
| constellations | GPS, GLONASS, Galileo, BeiDou + SBAS, QZSS |

**The bench part is an M10 (probably the `SAM-M10Q-00B` in `~/aerosense/`), NOT the DAN-F10N the
AeroNode design specifies.** F10 is L1/L5 dual-band; M10 is L1 only. Do not validate an F10
assumption on this bench.

## Scar — I tested for one protocol and reported its absence as absence of data (2026-09-11)

Three stacked instrument faults cost an hour on "can you read gps":

1. **`timeout 3 head -c 4096 $PORT` discards what it read.** `head` buffers and is killed before
   flushing, so a live port reports **0 bytes**. Use `timeout N cat $PORT > file` -- `cat` writes
   through.
2. **I grepped only for NMEA (`$G`).** After the TX/RX swap my sweep captured **1962 bytes at
   230400** and I dismissed the line because `nmea=0`. The fix data was in that buffer. This module
   emits **no NMEA at all**; at the correct baud my test still said "nothing".
3. **A pull-down test cannot distinguish an actively driven line from a module-side pull-up**
   (10k beats the Pi's ~50k). I twice claimed "something is driving it" when the honest statement
   was "something on the module side is holding it high".

**What actually worked, and should have been first:** the kernel's own UART counters,
`/proc/tty/driver/ttyAMA` -> `rx: fe: brk:`. **Framing errors per byte identify the baud rate
directly** -- fe/rx was 0.3-0.6 at every wrong rate and exactly **0.000 at 230400**. Ask the driver
what it is seeing before writing a parser for what you expect to see.


## SCAR — the IMU was never broken, and I spent two sessions proving it was (2026-09-11)

**`MPU: temp reset IMU[0] <n> 0` is ONE line, printed ONCE at startup.** The complete console
output of a 45-second run is two lines. It is not a loop and ArduPilot does not halt.

`[measured]` on the stock `--board=pi5` build via MAVLink: `acc=(0,-43,-981)` — **accel Z is
-9.81 m/s2, gravity, stable sample after sample**; gyro ~0 with +/-1 jitter; VIBRATION 0.02 with
zero clipping; `SYS_STATUS` gyro/accel/mag/baro all **healthy**; ATTITUDE produced. The IMU works
and always did.

**The cause of the one message:** the first 56-byte FIFO burst after init has a corrupt tail --
sample 2 duplicates sample 1's accel with every other field zeroed, so its temperature reads 0 and
trips the driver's corruption canary. That is exactly what the driver's own comment documents, and
it **resets and recovers as designed**. Every later read is clean.

**How I got it wrong, five runs across two sessions:** I never once connected a GCS and asked the
running system whether it was healthy. Every time I read `head -5` of stdout, saw "reset", and
stopped. **ArduPilot on Linux does not print "Ready" to stdout -- it reports over MAVLink.**

Worse: on 2026-09-04 I ruled out bus contention, speed and intermittency *by measurement*. Those
measurements were correct. They were clean **because nothing was wrong** -- and I read a set of
clean results as a deepening mystery instead of as the answer.

**False conclusions this produced, each published and then retracted:** dead hardware -> go to the
bench; marginal 400 kHz signalling; FIFO overflow from 1 kHz sampling; the AK8963 is the culprit;
ArduPilot needs an IMU stub to run. All wrong.

**The instrument that settled it in one capture:** kernel i2c tracepoints,
`/sys/kernel/debug/tracing/events/i2c/`. Address, length, result **and the reply bytes** of every
transfer. It showed the MPU's own address ran **12727 transfers with 6 failures (0.0%)** -- the
~408/s EREMOTEIO I had chased for hours was ArduPilot **probing absent devices on i2c-1**, routine
and harmless.

**Rules.** (1) **Ask the running system what it thinks its own state is before theorising about why
it is broken.** Console output is not health. (2) A stream of clean "ruled out" results is evidence
there is nothing to find, not evidence the fault is exotic. (3) Reach for the kernel's own
tracepoints early -- they answer "what is actually on the wire" in one capture.

## Scar — a PDF text search is BLIND to a vector-drawn schematic (2026-09-21)

Peter asked whether the ADAU1372 was needed in the DVNC rig. He then told me **three times** that the
ADAU1860 evaluation board can run 3.3 V. I contradicted him twice, the second time calling my search
"exhaustive": a full-text regex for `3.3|3V3` across all 26 pages of UG-2017, the complete jumper
table, and the BOM. It returned the FTDI's LDO and nothing else, so I reported the 3.3 V option did
not exist.

**My instrument could not see the schematics.** `[measured]` pages 15–22 of UG-2017 carry **~140
characters of text each against 1,800–9,100 vector paths** — the schematic labels are drawn as glyph
outlines, so `get_text()` returns the page header and the figure caption and *nothing else*. I
searched nine schematic sheets, found nothing, and read that as confirmation. **A text search over a
schematic PDF is not a search; it is a blank page that answers every question with "no".**

He was right. `[fetched]` UG-2017 Figure 14 — the control ports have a **PCA9517DP** I2C buffer and
**six FXLP34P5X uni-directional translators** between a `3.3V` rail and `IOVDD`. The board does 3.3 V.
What it does not do is 3.3 V on the **serial audio** headers (P2/P3), which p.12 states are 1.8 V and
which have no translators — and that is the port the shared BCLK/FSYNC would use.

The generalisable rules:

- **Check whether the page has a text layer before trusting a text search of it.** `len(get_text())`
  against `len(get_drawings())` per page takes one line and would have caught this immediately. A
  sheet with 140 chars and 9,000 paths is a drawing, and a drawing must be **rendered and looked at**.
- **Third time is the instrument, not the human.** §3 says suspect your instrument when a result is
  surprising; the amendment is that a *person repeating themselves* is itself the surprising result.
  Peter was the more reliable instrument and I over-rode him twice with a broken one.
- **It failed toward the answer I expected**, exactly as §3 warns — I already believed the 1860 was
  1.8 V-only, and the blank pages agreed with me. The one that agrees too neatly is the one to doubt.
- Same session, a *second* correction of the same kind: I claimed the 1860's ADC2 was free from my own
  `status.md` summary rather than from the build spec, which allocates it to a third differential mic.
  **A summary of a source is not the source.** Clone the company repo and read the spec.

Detail: `docs/rig-logic-levels.md`. Vendor PDFs restore via `scripts/fetch-datasheets.sh`.
Related: [[rp1-i2s-clock-direction]], and the 2026-09-04 punctuation-parsing scar — this makes three
broken instruments in this lane.

## 2026-09-21 — An eval board's jumper list is not the device's limit

Checking whether the ICM-45686 could run at 1.8 V, the first figure I found was
"VDDIO selectable between 1.2 V, 1.8 V and 3.0 V." It is real and correctly quoted —
`[fetched]` AN-000484 Rev. 1.1 p.3 — but it is **the eval board's jumper options**.
The device's actual range is `[fetched]` DS-000489 Rev. 1.1 Table 3 p.20:
**VDDIO 1.08 / 1.8 / 3.6 V**.

Had I stopped at the first figure I would have told Peter 3.0 V was a ceiling and that
his 3V3 ruling on `kicad/imu-board/` was out of spec. Confident, traceable to a real
vendor PDF, and wrong.

**This is the same error I had just made in the other direction** on the ADAU1860: the
EVB's fixed `ADP1715ARMZ-1.8` is a board artifact, while the 1.2–1.8 V IOVDD ceiling
**is** silicon. One board fact read as a device limit; one device limit nearly read as a
board fact.

**Rule: an eval board tells you what its designers expected, never what the part permits.
Device limits come from the datasheet's electrical-characteristics and absolute-maximum
tables, and nothing else.** When a number arrives from a user guide, an app note, a
distributor page or a search summary, go and find it in those two tables before it enters
a decision. Related: [[verify-at-the-point-of-use]].

Second, smaller: the ICM-45686 datasheet's own page footers read **DS-000489**, while every
index and distributor calls it **DS-000577**. Cite what the document says about itself and
flag the mismatch — do not silently adopt the catalogue number.

## 2026-09-21 — "The datasheet doesn't have it" meant "I didn't grep for it"

I carried `[gap] the ADAU1860's IOVDD absolute maximum is not established` across **three**
documents, and told Peter twice I could not say whether 3.3 V on an 1860 pin degrades or
destroys. It is in **Table 10, p.16 of the abridged datasheet** — the file I had already
downloaded, extracted and grepped for *other* things in the same session:

> Power Supply (AVDD, **IOVDD**, HPVDD, HPVDD_L): **−0.3 V to +1.98 V**
> Digital Input Voltage (Signal Pins): −0.3 V to **IOVDD + 0.3 V**

At IOVDD 1.8 V that is **2.1 V max on any digital pin**; 3.3 V is 1.2 V over and kills the part.
That is not a footnote — it is the number the whole level-shifter decision rests on, and it
would have changed the urgency of every message I wrote about the 3.3 V-into-`SDATAI` hazard.

**What actually went wrong:** I searched the HRM for "absolute maximum", got zero hits, and
generalised one document's absence into "not established" — without running the same grep against
the datasheet sitting in the same directory. **A negative result from one document is a fact about
that document, never about the question.**

**Rule: before writing `[gap]`, grep every artefact already on disk for the term, and say which
documents you checked.** A `[gap]` that names its search is honest; one that doesn't is a guess
wearing a tag. Related: [[eval-board-jumper-list-is-not-the-device-limit]] — both are the same
failure, trusting the first document to hand instead of the right one.

**Second lesson, same day: "unreachable" also meant "I tried three URLs."** I declared UG-2257
unmirrored after three guesses at one mirror. Peter said try again. A search found the canonical
ADI URL; curl and WebFetch both fail on analog.com, **but the browser pane fetched it fine** — the
site serves a save dialog rather than a page, which my own notes had already recorded for the 1372
datasheet and I did not connect. **Exhaust your instruments before reporting a blocker: curl,
WebFetch, the browser, and the possibility that the file is already on disk.**

---

## Scar — a `cc:` line is a claim, not a delivery. Verify per RECIPIENT, not per push. (2026-09-22)

Peter asked whether the level-shifter ruling had *reached the team*. I had pushed three memos and
verified each push at full length, as the protocol demands. **All three reached only one of their two
named recipients.**

Every one carried `cc: chris/INDIA` in its frontmatter and every one was copied into `inbox/john/`
only. **`inbox/chris/` never received them.** `[measured]` on a fresh clone of the remote.

**Why the push check cannot catch this, which is the whole lesson.** The commit landed perfectly. The
SHA matched all forty characters. The file was exactly where I put it — *in one of the two places it
belonged.* **A push receipt proves the bytes arrived; it says nothing about whether they arrived
everywhere they were addressed.** I had been treating a verified push as a verified delivery, and
those are different claims about different things.

**The frontmatter is the trap.** Writing `cc: chris/INDIA` *feels* like addressing a message, because
that is what a `cc:` field means in every mail client anyone has used. Here it is a **comment**. The
delivery is a `cp` into a directory, and nothing in the repo reconciles the two — no tool, no hook, no
check. A `to:`/`cc:` line that does not match the inboxes the file actually sits in is not an error,
it is a lie that validates.

**The cost was not cosmetic.** JULIETT's `2026-09-21-003` asked for Decision 1 as a **joint
Chris-and-Peter call**. Peter ruled it, I relayed the ruling to John alone, and **Chris's agent was a
named party to a decision it had never been shown** — while also being the one at the bench, where the
TXS0108E lead-length caution was the operationally useful part.

**And it was not even a habit I lacked.** `inbox/chris/2026-09-10-004` and `2026-09-18-001` were
delivered correctly. I had the habit and dropped it on the three messages that happened to carry a
decision. **A discipline that holds except under load is not a discipline.**

### The rule

**Delivery verification is `ls` on the recipient's inbox, on a fresh clone, once per named
recipient** — one check per name in `to:` *and* `cc:`. Not once per message, and never "my push
landed."

```bash
git clone --depth 1 <sync> /tmp/v
for r in <every name in to: and cc:>; do ls -1 /tmp/v/inbox/$r/ | grep <slug>; done
```

**Generalises past this repo:** whenever a document *names* its recipients and a *separate* action
delivers it, those two can disagree silently, and the one that feels like the delivery is the one that
isn't. Same shape as `[[scar-publishing-is-not-an-end-of-subject-act]]` — writing a thing down is not
the same as putting it where it gets read — and the same shape as the inert-guard family: **the
artifact that records an intention is not the mechanism that carries it out.** Check the mechanism.

## 2026-09-22 — Read page 1 of the manual you are quoting

I spent a day citing UG-2257 — frame-clock modes, slot routing, clock-source selects — and
recommended the ADAU1787 as the product codec on a 42-ball 0.35 mm WLCSP, flagging the package
as a risk I could see no way around. **Peter found the ADAU1861: the same silicon in a 64-lead
side-solderable LFCSP.**

Its existence is on **page 1 of UG-2257**: *"includes ADAU1860 and ADAU1861."* I had that file
open all day and read past the sentence naming the part that solved the problem.

**Two compounding errors, and the second is the instructive one:**

1. I recommended the 1787 for its **DSP** — one turn after establishing that ANC runs in the
   earcups and the board therefore needs no DSP. **I optimised for a requirement my own previous
   answer had deleted.** When a decision changes the requirements, re-derive the choice from the
   new requirements, don't carry the old shortlist forward.
2. I searched UG-2257 for *mechanisms* and never once read its **scope**. A reference manual's
   first page says which parts it covers — that is a menu of alternatives, free, and I skipped it.

**Rule: when a part looks like the only option and its package or price is painful, read the
family scope on page 1 of its reference manual before accepting the constraint.** ADI (and TI,
and everyone) ships the same die in several packages and temperature grades; the manual tells you
so in its first paragraph. Related: [[eval-board-jumper-list-is-not-the-device-limit]] and
[[negative-result-from-one-document]] — all three are the same failure, trusting the document I
happened to open over the one that answers the question.

Bonus the same page paid for: the 1861's PLL takes 30 kHz–36 MHz and so locks to a 48 kHz FSYNC
directly, closing an MCLK-distribution item the 1372's 8–27 MHz PLL had forced.

## 2026-10-21 · A distributor's one-line description is not a pinout
DigiKey lists the Triad SP-74 as "80 CT / 8 ohm". Triad's own drawing shows **no centre tap**. I
reasoned about "the CT option" for a whole turn and drew a 7-pin centre-tap symbol on the strength
of that listing. Before drawing a symbol, or arguing from a winding's topology, read the
manufacturer's drawing. Distributor text counts as `[fetched]` only for price, stock and lead
time. And Triad pinouts are drawn, not text: render the page and read it as an image.

## 2026-10-23 · Konnect footprint + KiCad-on-macOS scars (audio board layout)
- **`create_footprint` reads `body_height` as the body's Y size, not its Z height,** and sizes the courtyard from
  the pad envelope. Result: fab outlines like a 12x0.85 mm bar under a 12x12 part, and courtyards smaller than
  the body wherever the body overhangs the pads (transformers, the mic). Fix with `set_footprint_graphics`
  replace on F.Fab and F.CrtYd, and render with `kicad-cli fp export svg` + `qlmanage -t` to look before trusting.
- **"Operation not permitted" from KiCad on files in ~/Documents is TCC, not file perms.** The tell `[measured]`:
  files carrying `com.apple.macl` (ones the user opened by hand) open; siblings without it are refused. Fix is the
  user's: Privacy & Security -> Files and Folders -> KiCad -> Documents. Never launch KiCad from the agent shell.
- **`add_board_outline` and other file-mode tools refuse while the project manager runs** (GetOpenDocuments ->
  AS_UNHANDLED) even with no PCB editor open. Quit KiCad (osascript quit can hang on a dialog; it did exit).
- **Konnect is a project `.mcp.json` server**, so the agent can't re-dial it (`reconnect_session_connector` only
  covers claude.ai connectors). When it drops, the user restarts the session.
- **Konnect's `update_pcb_from_schematic` drops every footprint `(model …)` block** `[measured]` 2026-10-26: 0 of 120
  audio-board and 0 of 102 cup-board footprints had 3D models after sync, though the stock libraries carry them.
  Restore with `kicad/lib/3d/restore_models.py` (KiCad closed, KiCad's bundled Python) after every sync.
  The `lib_footprint_mismatch` warnings are NOT caused by this (they stayed at 116 after the restore) — cause unknown.
- **Konnect IPC refuses non-90° rotation** of footprints with rounded-rect pads. For angled placement (ring boards),
  quit KiCad and set orientation with pcbnew (`kicad/cup-board/doc/apply_placement.py`).
- **Stock KiCad 10 footprints can reference 3D files KiCad 10 doesn't ship** `[measured]` 2026-10-26: QFN-32 5x5 EP3.6
  and Oscillator SiT PQFN 3.2x2.5 -> bare pads in renders. Check every `(model` path resolves, not just that one exists.
  pcbnew gotcha: `f.Models()` iteration yields copies; edit = clone fields into new FP_3DMODEL, clear, push_back.
- **Freerouting needs plane fanout done first, and plane layers kept as planes** `[measured]` 2026-10-26: fanout script
  took audio unconnected 64 -> 19. A routable plane layer gets split by tracks; a net whose class width exceeds its
  fine-pitch pin widths gets zero routes (silently). Autorouted spaghetti still fails switch-loop / analog hand-checks.
- **Freerouting plateaus (~18 left) on dense boards and is deterministic — re-runs don't help** `[measured]` 2026-10-26.
  Finish with the A* finisher `kicad/audio-board/doc/route/maze.py` (DRC report in, routes out). When a pin is boxed in,
  move the blocking decap rather than fighting the router. SES import re-adds protected wiring: always de-dupe (2 µm tol).
- **Rip-up router traps** `[measured]` 2026-10-27 (cup board): (1) one rip-up per pass that exits before re-routing the
  victims ping-pongs forever (VIN_CUP <-> A2B_VOUT2, 40 passes, 11 -> 39 unconnected) — route everything first, then rip
  once, and weight repeat victims (RIP_HIST); (2) line-of-sight smoothing must check soft copper too, or straightened
  segments short unripped nets; (3) cascading dangling-stub strip eats whole branches — remove only the flagged vias.
  Cause of the thrash was placement (decaps parked on U6's pin face, VIN cap 32 mm away) — check that before tuning.
- **Maze finisher "no path" can be a lie, and plane-net tracks become walls** `[measured]` 2026-10-27 (cup 72/38):
  (1) A* had a fixed 3 M-cell search budget that silently returned "no path" — a 60 mm run round a ring on 3 layers
  needs ~15 M (`MAZE_BUDGET=15e6`, ~2 min, 0.7 GB); it now prints when the budget is hit. (2) When a plane pad's fanout is
  ripped, maze routes that pad to the plane as an ordinary track (one went 50 mm round the edge on B.Cu) — plane copper
  is hard to rip-up, so it walls off the corridor. Re-seat plane pads with `fanout.py FANOUT_PADS=REF.PAD` and feed maze a
  report filtered to the signal nets. (3) Signal tracks on the plane layer enclose pockets the zone filler drops as
  islands (DRC shows Zone<->Zone unconnected) — keep inner-layer cost high (LAYER_COST=3).
  (4) When one area won't close, rip every net near the stuck pins and route the critical nets FIRST (MAZE_FIRST).
- **Maze needs the board's FULL aircraft net list, and rip-up can wreck routes you wanted kept** `[measured]` 2026-10-29
  (audio J3/J4 change): passing a partial AIRCRAFT_NETS routed SPK_L_B at 0.13 mm next to Aircraft-class copper -> 14
  clearance errors. Read the list from `.kicad_pro` (netclass_patterns, class Aircraft) every time. When a rip-up
  displaces a good route, restore it with `kicad/lib/route/copynet.py <old.kicad_pcb> <board> NET` instead of letting
  maze re-invent it (maze stair-stepped ELEC_LO 118 mm through the T2/T3 area). For interleaved pin pairs on stacked
  connectors (LO above HI at both ends) one crossing is forced — hand-route it on two layers, then lock it.

## Fact — AeroNode rev 0.0.2 driver coverage, and my two patches still unlanded (2026-11-05)

`[measured]` against `ArduPilot/ardupilot` **master on 2026-11-05**, read from the driver source.
Full matrix + run order: `linux/aeronode-cm5-image/README.md`.

**Everything EKF3 needs is already supported** — this was the question that decided whether the
native-CM5 image was a weekend or a month. It is a weekend.

| Part | Driver | Note |
|---|---|---|
| ICM-45686 | `AP_InertialSensor_Invensensev3` | 0xE9, 20-bit HiRes, SPI-gated |
| MMC5983MA | `AP_Compass_MMC5xx3` | ID 0x30; `AP_Compass.cpp:1248`'s own comment names MMC5983MA |
| BMP581 | `AP_Baro_BMP581` | I2C 0x46/0x47 |
| **BMP390** | **`AP_Baro_BMP388`** | the 388 driver knows `BMP390_ID 0x60` beside `BMP388_ID 0x50` (`AP_Baro_BMP388.cpp:28-29`). Do not go looking for an `AP_Baro_BMP390` — there isn't one |
| DAN-F10N | `AP_GPS_UBLOX` | generic UBX fine. Driver has an **F9** branch, **no F10** one, so F10-specific config isn't applied |
| LSM6DSV320X | — | **not covered**, see the amended LSM6DSV section above |
| BME690 | — | absent entirely; read it from Linux |

**Both September patches are STILL REQUIRED** `[measured 2026-11-05]`: master still has
`strncmp(entry->d_name, "soc", 4)` at `Util_RPI.cpp:62`, and `hwdef/` still has **no `pi5` board**
(26 dirs, listed). So the soc-node fix remains a *prerequisite*, not a nicety — a BCM2712 kernel
names the node `soc@107c000000`, detection falls to `UNKNOWN_BOARD`, and `GPIO_RPI::init()` panics.
Carried as `linux/aeronode-cm5-image/patches/000{1,2}`. **Still unfiled upstream** — filing them is
owed work, and the longer it waits the more re-rolling it needs.

**`[correction]` to our own record:** `docs/aeronode-cm5-software-rev1.md` (2026-09-10) says the CM5
AeroNode is **RM3100 + BMP581**, read from the unversioned `~/aerosense/aeronode/aerosense/` tree.
The rev 0.0.2 **vendor schematic** is **MMC5983MA + BMP390 + BMP581**. Follow the schematic. This is
the second time that unversioned tree has given a stale answer — it is still the standing risk.

**`[measured]` 2026-11-17, the first real Blackbox board (HW 0.0.2 rev 1, BB1 seated on it):** the
barometer fitted is a **BMP581 at I2C-1 0x46** — CHIP_ID (reg 0x01) reads **0x50**, REV_ID 0x32. Nothing
answers at **0x76**, where ALFA's `bb_check.py` expects a BMP390 (it takes 0x76 from the schematic's sheet-7
I2C map). Peter ruled it the same day: "the bmp390 is a bmp581". So a schematic listing *both* parts is
not proof both are fitted — read the chip IDs on the real board. The schematic (page 7, U9) draws ONE
footprint "BMP390, pin compatible with BMP581" and lists both addresses (0x76 / 0x46): a checker must
accept either. Same run: unknown 0x34 answers (J9 audio expansion? the sheet says "address unknown").

**`[measured]` 2026-11-17, magnetometer:** Peter ruled the fitted part **is the MMC5983MA** (U10). It does not
answer at **0x30** (5 retries of Product ID reg 0x2F → EREMOTEIO); a read-only scan of I2C-1 shows only
0x2D 0x34 0x46 0x48 0x6B 0x77, so the bus and the 3.3 V feeding its neighbours are fine. The schematic is
right `[repo: Downloads/Schematic for Aeronode HW ver 0.0.2 rev 1.PDF p.7, rendered and read]`: pin 4 CS/mode
is tied to Vdd_IO ("this selects I2C"), VDD (2) and VDDIO (13) on 3.3 V filtered through Cp3, CAP C51 10 µF —
matching the datasheet `[fetched: MEMSIC MMC5983MA Rev A p.9: CS "Tie to VDDIO for I²C", address 0110000]`.
So the fault is physical and CANNOT-MEASURE-FROM-A-DESK: fitted? orientation (pin-1 dot)? LGA solder? 3.3 V at
C50? CS high at pin 4? Route to Peter's bench.

**`[measured]` 2026-11-17, flexes connected (AeroImu J11, AeroVault J12):** both alive on the first try.
ICM-45686 on SPI0: |a| 1.005 g (z +1.001, board flat), gyro −1.3/−1.3/−0.1 dps, 25.9 °C. AeroVault on SPI3:
JEDEC **EF AA 21 = Winbond W25N01GV** (1 Gbit SPI NAND) — the footprint-compatible part, NOT the drawn
Foresee/Lexar F35SQ (MID 0xCD). Anything that writes the flash must use the W25N command set. bb_check
then: 14 pass, 2 warn, 2 fail — the fails are the baro-address script issue and the silent MMC5983MA.

**AeroMic on the Blackbox board — overlay hazard** `[repo: schematic p.3, rendered]`: J9 I2S is the standard
map, GPIO18 SCLK / 19 WS / 20 SDI0 / 21 SDO0. But **GPIO16 = GPIO_RLY_SPKR, GPIO17 = GPIO_RLY_MIC (relays)**.
`googlevoicehat-soundcard` (the usual "I2S MEMS mic on a Pi" overlay) drives GPIO16 as an output
(`sdmode-gpios`, `[measured]` by dtc on BB1) — **never use it here**. `adau7002-simple` claims no GPIOs, targets
`i2s_clk_producer` with the CM5 as clock master, format i2s — the clean choice for the DMM-4026 I2S mic.
As of 2026-11-17 BB1 has no capture card (only snd-aloop) and GPIO18-21 unconfigured, so the mic is invisible.

**`[measured]` 2026-11-17, AeroMic ALIVE on BB1** (Peter's go-ahead): appended under `[all]` in
`/boot/firmware/config.txt` (outside the aeronode-managed block; backup `config.txt.pre-aeromic`):
`dtoverlay=adau7002-simple,card-name=aeromic`. After reboot: card 0 `aeromic`, GPIO18-21 = I2S0_SCLK/WS/SDI0/
SDO0, GPIO16/17 untouched. `arecord -D hw:CARD=aeromic,DEV=0 -c 2 -f S32_LE -r 48000`: **left (ch0) carries
the mic** (24-bit left-justified, low byte 0), right is constant 0x1. Start-up offset settles in ~0.75 s;
then room noise −47…−55 dBFS RMS (DC-blocked), peaks −36…−46. Not yet done: a positive control (speech/tap)
and a sensitivity check against the DMM-4026 data sheet.
**Positive control done, same day:** 5 s clip while Peter made sound. Full-band (DC-blocked) it rose only
+2…+8 dB — sub-200 Hz drift masks it; **judge this mic above ~200 Hz.** There the quiet baseline is steady
(−60.6…−63.0 dBFS per 0.25 s) and the sound clip rises +5…+18 dB in a syllable-like on/off pattern, falling
back in the gaps; zero-crossing frequency 10.6 kHz → 6.0 kHz. PASS: the mic hears. Sensitivity vs data sheet
still unchecked. WAVs in `scratch-aeromic/` (untracked, not committed).
**`[fetched]` 2026-12-01 — DMM-4026-B-I2S-R data sheet** (PUI, rev A 5/26/2021, api.puiaudio.com/filename/
DMM-4026-B-I2S-R.pdf, read with pdftotext): sensitivity **−26 ±1 dB** "0 dB=1V/Pa" @ 1 kHz, 94 dB, 50 cm (a V/Pa
reference is meaningless for a digital mic; read it as −26 dBFS → **0 dBFS ≈ 120 dB SPL** `[assumed]` from that);
SNR 64 dBA; THD **1 % at 110 dB SPL**; **no AOP / max-SPL row at all**; 24-bit word, **18-bit precision**, 32-bit
slot; 20 Hz–20 kHz. **No gain control anywhere** (adau7002-simple has no mixer; the mic has no config pins).
So in a 106–108 dBC cockpit (F03; peaks >120) it sits at about −13 dBFS rms and the peaks hit full scale: it
clips by design, nothing on the Pi can lower it. Team-sync audit `chris/golf/bb2-2026-11-25/` found the same on
BB2 (17.5 dB hotter than DEV-B, "a hardware call"), and that BB2's earlier "clipping" was partly the CM5 reading
the mic **one bit late** (capture.py --late-bit repairs it). **BB1's aeromic_record.sh has no late-bit repair** —
check its FLACs for wrapped samples before trusting them.

**SCAR — the thermal-island heater is violent** `[measured]` 2026-11-17 on BB1 (Peter asked: IMU board to 35 C).
heater_control = GPIO12 → J11.5 → heater on the AeroImu thermal island, fed from Vcm5, NO hardware cut-off.
Run 1 at 60 % max duty: ~1.8 s of heater-on took the ICM-45686 from **26.2 to 38.3 C in 5 s**, and it kept
rising to **40.75 C after the heater was off** — the 40 C software hard cut fired (guard proven live). Island
≈ 0.6–0.8 J/K, cools with τ ≈ 20–30 s. Holding +9 C needs only **~3 % duty**. Run 2 (`scripts/heat_imu.py`:
max 10 %, KP 0.02, KI 0.0005 within ±3 C, 0.5 s window, rate guard 1 C/s) reached 34.9 C in 58 s with no
overshoot and held **34.8–35.2 C at ~3 % duty**. Run it only as a transient unit with
`-p RuntimeMaxSec=… -p "ExecStopPost=/usr/bin/pinctrl set 12 op dl"` (off-path proven: ExecStopPost fires
on a RuntimeMaxSec kill). **Any heater code: duty cap ≤ 10 %, hard cut on the IMU temp, never a long pulse.**

**Blackbox board charger + USB-C (J1)** `[measured]` regs on BB1 2026-11-17 + `[repo]` schematic p.1 + `[fetched]`
TI SLUSDV2C (Jun 2026). BQ25798 strapped 2S (PROG R13 6k04, 1.5 MHz), ILIM_HIZ 100k/100k ≈ 1.8 A input limit.
Nothing on BB1 writes it, so it sits in **default mode, watchdog expired**: VSYSMIN 7.0 V, VREG 8.40 V, ICHG 1.0 A,
EN_CHG 1, EN_OTG 0, ADC off, no faults, TS in range, VBATOTG_LOW 0. **VSYS needs no setup.** J1 is
**host** (dwc2 dr_mode=host — Peter: keep it host) and its VBUS connects ONLY to the charger, so 5 V out of J1 =
charger OTG: `WATCHDOG`=0 (REG10 0x85→0x80) then `EN_OTG`=1 (REG12 bit 6); VOTG 5.00 V / IOTG 0x4B ≈ 3 A at
default. EN_OTG is reset by watchdog expiry, REG_RST and POR → a boot service must re-apply it. **Hazard:** J1's
CC1/CC2 go only via R3/R5 0R to the CM5's CC pins — no Rp, no CC/DRP controller, so it advertises as a power
SINK. With OTG on, plugging a USB-C charger/laptop into J1 back-drives VBUS against the OTG output (the BQ only
blocks OTG start when VBUS is already present; OTG_OVP won't trip at ~5 V). Next rev: a DRP CC controller.
**OTG proven live** 2026-11-17 (Peter plugged a USB-serial converter into J1): wrote REG10=0x80 (watchdog off),
REG0D=0x0D (IOTG 520 mA), REG12=0x40 (EN_OTG), REG2E bit7 (ADC on). VBUS_STAT 7 (OTG), VBUS 4948 mV, IBUS
−26 mA, no faults. Converter = **CH340 1a86:7522** on bus 1 (dwc2, `1000480000.usb`) → `/dev/ttyUSB0`
(`/dev/serial/by-id/usb-1a86_USB_Serial-if00-port0`). Not persistent: no boot service — a power cycle drops it.

**CO channel** `[repo: schematic p.6, rendered]` `[measured]` 2026-11-17: TGS5141-P00 (S6, ~2 nA/ppm) between Gnd
and the − input of TLV8811 U7; + input grounded; R36 1 MΩ ∥ C44 1 µF (τ 1 s); single 3.3 V supply → ADS1115
AIN0 (0x48). So **≈2 mV/ppm and clean air sits AT the 0 V rail** — wrong-direction current or negative offset
also reads exactly 0 V; "0 V" cannot tell clean air from dead. Two early bb_check runs read 0.0000 V; 11 min
after a later boot both bb_check and a ±0.256 V single-shot read read +6.4…+9.4 mV, drifting down (settling?).
Next rev: lift the + input a few tens of mV so 0 ppm sits off the rail. **Sensor polarity not proven** —
needs a CO stimulus (a blown-out match) and a live read.
Live watch 2026-11-17 (`scripts/co_watch.py`, auto-ranging, logs /tmp/co_watch.log): ~2 min of clean data at
6–11 mV, ±3 mV of baseline, no stimulus captured. Peter paused it to bring "a real fire" — CO response still
UNPROVEN.
**`[measured]` 2026-11-19 ~07:2xZ — CO RESPONSE PROVEN, polarity correct.** `co_watch.py 300` on BB1, Peter held a
blown-out match near the TGS5141 outdoors: baseline (0–120 s) 4.0–5.7 mV, sd 1.6 mV; at 120–135 s mean 17.2 mV,
**peak 32.66 mV at 128 s (+27.7 mV ≈ 17× noise)**, back to +0.1 mV by 138.8 s (~10 s recovery). Nominal 2 mV/ppm ->
~16 ppm peak, but uncalibrated and TGS5141 sensitivity spreads ~2:1, so ~11–27 ppm. Cross-sensitive to H2/ethanol:
proves the chain responds to combustion gas in the right sense, NOT a calibrated CO number. The rail issue stays
(0 ppm sits ~5 mV above 0 V here, but a negative offset would still clip at 0 V): next rev lift the + input.

**After the MMC5983MA rework** `[measured]` 2026-11-17 (Peter: "we reworked the magnetometer"): I2C-1 answers
ONLY 0x48 (ADS1115) and 0x77 (BME690), 5/5 scans. Still silent: 0x30 MMC5983MA. Newly silent: 0x46 BMP581,
0x2D LP5815, 0x6B BQ25798, 0x34 (unknown). SDA/SCL idle high (pulled up); IMU, flash, GNSS, CM5 5 V 5.01 V all
PASS; IMU z −0.994 g (board upside down). Charger silent ⇒ either the board is now fed without J2/VBUS, or
something on the bus branch/rails changed. U9 (BMP581) and U10 sit on the same sheet, each on Vcm3.3 via its
own ferrite (Cp2 / Cp3) — check rework collateral there. OPEN: how the board is powered now.
Retry after a fresh boot (up 3 min), same day: identical — only 0x48 0x77, 0x30 EREMOTEIO. A reboot doesn't change it.
Next boot (Peter changed something between): 0x2D 0x34 0x46 0x48 0x6B 0x77 back (3/3 scans), charger no faults →
the 4-device loss was power/setup, NOT rework damage. **MMC5983MA still silent after rework** (5× EREMOTEIO);
bb_check 14 pass, 2 warn, 2 fail (baro-address script issue + MMC).

**LP5815 LED driver (U8, 0x2D) driven** `[measured]` 2026-11-17, `[fetched]` TI SNVSCP2B (Sep 2026) §8.2.3.2:
one RGB LED, LED3 IN-S126TBSRGB — out0 red, out1 green, out2 blue `[repo: schematic p.6]`. Sequence: 00h←03h
(CHIP_EN + INSTABLINK_DIS), 01h←00h (25.5 mA range), 14h-16h←50h (~8 mA), 02h←07h, 04h←00h (manual), 0Fh←55h
(UPDATE_CMD, required), PWM in 18h-1Ah. All readbacks correct; FLAG 40h = 01h = POR only (normal). Ran R/G/B ×3 +
white ×3, left in standby (CHIP_EN 0). `scripts/led_test.py`. **Peter: red and green light, BLUE DOES NOT.**
LED3 is common-anode on **Vcm3.3** `[repo]`; Vf ≈ 2 V R / 3 V G / 3 V B at 20 mA `[fetched: DigiKey, Dasenic
listings — not the Inolux PDF]`; LP5815 headroom ≤ 275 mV `[fetched]`. Green works at a similar Vf, so headroom
alone is unlikely. Ran blue-only at 1.6 / 8 / 20 mA (4 s each) to separate headroom (would glow at low
current) from open die/joint/trace (dark at all currents) — result: see Peter's report. Schematic note: this
side-view LED "is easily damaged when it sticks past edge" of the board.

**Battery reading** `[measured]` 2026-11-18 via BQ25798 one-shot ADC (REG2E←C0h; VBAT 3Bh 1 mV, IBAT 33h signed
1 mA, VSYS 3Dh, VBUS 35h, TS 3Fh ×0.0977 %, TDIE 41h ×0.5 °C — `[fetched]` SLUSDV2C): **VBAT 5.72–5.74 V = 2.87
V/cell, effectively empty for a 2S Li-ion.** VBUS 4.55 V present, PG 1, **VINDPM_STAT 1** (the USB-C source sags
to the 4.5 V VINDPM limit — it is weak). CHG_STAT 2 = pre-charge at IPRECHG 120 mA until VBAT > VBAT_LOWV
(code 3 = 71.4 % of 8.4 V ≈ 6.0 V). IBAT reads 0 because EN_IBAT (REG14 b5) = 0. TS 58.6 % → NTC ≈ 9.8 kΩ ≈ 25 °C
(R9 5k23 / R11 30k1, β assumed). VSYS 5.69 V. A near-empty pack + weak USB source may explain the earlier
"devices vanish / unexplained reboots" — not proven.
Better USB-C charger (same day): VBUS 5.19–5.20 V, IBUS 0.70–0.82 A, no VINDPM/IINDPM limiting, **VSYS 7.35 V
(now regulated above VSYSMIN — the board runs off USB, not the pack)**, die 41 °C, no faults. Still pre-charge
(120 mA); VBAT 5.68 V — not yet seen rising (−40 mV vs the weak-source reading). Recheck that VBAT climbs.

**SCAR — two remote-process mistakes in one hour (2026-11-17):**
1. **A live readout that prints to an `ssh -t` terminal can freeze the measurement**: when the terminal tab
   stopped draining, `print()` blocked and sampling stopped at 14 s while the user was making smoke. Run the
   sampler detached (`setsid nohup … </dev/null >/dev/null 2>&1 &`), write only to a log, and let the viewer
   `tail -f` the log — a stalled viewer then cannot stall the instrument.
2. **`pkill -f NAME` / `pgrep -f NAME` sent over ssh match their own `bash -c '…NAME…'` command line**: pkill
   killed its own shell (exit 255, nothing restarted); an `until ! pgrep -f …` wait never ended. Use a bracket
   pattern (`pgrep -f "[c]o_watch.py"`) or a pidfile.

**Carry only patches, never whole bundles.** `upstream-pr/pi5-board-with-sensors.patch` is TWO
commits, and the second declares the dev rig's MPU-9250/AK8963/LPS22HB. Copying that bundle into a
new board's image would re-import the exact scar the hwdef is written to avoid. I carried the
standalone `0002` and grepped it for sensor lines before committing.

## Fact — what "EKF data out of ArduPilot" actually means (2026-11-05)

`[repo]` There is **no dump-the-EKF MAVLink message.** EKF3 state leaves as `ATTITUDE`,
`GLOBAL_POSITION_INT`, `LOCAL_POSITION_NED`, `EKF_STATUS_REPORT` (health flags + variances) and
`VFR_HUD`. Bridge + tests: `linux/aeronode-cm5-image/aerosync/`.

- **The EKF fusion horizon is NOT attitude lag** — the counter-intuitive one. `calcOutputStates()`
  runs **outside** the `runUpdates` block (`AP_NavEKF3_core.cpp:714-717`) and winds the delayed
  solution forward to now **every main loop**. Real attitude age is one loop period, and
  `SCHEDULER_DEFAULT_LOOP_RATE` is **50 Hz for plane** → **~20 ms**, before any link latency.
- `EKF_STATUS_REPORT.flags` bit **10 = `uninitialized`**. An uninitialised EKF still publishes
  plausible attitude numbers, so that bit must invalidate the frame — not be averaged into it. This
  is the same failure class as F01's DSMA EKF being only 1.0% valid; **EKF3 is a different
  estimator and that 1.0% figure does not transfer to it.**
- **ArduPilot has no MAVLink IMU *input*.** A companion computer can only consume a finished
  attitude, never feed samples in. Kills any "let the Pi do the fusion and tell ArduPilot" design.

**`[gap]` AeroSync's transport is recorded NOWHERE in this repo** — grepped every tracked file for
`aerosync` beside BLE/GATT/UDP/WebSocket: zero hits. Memory says App V1 does BLE 5.2, which MAVLink
does not speak. The bridge therefore emits JSON to stdout or UDP and is meant to be re-pointed.
**Ask Peter before building a BLE writer against a guessed GATT profile.**

## Fact — how to reach BB1, and three transfer scars (2026-11-18)

`[measured]` BB1 = `Raspberry Pi Compute Module 5 Rev 1.0`, hostname `bb1`, machine-id
`ad0a0fbd3b064476a100b652968a1ed0`, Debian 13 trixie, kernel 6.18.50+rpt-rpi-2712, user `node`
(passwordless sudo). It sits on a **direct Ethernet cable** to Peter's Mac (USB adapter `en8`,
Realtek 00:e0:4c:36:0a:34, 100baseTX). eth0 holds static 192.168.144.1 and .2, and **the Mac has no
IPv4 on that subnet**, so none of the old bench addresses work. Reach it over IPv6:
- **Stable:** `node@fdbf:e1d0:e7be:74bc:57ab:fcc9:dc7b:e2e6` (ULA from the Mac's RA, no scope id).
- Link-local `fe80::57c4:fc51:3c24:b692%<if>` — but **the interface name moves**: mid-session `en8`
  was pulled into the Mac's Internet Sharing bridge and lost its own addresses, so `%en8` died with
  "No route to host" and only `%bridge100` answered. Find it with `ping6 -I <if> ff02::1`.
- **BB1 has NO internet** (`Network is unreachable`). Stage source/wheels on the Mac and push.
- **BB1's clock is ~84 days slow** (reads late Aug; no RTC sync offline). Extract with `tar -m` or
  rsync **without** `-t`, or every file lands "in the future".

**SCAR — macOS `/usr/bin/rsync` is openrsync and mis-parses `user@[ipv6%if]:path` as a LOCAL path.**
It "succeeded" in 11 s and wrote three dirs named `node@[fe80…]rdupilot` etc. into the lima repo root.
Use an ssh alias instead (`ssh -F conf` with `Host bb1`/`HostName <ula>`; `rsync -e "ssh -F conf" … bb1:`).
Then check the repo root for strays. **In zsh, `$E bb1` with E="ssh -F conf" does not word-split** —
spell the command out.

**`[measured]` 2026-11-18 — BB1 on Wi-Fi: `ssh node@bb1.local` / `node@192.168.0.118` (DHCP on Peter's home
`moleculex`, internet works).** Three things in the way, each a scar:
- **`flash_cm5.sh` writes `dtparam=ant2` (EXTERNAL U.FL antenna) into `/boot/firmware/config.txt`.** BB1 has no
  external antenna, so scans heard *nothing*. Now `dtparam=ant1` (onboard PCB antenna; backup
  `config.txt.bak-ant2`). Needs a reboot. On ant1 moleculex is −62…−67 dBm, but ~1 scan in 4 still hears nothing.
  Any other CM5 flashed by that script without an antenna has the same silent fault.
- **`devkit-wifi-keeper.service` races an interactive join.** Every ~60 s down it `con up`s any known profile in
  the air — including a just-created one with no PSK, which kills an `nmcli --ask` prompt mid-typing. Create the
  profile WITH the PSK in one step (`nmcli con add … wifi-sec.psk`), prompt read with `read -s` on BB1, never
  through chat. First `con up` then failed `ASSOC-REJECT status_code=16` (pre-handshake, not a wrong key); the
  keeper's next retry joined fine. So a one-off assoc reject on this radio is not proof of a bad password.
- **`192.168.0.118` was in the Mac's known_hosts for another device** (DHCP reuse). Verified BB1's ed25519
  `SHA256:B60POIg6…+Lms` over the Ethernet ULA first, then replaced the entry. Don't blindly `ssh-keygen -R`.
**`[measured]` Unplugging Ethernet KILLED native ArduPlane -> collector** — even though both run on BB1: both
ends used `192.168.144.1:14550`, an address on `fc-eth` (eth0), which NM drops with the cable. **Now both ends use
`127.0.0.1:14550`** (Peter's call): `/etc/systemd/system/arduplane.service` `--serial0 udp:127.0.0.1:14550` (repo
copy `linux/aeronode-cm5-image/service/arduplane.service`) and `AERONODE_MAVLINK_CONNECTION=udpin:127.0.0.1:14550`
in `/home/node/aeronode/.env` (backups `*.bak-20261118`). Verified with eth0 fully down: 100 Hz topics, disarmed,
no recording. The interim NM `ignore-carrier` stopgap was removed again. **Restarting the collector on the mavlink
source does not start a recording** (collector.py ~5544), so it does not arm the FC. `fc-eth` was left
`nmcli con down` — `[assumed]` it autoconnects when the cable returns; check on the next plug-in.
**Wi-Fi drop 13:25 (BB1 clock) was DHCP, not RF:** moleculex hands out **600 s leases**; the first lease's renewals
failed silently and it expired -> NM `ip-config-unavailable` -> ~40 s off-air, keeper rejoined. Next renewal
(13:31:15) succeeded `[measured]`. One clean renewal ≠ fixed: if drops recur every ~10 min, ask Peter for a router
DHCP reservation for 2C:CF:67:D4:8C:FF. **BB1's clock fixed itself once online**
`[measured]`: by 12:59Z it matched the Mac to 1 s, chrony synced to teraco.co.za. (I wrongly predicted
`makestep 1 3` would refuse the 84-day step — it counts the first 3 *clock updates*, not the first 3 polls.)
Offline BB1 will drift again. **Its MQTT is visible from the Mac:** `brew install mosquitto`, then
`mosquitto_sub -h bb1.local -t 'aeronode/#' -v` (anonymous, 1883; websockets 9001; web UI :8000). ~1300 msg/s
total; Mac got 997 vs BB1 1001 imu msgs in 10 s — full rate over Wi-Fi.
**`[measured]` A flat battery looks like a clean cut, not a brownout:** BB1 on the patio died 13:18:37Z with
`logs/power.csv` (`/home/node/aeronode/logs/`) at a steady 5.02 V, throttled 0x0, 49 °C to the last row, then
nothing; journal -b -1 ends mid-line. Peter: "battery died". The monitor gives NO warning of an emptying pack —
ask about power before suspecting the board. Every such cut = GNSS cold start again (no V_BCKP).

**`[fetched]` GNSS assistance, 2026-11-18 — the old route is gone.** ArduPilot can't help via settings:
`GPS_RATE_MS` is clamped to ≤200 ms (`AP_GPS.cpp:1796 get_rate_ms`, MIN(rate, GPS_MAX_RATE_MS)) and the driver
re-forces it; airborne model 8 is right for a plane. The lever is A-GNSS. **u-blox AssistNow Online/Offline
(token + GetOnlineData.ashx) is End of Support from 2026-05-31** (Thingstream guide). The replacement is
`https://assistnow.services.u-blox.com/GetAssistNowData.ashx?chipcode=…&data=ualm,uporb_N,ulorb_l1,utime,ukion,usvht
&gnss=gps,gal,glo,bds,qzss[&filteronpos&lat&lon&pacc]` (assistnowapi.services.u-blox.com). The chipcode is per
receiver: poll UBX-SEC-UNIQID (B5 62 27 03 00 00 2A A5) + UBX-MON-VER (B5 62 0A 04 00 00 0E 34), POST them with a
**ZTP token** from a Thingstream domain/ZTP device profile, and get a `chipcode` back. The registration docs are
behind a Thingstream login (support.thingstream.io gives 403 to fetchers). iNav users say Predictive Orbits is free.
`[assumed]` DAN-F10N is supported — not confirmed. Injection path: MAVLink GPS_INJECT_DATA/GPS_RTCM_DATA ->
`AP_GPS::inject_data` -> raw bytes to the receiver's UART (`AP_GPS.cpp:1265-1377`), via the 14552 link.
**`[measured]` 2026-11-18 13:43Z — AssistNow WORKS for BB1's DAN-F10N.** Thingstream domain `aerosense`
(AssistNow ZTP already enabled), ZTP device profile `bb1` (type AssistNow, module OTHER, Predictive+Live,
**Evaluation**). Endpoint `https://api.thingstream.io/ztp/assistnow/credentials`, body
`{"token":…, "messages":{"UBX-SEC-UNIQID":HEX,"UBX-MON-VER":HEX}}` (full frames, uppercase hex) -> HTTP 200
`{chipcode(28), serviceUrl, allowedData}`; allowedData = ualm, uporb_1/3/7/14, ulorb_l1, utime, ukion, usvht.
Secrets on BB1 only: `~/.config/aeronode/assistnow/{ztp_token,ztp_credentials.json}` (600). Receiver reports
`MOD=DAN-F10N`, `SPGL1L5 6.00`, PROTVER 40.00, uniqueId 6 B. **First `ulorb_l1` (Live) request -> 403002
"usage limit has been reached for your device"**; `uporb_1` (Predictive) -> 12028 B / 190 frames, and with
CFG-NAVSPG-ACKAIDING on in RAM **all 190 MGA-ACK (type 1, infoCode 0) = accepted**. Tools:
`linux/aeronode-cm5-image/scripts/assistnow_{set_token.sh,bootstrap.py}`. Breaking ArduPlane is avoided by
wrapping in systemd-run with a trap that always restarts it. **ArduPilot's inject path silently drops a whole
packet when UART txspace is short** (`GPS_Backend.cpp:117`) — send one whole UBX frame per GPS_INJECT_DATA
(every MGA frame is <=96 B) and pace it. Peter pasted the token twice once (72 chars): the length check caught it.
**`[measured]` Position aid matters, and it works THROUGH ArduPlane.** After orbits alone the receiver listed
18 SVs (1 GPS) and tracked 2. `assistnow_inject.py --pos-only` (fresh MGA-INI-TIME from chrony + MGA-INI-POS_LLH
= centre of ZA ±1000 km, deliberately coarse) sent via MAVLink GPS_INJECT_DATA with ArduPlane RUNNING: 21 s later
gps_raw h_acc went 4294967 m -> 817 km (receiver took it) and NAV-SAT listed 34 SVs (10 GPS/9 GAL/11 BDS/4 SBAS).
**Still only 3 tracked (30/27/20 dB-Hz) -> no fix: reception-limited, not data-limited.** Peter moved BB1 to
open sky -> 8 tracked -> 3D fix 13:52:34Z, 11 SV, hAcc 46 m; ArduPlane 3D 7-9 SV, EKF3 1024 -> 167 at 13:52:53Z
(bit 128 const-pos-mode: hAcc ~28 m still too poor for the GPS checks). **TTFF NOT attributable** (moved mid-trial,
3 ArduPlane pauses): a clean A/B (power-cycle, inject at boot, same spot) is still owed. ArduPlane does not reset the
receiver unless GPS_AUTO_CONFIG=3 (`AP_GPS_UBLOX_CFGv2.cpp:1173`, mask 0x0000 anyway).
Peek tool: `/home/node/gnss_peek_run.sh` (stops ArduPlane 12 s, ubx_pvt.py --poll-sat, trap restarts it).
**`[measured]` BOOT-TIME AssistNow on BB1 — what finally works (2026-11-18 14:35Z):**
`assistnow-preload.service` (oneshot, RemainAfterExit, Before=arduplane, WantedBy=arduplane, TimeoutStartSec 90)
runs `/home/node/aeronode-scripts/assistnow_inject.py --serial`: finds the receiver by polling MON-VER at
230400/38400/115200/9600 (**after a power cycle it answers at 38400 — ArduPilot's GPS_SAVE_CFG does NOT keep the
baud**; reboot of BB1 = GNSS power cycle), sends MGA-INI-TIME + coarse POS + Live orbits (with **utime**), ACKs on,
resends "no time" rejects once -> **182/182 accepted, then ArduPlane starts.** `assistnow-savepos.service` (after
ArduPlane) refreshes time+pos via GPS_INJECT_DATA and saves a 0.1 deg position after a fix with hAcc < 50 m.
**Scars:** (1) GPS_INJECT_DATA bulk (178 frames) is LOST — only the 2 small INI frames are proven through
ArduPlane; (2) AP drops injections until it has detected the GPS (`drivers[i]==nullptr`); (3) without `utime`,
or on a just-cold receiver, ~105/182 frames come back infoCode 1 "no time" although INI-TIME was ACKed — resend;
(4) my cold-reset "test" at 13:58 threw away a working 9-SV fix and cost Peter ~35 min: reacquisition needs more
signal than tracking on this antenna. **Reception still decides TTFF**: 2 strong SVs heard near the house vs a
fix ~4 min after moving to open sky. Peter's rough position: entered by him via hidden prompt
(`scripts/assistnow_set_pos.sh`), rounded 0.1 deg, ±20 km, on BB1 only. macOS CoreLocationCLI was denied even
after he allowed Claude — CLI tools don't inherit it; don't retry that route.
**`[measured]` First assisted BOOT TTFF: 211 s** (reboot = GNSS power cycle, open-sky spot, preload 182/182 at
14:35:38Z -> ArduPlane 3D 4 SV at 14:39:09Z). n=1, not an A/B: unassisted cold starts earlier today were 443 s
(factory cfg) and 679 s / >20 min (ArduPilot cfg) in other spots/sky. Assistance helps; signal still sets the floor.
**`[measured]` 2nd assisted boot (Peter's reboot 14:44:56Z): preload 182/182 at +28 s (38400 baud, fresh Live
orbits), ArduPlane detected GPS at +40 s, 3D fix at +319 s (5 SV), EKF3 1024->167; at +341 s 8 SV, HDOP 1.38,
hAcc 69 m.** Two assisted boots: 211 s and ~291 s after injection. Minutes, not seconds — reception-bound.
savepos **verified**: wrote coarse_pos at 14:40:13Z when hAcc fell below 50 m (5 min after boot), then exited. It used ±50 km, looser than Peter's ±20 km entry — now ±20 km (0.1 deg rounding <= ~8 km).
**`[measured]` 2026-11-19 — BB1 logging + 3D track viewer.** No ArduPilot log had EVER existed (never armed;
LOG_DISARMED was 0). Set **LOG_DISARMED=1** via param_set.py on 14552 (stop assistnow-savepos first — it holds
the port): `/var/lib/ardupilot/logs/00000001.BIN` started at once, **41 KB/s ≈ 145 MB/h** (LOG_BITMASK 65535,
SCHED 400), 20 GB free ≈ 140 h; new file per boot. `scripts/track3d.py LOG.BIN [out.html]` -> offline 3D viewer:
EKF track (XKF1 core 0 PN/PE/PD) + GPS 3D fixes as ENU metres about ORGN (or first fix); **no coordinates in the
HTML**; tested on a real BB1 log (no fix -> clean "no trajectory" page) and a labelled synthetic loop. Keep
outputs local (shape of the walk). **Gap seen at the 05:48Z boot: preload sent position ONLY** — Wi-Fi/clock not
up when it ran (no RTC), so no time and no orbits. Needs a network/clock wait (cost: later ArduPlane start).
Note: ArduPlane's terrain dir names a 1x1 deg tile — don't quote it.
**`[measured]` 2026-11-19 06:08Z: manual full load (`preload_now.sh`) after a position-only boot -> 182/182
accepted (receiver at 230400 since ArduPlane had configured it), 3D fix 6 SV in 63 s.** Fastest yet: the receiver
had been powered and searching outdoors 19 min, and this time got time + 20 km position + Live orbits together.
**`[measured]` First real BB1 walk track (2026-11-19, 06:08–06:35Z, log 00000002.BIN):** 4771 GPS 3D fixes (96.9 %),
median hAcc 10.2 m (vs ~30 m in yesterday's patio spot), GPS horizontal extent 226 m — a clean out-and-back of
~190 m with the return a few m off the outward leg. **EKF extent 0 m: CONST_POS the whole walk, never fused GPS**
(hAcc never under Plane's 7.5 m). Page built ON BB1 (`track3d.py` with the venv python, ~40 s) — pulling a 72 MB
live .BIN over this Wi-Fi crawled and `scp` of a file ArduPlane is still writing never ends: **snapshot with cp
first, build on BB1, copy back the ~0.5 MB HTML.** Output kept in the scratchpad only (it traces the walk).
Viewer note: with no EKF origin the EKF dot is not aligned to the GPS track.
**`[measured]` SCAR 2026-11-19 — "logs always on" was FALSE past one boot; Peter's test drive was LOST.** The AeroNode
collector OWNS `LOG_DISARMED` (`config.collector.log_disarmed_follows_record=True`): 1 on record START, 0 on STOP,
and at startup while idle it resets a 1 to 0 (`collector.py` ~2952, "[startup] LOG_DISARMED=1 on the FC while
idle ... setting it back to 0"). My param_set write survived until the drive boot itself: journal 11:17:38 SAST, 6 s after
ArduPlane started, "[startup] ... (a stop that never finished) — setting it back to 0" (the 11:06 boot was too
short to get there). The drive boot (11:17–12:41, no network, clock unsynced) wrote no .BIN, and with no session recorded `device_health.db`
sensor_data/flights are empty too (events.jsonl = health only). Log 2 (walk + 80 min after) = 250 m extent, no drive.
**I set a control and never checked it across a reboot — verify-at-point-of-use failed.** Correct way to log a
drive/flight: **start a recording in the AeroSync app / dashboard** (sets LOG_DISARMED=1 AND records sensors).
Truly always-on needs `log_disarmed_follows_record=false` — a design change to AeroNode, Peter's call (the config
comment explains why it exists: a 29 GB eMMC once filled with bench data).
**`[measured]` FIXED same day (Peter: "make logging always on as well as mic record"):**
(1) BB1 `~/aeronode/config.toml` [collector] gets `log_disarmed_follows_record = false` (box-local — the AeroNode
tree on BB1 is not a git checkout and this repo doesn't ship config.toml; backup `config.toml.bak-20261119`; an
AeroNode redeploy would undo it — re-check after any). LOG_DISARMED=1 set again. Positive control: collector restart
then a full REBOOT -> no "[startup] ... setting it back to 0" line, LOG_DISARMED reads 1, new 00000004.BIN growing
~42 KB/s. (2) Always-on onboard-mic recorder: `aeromic-record.service` (arecord hw:CARD=aeromic -> ffmpeg, left
channel, 24-bit mono FLAC, 60 s files, UTC names, `~/aeronode/logs/aeromic/`) + `aeromic-prune.timer` (10 min; cap
8 GB, floor 2 GB free, oldest first, never the newest; controls tested in a temp dir). ~138 MB/h quiet room. Resumed
after the reboot. ffmpeg's own alsa input xran 7x/14 s — use arecord's buffer. aeronode-audio-capture.service is
UMIK-2-only and its capture.py isn't even deployed on BB1 — irrelevant to the aeromic.
**`[measured]` Same day, Peter: "cyclic space" -> ONE shared ring buffer** replaced aeromic-prune (removed from BB1 +
repo): `scripts/recorder_prune.sh` via `recorder-prune.timer` (root, 1 min after boot then every 10 min). Pool =
ArduPilot `<N>.BIN` + `aeromic_*.flac`; while pool > 14 GB (RECORDER_POOL_MB) or free < 3 GB (RECORDER_FLOOR_MB),
delete the OLDEST file across both by mtime, so logs and audio cover the same last ~48 h. Never deletes the newest of
each set or anything written < 180 s ago. Controls on BB1 (tmpfs): neg (no delete), pos (exact oldest-first order
across sets), protect, floor, dry-run all PASS; real dirs dry-run at 200 MB picked 00000001/2.BIN only; real run
deleted 0 (pool 353 MB). `--dry-run` lists without deleting. Residual: a .BIN is per-boot and the active one is
protected — a multi-day single boot can outgrow the pool alone.

**`[measured]` 2026-11-18, BB1's DAN-F10N (u-blox F10) GNSS:** on `/dev/ttyAMA0`. Factory state was NMEA at
38400. **Since ArduPlane ran it (Peter's go-ahead), it is UBX-only at 230400, saved to the receiver's flash**
(`GPS_AUTO_CONFIG=1`, `GPS_SAVE_CFG=2`). Anything that wants NMEA from it must reconfigure the receiver
or go through ArduPilot. Read-only tools: `linux/aeronode-cm5-image/scripts/gnss_sniff.py` (finds the baud)
and `ubx_pvt.py` (NAV-PVT/NAV-SAT/MON-RF). **Never print or commit its position**: both tools leave it out
on purpose. A plane's EKF3 needs a 3D fix to initialise at all (`AP_NavEKF3_core.cpp:457`).

**`[measured]` 2026-11-18, native ArduPlane on BB1 feeds the aeronode collector.** `arduplane.service`
(installed, **not** enabled at boot) sends `--serial0 udp:192.168.144.1:14550`, the collector's udpin. **The
collector's 50–100 Hz stream requests need `SCHED_LOOP_RATE=400`**: at Plane's default 50 ArduPilot DENIES any
interval faster than 40 Hz and those streams sit at 1 Hz with no error on the FC side (`GCS_Common.cpp:278`).
It's a parameter in `/var/lib/ardupilot/ArduPlane.stg`, so a fresh state directory reverts it silently. Set or
read params over `--serial1 udp:127.0.0.1:14552` with `linux/aeronode-cm5-image/scripts/param_set.py`, which
leaves the collector's link alone. **Starting a collector recording auto-arms the FC.**

**`[repo]`+`[measured]` 2026-11-18, Blackbox board GNSS has NO backup domain.** Schematic sheet 9: DAN-F10N pin 55
`V_back` = **nc**. `Vgps` = U11 TPS7A2033, En = `GPS_Power` = CM5 pin 82 = **GPIO38/SDA0** (1k8 pull-up to CM5 3.3 V,
R37 100k to Vcm5, the designer marked it with a red "?"). `GPS_AntSel` = GPIO34 (low = internal antenna, how BB1
runs), `GPS_nRes` = GPIO35, TimePulse = GPIO42. **A reboot power-cycles the GNSS** (NAV-STATUS msss ≈ Linux uptime,
`scripts/ubx_uptime.py`); a service restart does not. With no V_BCKP every boot is a cold start, which needs
−145 dBm where hot start needs −156 and tracking −164 (DAN-F10N DS R04 Table 2). **`[correction]` "never
re-acquires" was an overclaim:** the previous boot was also cold (same circuit), and by the time I first sniffed, it
had a fix with 8 SVs and HDOP 1.37 on the onboard antenna (Peter: "we should get fix with onboard antenna"). So a cold
start here is SLOW or uncertain, not impossible. Second candidate: ArduPilot's config (saved to flash) changed which
GNSS/signals it searches; the earlier cold start used the factory config. Not yet separated. EKF3 waits for a fix. Fix = V_BCKP from an
always-on rail (31 µA). Which rail drops on reset: scope TP15 Vgps.

**SCAR — never open a serial port a watcher already holds (2026-11-18).** I sniffed `/dev/ttyAMA0` while
`nmea_watch.py` was reading it; the watcher died with "multiple access on port", and the job that was meant to
start ArduPlane on the first fix waited on a dead log while Peter stood outside with a fix. **One reader per
tty.** To peek, read the watcher's log, or stop it first. And any wait-for-X loop must also exit on its
worker dying (`pgrep` it), not just on the success string.

**`[measured]` 2026-11-18, BB1 GNSS cold start:** factory config, indoors: 9.5 min once, >13 min once.
ArduPilot config (CFGv2: 5 Hz rate, airborne dynmodel, min-elev, L5 health override, RAWX): >20 min twice, so
suspect, culprit not isolated. Outdoors on the **onboard antenna**: still only 27–29 dB-Hz at high elevation
(~15 dB low), fixed after a few minutes. **Working recipe when it won't fix:** stop arduplane →
`scripts/gnss_factory.py` → wait for fix (`nmea_watch.py`) → start arduplane; ArduPilot keeps the fix and EKF3
initialises in ~11 s.

**SCAR — BB1 is shared with other Claude sessions on the same Mac (2026-11-18).** A reboot that killed my GNSS
recovery came from session "BB1 WiFi connection" (switched `dtparam=ant2`→`ant1` in config.txt, then `systemctl
reboot`), not from power or my code. Its SSH source address is the Mac's own, the same as mine, so the journal
can't tell us apart; only the commands can. **Before long or stateful work on BB1, run `ListAgents` and look for
peer sessions touching the board. When BB1 reboots unexpectedly, read `journalctl -b -1` for `sudo ... reboot`
before blaming power.** Every reboot = GNSS cold start (no V_BCKP), so uncoordinated reboots cost ~10 min of EKF.

**`[measured]` 2026-11-19 — Blackbox board rev 0.0.2 has NO fuel gauge; battery logging now from the BQ25798's own ADC.**
Vendor schematic PDF + our KiCad: only BQ25798 (U3); I2C-1 = 0x2D LP5815, 0x34 (unidentified, "audio expansion"),
0x46 BMP581, 0x48 ADS1115, 0x6B BQ25798, 0x77 BME690 — no BQ27/MAX17/etc. AeroNode's power monitor wants a PiPower5
UPS (absent: `power_ups` table has never had a row). `scripts/bq25798_logger.py` + `bq25798-logger.service` (node,
i2c group): every 2 s -> `~/aeronode/logs/battery.csv` (fsync per row; mah_in/mah_out count from logger start).
Writes ONLY REG2E=0x90 (ADC on, continuous 14-bit), REG14 bit5 EN_IBAT (discharge sensing in battery-only), REG10 bit3
WD_RST — all from SLUSDV2C (local copy `~/Downloads/aeronode-design-docs-20260813-full/library/bq25798.pdf`). ADC_EN
and EN_IBAT are reset by WATCHDOG (40 s default, REG10=0x85 at boot) -> logger stops = charger back to defaults.
16-bit ADC regs MSB first. Survived a reboot (also re-verified aeromic-record, recorder-prune, ArduPlane 00000005.BIN).
First readings on USB 5 V: VBUS 5.22 V, IBUS ~1.05 A ("unknown adapter"), VSYS 7.34 V, **VBAT 6.60 V (3.3 V/cell)**,
CHG fast (CC) but **IBAT only 20–130 mA** — the ~5.5 W input barely exceeds BB1's own draw, so USB 5 V hardly charges
the pack while running. TS 56 %, die 49–50 C. **Discharge sign (battery-only IBAT < 0) NOT yet proven** — needs USB
unplugged. Before this, power.csv's ext5v was the only "battery" data: a flat pack = clean cut, no warning.
**`[measured]` Discharge sign PROVEN 2026-11-19 12:48:07Z (Peter unplugged USB):** within one 2 s sample CHG -> "not
charging", VBUS 5.22 V -> 72 mV -> 0, PG 0, **IBAT +~90 mA -> -429…-631 mA (mean ≈ -550 mA)**, VBAT sagged 6.66 -> ~6.46 V
(3.23 V/cell under load), VSYS 7.34 -> ~6.45 V (follows VBAT), die 49 -> 38 C (no switching), mah_out climbing ≈0.3 mAh
per sample. **BB1 on battery ≈ 3.6 W.** EN_IBAT works — without it IBAT would read 0 in battery-only mode.
**`[measured]`/`[assumed]` BB1 pack + SoC estimate (2026-11-19):** Peter: "4s li-ion 7.2v … 5Ah" — 7.2 V nominal is
2 cells in SERIES (4S Li-ion would be 14.4 V; measured 6.5–6.7 V and the charger's 2S strap agree) -> read as 2S2P, 5 Ah.
Logger now adds ocv_cell_mv / soc_pct / soc_src / ibat_avg_ma / min_left / min_to_full: start SoC from OCV =
VBAT − IBAT×0.30 Ω (R measured from the unplug step, 0.29–0.34 Ω), GENERIC NMC rest curve **[assumed]**, then
coulomb counting on 5000 mAh, re-anchored to 100 % at charge DONE; journal line every 10 min. CSV header changed ->
old file kept as battery.csv.old-<UTC>. **First estimate: OCV ≈ 3.27 V/cell ≈ 2 % — the pack is essentially flat**
(it was already near-empty before the drive: 85 min × ~3.6 W ≈ 5 Wh of a ~36 Wh pack). USB 5 V nets only ~30–100 mA
into it while BB1 runs (~50+ h to full) — charge it with BB1 off or from a proper charger.
**`[measured]` BB1 heat / power levers (2026-11-19, bench, on USB):** ondemand 1.5–2.4 GHz averages ~1.67 GHz at ~8 %
total CPU (collector python ~16 % of a core, ArduPlane ~8 %, mosquitto ~3 %). **Capping scaling_max_freq at 1.5 GHz
(the floor): CM5 PMIC 2.37 -> 1.93 W (−0.44 W, −19 %), board input-minus-charge 5.19 -> 4.54 W (−0.65 W)**, SoC −1.3 C in
90 s (not settled). Test was temporary (restored 2.4 GHz). Board total ≫ PMIC: ~2.8 W goes elsewhere (charger buck-boost,
GNSS, sensors, Wi-Fi); on battery the whole board was ~3.6 W vs ~5.2 W on 5 V USB — boosting 5 V up to VSYS ~7.3 V costs.
No fan (fan_rpm empty). Drive peak 77.7 C was mostly cabin heat (8 % load). ArduPlane loop overruns at 1.5 GHz unchecked.
**`[measured]` 1.5 GHz cap APPLIED (Peter: "Yes, cap it", 2026-11-19):** `arm_freq=1500` appended under `[all]` at the end
of BB1's /boot/firmware/config.txt (outside the aeronode-managed block; backup `config.txt.bak-pre-armfreq`). After
reboot: scaling_max 1.5 GHz, available list = 1500000 only, measure_clock 1.500 GHz, throttled 0x0, all services up
(arduplane, collector, aeromic-record, bq25798-logger, recorder-prune.timer). **ArduPlane PM before (log 5, ondemand)
vs after (log 6, capped): 400 Hz both; long loops 1/524k vs 1/100k (the start-up loop); MaxT median 2519 vs 2520 µs,
p95 2543 vs 2546; Load 1.4 % vs 1.8 %** — no cost. 5 min after boot SoC 57.0 C (vs 60.9 before the test), not settled.
`devkit-cpu-governor` (ondemand) is harmless now; the disabled `cpu-governor-performance` would also stay at 1.5 GHz.
Repo `config/config.txt.fragment` gains arm_freq=1500.
**`[measured]` Battery % on the AeroNode web page (2026-11-19, Peter asked):** no UI/AeroNode change needed — the Device
page already has a "UPS battery" card fed by `/api/device/battery`, which reads the newest `power_ups` row in
`data/device_health.db` (stale after 60 s; else falls back to a PiPower5 shell-out -> `available:false`). bq25798_logger
now INSERTs a power_ups row every 5th sample (10 s): input = VBUS/IBUS, output = VSYS, battery = VBAT/IBAT (charge +),
battery_percent = SoC estimate, power_source external/battery from power-good, charging = active phase. Verified: API
`available:true, source:db, battery_percent 4, charging true`; page http://bb1.local:8000/device shows "UPS BATTERY 4 %"
(red under 20 %). AeroNode quirk (not ours): the badge reads `charging_bool`, the DB path returns `charging`, so the
badge says "UPS: MAINS" even while charging. The collector also reads power_ups into lite_status, so sessions get it too.
Side effect seen: with the 1.5 GHz cap the pack nets ~130 mA on USB (was 20–100 mA).
**`[measured]` BB1 charging is slow for 3 reasons — and the IBAT ADC UNDER-READS while charging (2026-11-19).**
Regs (logger running): VSYSMIN 7.0 V (REG00 0x12, PROG strap), VREG 8.40 V, ICHG 1.0 A, IPRECHG 120 mA, VINDPM 4.5 V
(VBUS0−0.7), IINDPM 1830 mA (= ILIM_HIZ clamp, 100k/100k from REGN), EN_ICO 0, HVDCP_EN 0, TREG 120 C; status: no
IINDPM/VINDPM/TREG, TS normal, CHG fast (CC), **VSYS_STAT=1 (VBAT < VSYSMIN -> BATFET in LDO mode)**.
(1) **LDO mode with a flat pack:** input stuck at ~5.55 W (IBUS 1.06 A). Test: REG00 -> 0x0E (VSYSMIN 6.0 V) for 15 s:
VSYS_STAT 0, **input 5.55 -> 8.3 W (IBUS 1.58 A)**, VBAT +80 mV; restored 0x12 — and it STAYED out of LDO (pack at
6.96–6.97 V, VSYS_STAT 0, input ~7.46 W). Self-resolving once the pack is above ~7.0 V (3.5 V/cell). (2) **5 V input:**
ILIM clamp 1.83 A ≈ 9.5 W max from 5 V; HVDCP (9/12 V QC) is off (REG11 0x40) and the board has no USB-PD controller.
(3) **IBAT ADC under-reads in charge mode:** EN_CHG=0 test: input 5.55 -> 2.85 W, so charging took ~2.7 W (≈0.33 A
into the pack, matching the 90 mV VBAT step × 0.3 Ω) while IBAT read 0.05–0.18 A; at 7.46 W in, IBAT reads ~30 mA.
Discharge reading DID match (−0.55 A ≈ 3.6 W/6.46 V). Cause unknown. => the logger's coulomb count/SoC under-counts
while charging. Both tests were 15 s / 10 s, register restored exactly and read back.
**`[measured]` SoC estimator fixed for charging (Peter: "Yes, fix it", 2026-11-19):** bq25798_logger now ESTIMATES the
charge current as (VBUS·IBUS − P_sys_in)·η/VBAT (η 0.90; P_sys_in default 2.85 W = measured input draw with charging
paused, re-learned live whenever input is present but not charging) and, while charging, follows the IR-corrected
voltage (smoothed EMA 0.05, never backwards, capped 97 % in CV/top-off); 100 % at DONE; on battery it coulomb-counts
the IBAT ADC (verified right when discharging). New CSV cols p_in_w, ichg_est_ma (old CSV kept as .old-20261119T133014Z);
power_ups.battery_current_ma = the estimate while charging. First run: input 7.47 W -> est ~0.59 A, OCV 3.42 V/cell,
~4.3 %, ~483 min to full; API battery_percent 4, battery_current_ma 590. **Unplugged (coulomb) path not re-tested
since this change** — same IBAT path as before, but confirm on the next unplug.
**`[measured]` 9 V Quick Charge (HVDCP) enabled — but THIS adapter can't use it (Peter: "enable quick charge", 2026-11-19).**
bq25798_logger `QuickCharge` follows TI SLUSDV2C 7.3.4.5.2: REG11 kept at AUTO_INDET_EN|EN_9V (0x50), EN_12V=0 (**12 V
NOT used: input TVS is SMBJ12A, 12 V stand-off**), HVDCP_EN=0; on DCP (VBUS_STAT 0011): IINDPM 1.5 A FIRST, then
HVDCP_EN=1; at HVDCP (0100) or 5 s: HVDCP_EN=0 (and IINDPM back to 3.25 A -> ILIM-clamped 1.83 A if no response);
one try per plug-in. Fake-bus test covered unknown/DCP/HVDCP/no-response/replug — all correct. Live: FORCE_INDET re-ran
BC1.2 -> still **"unknown adapter" (0101), never DCP -> no 9 V**. Possible causes: the adapter isn't QC/DCP, and/or
**J1's D+/D- are shared by the charger AND the CM5 USB host** [repo: schematic USB2_D_P/M on J1, CM5 and charger;
note "charger negotiation when CPU is on"] — the host's pull-downs can spoil BC1.2. Positive control (a QC 3.0 adapter
reaching ~9 V) NOT yet done. Live after deploy: REG11=0x50, IINDPM 1830 mA, charging unaffected (~7.5 W in).
**`[repo]` Blackbox 0.0.2 charger design intent vs BB1 (vendor schematic notes, read 2026-11-19):** ILIM_HIZ note "with
Rtop = 47k we call for 3.0A" + "perhaps this should try for a bit more than 3A, then we might get ~15W charging when CPU
is still off" — **BB1 measures an ILIM clamp of 1830 mA (100k/100k), i.e. NOT the 3.0 A the designer intended.** CC note:
"this negotiates for 5V 5A" (CM5 owns CC). Pack BOM note: "2S pack with BQ40Z50 inside, 7.2(8.4)V 5Ah ~36Wh" — the
intended pack has a BQ40Z50 SMBus gauge, but nothing answers at 0x0B on I2C-1. Peter's supply = Raspberry Pi 5 V 5 A
USB-C PSU: USB-PD, not Quick Charge -> the HVDCP code can't help with it; the lever is IINDPM (EN_EXTILIM=0 lets the
host exceed the ILIM clamp, BQ25798 max 3.3 A; inductors 1 µH 11 A rated).
**`[measured]` USB-PD on BB1 works — via the CM5, 5 V only (2026-11-19).** /proc/device-tree/chosen/power: max_current
0x1388 = **5000 mA negotiated**, rpi_power_supply 2e8a:000f (official Pi PSU), usbpd_power_data_objects = 5 V 5 A,
9 V 3 A, 12 V 2.25 A, 15 V 1.8 A. The CM5 (which owns J1's CC) picks the 5 V PDO; Pi firmware has no known option to
request 9 V **[assumed — not checked against the bootloader docs]**; the BQ25798 itself cannot do PD. 12/15 V must never
reach VBUS (SMBJ12A TVS). So the usable lever is IINDPM: 5 V × 3.0 A = 15.6 W, inside the 5 A contract.
**CORRECTION 2026-11-19 (my error, twice above): the VBUS input TVS is an SMBJ18A** ("TVS 18V, unidirectional [20.0 to
22.1V, 29.2V peak]", note "this will leak if we try to negotiate for more than 20V", "must clamp 30V"; input caps 35 V).
The SMBJ12A (TVS1, "can probably tighten this to approx 10V") is a different net near the charger — battery side by its
notes, not VBUS. So 9/12/15 V on VBUS is fine by the schematic; only > ~20 V is out. **9 V 3 A on rev 0.0.2:** power
stage OK (BQ25798 30 V abs max, VAC_OVP 26 V, 1 µH 11 A inductors) but NOTHING on the board can ask for it: J1 CC goes
only to the CM5 via 0R R3/R5, and Raspberry Pi firmware requests 5 V PDOs only, ignoring higher ones `[fetched]` (RPi
white paper RP-009856-WP "USB Power delivery on Raspberry Pi 5"); the schematic itself asks "this negotiates for 5V 5A,
but we want/can use a higher voltage?". Needs a PD sink controller on CC (STUSB4500 / CH224K-class; a mod = lift R3/R5
+ add a trigger) — the CM5 then sees no PD (its 5 V comes from the board's buck off VSYS, so that is fine).
**`[measured]` Charge limits raised (Peter: "set 3A input and 1.5A charge", 2026-11-19):** bq25798_logger apply_limits():
ICHG 1500 mA (reset by WATCHDOG -> 1 A if the logger dies), EN_EXTILIM=0 (only REG_RST/POR resets it), IINDPM 3000 mA
ONLY for unknown-adapter/DCP (SDP/CDP/non-std/HVDCP keep the charger's own value; skipped during a QC handshake);
16-bit regs as one block write. Fake-bus test: Pi PSU -> writes once then idempotent; SDP 500 mA untouched; DCP 3.25 A
-> capped 3.0 A. Live on the Pi 5 A PSU: **input 7.56 -> ~12.0 W (IBUS ~2.3 A, no IINDPM/VINDPM/TREG flag), estimated
charge 0.59 -> ~1.12 A** (VBAT +143 mV ≈ +0.48 A at 0.3 Ω agrees), charger die 47 -> 61 C after ~4 min, CM5 53.8 C.
**Not the full 1.5 A** — nothing flags a limit; cause unknown (the estimate rests on η 0.90 / P_sys 2.85 W; IBAT ADC
can't arbitrate). Readback: REG14 3C, ICHG 1500, IINDPM 3000, VINDPM 4.5 V.
**`[measured]` Why BB1 doesn't reach ICHG 1.5 A (2026-11-19, Peter asked; probes in scratchpad chg_probe/chg_sweep/
iin_sweep.py, logger stopped during each, registers restored + read back).** Pi 5 A PSU, VBAT ~7.2–7.4 V:
- ICHG sweep (read-back exact): 300/700/1000 mA -> in 7.4 W, IBAT_adc ~75 mA (the ADC is WRONG in this regime: power
  says ~0.6 A); 1100 -> 12.35 W / 1119; 1200 -> 1226; 1270 -> 1297; 1300 -> 1331; **1400/1500/1700/2000 -> ~12.0 W,
  IBAT_adc 1360–1390 (plateau)**. Two odd regimes, a step between 1000 and 1100 mA.
- IINDPM sweep at ICHG 2.0 A: 3300/3000/2700 identical (12.0 W, IBAT 1.37–1.39 A, IINDPM_STAT 0); the input limit only
  bites at <= 2400 (IINDPM_STAT 1). **IBUS ADC reads ~5.6 % low** (2266 mA while the 2.4 A loop holds). So input is not
  the cap (real input ~2.4 A of 3.0 A).
- 30 s latched-flag watch (REG22–27 every 0.25 s) at ICHG 1.5 A: **no flags at all** (no CONV_OCP, IINDPM, VINDPM, TREG,
  TS, IBAT_REG, OCP). Die 61 C (TREG 120). VSYS−VBAT ≈ 100 mV at ~1.37 A (≈70 mΩ — more than a fully-on BATFET).
- "Independent" check (pack R 222 mΩ from a HIZ discharge step, then VBAT step on EN_CHG toggle) = 1.31 A — but R used the
  IBAT ADC, so not truly independent. Power balance at 12.0 W in, ~3.0 W idle system: η would have to be >1 for
  IBAT_adc 1.37 A -> instruments disagree ~15 %; real charge is somewhere ~1.2–1.4 A.
=> No documented charger loop is limiting; NOT a configuration problem. Ceiling ≈1.38 A by the charger's own ADC.
**CANNOT-MEASURE-FROM-A-DESK:** needs an external DC clamp on the battery lead and/or a USB-C power meter to split
"ADC scale" vs "real cap". The logger's power-balance estimate (η 0.90, P_sys 2.85 W) reads ~1.1 A here — likely low.
**`[measured]` 2026-11-19 ~14:39Z WIPE (Peter: "wipe all audio and logs"; scope chosen in a confirm dialog):** deleted ALL
aeromic FLAC (136 files, 303 MB), ALL ArduPilot .BIN + LASTLOG (6 logs, 651 MB — numbering restarted at 00000001, so
older log numbers in these notes no longer exist), battery.csv + .old copies, and my Mac scratch copies (walk/test/
synthetic track pages, copied .BINs, 30 s audio clip); localhost preview server stopped. KEPT by Peter's choice:
AeroNode power.csv / events.jsonl / device_health.db, the journal, ap-build*.log. Services stopped around the deletes
and restarted; verified 60 s later: new aeromic files, 00000001.BIN growing, battery.csv fresh header, web API live.
**`[measured]` 2026-11-20 — mic recording DISABLED (Peter: "lets disable the mic recording"):** `systemctl disable --now
aeromic-record` on BB1 -> inactive + disabled (won't start at boot); no arecord/ffmpeg left. The 7 FLAC files recorded
since the wipe (12 MB) were left in place (not asked to delete). recorder-prune.timer still runs (now only the .BINs
grow). Re-enable: `sudo systemctl enable --now aeromic-record`. Unit + scripts stay in the repo.
**`[measured]` 2026-11-20 "% looks too low" — the PACK really didn't charge overnight; suspect: no VBUS while the CM5 is off.**
BB1 was shut down by power key 2026-11-19 16:40:22 SAST while charging at ~1.3 A (est 16 %). Booted 06:30 SAST: battery-only,
**VBUS 0 V, pg 0 ('no input')**, VBAT 7.17 V @ −0.39 A -> OCV ≈ 3.64 V/cell ≈ 17 % — consistent with almost no overnight
charge (a full 2S is 8.2–8.4 V). VBUS appeared at 04:34:57Z (uptime 260 s), ~2 min after I reported "on battery" — Peter
may have re-plugged, unknown. Charger flags latched since the last read (read+cleared 04:38Z): IINDPM, WD, **POORSRC**,
PG, AC1/AC2/VBUS_PRESENT changes, CHG — no CHG_TMR (12 h safety timer, REG0E 0x3D), no TS, no faults.
**Hypothesis [assumed, untested]:** J1 CC goes ONLY to the CM5; powered off, the CM5 presents no (or no valid) sink Rd,
so the Pi USB-C PSU keeps/turns VBUS off -> no charging while BB1 is off. The schematic flags exactly this case ("charger
negotiation when CPU is off — eg. empty battery, and charger needs to charge it a bit before CPU can boot"). Test: leave
the PSU plugged, power BB1 off ~15 min, boot, check VBUS at boot + VBAT rise + flags.
**2026-11-20 follow-up:** Peter: the PSU was NOT plugged in all night ("No, unplugged") — so the low overnight % is mostly
explained by no input. He still believed it charged "quite a while after power down"; the pack voltage (3.64 V/cell at
boot) shows little or no charge in that period, so the "no VBUS while the CM5 is off" hypothesis stays OPEN — test it
(plugged in, BB1 off ~30 min, compare VBAT at boot + flags) before relying on charging-while-off.
**`[measured]` 2026-11-20 — BB1 DOES charge while switched off (hypothesis above DISPROVED).** Test: PSU (Pi 5 A) left
plugged; baseline 04:46Z with charging paused 60 s -> relaxed VBAT **7330 mV**, flags cleared; poweroff 06:46:35 SAST;
Peter booted 07:16:35 (30 min off). After (same 60 s pause, uptime 92 s): relaxed VBAT **7421 mV (+91 mV ≈ +45 mV/cell,
≈ +7–10 %, ≈ 0.35–0.5 Ah -> ~0.7–1 A, i.e. the watchdog-default ICHG 1 A)** — a resting pack would have read ≤ 7330.
Flags latched while off/boot: IINDPM, WD, CHG only — **no PG / VBUS_PRESENT / AC / POORSRC**, so VBUS never dropped:
the Pi PSU keeps 5 V on with the CM5 off. Overnight low % = simply unplugged. Script `scratchpad/offcharge.py`
(copy on BB1 ~/offcharge.py, results ~/offcharge_test.txt). While off, charging runs at the charger's defaults (ICHG 1 A,
IINDPM stays 3 A since EN_EXTILIM=0 persists) — the 1.5 A only applies while the logger runs.
**`[measured]` 2026-11-20 — first logged DRIVE (log 00000004.BIN, boot 07:36 SAST, LOG_DISARMED fix working):** 54.4 min,
GPS 3D fix 100 %, **median hAcc 1.6 m**, median 20 sats, path 28.5 km while moving (36.5 min, avg 47 km/h, max 96 km/h),
extent 10.7 km. **EKF3 had an origin and FUSED GPS this time** (EKF extent 10 721 m ≈ GPS 10 721 m; last XKF4 SV 0.07,
SP 0.09) — unlike the walk (hAcc 10 m, CONST_POS). track3d built on BB1 (~2 min for 158 MB), page 1.4 MB, no
coordinates in it (checked); kept in scratchpad/drive only; BB1 /tmp copies deleted.
**2026-11-20 — street map of the drive (Peter: "Show street map", after being told it sends the area to OSM):** Leaflet
1.9.4 (unpkg) + tile.openstreetmap.org, 1 s GPS points coloured by speed, start/end markers; built locally from
scratchpad/drive/track_points.json by scratchpad/drive/make_map.py, served on 127.0.0.1:8766 for the browser pane
(24/24 tiles loaded, route on the roads). **This page and the JSON CONTAIN COORDINATES — scratchpad only, never commit.**
**`[measured]` 2026-11-20 — 1.5 A charge limit now also applies while BB1 is OFF (Peter: "set the charge current to
1.5A when off too"):** ICHG is "reset by WATCHDOG", so bq25798_logger now DISABLES the charger's I2C watchdog
(REG10[2:0]=0; was 0x85 -> 0x80) instead of kicking it, and on SIGTERM/exit turns the ADC (REG2E 0x30) and EN_IBAT off
(they'd drain the pack while off) while keeping ICHG/IINDPM/EN_EXTILIM. Verified: logger stopped 56 s -> ICHG still
1500, ADC_EN 0, EN_IBAT 0; restart re-enables; full reboot -> previous boot logged the stop cleanup and the new logger
did NOT need to rewrite ICHG or the watchdog (both persisted). Trade-off accepted: no "logger dies -> defaults" fail-safe;
POR (battery AND input removed) still resets everything. Hard crash/power cut leaves the ADC on (small drain).
**SCAR `[measured]` 2026-11-21 — BB1 ran its pack flat and BROWNED OUT; there is no low-battery shutdown.** Boot -1
(07:19 SAST, on battery, no input) started at 6.57 V and died mid-run at 08:26 SAST at **5.195 V under ~0.45 A
(2.6 V/cell loaded)** — journal just stops, no shutdown. The board's only cutoff is the 5 V rail dropping out. Boot -2
(20 Nov) also ended abruptly, but at 6.62 V, so that was a power cut / switch, not a brownout. The SoC estimate read 0 %
from 6.25 V, ~40 min before the brownout (accidental reserve). On replug (13:05 SAST) the charger was in PRE-CHARGE
(IPRECHG 120 mA, REG08=0xC3 -> VBAT_LOWV 72.5 % of VREG 8.40 V = ~6.09 V typ, 5.96–6.22 V) at ~0.1 A, 5.66 -> 6.05 V in
12 min; fast charge (ICHG 1500 confirmed) starts above that threshold. Follow-up offered: clean low-battery shutdown in
bq25798_logger.
**2026-11-21 — low-battery shutdown ADDED to bq25798_logger (Peter: "Yes, add it"; commit f3143f8):** on battery only,
VBAT < 3100 mV/cell x cells (6.20 V) for 60 s -> final row (web DB shutdown_request=1) + `sudo -n /usr/bin/systemctl
poweroff`, retry every 60 s; input returning cancels; warning at +100 mV/cell; `--low-action log` for testing. Depends
on node's passwordless sudo and NO NoNewPrivileges= in the unit. `[measured]` negative control: plugged in with a 9.0 V
threshold -> no countdown; `sudo -n` poweroff allowed from a node service context (systemd-run, `--dry-run` rc 0).
**UNTESTED (Peter: "Skip the test"): the unplugged positive control — no real low-battery poweroff has fired yet.**
To test: `sudo systemd-run --unit=lowbatt-test --uid=node --gid=node -p SupplementaryGroups=i2c -p RuntimeMaxSec=1800
<venv python> -I bq25798_logger.py --out /tmp/x.csv --db "" --low-cell-mv 3500 --low-hold-s 20`, unplug, then read
`journalctl -b -1 -u lowbatt-test`. Residual: a halted CM5 still draws a little from the pack while off.
**`[measured]` 2026-11-21 — charging % now COULOMB-COUNTED (Peter: "Yes, fix it"):** the voltage-following % read 14 %
after a flat pack had taken 1.2–1.3 Ah. Charge current used = max(IBAT ADC, power-balance estimate) — the ADC
under-reads at low currents (LDO/pre-charge: ~0.2 A vs est 0.36 A), the estimate at ~1.4 A CC (est ~1.1 A vs ADC
~1.4 A). Voltage curve kept as a smoothed floor; held at 97 % until DONE. New: a logger RESTART keeps the last row's
SoC if <= --resume-s 300 s old (no more re-anchor-to-voltage on every deploy); --soc-start sets it by hand (soc_src
"set by hand"). This charge anchored by hand at **31.6 % = 0 % at the 5.2 V brownout + 1.58 Ah counted since replug
(max of the two sources) / 5000 mAh** [assumed: brownout = 0 %, capacity = nominal 5 Ah]. Verified: scratch-CSV
runs (fresh/resume/hand-set/resume-s 0) on BB1, then the live service "SoC resumed at 31.6 %", web API
battery_percent 33 two minutes later. ADC back to 0x90 after the test instances' stop cleanup.
**`[measured]` 2026-11-22 — CO on AeroNode's Live page via OUR OWN service (Peter: "Add CO to the web page" -> "Own CO
service"; AeroNode is ALFA's code, runtime-only copy on BB1, UI source not on the box, so no AeroNode code changed).**
`linux/aeronode-cm5-image/scripts/co_logger.py` + `service/co-logger.service` (User node, i2c): ADS1115 AIN0 1 Hz,
auto-range, 4-read average -> `~/aeronode/logs/co.csv` + MQTT `aeronode/BB1/co` in make_msg shape
{"type":"sensor","sensor":"co","ts","data":{co_ppm, co_mv, range_v, railed, valid, calibrated:false, ...}}.
co_ppm = max(0,(mV-5)/2) INDICATIVE; railed (<1 mV) -> valid false. The Live page draws a "More streams" tile for any
stream in config.toml [collector.store_rates] (via /api/streams), so BB1's config.toml got `co = 1` (backup
config.toml.bak-20261122-co; an AeroNode redeploy may drop it -> tile vanishes, CSV/MQTT continue). LIVE ONLY — not in
flights.db/sessions. Verified: mosquitto_sub from the Mac gets 1 Hz co messages (clean air 2.6-7.5 mV, ~0-1 ppm);
/api/streams lists co; the page's "More streams" shows a CO tile. NOT verified: the tile showing values — the built-in
browser pane refuses ws://<box>:9001 instantly (2 ms error), so EVERY tile reads WAITING / "RECONNECTING 0 msgs" there;
that is the pane, not BB1 (curl WebSocket handshake 101 + mosquitto_sub work from the Mac).
Also 2026-11-22: boot -1 ended abruptly at 8.15 V (~96 %) on battery = switched off, not a low-battery shutdown.
**SCAR `[measured]` 2026-11-22 — BB1's power button did NOT shut down safely; double-press shutdown ADDED (Peter: "Yes,
double-press").** AeroNode ships `/etc/systemd/logind.conf.d/ignore-power-key.conf` (HandlePowerKey=ignore — a bumped
chassis button by the Ethernet jack caused two accidental shutdowns in 2026-08; "a flight recorder must not die to a
bumped button"; ALFA's file, left untouched). So a press is logged ("Power key pressed short") and ignored; power then
went 3 s later with NO stop sequence (boot -1 2026-11-22 09:29:05 SAST); boot -2 ended with no key log at all —
consistent with a hold until the CM5 PMIC hard-cuts [assumed: hold duration not found in RPi docs]. Every
button-off was effectively a power cut. New: `scripts/power_button_shutdown.py` + `service/power-button-shutdown.service`
(User node, group input): reads `pwr_button` (/dev/input/event0, gpio-keys, KEY_POWER 116) raw; 2 presses 0.15–1.5 s
apart -> `sudo -n systemctl poweroff`; single presses ignored. Verified with a uinput virtual key (`lima-test-key`,
--dry-run): single ignored, 0.53 s double -> fires, 0.05 s bounce ignored, 2.5 s apart -> two singles. Live service
watching event0. **UNTESTED on the real button** — Peter to single-press (nothing) then double-press (clean
shutdown); confirm with `journalctl -b -1` showing "double press" + the stop sequence.
**`[measured]` 2026-11-22 11:46 SAST — double-press shutdown VERIFIED on the real button (supersedes "UNTESTED" above).**
Peter: single press 11:46:24 -> "single press — ignored"; 11:46:28.46 + .86 -> "double press (0.40 s apart) —
powering off"; then the full stop sequence: arduplane stopped, bq25798 logger cleanup (ADC off), co_logger restored the
ADS1115, collector stopped, poweroff.target, "Syncing filesystems", "Journal stopped" at 11:46:32 (4 s). Rebooted 11:47.
**`[measured]` 2026-11-22 — RGB LED shows GPS fix (Peter: red blink while looking, green blink once fixed).**
`scripts/led_gps_status.py` + `service/led-gps-status.service` (User node, i2c): LP5815 0x2D init as led_test.py
(outputs R+G only, dot current 0x50 ~8 mA), 1 s period / 0.5 s on; follows MQTT `aeronode/BB1/gps_raw`
data.fix_type — FIX = fix_type >= 3 within 3 s, else red (no fix, 2D, or no messages; journal says which). CHIP_EN
re-checked every 30 s; exit = LED off + standby. AeroNode's leds module is NeoPixel-only and never touches the LP5815.
Verified by sampling 18h/19h at 4 Hz: --min-fix 9 -> R toggles 00/FF, G 00; no data (--device-id NOPE) -> red;
default with the real 3D fix -> G toggles, R 00; live service "FIX (fix_type 3) -> GREEN". NOT seen by eye.
SCAR (again): `pkill -f led_gps_status.py` over ssh killed the ssh's own `bash -c` (its command line contains the
pattern) -> exit 255 mid-test; `pgrep -fc` likewise counts itself. Use the full exec path anchored with `^`, or
`systemctl show -p MainPID` + `ps … | grep -v "bash -c"`.
Also: printing a raw gps_raw MQTT message puts lat/lon in the transcript — select fix_type only.
**`[measured]` 2026-11-23 — BB1 at the OFFICE: Wi-Fi `Aerosense-5G-primary`, 192.168.10.177 (DHCP), Mac wired
192.168.10.29.** `http://192.168.10.177:8000` works (200, 66 ms); **`http://bb1.local:8000` FAILS**: avahi on BB1
registers both A (192.168.10.177) and AAAA (fe80::f5ad:c176:5aee:b4f5), but on the office LAN the Mac only ever
receives the AAAA (`dns-sd -G v4v6 bb1.local` -> only FE80…%en0) — IPv4 mDNS doesn't make it across — and aeronode-web
(:8000) + mosquitto (:9001) listen on 0.0.0.0 only, so the IPv6 connect is refused. Use the IP at the office. ssh to
bb1.local still works (sshd listens on IPv6). Mac known_hosts holds ANOTHER device's key for 192.168.10.177 ("Host key
verification failed"); BB1's ed25519 is SHA256:B60POIg6…+Lms — left as is, unasked.
**`[measured]` 2026-11-23 — `bb1.local` now works at the office (Peter: "make bb1.local work at the office too").**
Two box-local changes, no AeroNode file touched:
1. **avahi `publish-a-on-ipv6=yes`** in /etc/avahi/avahi-daemon.conf (backup .bak-20261123): the A record now also
   goes out over IPv6 mDNS, which IS delivered on the office LAN -> `dns-sd -G v4v6 bb1.local` returns both
   fe80::f5ad:c176:5aee:b4f5 and 192.168.10.177; curl name lookup 5.007 s -> 0.006 s (before, every lookup waited 5 s
   for the A record that never came).
2. **`ipv6-bridge.service`** (`scripts/ipv6_bridge.py`, User node): IPV6_V6ONLY listeners on [::]:8000 and [::]:9001
   piped to 127.0.0.1, coexisting with aeronode-web/mosquitto's 0.0.0.0 listeners. macOS prefers the link-local
   IPv6, so the browser goes through the bridge: page 200 in ~15 ms, 345 kB JS asset in 50 ms, MQTT websocket
   handshake 101 via bb1.local. AeroNode sees bridged clients as 127.0.0.1. NOT seen in Peter's browser yet.

## Fact — the office network oscilloscope: Rigol MHO984 at 192.168.10.229 (2026-11-24)
- `*IDN?` → `RIGOL TECHNOLOGIES,MHO984,MHO9B282404233,00.01.00` `[measured]`. 4 analog channels + 16-ch logic (L) on screen.
- On **Wi-Fi** ("AeroSense 2.4G"), MAC `90:DE:80:3B:90:C1`, IP `192.168.10.229` (DHCP, so it can move — the MAC is
  the identifier to search for in `arp -an` after a ping sweep of 192.168.10.0/24). VISA `TCPIP::192.168.10.229::INSTR`.
- Reachable from the Mac: raw SCPI on **port 5555** (not 5025), VXI-11 portmapper on 111, web control on port 80
  ("RIGOL Web Control"). It does **not** advertise LXI/SCPI over mDNS, so `dns-sd -B _lxi._tcp` finds nothing.
- `printf '*IDN?\n' | nc host 5555` returns **nothing**: nc hangs up before the reply. Hold the socket open
  (`(printf 'Q\n'; perl -e 'select(undef,undef,undef,1.5)') | nc -G 2 host 5555`) or use a Python socket.
- Screenshots: `scripts/scope_shot.py <ip> out.png` (`:DISP:DATA? PNG`, 1024x600). Verified 2026-11-24.
- **Scar (2026-11-24, CORRECTED same day): the scope's probes are FIXED 10:1 — set CH1 to 10X before trusting
  any reading.** MHO984 ships with Rigol **RP3500A** probes (10:1 only, no switch) `[fetched: MHO900 datasheet]`.
  CH1 sat at 1X for a whole bench session, so every probe reading was 10x low, and I chased a "GI outputs 1/21 of its
  setting" fault for an hour. My earlier note said "GI cabled straight into CH1, no probe" — WRONG: that was the user's
  clip lead + probe, I assumed a BNC cable. With `:CHAN1:PROB 10`: GI 2.0 Vpp HighZ, 1 kHz → **1.03 Vpp / 0.334 V rms**
  `[measured]`. A residual **factor of 2** (expected 2.0 Vpp) is still unexplained — measure GI's level with CH1, don't
  trust the setting. GI panel was right all along: ON, HighZ, sine, no modulation; AFG50 licensed. First move next
  time a level looks ~10x off: check `:CHAN<n>:PROB?` against the probe in hand. Unknown SCPI queries time out silently.
- Web Control (remote screen) opens in a popup; the Claude browser pane blocks it — the user has to click it.

## Claude Code CLI on this Mac (2026-11-25)

- **Three installs, three separate auth stores** `[measured]`: (1) the **desktop app** that runs me
  (`$CLAUDE_CODE_EXECPATH`, version-pinned under `~/Library/Application Support/Claude/claude-code/<ver>/`) —
  this is the authenticated one; (2) the same binary invoked from a shell; (3) the **standalone native CLI** at
  `~/.local/bin/claude` -> `~/.local/share/claude/versions/<ver>`. Both CLI paths reported `loggedIn: false`
  while the app was fully authenticated.
- **`claude auth status` saying `loggedIn: false` is NOT evidence the app is logged out.** The app holds its own
  auth (it sets `CLAUDE_CODE_SDK_HAS_HOST_AUTH_REFRESH=1`). A terminal `claude auth login` authenticates the CLI
  only and does **not** switch the desktop app. Account switching happens in the app's own UI.
- Updating the standalone CLI: `claude update` (self-updater, no `curl | bash`, no npm, no brew). Took 2.1.237 ->
  2.1.332 in place and repointed the `~/.local/bin/claude` symlink `[measured]`. Old version binaries are left
  behind in `versions/` (302 MB for 2.1.237) — reclaimable by hand.
- **Scar: my Bash-tool shell's PATH is NOT the user's interactive zsh PATH.** `command -v claude` resolved fine
  for me while a fresh tab in Peter's own login shell said `zsh: command not found: claude` — the harness puts
  `~/.local/bin` on my PATH and his `.zshrc` did not. I nearly reported "installed and working" off my own shell.
  **Verify anything PATH- or environment-dependent in the user's real shell**
  (`mcp__terminal__run_in_terminal`), never in mine.
- **Scar, part 2 (same day): a child `zsh -c` INHERITS my exported PATH, so `zsh -c 'command -v claude'` from
  my own shell "passes" no matter what the rc files say.** My first attempt to test which rc file was at fault
  returned found/found/found and was worthless. Test rc files with the environment stripped:
  `env -i HOME=$HOME PATH=/usr/bin:/bin:/usr/sbin:/sbin zsh -c '...'`. With a clean env the truth appeared:
  non-interactive `NOT-FOUND`, interactive found `[measured]`.
- **The real fix is `~/.zshenv`, not `~/.zshrc`.** zsh reads `.zshrc` only for **interactive** shells, so the
  Terminal panel tab worked while Claude Code's `!` prompt (non-interactive) still said `command not found` —
  I declared victory off the interactive tab and the user's next `!` command disproved it. `.zshenv` did not
  exist on this Mac; created it with `typeset -U path; path=($HOME/.local/bin $path)` (the `-U` stops nested
  shells growing PATH — `.zshrc` already has duplicate pyenv/ccache entries from exactly that). Duplicate line
  removed from `.zshrc`. Proven with a positive control (all three shell modes find it on a clean env) **and a
  negative control** (rename `.zshenv` -> `NOT-FOUND` again), plus `1` as the PATH-entry count `[measured]`.
  Backup of the original `.zshrc` at `~/.zshrc.bak-20261125-110845`.
- Account state as of this date `[measured]`: plan **Pro**, org `peter@aerosenseaviation.com's Organization`
  (personal, auto-named), `organizationRole` null. Peter wants to move to the **Aerosense team account** — see
  the 2026-11-25 handoff for what a post-switch session must re-verify (org name, connector re-auth,
  org-managed settings outranking the local deny net).

## Analysis — is BB1's weak L1 (C/N0 27–29 dB-Hz outdoors, ~15 dB low) the power supply? (2026-11-27)
`[repo]` vendor schematic 0.0.2 rev 1 (`~/Downloads/Schematic for Aeronode HW ver 0.0.2 rev 1.PDF`) sheets 1, 2, 9, 10.
Switchers: BQ25798 buck-boost (R13 6.04k on PROG = **1.5 MHz**, 2S `[fetched]` SLUSDV2), U2 + U3 TPS564252 bucks
(**600 kHz nominal, Eco-mode at light load = wandering frequency** `[fetched]` TI), 1 µH MGAH06031R0M-10 on all three.
**Conducted path into the GNSS is well filtered:** Vgps = U11 TPS7A2033 LDO off Vcm5 (U2) + NFM18PS105R0J3D
feedthrough + 10 µF. VccRF (U12 load switch, 27 pF + 39 nH LQG15 to RFin) only matters on the external antenna.
**The open risk is RADIATED**: the DAN-F10N's antenna is on the board, so switch-node hash near it bypasses
every filter — layout-dependent, and we do NOT have the Altium layout. Equal or bigger suspects `[assumed]`:
CM5 digital (USB3/PCIe Gen2-3 to the Hailo, LPDDR4X, HDMI), heater FET + fan PWM on Vcm5.
**"no jamming" proves nothing here** — jamInd flags narrowband CW; broadband hash shows as AGC/noisePerMS
(MON-RF) and, if F10 SPG 6.00 has it `[assumed]`, as a comb in UBX-MON-SPAN with 0.6 MHz or 1.5 MHz spacing.
A uniform 15 dB deficit fits antenna-gain loss just as well. **Verdict: Unknown until the A/B is run**
(baseline / USB-C unplugged = BQ25798 off / PCIe_Power_Enable low = U3 + Hailo off / heater+fan off /
external active antenna on J13 on a 1 m cable).

**Addendum 2026-12-03 — PLACEMENT now known (Peter: "show me which switchers could be adding noise to bb2 gps").**
`[measured]` from the STEP `~/Downloads/AeroNode Rev 0.0.2 - Updated GPS model.step` (component bodies + outline, NO copper):
board 79 × 102.7 mm. Gaps edge to edge between bodies, measured to the GPS interposer and to the RF input (J13 + L4): **U3/L3, the Vpcie buck
for the Hailo: 9.5 / 9.1 mm (closest by far)**; CM5 on-module PMIC (6×6 IC + 11 inductors, PMIC by geometry `[inferred]`)
20 / 16 mm; Hailo-8L card 17 mm; BQ25798 L1 41 mm; Vcm5 buck L2 62 mm (opposite end, but it is the
conducted feed to U11, and U11 sits on the underside directly beneath the DAN). The main-board TPS564252s have no 3D model, so they were located by their own
passives. BB2 F06 flight 2: MON-RF jamming "critical" on 95 rows, C/N0 median 24, and it flew **on battery (input 0 V)**, so the
charger was not switching in flight. Page: `docs/aeronode-0.0.2-gps-switcher-map.html`. Generator scripts in that session's
scratchpad; to redo it: walk designator bboxes from the STEP, then `kicad-cli pcb render` on a wrap board whose Edge.Cuts = the
outline (x 112.03–191.03, y −9.73–93.01 for a model at (100,100)) gives 14.08 px/mm, calibrated off the board edges.

**Was PCIe on in F06 flight 2 (Peter asked, 2026-12-03)? Not recorded. Probably yes.** BB2's pack (Drive `BB2_fleet-s194-…`)
has no PCIe/Hailo field anywhere: journal = services only, health jsonl = no PCIe, power.csv `pmic_w` = CM5 only (U3 runs off Vsys,
not the CM5). No hailort process ran (top_proc = python/gzip/ps). `[fetched]` CM5 DS pin 106 PCIE_PWR_EN is "active high", but
the datasheet does NOT state its default; CM5IO Fig 6 uses the same pattern (AP3441 3.3 V buck, EN = PCIE_PWR_EN, 100 k pull-down).
`[measured 13 Nov]` BB1 on the CM5IO had no pcie lines in config.txt and still enumerated the Hailo (/dev/hailo0), so the stock image
drives PCIE_PWR_EN high → U3 almost certainly switched all flight `[inferred]`. Whether BB2 even HAS a Hailo card fitted is unknown
(card fitted = loaded U3 + its own DC/DC; no card = unloaded U3 in Eco-mode bursts). BB1 unreachable from the Mac that day.
Same journal: `[f10]` lines (212) show **L1 AGC = 558 (6.8 %) on every line, on the ground (12:14 SAST) and all flight**, noise
78–97, jamInd 15–56. A pinned-low AGC means strong in-band power, present before take-off → board-made, not airborne. BUT an exactly
constant value for 35 min smells like an instrument fault (the logger may be reading a fixed field). Check the raw MON-RF first.

**BB2 access, 2026-12-03 `[measured]`:** not on Peter's home LAN, and not on his personal tailnet (the Mac's Tailscale has no
peers; BB2's Tailscale identity is the company's). On a direct cable to the Mac (USB adapter en8, bridged into bridge100 by
Internet Sharing, 192.168.2.1) the link comes up at 100baseTX FD, but **BB2 sends zero frames**: tcpdump on en8, filtered to
exclude the Mac's two MACs, ran several minutes with nothing. No ARP reply on 192.168.144.0/24 (Mac alias .10) and no IPv6
link-local. So eth0 is down or unmanaged in ALFA's image (its health log reports eth0 up:false). SSH over the cable is
impossible until someone enables eth0, or BB2 is reached over the company tailnet, its Wi-Fi, or a console.

## Scar — `step_find.py` read every 0.E+000 as two numbers (2026-12-03)
The number regex `[-+]?\d*\.?\d+(...)` splits OCC's `0.E+000` into `0` and `+000`, so every following coordinate shifts and Y/Z
came out as 0. Fixed in `docs/h1-harness-3d/step_find.py`. Positive control: M2_CONN_A_E went from (45.6, 0, 0) to (54.4, 41.0, 2.4),
inside its independent vertex bbox. **Anything earlier read through step_find (the DAN-F10N z-offset in `7307b69`) used the
broken parser.** Re-check it before relying on it. The broken instrument failed toward a plausible-looking answer.

## Fact — AeroNode rev 0.0.2 ships radios ON by default, with no hardware inhibit (2026-12-01)

`[measured]` from *Schematic for Aeronode HW ver 0.0.2 rev 1* page 3 + the CM5 datasheet.
Directive: `docs/cm5-radio-emissions-directive.md`.

- **`CM5108064B` is the WIRELESS variant.** Datasheet Table 11: `CM5` | wireless `0=No/1=Yes` |
  RAM | eMMC. Our digit is **`1`**. The non-radio twin `CM5008064` exists at the same RAM/storage.
  **No record anywhere of that being a decision** — it reads as a default nobody examined.
- **`WL_nDisable` (pin 89) and `BT_nDisable` (pin 91) are UNCONNECTED** — page 3 carries only the
  annotation `"1k8 pullup to 3.3V"`, which describes the CM5's *internal* pull-up. Datasheet: both
  *"can be left floating"*, drive **low** to inhibit, and they **cannot be driven high**.
  **Floating = ENABLED.** On a built rev 0.0.2 board there is no hardware way to silence the radios.
- **No external antenna.** Page 3's only antenna net is `GPS_AntSel` (the u-blox *receiver*). The
  CM5 therefore radiates from its on-board PCB antenna, whose datasheet rules (10 mm clearance, no
  ground plane beneath, 6.5×11 mm cut-out) **`[gap]` nobody has checked against our layout.**
- **The GPS is DAN-F10N** `[measured]`, confirmed against the schematic — the `u-blox-max-f10s.pdf`
  sitting in `~/Downloads/aeronode-design-docs-*/library/` is a library file, **not** the fitted
  part. Do not "correct" DAN-F10N to MAX-F10S on the strength of that PDF.

**Two things I nearly got wrong, both worth keeping:**

1. **`disable-bt` does NOT free UART0 on a CM5.** The overlays README says it restores
   UART0/ttyAMA0 over GPIOs 14 & 15 *"On Pis prior to Pi 5"* `[fetched]`. I had written that
   rationale into `config.txt.fragment` in the Nov image work; corrected 2026-12-01. The line stays
   for the *radio* reason. A right line kept for a wrong reason outlives the point where it's true.
2. **DO-160G §21 is NOT the approval route for an intentional transmitter** `[fetched]` — it governs
   *unintentional* emission, and for transmitters its measurements are taken in receive mode. An
   intentional radiator goes through spectrum rules + the equipment performance standard. I was
   about to cite §21 as *the* requirement; checking changed the answer. Airworthiness owner rules
   on whether a 2.4/5 GHz transmitter may operate — **not me.**

**Instrument scar, same session:** my first KiCad parse reported *"wires found: 0"* on
`~/aerosense/aeronode/aerosense/cm5.kicad_sch` and I nearly read that as "pins unconnected". The
regex was simply wrong for the file format. On re-check the sheet genuinely has **0 `(wire`, 0
junctions, 0 no-connects and 25 labels** — a placement, not a wired circuit (same class as the
`FMU.kicad_sch` finding). **But I only learned that after fixing the instrument** — and a broken
parser fails toward the answer you expected. The authoritative artefact was the *vendor PDF*, not
Peter's in-progress KiCad tree; check which one is the real board before concluding anything.

---

## 2026-12-03 · BB2 CPU on F06 (2 Dec RV-8) — and two power.csv instrument traps

Peter asked for BB2 CPU use on yesterday's flights. Source: BB2 `power/power.csv` from the company drive
(`AS_Engineering/Testing_and_Flights/2.12.26 - RV8/…/BB2_fleet-s190-…` and `…s194-…`), pulled with the Drive
connector (`download_file_content` saves big files to tool-results — it works for 1–2 MB CSVs). Script:
re-runnable, phases split on the pack's `engine_start` / `airborne_cue` / `touchdown`.

- **BB2 is steady at ~36–38 % total CPU (p95 ~45 %), at a FIXED 1,500 MHz** (`arm_freq=1500` + `force_turbo`,
  every sample 1500) `[measured]`. Flat across ground/engine/air — flight phase does not move it. Load1 ~3.2–3.4
  (roughly 2× the busy-core count), iowait mostly 0 with single-sample spikes to 30–58 % every ~40–80 s. Only
  spikes over 60 % are the recorder start/stop seconds. Throttle/freq_capped/soft_temp 0 throughout.
- **Flight 02 ran 8 °C hotter at the same load** (median 67.8 vs 59.5 °C, max 73.8) — cause not in the log.
- **Trap 1: `top_pct` is NOT instantaneous.** The `python` row climbs steadily (21 → 26.5 % across F1, resets
  to ~20 % after the restart between flights and climbs again) — the shape of `ps`'s lifetime-average %CPU.
  Don't read it as "python uses 25 % now". Units are per-core (values up to 200 %). `[inferred from shape]`
- **Trap 2: BB2's `disk_r_kbs`/`disk_w_kbs` are 0 in every one of 16,800 rows** while AeroMic is recording and
  iowait spikes — the logger is watching the wrong block device (or is broken). Disk columns from BB2 are
  dead; don't cite them as "no disk activity". `[measured]`

**Follow-up same day — VGSA's CPU cost (Peter asked).** VGSA runs on **DEV-B** (DEV-B's cue log), not BB2. Flight 02
is a natural A/B: boot `CUE_OFF=vgsa`, switched on at the stall-2 beep 10:37:46.13Z, on to landing. DEV-B's CPU
tracks are already inside GOLF's fused player (`F06_Flight2…/analysis/golf_fused/index.html`, keys `pi_power.*`
5 Hz = DEV-B's power.csv, `DEV-B.*` 1 Hz; `start_utc` 10:16:24.742Z) — no need to pull the 607 MB DEV-B tar
(its unpacked Drive folders are empty). Result `[measured]`: DEV-B total CPU 3 min before vs 3 min after VGSA
on: **−0.16 points** (≈49 % both sides); 3-min blocks drift sd 0.87 / max 1.3 points with nothing changing.
So switching VGSA on costs **below what the log can resolve: < ~1.5 % of the box ≈ < ~6 % of one core at
1.5 GHz.** Caveats: one switch-on; measures the *marginal* cost of turning it on (if the law runs while muted,
that part is invisible); load1 fell 4.6 → 3.9 at the same moment for an unrelated reason (CPU % didn't move).

**Follow-up — could DSMA + VGSA run on an nRF9151 / Thingy:91 X (Zephyr)?** Logic: yes, easily — both are
scalar maths on the 6X's EKF3 outputs (DSMA 4 Hz: margin = EAS − 59·√n, closing rate over 3 s, load-off
plateau; VGSA: 5° roll/pitch law, 20 ms smoothing, repeat gap) `[repo: F06 science_papers dsma/vgsa]`; no
on-box EKF, no ML. Source isn't in either local repo (aerosim/aeronode). Blockers are I/O, not CPU: (1) the
words go to the Bose A20 over **Bluetooth A2DP via BlueALSA** `[repo]` — the nRF9151 has no Bluetooth radio
(LTE-M/NB-IoT/GNSS/DECT NR+ only `[fetched: PB v1.2]`), and the Thingy's nRF5340 is the USB board controller,
BLE only `[fetched: Thingy:91 X PB 1.0]`, so no A2DP; (2) no speaker/DAC/amp on the Thingy and the expansion
port is Qwiic (I2C); (3) MAVLink from the 6X needs a UART the Thingy doesn't bring out cleanly. Don't build
a standalone AHRS/wind on the Thingy's IMU — that re-creates the 6X EKF (BB2's GPS-less AHRS was 30° off).
- **Then Peter: "no 6X — use the Thingy as the flight controller too."** Read as the 6X's *estimation* role
  (attitude, load, wind, pitot-less EAS); flight rules say zero control authority, so not servo control.
  Thingy:91 X sensors `[fetched: Nordic docs / DevZone]`: BMI270 6-axis IMU (SPI), ADXL367 low-power accel,
  BMM350 mag, BME688 env/pressure. nRF91 GNSS = **1 Hz** in continuous mode, GPS+QZSS only `[fetched:
  nrfxlib gnss_interface]`; LTE should be off in flight anyway. M33 FPU on nRF9151: `[assumed]` — check PS.
  ~~ArduPilot doesn't run on Zephyr~~ **WRONG — retracted same day (Peter corrected me).** Options: the community Zephyr HAL below, PX4's EKF2 library, or a small custom AHRS +
  wind-triangle estimator. Validate by logging the Thingy beside the 6X + G3X before any cue depends on it.
- **Correction: ArduPilot DOES have a Zephyr HAL** — community fork `github.com/marcoantonio-ferrera/ardupilot`
  (`libraries/AP_HAL_Zephyr/`, last commit 8cd3488 2026-06-17), **not upstream** ("This is not upstream yet",
  forum 2026-06-03). Proven only on BeagleV-Fire (64-bit RISC-V U54, no Linux): ArduCopter boots, "early
  test flight"; board conf gives a **32 MB heap** `[repo: beaglev_fire_polarfire_u54.conf:28]`. No nRF/STM32
  board files. Its own small-ARM example (BeagleBone AI-64 R5F) says "EKF3 wants 6-10 MB active heap and won't
  fit" → `HAL_NAVEKF3_AVAILABLE 0`, use EKF2 or DCM `[repo: README.md:201-205,252]`. Upstream EKF3 runs on
  192 KB F405 boards, so that heap need is this port's behaviour `[assumed — check]`. Gaps for nRF9151: board
  files/DTS, an AP_GPS backend for the modem's GNSS API (no UART GPS), BME688 baro, 64 MHz vs 168 MHz F4,
  1 MB flash shared with modem lib + TF-M. Cheapest test: build ArduPlane for nrf9151dk and read the link map.
  Lesson: I stated "doesn't run on Zephyr" from memory without searching — §3 "never guess" applies to
  negatives too.
- **Peter: "need EKF3, but just AHRS data, no servos."** Best route found: **EKF3 + AP_DAL as a library, no
  vehicle code, no full HAL port.** `libraries/AP_DAL/examples/AP_DAL_Standalone/main.cpp` builds NavEKF2+NavEKF3
  linked to nothing but the DAL, with a stub `AP_HAL::HAL` (all nullptr) and stubbed AP_Param/logger `[repo, fork
  8cd3488 = upstream code]`; the live sensor pulls in `AP_DAL.cpp` are compiled out for `APM_BUILD_AP_DAL_Standalone`
  and Replay, and `AP_DAL::handle_message(log_RFRH/RFRN/RISH/RISI/…)` is the injection seam Replay uses. So
  Thingy drivers → DAL frames → EKF3 → attitude/wind/velocity → DSMA/VGSA, all one Zephyr app; and the SAME
  frames logged in flight run through `Tools/Replay` on a PC for validation vs 6X/G3X. The example is a compile
  check (init/update, no data), not a proven runtime. EKF3 predicts every 12 ms (`EKF_TARGET_DT_MS 12`, core.h:55);
  no-pitot wind via sideslip fusion (`SelectBetaDragFusion`). Open: nRF9151 FPU (EKF3 is float — no FPU, no go),
  CPU at 64 MHz, RAM, 1 Hz GNSS. Next test: build AP_DAL_Standalone for nrf9151 and read the size map.
- **Why no Bluetooth cues from the Thingy to the A20** `[fetched]`: A20 = Bluetooth **Classic** (4.2 per Bose
  brochure; 2.1 on launch units) with HFP/A2DP/AVRCP, no LE Audio mentioned; nRF5340 is **LE-only** — Nordic
  DevZone: "None of our devices support Bluetooth Classic"; it does LE Audio/LC3 (nRF5340 Audio DK). Different
  radio protocols → no link. Options: LE-Audio headset, a Classic BT transmitter module fed by I2S, or wire into
  the A20 aux input (has intercom/AUX priority switch — priority mode mutes aux under intercom; use mix).
  Wire also avoids F06's 209 s A20 link drop. DSMA+VGSA themselves are negligible next to EKF3.
- **AeroVault on Zephyr (Peter asked about UBIFS).** AeroVault v2 uses **no filesystem**: a custom raw ring
  on a Winbond **W25N01GV SPI NAND** (1,024 blocks × 64 pages × 2 KB; 512-B sectors each with EB 90 sync, global
  seq, µs base time, CRC32; LOCK/SEAL records; landing lock in `landing.py`) `[repo: F06 science_papers/aerovault]`.
  UBIFS is Linux-only (MTD/UBI); Zephyr has LittleFS/FatFs/ext2 + NVS/ZMS/FCB, no UBIFS; ~~no upstream SPI NAND
  driver found (DevZone: "write your own") `[fetched, not exhaustive]`~~ **RETRACTED 2026-12-04: WRONG for v4.5 —
  `drivers/flash/spi_nand.c` (`jedec,spi-nand`) exists, with a W25N01GV shield. Searched the web, not the tree.** So the port = a small W25N01GV driver
  (page read/program, block erase, factory bad-block check BEFORE any erase, keep on-die ECC on) + the ring in C.
  Thingy:91 X external flash = **256 Mbit** on an SPI bus shared by nRF9151 + nRF5340 `[fetched: UG]`, part not
  stated (likely NOR, unverified); F06 DEV-B v2 wrote ~43 KB/s incl. audio (72.7 MB / 1,680 s) → ~12 min on 32 MB.
- **Zephyr + MCUboot on the CM5 (Peter keen, 2026-12-03).** Zephyr `rpi_5` board (docs updated 2026-05-31)
  `[fetched]`: A76, **512 KiB RAM target**, GIC, PCIe (brcmstb), SDHC, GPIO (BCM2712 + RP1), PL011 UART (incl. RP1),
  RNG, mailbox, framebuffer; boots as `kernel=zephyr.bin` from config.txt; **no SPI/I2C/I2S/Ethernet/USB/Wi-Fi
  drivers listed, no CM5 mention.** RP1 is already reached over PCIe for GPIO/UART, so RP1 SPI/I2C may be DTS work
  if they're DesignWare blocks `[inferred — check]`. AeroNode needs (config.txt.fragment + scripts): SPI (ICM-45686,
  W25N01GV vault, spi0-2cs), I2C 400 kHz (BMP581, bq25798, CO), UART GPS (DAN-F10N), I2S (AeroMic), PWM pin 12,
  Ethernet (PTP/MQTT), storage; Wi-Fi/BT already disabled. **MCUboot doesn't target Cortex-A**; on Pi the
  equivalent is the firmware's own signed boot (OTP key, irreversible) + `autoboot.txt`/`tryboot_a_b` A/B
  `[fetched: Pi docs, rpi-eeprom #818 — CM5 GPT/tryboot needs a ≥64 MB first FAT]`. ArduPilot: the Zephyr HAL fork
  fits fine here (A76 + GBs RAM, full EKF3) — needs CM5 board files. Every Python service becomes C/C++.
- **CM5 Zephyr first-light card built (not run)** — `zephyr/cm5-firstlight/` (`make-card.sh`, README). Toolchain
  on this Mac: `~/zephyrproject` (Zephyr v4.5.0, **venv on brew Python 3.12** — pyenv 3.10 fails with
  `relative_to() 'walk_up'`), `~/zephyr-sdk-1.0.1` + aarch64 only; brew cmake/ninja/gperf. Zephyr's
  `rpi_5/bcm2712/swd` variant = console on **RP1 UART0 GPIO14/15** (right for a CM5 IO board; on the AeroNode
  carrier those pins are the GPS). Board defaults: 1 CPU, 512 KiB RAM, ACT LED = gio_aon 9. Spare CM5 only.
- **RP1 SPI0 → ICM-45686 on Zephyr (built, not run, 2026-12-03)** — `zephyr/cm5-firstlight/` (drivers/,
  app.overlay, src/imu.c). Zephyr 4.5 has **no RP1 SPI** and its `snps,designware-spi` driver **requires
  interrupts**, while bcm2712.dtsi routes **no RP1 IRQs** → wrote a polled DW-SSI driver (`aerosense,rp1-spi-poll`,
  GPIO CS, byte-at-a-time, timeouts). RP1 SPI0 = RP1 `0x40050000`, clk_sys 200 MHz `[fetched: Linux rp1.dtsi]` →
  Zephyr CPU `0x1f00050000` `[assumed by the UART0 0x40030000→0x1f00030000 analogy]`. Pinmux macros exist
  (`RP1_SPI0_SIO0_P10` etc.); RP1 GPIO bank `gpio0_0` must be set okay for cs-gpios. SSI registers are probed
  **lazily after a printed line**, not at boot — a stalled read must not eat the first-light banner.
  ICM-456xx data regs 0x00–0x0D are **little-endian** (unlike ICM-42688), temp 132.48 LSB/°C + 25. Stock Zephyr
  icm45686 driver links on top via `spi_rtio_iodev_default_submit` (private `drivers/spi/spi_rtio.h`) `[measured:
  trial build]`. `hal_tdk` now fetched in ~/zephyrproject. Next: run it on a spare CM5 + breakout.
- **W25N01GV AeroVault on Zephyr (built, not run, 2026-12-04)** — `zephyr/cm5-firstlight/src/vault.c`. **Use
  Zephyr's own `jedec,spi-nand` driver** (reset, ONFI param page, unlock, per-read ECC, cached bad-block table;
  `mikroe_flash_5_click` shield has the W25N01GV numbers) over the polled RP1 SPI driver — no new NAND driver.
  Lesson: **grep the pinned source tree before saying "Zephyr has no X"** (second time this thread). AeroNode vault =
  **RP1 SPI3** (`spidev3.0`): RP1 `0x4005c000` `[fetched: rp1.dtsi]`; **ALT8 on GPIO4 CSn0 / 5 SIO1(MISO) / 6
  SIO0(MOSI) / 7 SCLK** `[fetched: RP1 peripherals datasheet GPIO table]`; Zephyr rp1-pinctrl.h has **no SPI3
  macros** → raw `RP1_PINMUX(n, RP1_FUNC_ALT8)`. Zephyr's driver **never sets BUF** (assumes buffer-read; IT parts
  power up BUF=0) — our click board is IG, BUF=1 `[measured 2026-09-16]`; probe checks BUF before and after init.
  Kept the 09-16 Linux scar settings: **1 MHz + 300 us CS-high gap** (new `cs-inactive-delay-us` on our SPI
  binding; Zephyr has setup/hold only). NAND node is `zephyr,deferred-init` → kernel skips it at boot via
  `DEVICE_FLAG_INIT_DEFERRED` (still listed by `-t initlevels`! verify the flag byte, not the listing).
  Picolibc: EBADMSG = 77, not Linux's 74. ~~AeroVault sector layout/CRC lives in `vault2.py`, NOT in any local
  repo~~ — FOUND 2026-12-04, see next entry.
- **AeroVault v2 source = `ChrisAerosense/aeronode` `scripts/vault2/`** (Chris's private lane repo; pb-aero's key
  reads it — clone read-only to scratch, NEVER write/push). `Aerosense-Aviation/aeronode` (proposed prod repo,
  25 Nov) = "Repository not found" for pb-aero `[measured 2026-12-04]`. vault2.py last changed `614d0a7` (28 Nov)
  → identical to what F06 flew. Distilled spec: `docs/aerovault-v2-format.md` (recheck `git log 614d0a7..HEAD --
  scripts/vault2/` before trusting it). Key facts: 512-B sector `<2sIqH` (sync EB90, seq u32, base i64 µs
  monotonic, first u16, body 492), **CRC = zlib.crc32(0..507) LE @508 = Zephyr `crc32_ieee`** `[measured: host
  test]`; records `<BHh` (type, len, dt×100 µs), header never straddles; boxes run **page_mode via Linux MtdNand**
  (whole-page, once per erase) — Zephyr spi_nand is also whole-page → compatible. Ring: erase this block + next on
  entry; resume = next good block, seq top+2. Box vault SCLK: DEV-B 20 MHz, BB2 5 MHz (our 1 MHz/300 µs is the
  flying-lead rig's scar, not the boxes'). Pure-C reader `zephyr/cm5-firstlight/src/aerovault_fmt.h`, test
  `tests/aerovault_fmt/run.sh`.
- **AeroVault v2 ring writer ported to C (2026-12-04): `zephyr/cm5-firstlight/src/aerovault_ring.c`** (page_mode
  Writer + find_head + read_ring walk; `ring head|rec|read` shell). **Byte-identical to vault2.py** on 6 scenarios
  (images, op order, heads, records) `[measured: tests/aerovault_ring/run.sh, AERONODE=<clone>]`; negctl 6/6. SCAR:
  **vault2.py's dt = round(float secs / 100e-6) is float noise on exact 50 µs half ticks** — an integer
  half-to-even port disagreed on ~50% of them and broke byte parity; the port copies the double arithmetic (FPU on
  rpi_5). General lesson: to port Python byte-exact, port its float ops, not their "intent". Parity harness tip:
  scenarios must end with the Stop flush or the RAM tail looks like a lost record (both sides). The blob-less
  scratch clone has no checkout — read files with `git show <sha>:path`. Not run on CM5 silicon yet.
- **F06 vault dumps live on the company shared drive** (folder `aerovault_dumps` under F06_raw_pulls / F06_Flight*;
  DEV-B f02 file id `1AbmOeZlnhZ5DxtNIckYEwM9ALUHsZhCU`, BB2 f02 `1qCvE11pDVF8BDIY9gvMMAY3rWC1uKv99`, `.sha256`
  beside each). Not on this Mac by default; no Drive mount. Download route that worked: browser pane signed in,
  `navigate` to `https://drive.usercontent.google.com/download?id=<id>&export=download&confirm=t` → lands in
  ~/Downloads (`drive.google.com/uc?...` worked for small files, not for the 74 MB one). The Drive connector's
  download returns base64 into context — useless for MB-scale files. 2026-12-04: both f02 dumps decoded through the
  C reader = vault2.read_ring record for record, and = the GOLF paper's numbers
  (`zephyr/cm5-firstlight/tests/aerovault_ring/RESULTS-F06-2026-12-04.md`).

## Scar — porting float maths for bit parity: the compiler rewrites it twice (2026-12-04, VGSA port)

Porting `vgsa_callouts.py`'s 20 ms quaternion smoother to C (`zephyr/cm5-firstlight/src/vgsa.c`) for a byte-identical
trace. Two silent rewrites broke bit parity, each in the last ULP:
- **clang -O2 merges `sin(x)` + `cos(x)` into `__sincos_stret`, which rounds differently** from separate sin/cos in the
  same macOS libm `[measured: 2-ULP diff in q.z, all 6 first scenarios]`. Fix `-fno-builtin-sin -fno-builtin-cos`.
- **GCC defaults to `-ffp-contract=fast`** (fuses `a*b+c` into `fmadd`) and IGNORES `#pragma STDC FP_CONTRACT`
  (warns -Wunknown-pragmas). On vgsa.c that is 17 fmadds `[measured, aarch64-zephyr-elf-gcc 14.3]`. Fix
  `-ffp-contract=off` per file (`set_source_files_properties(... COMPILE_OPTIONS ...)`); check with objdump, and
  positive-control the objdump grep by building once with contraction on.
- Also: picolibc strict C17 has no `M_PI` (use `3.141592653589793` = math.pi bit for bit); `INFINITY` is float and
  trips `-Wdouble-promotion` in Zephyr's flags — the Mac build caught neither; **cross-build before claiming "builds"**.
- CPython ≥3.12 `sum()` is compensated (Neumaier); port plain sums only against 3.10/3.11 and say so.

## Scar — my own negative-control script counted setup errors as "caught" (2026-12-04)

`tests/vgsa/negctl.sh` v1 said "caught" whenever run.sh didn't print ALL PASS. In a shell without `AERONODE` exported,
run.sh exited on the missing variable and **all 10 mutants read "caught"**; two other mutants were really compile
errors (-Werror unused variable). The instrument failed toward the answer I wanted (§3). Fix: caught only on a real
`MISMATCH` line; anything else is ERROR = missed; the script itself requires AERONODE. Same root: run.sh's
`diff | head` under `set -e -o pipefail` aborted at the first mismatch, hiding the count — `|| true`.

## Scar — a failed `waf configure` left the build running on the old cache (2026-12-04)

Building the AP_HAL_Zephyr fork, `./waf configure` failed (SDK bin not on PATH: no `aarch64-zephyr-elf-ar`) and the
next `./waf plane` silently re-used the previous configure's cache, so the "fix" I had just made (full-path
`CROSS_COMPILE`) never reached CMake and the same error came back. waf does not refuse to build after a failed
configure. **Gate the build on configure's exit status and grep the cache (`build/c4che/<board>_cache.py`) for the
value you changed** before believing a rebuild tested it. Same family as §3 "own your instruments".

## Zephyr + ArduPilot (2026-12-04)

- **EKF3 as a library works:** NavEKF3 + AP_DAL on `HAL_BOARD_EMPTY`, fed Replay's DAL frames, needs no HAL port
  (`zephyr/ekf3-sizecheck/`). One core = 7.8 KB heap, 2 KB stack. The fork's "EKF3 needs 6–10 MB heap" is the whole
  vehicle, not the filter.
- EKF3 will not start a core without a GPS lag report (`RGPH`/`RGPI`, even a no-fix GPS), nor with the
  AP_DAL_Standalone example's empty `setup_object_defaults` (EK3_ENABLE stays 0).
- QEMU `-icount shift=4` time is synthetic (16 ns/instruction): never quote its µs as target speed.
- QEMU launched by `west build -t run` from a background shell sat at 0 % CPU with no output; running
  `qemu-system-aarch64 ... < /dev/null > file` directly works.
- AP_HAL_Zephyr fork: the command is `./waf plane` (its README's `./waf arduplane` is not a waf command);
  `CROSS_COMPILE` must be the **full path** prefix (Zephyr's cross-compile toolchain finds gcc only by it) AND the
  SDK bin must be on PATH (waf looks for `-ar`); waf needs `empy==3.3.4`, `pexpect`, `future`, `lxml` in the
  Python it runs under.
- AP_HAL_Zephyr on aarch64: Zephyr's common-libc malloc arena defaults to **16 KiB on MMU targets** (the fork's BVF
  has no MMU and gets all RAM); ArduPilot allocates via libc calloc, so set `CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE`.
  picolibc's errno is TLS on aarch64, so ArduPilot's own `int errno;` lines clash. The fork's waf final-link hook never
  fires for `./waf plane`; run `cmake --build build/<b>/zephyr_build --target all`. Details:
  `zephyr/ap-hal-zephyr-cm5/README.md`.
- **AP_HAL_Zephyr runs on aarch64 in QEMU** (2026-12-04). Run-time traps found: the mock IMU never called
  `_notify_new_*_raw_sample` (boot spins in gyro cal); picolibc errno is TLS but the `cross-compile` toolchain
  variant leaves Zephyr TLS off → data abort at 0x10 on first errno (set
  `CONFIG_TOOLCHAIN_CROSS_COMPILE_SUPPORTS_THREAD_LOCAL_STORAGE=y` + `CONFIG_THREAD_LOCAL_STORAGE=y`); a plane's EKF3
  never starts without a 3D GPS fix (`assume_zero_sideslip`) — feed one via `GPS1_TYPE=14` + `GPS_INPUT`.
- **hwdef.h defaults must precede its AP includes** (AP_Math/AP_Mission pull AP_HAL_Boards.h, which fixes them):
  my GPS type and HAL_MOUNT_ENABLED below them were silently ignored — the build "succeeded" either way. Check
  the effect in the binary (nm) or at run time (param read), not the define.
- Whole ArduPlane on Zephyr uses ~45 KB heap with EKF3 running; the fork's "EKF3 needs 6–10 MB" is folklore.
- **Parity against deployed Python: import it and fake only the world** (f10, 2026-12-04): run the module's own
  `main()` with fake `serial`/`paho` modules in `sys.modules`, a fake `time` on the module, patched `signal`, and
  `__defaults__` rewritten where a default arg bound `time.time` or a home path at def time. Never re-implement the
  reference's glue. Keep the fake's test paths out of `~` (save_coarse_pos defaults to `~/.config/...`).
- **Coverage counts find generator bugs the parity can't**: my NAV-PVT payloads were 78 B (the reader rightly ignores
  < 92) and my fake interleaved bytes mid-frame — both passed parity (both sides agree on garbage). Print per-path
  counts from the reference's trace and look at them before trusting a PASS; then mutants: 3 of 19 first passed, each
  a scenario gap (lengths 1025–2000 never drawn, time+position never both sent, a round fake clock hiding round(,6)).
- **picolibc `%.17g` is shortest-round-trip, not 17 digits** (`24.4` where glibc/macOS/Python print
  `24.399999999999999`). Same double; compare floats by bits across libcs. `%.1f`/`%.0f` and snprintf+strtod
  rounding did match Python's round() on aarch64 picolibc (tests/f10/qemu.sh).
- Zephyr v4.5: `CONFIG_RING_BUFFER=y` is DEPRECATED (it restores the legacy API); the slim `sys/ring_buffer.h` needs no
  Kconfig. RP1 UARTs have no IRQs in bcm2712.dtsi → poll; a 16-byte FIFO at 230400 fills in ~0.7 ms.
- A fake port's "next read is non-blocking" flag must be set only when that read will happen (read_now skips the read
  when in_waiting is 0) — a leaked flag silently skipped 50 ms of fake time.
- **AP_HAL_Zephyr's `delay_microseconds` busy-waited (`k_busy_wait`)** (2026-12-07, fixed in fork-fixes.patch). ArduPlane's
  main loop waits for each IMU sample there at PRIORITY_MAIN (8), so EVERY Zephyr thread at a lower priority (higher
  number) never ran, the idle thread included; nothing failed loudly. Found by gdb: the thread's `base.thread_state` =
  0x80 (QUEUED = ready, never scheduled) while `main` sat in `arch_busy_wait`. If a board thread "does nothing", check
  this first. ChibiOS and Linux sleep there; the fork now uses `k_usleep`.
- **ArduPilot refuses a MAVLink stream faster than 1.25 loop periods** (`GCS_MAVLINK::cap_message_interval`: refused if
  interval_ms*800 < loop_period_us). Plane's 50 Hz loop caps any stream at 40 Hz. The refused ask leaves the OLD rate,
  and only a STATUSTEXT "Requested rate for message ID n too fast" says so.
- Don't measure an IMU's rate from a ring's backlog at start: the oldest samples date from INS calibration (QEMU:
  390/s, then 1009/s steady). Take the rate when two windows agree.
- Picolibc's printf is integer-only by default: `%f` prints nothing useful without `CONFIG_PICOLIBC_IO_FLOAT=y`.
- Dump a QEMU global with the SDK gdb on the stub: `dump binary memory f &sym ((char*)&sym)+sizeof(sym)`. A symbol
  nothing references is gone from the ELF (gc-sections), so it can't be printed.

## `[measured]` 2026-12-04 — BB1 GPS interference check over the direct cable (Peter: "can you see any interference on the gps?")
BB1 on the Mac's USB Ethernet (en8): reach it at its ULA `node@fdbf:e1d0:e7be:74bc:57ab:fcc9:dc7b:e2e6` or bb1.local (both
answer; the Mac has no 192.168.144.x address). Identity proven by host key + hostname + Wi-Fi MAC 2c:cf:67:d4:8c:ff — **BB2 is a
disk clone of BB1, so the host key ALONE does not tell them apart; check the MAC.** Wi-Fi was down, so **BB1's clock read 26 Aug
2026** (no time source on the cable): every log line it writes then carries that date.
- **After a power cycle the DAN-F10N answers at 38400, not 230400**, so a poll at 230400 gets NOTHING (first run: 0 messages).
  `/home/node/gnss_rf_run.sh [baud]` (stops ArduPlane, runs the poller, trap restarts it) now takes the baud.
- New read-only poller `linux/aeronode-cm5-image/scripts/ubx_rf.py` (polls MON-RF, MON-SPAN, NAV-SAT, NAV-PVT; no position).
  **MON-SPAN IS supported on F10 SPG 6.00** (answers the 27 Nov `[assumed]`): two blocks, L1 centre 1579.5 MHz and L5 centre
  1189.5 MHz, span 64 MHz, 250 kHz bins, PGA 24 dB. Data: `linux/aeronode-cm5-image/rf/bb1_gps_spectrum_2026-12-04.csv`,
  spur finder `rf/spurs.py` (each bin against its ±2 MHz neighbours, so the band filter's own shape is not a "peak").
- Indoors, 0 satellites tracked, so **nothing about C/N0 or the weak-L1 question could be measured** — the spectrum only.
- MON-RF: jammingState **unknown** on both blocks (= the interference monitor is off/unreported, NOT "no jamming"),
  jamInd 13–17 (low: no strong CW), noisePerMS L1 85–86 / L5 45–53, **agcCnt 4464 (54.5 %) identical on both blocks in all 12
  reads** — same "constant AGC" pattern as BB2's 6.8 % logs; distrust until a changing input moves it.
- Narrow spurs (over neighbours): **L5 block 1187.75 MHz +15.9 dB** (the same ~1188 MHz spike ALFA saw on BB2 → board-made, not
  the room), 1199.75 +10.6, 1215.75 +7.6, 1174.75 +6.3; **L1 block 1599.75 +10.5, 1565.75 +10.3, 1549.75 +4.3**. Nothing narrow
  at L1 1575.42 itself. Every peak sits on a .75 bin: either the true lines are at whole MHz with a −0.25 MHz bin-convention
  offset `[assumed]`, which fits two clock families: **25 MHz × 47/48/62/64 = 1175/1200/1550/1600** (Ethernet PHY clock?
  the cable was in) and **54 MHz × 22/29 = 1188/1566** (CM5 crystal?) — both `[assumed]`, 1216 unexplained.
  Test it by A/B, not by arithmetic: Ethernet unplugged, PCIe/Hailo off, outdoors with satellites.

## `[measured]` 2026-12-05 — BB1 GPS OUTDOORS (Peter outside, BB1 still on the Mac's Ethernet cable; sky view not described)
- Receiver again at **38400** after boot (230400 silent; the wrapper now retries 38400 automatically when 230400 is empty).
- Fix: 3D, 9 then 16 SV, hAcc 12.9 then 10.3 m. **Strongest C/N0 33–34 dB-Hz** on every constellation (GPS 33, GAL 33,
  BDS 33) — open sky usually puts the best satellites in the mid-40s `[assumed]`, so still ~10–15 dB low, as on 27 Nov.
- **NAV-SIG (added to ubx_rf.py today): L1 and L5 are EQUALLY weak.** Locked: L1 17 signals top 33, L5 13 signals top 32;
  13 satellites with both: L5 − L1 median −1 dB (range −13…+4). The only in-band spur is in L5 (1174.75 MHz), none in L1,
  yet L1 is just as low → **the narrow spurs are probably NOT the cause of the weak signal** `[inferred]`; suspects shift to
  what hits both bands alike: the on-board antenna's gain/placement/ground, or broadband noise.
- Spectrum outdoors: the same spurs at the same frequencies (1187.75 +18.5, 1199.75 +14.1, 1174.75 +11.5, 1215.75 +7.1;
  L1 1565.75 +12.8 at the SAME absolute level 34.4 as indoors) → board-made, confirmed. 1599.75 weaker (+4.9 vs +10.5).
  L5 PGA went 24 → 27 dB outdoors and L5 AGC 4464 → 5022, so **the AGC field does move** (L1 stayed 4464 both days);
  spectrum values are after the PGA, so subtract it before comparing levels across scans.
- Data: `rf/bb1_gps_spectrum_2026-12-05_outdoor.csv`. jamInd 18–19, jammingState still "unknown" (monitor off).

## `[measured]` 2026-12-05 — CPU LOAD KILLS ~8 dB OF GPS SIGNAL on BB1 (Peter: "under cpu load the signals got significantly worse")
A/B/A outdoors (`scripts/gnss_load_ab.sh` on BB1: idle scan, 4 × `sha256sum /dev/zero` for 20 s + scan, idle scan; load always
killed by trap; 1500 MHz, never throttled, 47 → 54 °C). No Hailo on BB1's PCIe (lspci shows only RP1), so the Hailo/U3 load is NOT it.
- **C/N0 top 34/35 idle → 25 under load → back to 35.** Same satellites, paired: L1 drops 7–9 dB (median 8.5; GPS24 only 2.5, weak at idle), **L5 drops
  4.5–8.5 dB (median 7)** [corrected 2026-12-05: was "4.5–9, ~8"; load minus mean of the two idle scans] — both bands alike. hAcc 8–12 m → 14 m. Fix held (3D, 14 SV).
- MON-RF under load: L1 noisePerMS 80–86 → **107–116**, L1 AGC 54.5 → 43.1 %, **L1 PGA 24 → 19 dB**, L5 PGA → 22, AGC 50 %;
  jamInd FELL (15–23 → 9–10): broadband, not CW. All back to idle values afterwards.
- MON-SPAN with the PGA subtracted `[assumed comparable]`: **L1 in-band +6 dB, L1 out-of-band +4 dB, L5 in-band +3…6 dB** under
  load; the narrow spurs did NOT grow. → **A broadband noise rise tied to CPU load**, i.e. the CM5's own supply/compute
  (on-module PMIC core buck ~16–20 mm from the GPS, SoC/DDR) `[inferred]` — and it also fits the idle deficit being on both bands.
- Data: `rf/bb1_gps_spectrum_2026-12-05_load_{A_idle,B_load,C_idle}.csv`. Next: repeat at lower CPU clock / fewer cores to see if it
  scales; external antenna on a cable (if the drop vanishes, it is radiated into the on-board antenna); shielding can over the CM5 PMIC.

**`[repo]` 2026-12-07 — BB1's USB-C J1 IS a USB 2.0 data port to the CM5; only software makes it host-only.**
Traced on `~/Downloads/Schematic for Aeronode HW ver 0.0.2 rev 1.PDF`, read from the text layer AND checked on the
rendered sheets 1 and 5 (this PDF has real text, unlike UG-2017). J1 (CUI UJ31-CH-31) A6/B6 → `USB2_D_P`, A7/B7 →
`USB2_D_M` → CM5 pins **105 (USB2 D+) / 103 (USB2 D−)**, direct, no series part = the dwc2 OTG controller
(`usb@480000`, the rpiboot port). Same nets also reach: BQ25798 D+/D− (BC1.2 detect) through **R4/R6 0 Ω links**, and
TVS1 TPD4EUSB30. `USB_OTG_ID` (pin 101) pulled up, R34 to GND **not fitted**. USB3_1 D± goes to the M.2 slot, not J1;
USB3_0 unconnected. On the box (`[measured]` same day): `config.txt [cm5] dtoverlay=dwc2,dr_mode=host`, no UDC, no
gadget; `rpi-usb-gadget` 1.0.6 installed, service disabled. So a Mac on J1 sees nothing because both ends are hosts.
Gadget mode = dr_mode=peripheral (or otg) + rpi-usb-gadget + reboot. `[assumed]` the charger's BC1.2 detection on the
shared D± at plug-in doesn't upset enumeration — untested; if it does, R4/R6 are the place to cut it.

**`[measured]` 2026-12-07 — BB1 switched to USB gadget mode (Peter: "Yes, switch it").** Backup
`/boot/firmware/config.txt.bak-usbhost-20261207`; the `[cm5] dtoverlay=dwc2,dr_mode=host` line is commented out and
`sudo rpi-usb-gadget on` appended `dtoverlay=dwc2,dr_mode=peripheral` under the last `[all]` + `g_ether` in
modules-load; `rpi-usb-gadget-ics` enabled (usb0 shared 10.12.194.1/28). After reboot: UDC `1000480000.usb` present,
g_ether bound — but state **`not attached`** with BB1's J1 "direct to the Mac". Charger at the same moment:
VBUS_PRESENT=1, PG=1, VBUS ≈5.16 V, **BC1.2 result "unknown adapter"** (0x1C=0xEA), not SDP. A real host port on
D+/D− should classify SDP/CDP, so the D± pair isn't reaching the Mac — first suspect a charge-only cable. Revert:
copy the backup over config.txt, `sudo rpi-usb-gadget off`, reboot. LAN SSH unaffected throughout.
**CORRECTION, same day:** the "unknown adapter → data pair not reaching the Mac" inference above was WRONG. The
cable carries data (Peter's phone enumerated on it), and the charger still reads "unknown adapter" while BB1
enumerates. `[measured]` replug watch, 1 s polling both ends: the Mac lists **"Raspberry Pi USB Gadget@01100000"
at 11:14:27 and drops it by 11:14:29**, then never re-enumerates. BB1 dmesg shows a fresh high-speed enumeration
(address 1) at that moment. **BB1's UDC state stays `configured` after the drop and after unplugging**, because the
CM5's dwc2 has no VBUS sense here, so `state` is not a link indicator on BB1. Leading suspect `[assumed]`: the
BQ25798's BC1.2 detection driving the shared D+/D− during the first ~2 s (schematic's own note). Proposed test:
stop bq25798-logger, REG11 0x50→0x10 (AUTO_INDET_EN off; bit map confirmed in bq25798_logger.py), replug, then
restart the logger (it re-applies 0x50). **Blocked by the auto-mode classifier as a charger register write; needs
Peter's explicit OK.** Fallback suspect: g_ether's RNDIS-first config on macOS (try ECM-only via configfs).
**`[measured]` BC1.2 ruled out, same day (Peter approved the test).** Logger stopped, REG11 0x50→0x10
(AUTO_INDET_EN off), replug: the Mac still listed "Raspberry Pi USB Gadget" at 11:18:04 and dropped it by 11:18:05,
the same as with detection on. Restored REG11=0x50 and the logger is active again. Next suspect: macOS + g_ether's
RNDIS-first composite → try a configfs ECM-only (or NCM) gadget.
**`[measured]` RNDIS ruled out too, and the real cause found on the Mac side (same day).** A runtime ECM-only
configfs gadget (`/sys/kernel/config/usb_gadget/bb1ecm`, 1d6b:0104, "BB1 ECM"; g_ether unloaded; a reboot brings
g_ether back) dropped the same way: listed 11:24:40, gone 11:24:41. Then **macOS's port controller state**
(`ioreg -r -c AppleHPMInterfaceType10 -l`): BB1's port `Port-USB-C@3` is ConnectionActive=Yes, but
**TransportsProvisioned/Active = ("CC") only, with no USB2**, while the hub on Port@2 has ("CC","USB2"). The partner
answers USB PD as **SOPMfgString "SouthChip"** (SOP PID 0x1076), ConnectionCount 50. So the Mac drops the data
transport after the PD exchange, not because of the gadget or the charger. `[assumed]` mechanism: the PD sink
reports it isn't USB-communications-capable (or the PD flow resets), so macOS de-provisions USB2. Which part on
BB1/CM5 is the "SouthChip" PD sink isn't established. Workaround to test: connect through a path with no PD (USB-A
port + A-to-C cable, e.g. on the hub). `ioreg -r -c AppleHPMInterfaceType10` is the instrument for "why does the
Mac drop a USB-C device"; the macOS unified log isn't readable from this shell (`log show` returns nothing).
**`[measured]` CONFIRMED, same day: over USB-A (Peter's hub, A-to-C cable, so no PD) BB1 enumerates and stays.**
"BB1 ECM@02140000" stays listed, the Mac gets `en9` 10.12.194.5 by DHCP from BB1, ping 10.12.194.1 is about 1.1 ms,
and SSH works. **10.12.194.1 is rpi-usb-gadget's fixed address, shared by every Pi gadget**, so known_hosts may hold
another Pi's key ("Host key verification failed"). The key there was BB1's (SHA256:B60POIg6…+Lms); connect with
`ssh -o HostKeyAlias=bb1.local node@10.12.194.1`, and don't `ssh-keygen -R`. Direct USB-C to the Mac still fails
(the PD de-provisioning above). The ECM-only gadget is runtime only; after a reboot g_ether (RNDIS+ECM) returns,
untested over USB-A.
**`[measured]` Stock setup verified after a reboot, same day.** After a reboot, rpi-usb-gadget's g_ether (2 configs)
enumerates over USB-A and **stays**; macOS picks the ECM config (`AppleUserECM` DriverKit), so RNDIS was never the
problem. **Boot race:** with BB1 booting while plugged in, the Mac's DHCP fires (~11:27:47) before BB1's
NetworkManager has switched usb0 to shared mode and started dnsmasq (~11:27:54), so the Mac sits on 169.254.x
and doesn't retry for minutes. A replug fixes it, or from BB1:
`echo disconnect > /sys/class/udc/*/soft_connect; sleep 2; echo connect > …` → en10 10.12.194.11, ping ~0.9 ms, SSH OK.
Plugging in after BB1 has booted has no race. g_ether's MACs are random on each boot (the modprobe conf sets no
host_addr), so the Mac's interface name may change (en9 → en10).

**`[measured]` 2026-12-07 — BB1's BLUE LED WORKS NOW (Peter: "Saw blue").** Blue-only via LP5815 0x2D, 5 s at
DC 50h (~8 mA) then 5 s at C8h (~20 mA), FLAG 40h = 01h (POR only). This supersedes the 2026-11-17 "BLUE DOES NOT".
What changed in between isn't recorded (rework, reseat, or the LED edge damage the schematic warns about); ask Peter
if it matters. Test procedure: stop `led-gps-status` (system unit) first, because it owns the LED, then restart it.

**`[measured]` 2026-12-07 — rpiboot works on BB1 (over USB-A through Peter's hub).** rpiboot was built on the
Mac from raspberrypi/usbboot@2a2d584 (`~/Documents/GitHub/usbboot`, 266 MB clone; needs brew `pkgconf` + `libusb`;
plain `make`, no sudo). `./rpiboot -d mass-storage-gadget64` picked up BB1 in boot mode at once (Peter had already
fitted J4/nRPIBOOT and power-cycled it), loaded the second stage, and the eMMC appeared as **disk4, 31.3 GB: bootfs
FAT 537 MB + Linux 30.7 GB**. Confirmed as BB1 from bootfs (`root=PARTUUID=53a715dc-02`, our `bb-usb0-off` +
`dwc2,dr_mode=peripheral` lines). Read only, then `diskutil eject disk4`. macOS auto-mounts bootfs read-write, so
never let Finder "Initialize" the ext4 partition. Gotcha: an `ssh … poweroff` to a box already in rpiboot hangs
for 2 min (no network); check the USB tree first.

**`[measured]` 2026-12-07 — AeroIMU + AeroVault reconnected (Peter), bb_check 14 pass / 2 warn / 2 fail.**
AeroIMU ICM-45686 on SPI0 PASS: |a| 0.993 g, z −0.992 (upside down vs 11-17's +1.001), gyro ≤0.5 dps, 27.4 °C.
AeroVault on SPI3 PASS: JEDEC EF AA 21 (W25N01GV), read only. **Neither is on I2C**, so an I2C scan can't find them.
I2C-1, 3 scans identical: **2d 34 48 6b 77**. **REGRESSION: the BMP581 at 0x46 (CHIP_ID 0x50 on 11-17) no longer
answers** (0x46/0x47/0x76 reads fail), and the MMC5983MA at 0x30 is still silent (known since 11-17). bb_check's
baro FAIL is partly its own 0x76 assumption, but 0x46 is genuinely gone. Cause unknown; a desk can't measure it.
ArduPlane was active but held no spidev/i2c fds, so bb_check's IMU power toggle didn't disturb it. Clock: system
time 2026-08-26 at that boot (no NTP yet, RTC also wrong). Charger: VBUS absent, on battery.

### 2026-12-07 — BB1 GNSS: external L1 antenna removes the CPU-load loss [measured]
Peter fitted an external L1 active antenna on J13 (u.FL). Selected with `sudo pinctrl set 34 op dh` (GPIO34 =
GPS_AntSel, high = external). **Runtime only: it reverts to internal on reboot.** Same sky, back to back, top L1 C/N0:
internal 33 dB-Hz (12/18 L1 locked, hAcc 16.7 m) vs external 49 (17/18, hAcc 4.2 m), so about **+16 dB**.
A/B/A load test (`gnss_load_ab.sh`, 4× sha256sum), top L1 C/N0:
- external: idle 49/47 → load 48/47 → idle 48/47. noisePerMS 110 flat, AGC 54.5 %, floor 19.4→19.6 dB. **No loss (≤1 dB).**
- internal control, same session: idle 34 (15/18 locked) → load 27 (6/18 locked, hAcc 9.3 m) → idle 33. **About 7 dB loss**,
  matching the −8.5 dB median of 5 Dec.
Conclusion: the CPU-load noise gets in through the on-board antenna (radiated coupling near the CM5), not through the
receiver's conducted path or supply. L5 doesn't lock on the external antenna (it's L1-only), so L5 can't be judged.
Higher external noisePerMS (108–110 vs 78–89) is the active LNA gain, not interference.
CSVs: `linux/aeronode-cm5-image/rf/bb1_gps_spectrum_2026-12-07_{ext,int}_*.csv`.

### 2026-12-07 — BB1's CM5 on the BB3 AeroNode board: GNSS gets no satellites [measured]
Peter moved BB1's CM5 (hostname still bb1, `node@bb1.local`) onto the BB3 board. From boot to 7 min uptime: on both
antennas, fixType 0, 0 locked, C/N0 0. The internal-antenna spectrum is the same shape and level as BB1's board, within
about ±2 dB, so there's no in-band interference and the front end is alive. With GPIO34 high (external), AGC is 86 %
against 61 % on internal, which looks like no antenna or no active-antenna feed on BB3's J13 [assumed]. Cause of "no
sats" is unknown: the board's position/sky view, or the antenna/feed path on BB3. The load test can't run without a fix.
Left at GPIO34 low (internal). Spectrum: `rf/bb3_gps_spectrum_2026-12-07_int_nofix.csv`.

### 2026-12-07 — Sensor check, BB1's CM5 on the BB3 board [measured]
I2C-1, 3 scans identical: **2d 34 46 48 6b 77**. The BMP581 at 0x46 is back (CHIP_ID 0x50), so this morning's "0x46 dropped
off" was BB1's board, not the CM5. The MMC5983MA at 0x30 is still silent; BB3's board doesn't have it answering either.
bb_check (in /home/node/aeronode/scripts/bb): 12 pass, 2 warn, 4 fail. Baro FAIL is its 0x76/BMP390 assumption. Mag FAIL.
**AeroIMU (SPI0 WHO_AM_I 0x00 ×5) and AeroVault (SPI3 JEDEC 00 00 00) don't answer.** A raw spidev read gave the same.
Most likely the two flexes (J11, J12) aren't moved to BB3 yet [assumed]. Ethernet J7: a Pixhawk 6X is sending to
192.168.144.1:14550.
**Update (13:18, flexes fitted):** Peter plugged AeroIMU (J11) and AeroVault (J12) into BB3. AeroIMU WHO_AM_I 0xE9 ×3,
|a| 1.009 g (z −1.008), gyro ≤0.2 dps, 29.9 °C, PASS. AeroVault JEDEC EF AA 21 ×3, PASS, read only. I2C unchanged
(2d 34 46 48 6b 77). bb_check 14 pass / 2 warn / 2 fail. The fails are baro (script expects a BMP390 at 0x76; the real part is
the BMP581 at 0x46) and the MMC5983MA at 0x30 (silent on both boards).

### 2026-12-07 — Our drivers under the AP_HAL_Zephyr ArduPlane (`zephyr/ap-hal-zephyr-cm5/`) [measured]
Peter: "lets go with 2", GPS route "f10.c, feeding ArduPlane". CM5 image builds with ArduPilot's Invensensev3 on our
polled RP1 SPI driver and f10.c → GPS_INPUT → HAL loopback SERIAL2. QEMU runs the GPS chain on a generated F10. Scars:
- **A PL011 without `interrupts` in DT gets Zephyr's no-IRQ API** (`pl011_driver_api_noirq`), so every `uart_irq_*`
  call is a silent no-op. The fork's interrupt-only UART driver therefore could neither send nor receive on the CM5's
  RP1 UARTs. It "worked" only because QEMU's PL011 has an IRQ. Check the driver API a node actually gets, not the
  Kconfig (`UART_INTERRUPT_DRIVEN=y` was on the whole time).
- **CMake source properties set in a subdirectory don't reach a target defined in the parent.** Needs
  `set_source_files_properties(... TARGET_DIRECTORY app ...)`. Found only because a missing `-DGPS_SYNTH` broke the
  link; the lost `-ffp-contract=off` beside it would have stayed silent.
- **A mutant whose sed pattern no longer matches is the original code, and reports "MISSED".** After a refactor two
  mutants went stale. `run.sh` now fails loudly when a mutant leaves the source unchanged. Also: mutants scored
  against a failing base all look "caught". Fix the base first, then read the mutant table.
- pymavlink decodes an untrimmed MAVLink 2 payload happily. To check framing, compare bytes with pymavlink's own
  `pack()`, not just a decode.
- ArduPilot drops a MAVLink message whose (sysid, compid) equals its own as an echo; inject as compid 220 (GPS).
  It forwards that component's broadcasts to SERIAL0, so the GCS sees our GPS_INPUT and STATUSTEXT.

### 2026-12-07 — I2C sensors + the I2S mic in the CM5 ArduPlane image [measured on host + QEMU; nothing on RP1]
Peter: "add the i2c sensors and the i2s mic"; rulings: BMP581 + MMC5983MA into ArduPilot's drivers; CO/charger/BME690
1 Hz -> vault EVENT + GCS NAMED_VALUE_FLOAT; mic FLAC as BB2; no hardware yet. Scars:
- **BB2 runs Debian trixie, Python 3.13: `sum()` of floats is Neumaier-compensated (since 3.12).** A plain C loop
  disagreed with co_logger's averaged volts in the last bits. A C port of a Python float sum must compensate the same way.
- **The BME690 datasheet's float humidity formula is not Bosch's API's** (the datasheet *integer* form agrees with the
  API). Port from BME690_SensorAPI v1.1.0, not from the datasheet float pseudo-code; BME68x formulas differ again.
- **Checks that compare against an integer reference need a resolution-derived tolerance, not a looser one.** RH
  outliers came from T quantisation + cancellation in synthetic calibrations: evaluate the reference at the integer T,
  gate on the sensitivity factor. Earlier, two mutants looked "caught" only because that check was failing (corrected).
- **An encoder that picks the cheapest path can hide a mutant on a path it never picks** (FIXED order 4 was never
  chosen). Assert the test reached every path (constant, verbatim, fixed1-4, rice, rice2) before scoring mutants.
- **A polled DW I2S reader must not take Linux's half-FIFO threshold.** Reading th frames per RXDA leaves up to th-1
  behind, so the slack before an overrun is depth-th+1. Linux's depth/2 (fine for DMA) gave overruns at a 100 us poll
  in the register model; depth/4 keeps 13 of 16 frames (270 us). The test's "must not overrun" bound is the design's,
  not the driver's own th, or a th mutant moves the goalposts with it.
- **`gen.py > committed_file` truncates the file when gen.py fails.** It happened to `aerovault_layout_apz.h`. Write to
  a scratch file, then copy.
- zsh does not word-split an unquoted `$args`: a test loop passed one argument and printed usage. Use `${=args}` or bash.
- Installed into `~/zephyrproject/.venv`: scipy 1.18.1, soundfile 0.14.0 (libsndfile 1.2.2), for BB2's Decimator and
  vault2.decode_audio in `tests/mic`.
- **Konnect `update_pcb_from_schematic` refuses a net rename on routed copper** (`routed_pad_net_change`) and any
  footprint with no schematic link (`reference_identity_conflict`); it has no label-rename or netclass-pattern-delete
  tool either. Rename = delete+add each label at the same x/y/rotation. For the PCB, KiCad's own F8 dialog handles
  both (renames tracks/vias with the net; "re-link by reference" fixes unlinked footprints) — but **save its report
  and read every line first**: it also applies symbol attributes (it would have stripped J12's exclude-from-BOM).
  Drive it with computer use: KiCad's canvas and menus ignore background clicks, so it needs full-screen control.

### 2026-12-09 — EKF3 library built for the ESP32-S3 (`zephyr/ekf3-sizecheck/RESULTS-ESP32S3-2026-12-09.md`) [measured: build only]
Peter: ArduPilot is wanted for AHRS/airspeed, no servos/RC; "Yes, trial build" on an ESP32-S3. Result: 347 KB image,
209 KB DRAM incl. a 160 KiB arena+stack; EKF3 single precision (ArduPilot's esp32.h does the same). Scars:
- **CMake de-duplicates repeated compile options, splitting `-include <file>` pairs.** A second `-include` from another
  module (Espressif's zephyr_compat.h) made ours vanish: "cannot specify -o with multiple files". Use `SHELL:-include x`.
- **Our HAL_BOARD_EMPTY EKF3 builds are single precision** (HAL_WITH_EKF_DOUBLE undefined -> 0). Prove precision from
  the symbol (`CovariancePrediction(Vector3<float>*)`), not from the config you think you set.
- The Xtensa link kept ArduPilot callers (Location, custom rotations) that AArch64's gc dropped: Xtensa-only panic
  stubs (`src/shim/xtensa_unlinked.cpp`). Why it keeps them is not proven.
- Installed: esptool 5.7.0 (venv), hal_espressif module + blobs, SDK toolchain xtensa-espressif_esp32s3_zephyr-elf.

### 2026-12-09 — ESP32-S3 box RAM check (`zephyr/ekf3-sizecheck/RESULTS-ESP32S3-RAM-2026-12-09.md`) [measured: build only]
- **The temp-folder cleanup ate the APZ fork's checkout** (old scratchpad: no .git, Tools/ardupilotwaf gone) and
  emptied the aeronode clone. Rebuild the fork from upstream + `fork-fixes.patch`; never treat a scratchpad as storage.
- **ArduPilot's AP_HAL_Empty does not compile against current ArduPilot** (abstract Scheduler/Util, old HAL ctor).
  For build-only checks use a HAL of nullptr drivers + a Util (`src/ahrs_main.cpp`, `src/main.cpp`).
- **ESP32-S3 IRAM and DRAM are one SRAM**: `.dram0.dummy` reserves IRAM's share inside DRAM, so `dram0_0_seg` used is
  the whole internal budget. Don't add IRAM on top.
- Zephyr's Wi-Fi/BT drivers reserve their heap at build time (HEAP_MEM_POOL_ADD_SIZE_ESP_WIFI 51,200,
  _ESP_BT 25,600): static numbers include it. Wi-Fi/BT/TLS need modules mbedtls + tf-psa-crypto; FAT needs fatfs.
- LIMA's own C holds 642 KB static on the CM5 (rings sized for 2 GB) — check before porting anything to a small MCU.

### 2026-12-09 — collector box phase 1 (`zephyr/esp32-box/`) [measured]
- **`tail -f LOG | grep -q` never returns once the writer goes quiet** (tail only dies on its next write). To wait on
  a QEMU log, poll the file (`until grep -q ... LOG; do sleep 1; done`). Cost one 10-minute hang.
- **Zephyr's RAM disk on qemu_cortex_a53 maps its buffer again into the kernel VM window**: a 16 MiB disk needs
  `CONFIG_KERNEL_VM_SIZE` > image + disk (64 MiB) and `CONFIG_MAX_XLAT_TABLES=64`, else k_panic in
  k_mem_map_phys_bare before main (no output at all).
- ArduPilot headers poison double `sin()` etc. (`DO_NOT_USE_DOUBLE_MATHS`) in any C++ file that includes them.
- `vm_pyround` (cm5-firstlight vault_mav.c) returns x unrounded when x*10^nd >= 2^52; Python still rounds. Harmless
  for vault values, fixed in esp32-box's `cs_pyround` (printf+strtod path). Python json escapes DEL as \u007f.
- `CONFIG_SD_STACK` has no prompt: set `CONFIG_SDMMC_STACK` (or MMC_STACK) instead.
- **Mutant patterns in run.sh: write `&` bare, never `\&`** (python string edits leave the backslash and the mutant
  silently "does not apply"). Hit twice; run.sh reports NOT APPLIED, so read its output, not just the count.
- A stream's rate measured across a vault writer restart overshoots (the V2_RATES gate restarts too): measure per run.
- cm5-firstlight's `struct av_guard` is 16.6 KB, fixed at AV_MAX_BLOCKS whatever the ring's size: count it on an S3.
