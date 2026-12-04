#!/usr/bin/env bash
# F10 parity on the target's own C library: tests/f10/qemu (test_f10.c + src/f10.c, Zephyr, picolibc, aarch64) run in
# QEMU on scenarios from ref.py, each trace compared with aeronode's f10_reader.py run on the host. run.sh proves the
# port on the host's libc; this proves the same output from picolibc's printf/strtod and the A53's FPU.
#
#   AERONODE=<clone> [SCENARIOS="edges:1 warm:1 stuck:3 flight:1"] ./qemu.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
PIN="${F10_COMMIT:-450cc88}"
SCENARIOS="${SCENARIOS:-edges:1 edges:2 warm:1 warm:3 stuck:3 flight:1}"
SDK="${ZEPHYR_SDK:-$HOME/zephyr-sdk-1.0.1}"
: "${AERONODE:?set AERONODE to a clone of aeronode}"
T="$(mktemp -d)"; trap 'pkill -f "qemu-system-aarch64.*$T" || true; [ -n "${KEEP:-}" ] && echo "kept $T" || rm -rf "$T"' EXIT
mkdir -p "$T/py"
git -C "$AERONODE" show "$PIN:scripts/sensors/f10_reader.py" > "$T/py/f10_reader.py"

names=()
for ks in $SCENARIOS; do
  k=${ks%%:*}; s=${ks##*:}; n="$k-$s"; names+=("$n")
  python3 -I "$HERE/ref.py" gen "$T/$n.scn" "$k" "$s"
  python3 -I "$HERE/ref.py" py "$T/py" "$T/$n.scn" "$T/$n.py.txt" "$T/$n.work"
done
python3 -I - "$T" "${names[@]}" <<'PY'
import json, sys
t, names = sys.argv[1], sys.argv[2:]
with open(f"{t}/scn.inc", "w") as fh:
    fh.write("static const struct { const char *name; const char *text; } scenarios[] = {\n")
    for n in names:
        fh.write(f'{{"{n}",\n')
        for line in open(f"{t}/{n}.scn"):
            fh.write(json.dumps(line) + "\n")
        fh.write("},\n")
    fh.write("};\n")
PY

. "${ZEPHYR_WS:-$HOME/zephyrproject}/.venv/bin/activate"
export ZEPHYR_BASE="${ZEPHYR_BASE:-$HOME/zephyrproject/zephyr}" ZEPHYR_SDK_INSTALL_DIR="$SDK"
west build -p always -b qemu_cortex_a53 -d "$T/build" "$HERE/qemu" -- -DSCN_DIR="$T" > "$T/build.log" 2>&1 \
  || { echo "BUILD FAILED"; grep -E 'error|Error' "$T/build.log" | head -20; exit 1; }
"$SDK/hosttools/usr/bin/qemu-system-aarch64" -cpu cortex-a53 -machine virt,secure=on,gic-version=3 -nographic \
  -monitor none -chardev file,id=s0,path="$T/serial.log" -serial chardev:s0 -no-reboot -net none \
  -kernel "$T/build/zephyr/zephyr.elf" < /dev/null > "$T/qemu.out" 2>&1 &
qpid=$!
for _ in $(seq 1 600); do
  grep -q '^=== ALL DONE' "$T/serial.log" 2>/dev/null && break
  grep -q 'FATAL' "$T/serial.log" 2>/dev/null && break
  sleep 1
done
kill "$qpid" 2>/dev/null || true
grep -q '^=== ALL DONE' "$T/serial.log" || { echo "QEMU RUN DID NOT FINISH"; tail -5 "$T/serial.log"; exit 1; }
# picolibc's %.17g prints the shortest digits that read back to the same double ("24.4"), glibc/macOS and Python print
# all 17 ("24.399999999999999"). Row floats (f...) are compared by their bits; every other byte must be the same.
bits() { python3 -I -c '
import re, struct, sys
f = lambda m: "f" + struct.pack(">d", float(m.group(1))).hex()
for line in open(sys.argv[1]):
    sys.stdout.write(re.sub(r"(?<=[=,])f(-?(?:nan|inf|[0-9.]+(?:e[-+][0-9]+)?))(?=[ ,\n])", f, line) if line[0] in "JM" else line)
' "$1"; }
pass=0; fail=0
for n in "${names[@]}"; do
  tr -d '\r' < "$T/serial.log" | awk -v n="$n" '$0=="=== BEGIN " n {on=1; next} $0=="=== END " n {on=0} on' > "$T/$n.qemu.raw"
  bits "$T/$n.qemu.raw" > "$T/$n.qemu.txt"; bits "$T/$n.py.txt" > "$T/$n.py.bits"; mv "$T/$n.py.bits" "$T/$n.py.txt"
  if cmp -s "$T/$n.py.txt" "$T/$n.qemu.txt"; then
    pass=$((pass+1)); echo "  identical: $n ($(wc -l < "$T/$n.py.txt" | tr -d ' ') trace lines)"
  else
    fail=$((fail+1)); echo "MISMATCH $n:"; diff "$T/$n.py.txt" "$T/$n.qemu.txt" | cut -c1-200 | head -6 || true
  fi
done
echo "qemu_cortex_a53 (picolibc): $pass identical, $fail mismatched (row floats by bits; lines whose only difference is"
echo "  %.17g digits: $(cat "$T"/*.qemu.raw | grep -c '^[JM]' || true) row lines, $(for n in "${names[@]}"; do diff <(bits "$T/$n.qemu.raw") "$T/$n.qemu.raw" | grep -c '^<' || true; done | paste -sd+ - | bc) of them printed shorter)"
[ "$fail" -eq 0 ] && echo "ALL PASS" || { echo "FAIL"; exit 1; }
