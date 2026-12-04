# VGSA on Zephyr: the C port and its parity test (LIMA, 2026-12-04)

`src/vgsa.c` / `src/vgsa.h` are a pure-C port of the cue box's VGSA layer as aeronode runs it:
`scripts/cues/vgsa_callouts.py` and `scripts/cues/stall_recovery.py` at **9cb11b7** (2026-12-04, the
stall-recovery hold from GOLF's F06 review). Those files are themselves BRAVO's deck (aerosync `law.ts` /
`controller.ts` / `engine.ts`) with the default Sound settings.

## What's ported

| Python | C | What it does |
|---|---|---|
| `vario_voice_law`, `voice_gap_s`, `clip_gain` | `vgsa_law`, `vgsa_voice_gap_s`, `vgsa_clip_gain` | ±5° roll/pitch → the word that names the correction. The repeat gap is 2.5 s, falling on a cube curve to 1.0 s at 90°. |
| quaternion maths + `smooth_alpha` | `vgsa_euler_deg_to_quat`, `vgsa_quat_to_euler_deg`, `vgsa_qslerp`, `vgsa_smooth_alpha` | The 20 ms one-pole slerp smoother the law reads |
| `VoiceArbiter` | `struct vgsa_arbiter` | One clip at a time, DSMA first. A caution is held ≤ 1.5 s; STALL is held until it plays. VGSA starves out after 2.5 s. Round robin between the axes. |
| `VgsaCallouts` | `struct vgsa_callouts` | The gates (NO_DATA, SIGNAL_LOST after 2 s unchanged, GROUND ≤ 8 m), the hard mute, and `pitch_hold` |
| `StallRecovery` | `struct stall_recovery` | The recovery is over when the nose has dropped below −2° and then held level for 2 s, never before 5 s. It also ends at 12 s if the nose never dropped, and at 20 s regardless (the cap). |
| `DsmaEvents` | `struct vgsa_dsma_events` | The ABOUT TO STALL beep on a new `imminent_seq`, and feeding the ladder (airborne, `cue ?? speed`, mute while learning, quiet rungs) |

**Not ported:**
- DELTA's `CalloutLadder` (aerosim `bridge/cm5/dsma_cues.py`). It is a callback here (`vgsa_ladder_fn`).
  `ChrisAerosense/aerosim` returns "Repository not found" to pb-aero, so there is nothing to port it from.
- The DSMA margin maths, the tone, WAV playback and the beep's samples.

On the CM5 `vgsa.c` is compiled into the app but nothing calls it yet. It needs an attitude source and an
audio path, and `rpi_5` has neither.

## The test

```bash
AERONODE=<clone of ChrisAerosense/aeronode> ./run.sh          # SEEDS=20 → 40 scenarios
AERONODE=<clone> ./negctl.sh                                   # 10 mutants, each must fail
```

**How `run.sh` sets up.**
- It takes the two Python files and the deck's eight WAVs from the clone at the pinned commit with `git show`.
  Nothing is written there.
- The clip durations come from those WAVs, through the Python's own `clip_durations`.

**What each scenario holds** (`ref.py gen`), at 50 Hz:
- direct checks of the law, the gap and the quaternion maths on exact edges: ±5.000°, ±0, ±90°, 180°, a yaw of −0.0;
- an attitude random walk, with freezes, no-data gaps, dt clamps, repeated instants and ground/air transitions;
- three stall shapes: nose drops, never drops, wobbles to the cap;
- DSMA messages: sequence steps and resets, learning wind, quiet rungs, repeated ticks;
- direct offers, cuts, `clip_ended` and timing resets.

**What is compared.** `ref.py py` drives the Python the way `cue_player.py` does (`block()`, `dsma()`).
`test_vgsa.c` drives the C the same way. The two traces must be **byte-identical**, and they print every
value with `%.17g`, so the smoothed attitude must match bit for bit:
- the clips started, the gate and its reason;
- the smoothed roll/pitch and the quaternion;
- every arbiter note;
- the recovery state;
- DSMA events and the ladder's inputs.

`FakeLadder` is a stand-in with the ladder's call shape, written identically on both sides. It tests the
plumbing, not DELTA's rules.

### Results `[measured]`, 2026-12-04, macOS arm64, Python 3.10.18

- **40 of 40 scenarios identical**: 111,117 trace lines and 1,153 ticks that started a clip.
- **Every rule was reached** (`run.sh` prints the counts):
  - 3,726 SIGNAL_LOST, 11,304 NO_DATA and 8,768 GROUND ticks;
  - 503 held DSMA words: 128 replaced, 20 dropped behind a held STALL, 22 dropped after 1.5 s, 171 dropped by a hard mute;
  - 450 beeps and 123 stall events;
  - recoveries ending at the cap, nose-level, and with no drop.
- **The negative controls caught 10 of 10 mutants:**
  - the threshold `>=` changed to `>`;
  - the round robin inverted;
  - no starvation;
  - the hold 1.6 s instead of 1.5 s;
  - the first attitude counted as a change;
  - the recovery hold 1 s instead of 2 s;
  - buffet passed to the ladder on the ground;
  - a beep on the ground;
  - a −0.0 yaw kept as −0.0;
  - a build that merges `sin`+`cos`.

  A mutant counts as caught only when the parity test reports a mismatch. A build or setup error counts as
  missed.
- **CM5 build** (`west build -b rpi_5/bcm2712/swd`, GCC 14 + picolibc): it builds with no warnings from
  `vgsa.c`. Its object code has **0** fused multiply-adds and calls `sin`/`cos` separately. As a positive
  control, the same compile with GCC's default `-ffp-contract=fast` emits **17** fused multiply-adds.

## Two things that would silently break parity

1. **clang merges `sin(x)` and `cos(x)` into one `__sincos_stret` call at -O2, and that call rounds
   differently** from separate `sin`/`cos` in the same macOS libm `[measured]`. The first run differed in the
   2nd ULP of the quaternion's z. That was enough to differ, though not enough to change a word in 3 seeds.
   **Fix:** `-fno-builtin-sin -fno-builtin-cos`, in both `run.sh` and `CMakeLists.txt`.
2. **GCC contracts `a*b + c` into `fmadd` by default** (`-ffp-contract=fast`), and ignores
   `#pragma STDC FP_CONTRACT`. **Fix:** `-ffp-contract=off` on `vgsa.c` (the build line above shows the 17 → 0).

Also note that CPython ≥ 3.12 `sum()` uses compensated summation. The C does plain left-to-right sums, as 3.10
and 3.11 do. If the box moves to 3.12, re-run this test.

## What this does NOT show

- **That the CM5 gives the same bits.** Zephyr uses picolibc's `sin`/`cos`/`acos`/`atan2`/`exp`/`pow`, and the
  box's Python uses glibc's. A last-bit difference in the smoothed attitude can only change a word when the
  attitude sits on the 5° threshold to the last bit.
- **That the cue is right for a pilot.** Parity with the Python proves the port, not the law (CLAUDE.md §10).
- **DSMA's ladder, the margin maths, and any audio.**
