#!/usr/bin/env bash
# Host test: src/aerovault_fmt.h against sectors built the vault2.py way, with
# Zephyr's own crc32_ieee source. Needs python3 and cc; ZEPHYR_BASE defaults to
# ~/zephyrproject/zephyr. Writes only to a temp dir.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ZB="${ZEPHYR_BASE:-$HOME/zephyrproject/zephyr}"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT

# Zephyr's crc32_ieee_update + crc32_ieee, verbatim, minus the header include and __weak.
{ printf '#undef __weak\n#define __weak\n'
  sed -n '/^uint32_t __weak crc32_ieee_update/,/^}/p; /^uint32_t __weak crc32_ieee(/,/^}/p' \
      "$ZB/subsys/crc/crc32_sw.c"; } > "$T/crc32_zephyr.inc"
grep -q crc32_ieee_update "$T/crc32_zephyr.inc" || { echo "could not extract crc32 from $ZB"; exit 1; }

python3 -I "$HERE/gen_vectors.py" "$T"
cc -std=c11 -Wall -Wextra -Werror -I "$T" -o "$T/test_fmt" "$HERE/test_fmt.c"
"$T/test_fmt" "$T"

# CRC identity: Zephyr crc32_ieee vs Python zlib.crc32 on random buffers of many lengths.
cat > "$T/crc_cli.c" <<'C'
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include "crc32_zephyr.inc"
int main(void) { static uint8_t b[4096]; size_t n = fread(b, 1, sizeof b, stdin); printf("%08x\n", crc32_ieee(b, n)); return 0; }
C
cc -std=c11 -Wall -Werror -I "$T" -o "$T/crc_cli" "$T/crc_cli.c"
fails=0
for len in 0 1 2 3 7 64 491 507 508 512 2048 4096; do
  dd if=/dev/urandom of="$T/r.bin" bs=1 count="$len" 2>/dev/null
  z=$("$T/crc_cli" < "$T/r.bin")
  p=$(python3 -I -c 'import sys,zlib; print("%08x" % (zlib.crc32(open(sys.argv[1],"rb").read()) & 0xffffffff))' "$T/r.bin")
  [ "$z" = "$p" ] || { echo "CRC MISMATCH len $len: zephyr $z zlib $p"; fails=$((fails+1)); }
done
echo "crc32: 12 lengths, $fails mismatches"
[ "$fails" -eq 0 ]
echo "ALL PASS"
