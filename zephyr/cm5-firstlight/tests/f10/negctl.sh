#!/usr/bin/env bash
# Negative controls for tests/f10/run.sh: each mutant of src/f10.c must make the parity test FAIL with a MISMATCH.
# A mutant that passes means the scenarios don't reach that rule.
#   AERONODE=<clone> [SEEDS=5] ./negctl.sh
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../../src"
SEEDS="${SEEDS:-5}"
: "${AERONODE:?set AERONODE to a clone of aeronode}"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
caught=0; missed=0
try() {  # name, sed expression on f10.c / f10.h
  rm -rf "$T/src"; mkdir -p "$T/src"; cp "$SRC/f10.c" "$SRC/f10.h" "$T/src/"
  sed -i '' "$2" "$T/src/f10.c" "$T/src/f10.h"
  if cmp -s "$SRC/f10.c" "$T/src/f10.c" && cmp -s "$SRC/f10.h" "$T/src/f10.h"; then
    echo "  BROKEN MUTANT (sed changed nothing): $1"; missed=$((missed+1)); return
  fi
  out=$(F10_SRC="$T/src" SEEDS="$SEEDS" "$HERE/run.sh" 2>&1)
  if echo "$out" | grep -q '^MISMATCH'; then
    echo "  caught: $1 ($(echo "$out" | grep -o '[0-9]* mismatched' | head -1) of $((4*SEEDS)) scenarios)"; caught=$((caught+1))
  elif echo "$out" | grep -q '^ALL PASS'; then echo "  MISSED: $1"; missed=$((missed+1))
  else echo "  ERROR (not a parity result, counted as missed): $1"; echo "$out" | tail -3 | sed 's/^/      /'; missed=$((missed+1)); fi
}
try "framer: no sync drops the last byte too"     's/drop(u, u->len - 1);/drop(u, u->len);/'
try "framer: length limit 1024 becomes 2000"      's/if (ln > 1024) {/if (ln > 2000) {/'
try "fix_type kept without gnssFixOK"             's/r->fix_type = r->fix_ok ? p\[20\] : 0;/r->fix_type = p[20];/'
try "UTC without fullyResolved"                   's/if ((valid \& 0x07) == 0x07) {/if ((valid \& 0x03) == 0x03) {/'
try "NAV-DOP: hDOP and vDOP swapped"              's/hd = (double)u16(p + 12) \/ 100.0, vd = (double)u16(p + 10) \/ 100.0;/hd = (double)u16(p + 10) \/ 100.0, vd = (double)u16(p + 12) \/ 100.0;/'
try "DOP hold 0.15 s becomes 0.25 s"              's/#define F10_DOP_HOLD_S   0.15/#define F10_DOP_HOLD_S   0.25/'
try "C/N0 mean of the top 3, not 4"               's/for (j = ntop < 4 ? ntop : 4; j > 0/for (j = ntop < 3 ? ntop : 3; j > 0/'
try "C/N0 >= 30 becomes > 30"                     's/ge30 += c >= 30;/ge30 += c > 30;/'
try "svUsed read from bit 0"                      's/if (u32(p + o + 8) \& 0x08) {/if (u32(p + o + 8) \& 0x01) {/'
try "first dump at 299 s, not 300"                's/#define F10_FIRST_DUMP_S 300.0/#define F10_FIRST_DUMP_S 299.0/'
try "dump timeout 30 s becomes 40 s"              's/#define F10_DUMP_MAX_S   30.0/#define F10_DUMP_MAX_S   40.0/'
try "a stop dumps even with no fix this run"      's/(f->stop \&\& f->has_first_ok))) {/(f->stop))) {/'
try "stuck after 170 s, not 180"                  's/#define F10_STUCK_S      180.0/#define F10_STUCK_S      170.0/'
try "restore paces entries 20 ms, not 10"         's/drain(f, 0.01);/drain(f, 0.02);/'
try "restore: every MGA-INI ack counts as time"   's/bool is_time = st->time == F10_ACK_SENT;/bool is_time = st->time != F10_ACK_NONE;/'
try "iso(): milliseconds rounded, not truncated"  's/(int)fp \/ 1000);/((int)fp + 500) \/ 1000 % 1000);/'
try "mono rounded to 5 places, not 6"             's/r.mono = f10_py_round(m, 6);/r.mono = f10_py_round(m, 5);/'
try "coarse position every 60 s, not 600"         's/m - f->t_pos >= 600)/m - f->t_pos >= 60)/'
try "RF poll every 2.5 s, not 2"                  's/#define F10_RF_EVERY_S   2.0/#define F10_RF_EVERY_S   2.5/'
echo "negative controls: $caught caught, $missed missed"
[ "$missed" -eq 0 ]
