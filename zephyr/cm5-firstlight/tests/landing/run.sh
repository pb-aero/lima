#!/usr/bin/env bash
# Parity test: src/landing.c (the AeroVault landing lock) against aeronode's own landing.py + gps_gate.py, then the
# negative controls (each must FAIL).
#
#   AERONODE=<read-only clone of ChrisAerosense/aeronode> ./run.sh
#
# The Python is taken from that clone at the pinned commit (git show; nothing is checked out or written there).
# Needs python3 with numpy (~/zephyrproject/.venv), and cc.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="${AV_SRC:-$HERE/../../src}"
PIN="${VAULT2_COMMIT:-450cc88}"
: "${AERONODE:?set AERONODE to a clone of ChrisAerosense/aeronode}"
. ~/zephyrproject/.venv/bin/activate
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
mkdir -p "$T/ref/scripts/vault2"
git -C "$AERONODE" show "$PIN:scripts/vault2/landing.py" > "$T/ref/scripts/vault2/landing.py" || exit 1
git -C "$AERONODE" show "$PIN:scripts/gps_gate.py" > "$T/ref/scripts/gps_gate.py" || exit 1
echo "reference: aeronode@$PIN (landing.py last changed $(git -C "$AERONODE" log -1 --format=%h "$PIN" -- scripts/vault2/landing.py))"

cc -std=c11 -O2 -Wall -Wextra -Werror -ffp-contract=off -I"$SRC" -o "$T/t" "$HERE/test.c" "$SRC/landing.c" "$SRC/vault_mav.c" -lm || exit 1
ok=0
for seed in ${SEEDS:-1 2 3}; do python3 -I "$HERE/ref.py" "$T/ref" "$T/t" "$seed" "${N:-400}" || ok=1; done

echo "== negative controls (each must be caught)"
caught=0; total=0
mutant() {   # name, sed expression on landing.c
  total=$((total+1)); sed "$2" "$SRC/landing.c" > "$T/mut.c"
  if cmp -s "$SRC/landing.c" "$T/mut.c"; then echo "  $1: STALE PATTERN (source unchanged)"; return; fi
  cc -std=c11 -O2 -w -ffp-contract=off -I"$SRC" -o "$T/m" "$HERE/test.c" "$T/mut.c" "$SRC/vault_mav.c" -lm || { echo "  $1: did not build"; return; }
  if python3 -I "$HERE/ref.py" "$T/ref" "$T/m" 11 150 > "$T/mut.log" 2>&1; then echo "  $1: MISSED"; else echo "  $1: caught"; caught=$((caught+1)); fi
}
mutant usable_sats     's/g->satellites < LD_MIN_SATS/g->satellites < 5/'
mutant usable_hacc     's/if (g->has_hacc \&\& g->h_acc_m > LD_MAX_H_ACC_M) {/if (0) {/'
mutant usable_2d       's/if (g->fix_type < 3) {/if (g->fix_type < 2) {/'
mutant median_low      's/(v\[h - 1\] + v\[h\]) \/ 2.0/v[h - 1]/'
mutant no_window_trim  's/l->slow_t\[l->slow_head\] < now - LD_FIELD_WINDOW_S/0/'
mutant fast_no_hold    's/now - l->fast_since >= LD_AIRBORNE_HOLD_S/1/'
mutant or_quirk        's/if (!\*has || \*t == 0.0) {/if (!*has) {/'
mutant refast_off      's/if (now - l->stop_since >= LD_REFAST_S) {/if (0) {/'
mutant impact_speed    's/l->gs_kt >= LD_IMPACT_MAX_KT/l->gs_kt > 1000/'
mutant impact_fresh    's/now - l->alt_t > LD_ALT_FRESH_S/0/'
mutant rollout_hold    's/now - l->slow_since >= LD_SLOW_HOLD_S/now - l->slow_since >= 4.0/'
mutant disarm_off      's/if (now - l->stop_since >= LD_DISARM_STOP_S) {/if (0) {/'
mutant maxh_min        's/if (h > l->max_h) {/if (h < l->max_h) {/'
mutant mean_no_hole    's/if (m->has_next \&\& first_index != m->next) {/if (0) {/'
mutant mean_window     's/double w = rint(LD_IMPACT_WINDOW_S \* fs);/double w = ceil(LD_IMPACT_WINDOW_S * fs);/'
mutant fmt_no_trim     's/while (fd > 1 \&\& frac\[fd - 1\] == .0.) {/while (0) {/'
mutant td_g_int        's/strcat(g, ".0");/(void)0;/'
mutant peak_le         's/peak <= l->touchdown_g/peak < l->touchdown_g - 0.5/'
echo "negative controls: $caught/$total caught"
[ $ok -eq 0 ] && [ $caught -eq $total ]
