#!/usr/bin/env bash
# Decode a box's AeroVault v2 dump (vault2_service.py dump output) through the
# firmware's C reader (src/aerovault_ring.c), and, with AERONODE set, check it
# record for record against vault2.read_ring (the box's own reader, taken from
# that clone at the pinned commit with git show; nothing is written there).
#
#   [AERONODE=<clone of ChrisAerosense/aeronode>] ./decode_dump.sh <dump.bin> [outdir]
#
# Without an argument it decodes a synthetic dump made from the parity test's
# "torn" scenario, as a self-test of this script.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../../src"
ZB="${ZEPHYR_BASE:-$HOME/zephyrproject/zephyr}"
PIN="${VAULT2_COMMIT:-450cc88}"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
OUT="${2:-$T}"
mkdir -p "$OUT"

{ printf '#undef __weak\n#define __weak\n'
  sed -n '/^uint32_t __weak crc32_ieee_update/,/^}/p; /^uint32_t __weak crc32_ieee(/,/^}/p' \
      "$ZB/subsys/crc/crc32_sw.c"; } > "$T/crc32_zephyr.inc"
cc -std=c11 -O2 -Wall -Wextra -Werror -I "$T" -I "$SRC" -o "$T/av_decode" \
   "$HERE/av_decode.c" "$SRC/aerovault_ring.c" -lm

if [ -n "${AERONODE:-}" ]; then
  mkdir -p "$T/vault2"
  for f in vault2.py vault2_nand.py; do
    git -C "$AERONODE" show "$PIN:scripts/vault2/$f" > "$T/vault2/$f"
  done
fi

DUMP="${1:-}"
if [ -z "$DUMP" ]; then
  : "${AERONODE:?the self-test needs AERONODE (it makes its dump with vault2.py)}"
  python3 -I "$HERE/ref.py" gen "$T/torn.scn" torn 1
  python3 -I "$HERE/ref.py" py "$T/vault2" "$T/torn.scn" "$T"
  python3 -I "$HERE/ref.py" mkdump "$T/py_image.bin" "$T/torn.scn" "$T/synthetic.dump"
  DUMP="$T/synthetic.dump"
fi

if [ -f "$DUMP.sha256" ]; then
  want=$(awk '{print $1}' "$DUMP.sha256"); got=$(shasum -a 256 "$DUMP" | awk '{print $1}')
  [ "$want" = "$got" ] && echo "sha256 matches $DUMP.sha256 ($got)" \
                       || { echo "SHA256 MISMATCH: file $got, .sha256 says $want"; exit 1; }
fi

"$T/av_decode" "$DUMP" "$OUT"

if [ -n "${AERONODE:-}" ]; then
  python3 -I "$HERE/ref.py" dump "$T/vault2" "$DUMP" "$OUT"
  fails=0
  for k in sorted walk; do
    if cmp -s "$OUT/c_dump_$k.txt" "$OUT/py_dump.txt"; then
      echo "  C reader ($k) == vault2.read_ring: $(wc -l < "$OUT/py_dump.txt" | tr -d ' ') records, identical (type, time, length, payload CRC)"
    else
      echo "  C reader ($k) != vault2.read_ring"; diff "$OUT/c_dump_$k.txt" "$OUT/py_dump.txt" | head -5
      fails=$((fails+1))
    fi
  done
  [ "$fails" -eq 0 ] && echo "MATCH" || { echo "$fails MISMATCHED"; exit 1; }
fi
