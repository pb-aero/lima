#!/usr/bin/env bash
# F10 own-GPS parity: src/f10.c against aeronode's own scripts/sensors/f10_reader.py, taken with `git show` at the
# pinned commit from a clone of aeronode (read-only; nothing is written there). Each scenario runs through both, the
# Python as deployed (its main(), with a fake serial port, clock, MQTT and SIGTERM) and the C through the same fake,
# and the traces (every serial write, print, published row, saved database) must be byte-identical.
#
#   AERONODE=<clone> [SEEDS=20] [CFLAGS_EXTRA=...] [F10_SRC=<dir with f10.c>] ./run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="${F10_SRC:-$HERE/../../src}"
PIN="${F10_COMMIT:-450cc88}"
SEEDS="${SEEDS:-20}"
: "${AERONODE:?set AERONODE to a clone of aeronode}"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT

mkdir -p "$T/py"
git -C "$AERONODE" show "$PIN:scripts/sensors/f10_reader.py" > "$T/py/f10_reader.py"
echo "f10_reader.py $(shasum -a 256 "$T/py/f10_reader.py" | cut -c1-12) @ $PIN"

cc -std=c11 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -Werror ${FPFLAGS--ffp-contract=off} ${CFLAGS_EXTRA:-} -I "$SRC" -o "$T/test_f10" \
   "$HERE/test_f10.c" "$SRC/f10.c" -lm

pass=0; fail=0
for kind in flight edges stuck warm; do
  for seed in $(seq 1 "$SEEDS"); do
    s="$T/$kind-$seed"
    python3 -I "$HERE/ref.py" gen "$s.scn" "$kind" "$seed"
    python3 -I "$HERE/ref.py" py "$T/py" "$s.scn" "$s.py.txt" "$s.work"
    "$T/test_f10" "$s.scn" "$s.c.txt"
    if cmp -s "$s.py.txt" "$s.c.txt"; then
      pass=$((pass+1))
    else
      fail=$((fail+1))
      echo "MISMATCH $kind seed $seed:"; diff "$s.py.txt" "$s.c.txt" | cut -c1-220 | head -6 || true
    fi
  done
done
# what the scenarios reached (counted in the Python's own traces)
cov() { printf '  %7d  %s\n' "$(cat "$T"/*.py.txt | grep -c -E "$1" || true)" "$2"; }
echo "coverage (trace lines):"
cov '^J own_gps .* hdop=' "own_gps rows with their DOP"; cov '^J own_gps ' "own_gps rows in all"
cov '^J own_gps .* utc=null' "  ... with no UTC"; cov '^J own_gps .*fix_ok=false' "  ... without gnssFixOK"
cov '^J own_gps_rf ' "own_gps_rf rows"; cov '^J own_gps_rf .*sats_tracked' "  ... with a NAV-SAT summary"
cov '^J own_gps_rf .*agc_rf' "  ... with an RF block other than L1/L5"
cov 'bad frames [1-9]' "stats lines counting bad frames"; cov 'RF: no MON-RF yet' "stats lines before any MON-RF"
cov 'first valid fix' "first-fix lines"; cov 'first usable fix' "first-usable lines"
cov '^C ' "coarse positions written"; cov 'database saved' "databases saved"
cov 'NOT saved \(too few' "dumps too few"; cov 'NOT saved \(empty' "dumps empty"; cov 'NOT saved \(timeout' "dumps timed out"
cov "warm start in .*'sent': [1-9]" "warm starts that sent a database"; cov "'refused': [1-9]" "  ... with refusals"
cov "'pos': 'accepted'" "  ... position accepted"; cov "'pos': 'refused" "  ... position refused"
cov "'time': 'refused" "  ... time refused"; cov "'time': None" "  ... no time source"
cov '^W b5620604' "cold restarts sent"; cov 'stopped \(no valid fix' "stops with no fix this run"
cov '^E stopped' "runs stopped by SIGTERM"; cov '^E end' "runs to the scenario's end"
echo "scenarios: $pass identical, $fail mismatched"
[ "$fail" -eq 0 ] && echo "ALL PASS" || { echo "FAIL"; exit 1; }
