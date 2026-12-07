#!/usr/bin/env bash
# Parity test: src/aerovault_ring.c against vault2.py's own Writer, find_head and
# read_ring, on the same scenarios (vault2_service's writer loop: adds, age
# flushes, seals, restarts, a torn page, late rows, wraps).
#
#   AERONODE=<read-only clone of ChrisAerosense/aeronode> ./run.sh
#
# vault2.py is taken from that clone at the pinned commit (git show, nothing is
# checked out or written there). Needs python3 with numpy (vault2.py imports
# it), cc, and ~/zephyrproject/zephyr for Zephyr's crc32_ieee source.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="${AV_SRC:-$HERE/../../src}"
ZB="${ZEPHYR_BASE:-$HOME/zephyrproject/zephyr}"
PIN="${VAULT2_COMMIT:-450cc88}"
: "${AERONODE:?set AERONODE to a clone of ChrisAerosense/aeronode}"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT

mkdir "$T/vault2"
git -C "$AERONODE" show "$PIN:scripts/vault2/vault2.py" > "$T/vault2/vault2.py"
echo "vault2.py from aeronode@$PIN ($(git -C "$AERONODE" log -1 --format=%h "$PIN" -- scripts/vault2/vault2.py) last changed it)"

{ printf '#undef __weak\n#define __weak\n'
  sed -n '/^uint32_t __weak crc32_ieee_update/,/^}/p; /^uint32_t __weak crc32_ieee(/,/^}/p' \
      "$ZB/subsys/crc/crc32_sw.c"; } > "$T/crc32_zephyr.inc"
grep -q crc32_ieee_update "$T/crc32_zephyr.inc" || { echo "could not extract crc32 from $ZB"; exit 1; }

cc -std=c11 -O2 -Wall -Wextra -Werror -I "$T" -I "$SRC" -o "$T/test_ring" \
   "$HERE/test_ring.c" "$SRC/aerovault_ring.c" -lm

fails=0
# The LAYOUT record: the committed header must be what vault2.layout_payload() makes today, byte for byte.
python3 -I "$HERE/gen_layout.py" "$T/vault2" > "$T/aerovault_layout.h"
if cmp -s "$T/aerovault_layout.h" "$SRC/aerovault_layout.h"; then
  printf '#include <stdio.h>\n#include <string.h>\n#include "aerovault_layout.h"\nint main(void){fwrite(av_layout_json,1,strlen(av_layout_json),stdout);return strlen(av_layout_json)!=AV_LAYOUT_LEN;}\n' > "$T/lay.c"
  cc -std=c11 -Wall -Werror -I "$SRC" -o "$T/lay" "$T/lay.c" && "$T/lay" > "$T/lay_c.json"
  python3 -I "$HERE/ref.py" layout "$T/vault2" "$T/lay_c.json" || fails=$((fails+1))
else
  echo "LAYOUT: src/aerovault_layout.h is stale or hand-edited; regenerate with gen_layout.py"; fails=$((fails+1))
fi
# The ArduPlane image's LAYOUT head (ap-hal-zephyr-cm5 vault_feed.c closes it with run + clock; qemu/vault.sh then checks
# the whole record with vault2's reader): the same rule.
python3 -I "$HERE/gen_layout.py" "$T/vault2" apz > "$T/aerovault_layout_apz.h"
if cmp -s "$T/aerovault_layout_apz.h" "$SRC/aerovault_layout_apz.h"; then echo "LAYOUT (apz head): current";
else echo "LAYOUT: src/aerovault_layout_apz.h is stale or hand-edited; regenerate with gen_layout.py apz"; fails=$((fails+1)); fi
for kind in ${KINDS:-clean torn full}; do
  for seed in ${SEEDS:-1 2}; do
    d="$T/$kind-$seed"; mkdir "$d"
    echo "== $kind, seed $seed"
    python3 -I "$HERE/ref.py" gen "$d/$kind.scn" "$kind" "$seed"
    python3 -I "$HERE/ref.py" py "$T/vault2" "$d/$kind.scn" "$d"
    "$T/test_ring" "$d/$kind.scn" "$d" || { fails=$((fails+1)); continue; }
    python3 -I "$HERE/ref.py" check "$T/vault2" "$d/$kind.scn" "$d" || fails=$((fails+1))
  done
done
python3 -I "$HERE/ref.py" dt
[ "$fails" -eq 0 ] && echo "ALL PASS" || { echo "$fails FAILED"; exit 1; }
