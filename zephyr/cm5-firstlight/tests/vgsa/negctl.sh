#!/usr/bin/env bash
# Negative controls for tests/vgsa/run.sh: each mutant of src/vgsa.c (or of its build flags) must make the parity
# test FAIL. A mutant that passes means the scenarios don't reach that rule.
#   AERONODE=<clone> ./negctl.sh
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../../src"
: "${AERONODE:?set AERONODE to a clone of ChrisAerosense/aeronode}"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
caught=0; missed=0
try() {  # name, sed expression on vgsa.c ('' = none), [FPFLAGS]
  rm -rf "$T/src"; mkdir -p "$T/src"; cp "$SRC/vgsa.c" "$SRC/vgsa.h" "$T/src/"
  [ -n "$2" ] && sed -i '' "$2" "$T/src/vgsa.c" "$T/src/vgsa.h"
  if [ -n "$2" ] && cmp -s "$SRC/vgsa.c" "$T/src/vgsa.c" && cmp -s "$SRC/vgsa.h" "$T/src/vgsa.h"; then
    echo "  BROKEN MUTANT (sed changed nothing): $1"; missed=$((missed+1)); return
  fi
  if [ $# -ge 3 ]; then out=$(VGSA_SRC="$T/src" SEEDS=3 FPFLAGS="$3" "$HERE/run.sh" 2>&1)
  else out=$(VGSA_SRC="$T/src" SEEDS=3 "$HERE/run.sh" 2>&1); fi
  if echo "$out" | grep -q '^MISMATCH'; then
    echo "  caught: $1 ($(echo "$out" | grep -o '[0-9]* mismatched' | head -1) of $((2*3)) scenarios)"; caught=$((caught+1))
  elif echo "$out" | grep -q '^ALL PASS'; then echo "  MISSED: $1"; missed=$((missed+1))
  else echo "  ERROR (not a parity result, counted as missed): $1"; echo "$out" | tail -3 | sed 's/^/      /'; missed=$((missed+1)); fi
}
try "law: roll threshold >= becomes >"          's/} else if (roll_deg >= threshold_deg) {/} else if (roll_deg > threshold_deg) {/'
try "round robin picks the axis that spoke last" 's/if (ready\[i\]->axis != a->rr_axis) {/if (ready[i]->axis == a->rr_axis) {/'
try "VGSA never starves a held caution"         's/if (a->held \&\& (is_red(a->held_key) || !starved)) {/if (a->held \&\& (is_red(a->held_key) || !starved || 1)) {/'
try "DSMA hold 1.5 s becomes 1.6 s"             's/#define VGSA_DSMA_HOLD_S 1.5/#define VGSA_DSMA_HOLD_S 1.6/'
try "first attitude counts as a change"         's/c->changed_at = first ? NEG_INF : now;/c->changed_at = (first \&\& 0) ? NEG_INF : now;/'
try "recovery hold 2 s becomes 1 s"             's/#define SR_HOLD_S 2.0/#define SR_HOLD_S 1.0/'
try "buffet passed to the ladder on the ground" 's/airborne \&\& buffet,/buffet,/'
try "beep while on the ground"                  's/|| !o->has_speed || !airborne)/|| !o->has_speed)/'
try "-0.0 yaw kept as -0.0"                     's/yaw = 0.0;               \/\*/(void)0;               \/*/'
try "built with sin+cos merged into sincos"     '' "-ffp-contract=off"
echo "negative controls: $caught caught, $missed missed"
[ "$missed" -eq 0 ]
