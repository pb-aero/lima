#!/bin/bash
# The AeroVault in the QEMU image, end to end: boot ArduPlane (run.sh + mavf10.py: the F10 synth feeds GPS1 and UTC), let it
# record onto the RAM chip, then dump vault_ram through QEMU's gdb stub and read it with aeronode's own vault2 reader.
#   APZ=<fork checkout> AERONODE=<read-only aeronode clone> ./vault.sh [seconds]
# The reader is taken from that clone at the pin (git show; nothing is written there).
set -u
: "${APZ:?set APZ to the fork checkout}"; : "${AERONODE:?set AERONODE to a clone of ChrisAerosense/aeronode}"
HERE=$(cd "$(dirname "$0")" && pwd); OUT=${OUT:-$HERE/out}; mkdir -p "$OUT"
SECS=${1:-90}; PIN=${VAULT2_COMMIT:-450cc88}; B=qemu_a53_zephyr
SDK=${ZEPHYR_SDK:-$HOME/zephyr-sdk-1.0.1}; GDB=$SDK/gnu/aarch64-zephyr-elf/bin/aarch64-zephyr-elf-gdb
REF=$OUT/ref; mkdir -p "$REF"
for f in vault2 vault2_service; do
  git -C "$AERONODE" show "$PIN:scripts/vault2/$f.py" > "$REF/$f.py" || { echo "cannot read $f.py at $PIN"; exit 1; }
done
OUT=$OUT "$HERE/run.sh" mavf10.py "$SECS" | tee "$OUT/vault_run.log"
grep -q 'AeroVault recording' "$OUT/vault_run.log" && echo "vault STATUSTEXT seen" || echo "NO 'AeroVault recording' STATUSTEXT"
ELF=$APZ/build/$B/zephyr_build/zephyr/zephyr.elf
rm -f "$OUT/vault_ram.bin"
"$GDB" -q -batch -ex 'target remote 127.0.0.1:1234' \
  -ex "dump binary memory $OUT/vault_ram.bin &vault_ram ((char *)&vault_ram) + sizeof(vault_ram)" \
  -ex 'detach' "$ELF" > "$OUT/gdb.log" 2>&1
pkill -f "qemu-system-aarch64.*$B"

[ -s "$OUT/vault_ram.bin" ] || { echo "no dump (gdb.log:)"; tail -5 "$OUT/gdb.log"; exit 1; }
. ~/zephyrproject/.venv/bin/activate
python3 -I "$HERE/vault_decode.py" "$OUT/vault_ram.bin" "$REF" "$SECS"
