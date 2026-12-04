#!/usr/bin/env bash
# Negative controls for run.sh: break the port one rule at a time (on a temp
# copy of src/) and require the parity test to FAIL each time. A mutation that
# doesn't change the source is reported as VOID, not as a pass.
#
#   AERONODE=<clone of ChrisAerosense/aeronode> ./negctl.sh
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../../src"
: "${AERONODE:?set AERONODE to a clone of ChrisAerosense/aeronode}"

# name | sed expression on aerovault_ring.c | scenarios to run
MUTANTS=(
  "no erase-ahead of the next block|s/err = err ? err : erase_g(w, g + 1);/(void)0;/|clean"
  "header may straddle (room < 4)|s/AV_BODY - w->open_len < AV_RHDR)/AV_BODY - w->open_len < AV_RHDR - 1)/|clean"
  "resume at top + 1, not + 2|s/s->resume_seq = s->top_seq + 2;/s->resume_seq = s->top_seq + 1;/|torn"
  "integer dt (truncate) instead of vault2.py's float round|s/(int64_t)rint(d)/(int64_t)d/|clean"
  "flush leaves the head mid-page|s/w->head += AV_SECTORS_PER_PAGE - w->head % AV_SECTORS_PER_PAGE;/(void)0;/|clean"
  "ring walk starts at the newest block|s/good\[(s->best_gi + i) % n_good\]/good[(s->best_gi + i - 1) % n_good]/|full"
)
caught=0 void=0 missed=0
for m in "${MUTANTS[@]}"; do
  IFS='|' read -r name expr kinds <<< "$m"
  T="$(mktemp -d)"
  cp "$SRC"/aerovault_fmt.h "$SRC"/aerovault_ring.h "$SRC"/aerovault_ring.c "$T/"
  sed -i '' "$expr" "$T/aerovault_ring.c"
  if cmp -s "$SRC/aerovault_ring.c" "$T/aerovault_ring.c"; then
    echo "VOID   $name (sed changed nothing)"; void=$((void+1)); rm -rf "$T"; continue
  fi
  if AV_SRC="$T" KINDS="$kinds" SEEDS=1 AERONODE="$AERONODE" "$HERE/run.sh" > "$T/log" 2>&1; then
    echo "MISSED $name"; missed=$((missed+1))
  else
    why=$(grep -m1 -E "DIFFER|FAIL|MISMATCH" "$T/log" | sed 's/^ *//')
    echo "caught $name -> $why"; caught=$((caught+1))
  fi
  rm -rf "$T"
done
echo "negative controls: $caught caught, $missed missed, $void void"
[ "$missed" -eq 0 ] && [ "$void" -eq 0 ]
