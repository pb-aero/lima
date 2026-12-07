#!/usr/bin/env bash
# Parity test: src/vault_mav.c (ArduPlane's MAVLink -> AeroVault v2 rows) against aeronode's own Python path
# (mavlink_source decode + _sanitize -> make_msg JSON -> Router/RateGate(V2_RATES) -> pack_row / EVENT), then the
# negative controls (each must FAIL).
#
#   AERONODE=<read-only clone of ChrisAerosense/aeronode> ./run.sh
#
# The Python is taken from that clone at the pinned commit (git show; nothing is checked out or written there).
# Needs python3 with pymavlink and numpy (~/zephyrproject/.venv), and cc.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="${AV_SRC:-$HERE/../../src}"
PIN="${VAULT2_COMMIT:-450cc88}"
: "${AERONODE:?set AERONODE to a clone of ChrisAerosense/aeronode}"
. ~/zephyrproject/.venv/bin/activate
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
mkdir -p "$T/ref/ms" "$T/ref/scripts/vault2"
get() { git -C "$AERONODE" show "$PIN:$1" > "$T/ref/$2" || { echo "cannot read $1 at $PIN"; exit 1; }; }
get src/aeronode/sensors/mavlink_source.py ms/mavlink_source.py
get src/aeronode/sync/protocol.py ms/protocol.py
for f in aerovault_service aerovault_store aerovault gps_gate; do get "scripts/$f.py" "scripts/$f.py"; done
for f in vault2 vault2_service vault2_nand landing; do get "scripts/vault2/$f.py" "scripts/vault2/$f.py"; done
echo "reference: aeronode@$PIN (mavlink_source.py last changed $(git -C "$AERONODE" log -1 --format=%h "$PIN" -- src/aeronode/sensors/mavlink_source.py))"

fails=0
# The CRC_EXTRA table: the committed header must be what gen_crc.py makes from this pymavlink, byte for byte.
python3 -I "$HERE/gen_crc.py" > "$T/crc.h"
if cmp -s "$T/crc.h" "$SRC/vault_mav_crc.h"; then echo "vault_mav_crc.h: current ($(grep -c '{' "$T/crc.h") lines)";
else echo "vault_mav_crc.h: STALE or hand-edited; regenerate with gen_crc.py"; fails=1; fi

build() { cc -std=c11 -O2 -Wall -Wextra -Werror -ffp-contract=off -I"$SRC" -o "$2" "$HERE/test.c" "$1" -lm; }
build "$SRC/vault_mav.c" "$T/t" || exit 1
ok=$fails
for seed in ${SEEDS:-1 2 3}; do python3 -I "$HERE/ref.py" "$T/ref" "$T/t" "$seed" "${N:-20000}" || ok=1; done

echo "== negative controls (each must be caught)"
caught=0; total=0
mutant() {   # name, sed expression on vault_mav.c
  total=$((total+1)); sed "$2" "$SRC/vault_mav.c" > "$T/mut.c"
  if cmp -s "$SRC/vault_mav.c" "$T/mut.c"; then echo "  $1: STALE PATTERN (source unchanged)"; return; fi
  cc -std=c11 -O2 -w -ffp-contract=off -I"$SRC" -o "$T/m" "$HERE/test.c" "$T/mut.c" -lm || { echo "  $1: did not build"; return; }
  if python3 -I "$HERE/ref.py" "$T/ref" "$T/m" 11 4000 > "$T/mut.log" 2>&1; then echo "  $1: MISSED"; else echo "  $1: caught"; caught=$((caught+1)); fi
}
mutant tie_half_up     's/k = fmod(fl, 2.0) == 0.0 ? fl : fl + 1;/k = fl + 1;/'
mutant tie_ignore_err  's/} else if (e > 0) {/} else if (0) {/'
mutant rint_to_round   's/double r = rint(y);/double r = round(y);/'
mutant yaw_no_mod      's/pk(\&k, vm_pymod360(PR(vm_pymod360(f32(m + 12) \* R2D), 2)), 100/pk(\&k, PR(vm_pymod360(f32(m + 12) * R2D), 2), 100/'
mutant climb_clamp     's/climb = 0;/climb = climb < 0 ? -60.0 : 60.0;/'
mutant gps_fix2_alt    's/double alt = fix >= 3 ?/double alt = fix >= 2 ?/'
mutant vel_sentinel    's/double kt = vel != 65535 ?/double kt = vel != 65534 ?/'
mutant gate_from_now   's/? g->due\[s\] + period : now + period;/? now + period : now + period;/'
mutant gate_no_early   's/now < g->due\[s\] - 0.25 \* period/now < g->due[s]/'
mutant text_no_strip   's/while (a < n \&\& py_space(t\[a\])) {/while (0) {/'
mutant text_ctrl_upper 's/"\\\\u%04x"/"\\\\u%04X"/'
mutant seq_v1_swap     's/f.seq = p->buf\[2\];/f.seq = p->buf[3];/'
mutant crc_skip_frame  's/p->bad_crc++;/p->bad_crc++; drop(p, total - 1);/'
mutant unknown_skip    's/p->unknown++;/p->unknown++; drop(p, total - 1);/'
mutant no_del_escape   's/c < 0x20 || c == 0x7f/c < 0x20/'
mutant no_signed_zero  's/k == 0 ? copysign(0.0, x) : k \/ s/k \/ s/'
mutant v2_signed_len   's/(v2 \&\& (p->buf\[2\] \& 1) ? 13 : 0)/0/'
mutant ekf_round3      's/pk(\&k, PR(f32(m + 0), 4), 1000/pk(\&k, PR(f32(m + 0), 3), 1000/'
mutant nonfinite_kept  's/k->ok = false;/k->ok = true;/'
mutant interval_notrim 's/while (len > 1 \&\& pl\[len - 1\] == 0) {/while (0) {/'
mutant gps_before_gate 's/if (s == VM_GPS_RAW \&\& f->on_gps) {/if (0) {/'
mutant health_cpu_x100 's/h->cpu_pct : 0, 10, /h->cpu_pct : 0, 100, /'
mutant health_none_nan 's/h->has_temp ? h->temp_c : 0, 100/h->has_temp ? h->temp_c : NAN, 100/'
echo "negative controls: $caught/$total caught"
[ $ok -eq 0 ] && [ $caught -eq $total ]
