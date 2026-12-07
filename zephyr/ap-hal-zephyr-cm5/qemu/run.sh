#!/bin/bash
# Build (incremental) + final link + boot ArduPlane in QEMU + a MAVLink check.
#   APZ=<fork checkout with LIMA's board files + fork-fixes.patch>  ./run.sh [check.py] [seconds]
# check.py: mavcheck.py (heartbeats, params, streams), mavf10.py (BB2's own-GPS code on a generated F10 as GPS1,
# nothing fed from outside) or mavgps.py (feeds a 3D-fix GPS over SERIAL0 itself — it then competes with the f10 feed).
# QEMU's serial is a TCP socket on 127.0.0.1:5760 (MAVLink), every byte also logged to $OUT/serial.log;
# gdb stub on 127.0.0.1:1234. Configure first: ./waf configure --board qemu_a53_zephyr --no-submodule-update
set -u
: "${APZ:?set APZ to the fork checkout}"
HERE=$(cd "$(dirname "$0")" && pwd); OUT=${OUT:-$HERE/out}; mkdir -p "$OUT"
B=qemu_a53_zephyr; CHECK=${1:-mavcheck.py}; SECS=${2:-60}
SDK=${ZEPHYR_SDK:-$HOME/zephyr-sdk-1.0.1}
cd "$APZ" && . ~/zephyrproject/.venv/bin/activate
export LIMA_ZEPHYR=${LIMA_ZEPHYR:-$(cd "$HERE/../.." && pwd)}
export ZEPHYR_BASE=${ZEPHYR_BASE:-$HOME/zephyrproject/zephyr} PATH=$SDK/gnu/aarch64-zephyr-elf/bin:$PATH \
       CROSS_COMPILE=$SDK/gnu/aarch64-zephyr-elf/bin/aarch64-zephyr-elf-
./waf plane > "$OUT/build.log" 2>&1 || { echo "WAF FAILED"; grep 'error:' "$OUT/build.log" | head; exit 1; }
cmake --build build/$B/zephyr_build --target all > "$OUT/link.log" 2>&1 || { echo "LINK FAILED"; exit 1; }
pkill -f "qemu-system-aarch64.*$B"; sleep 1; rm -f "$OUT/serial.log"
timeout $((SECS + 60)) "$SDK/hosttools/usr/bin/qemu-system-aarch64" -cpu cortex-a53 \
  -machine virt,secure=on,gic-version=3 -nographic -monitor none -gdb tcp:127.0.0.1:1234 \
  -chardev socket,id=s0,host=127.0.0.1,port=5760,server=on,wait=off,logfile="$OUT/serial.log" -serial chardev:s0 \
  -no-reboot -net none -kernel "build/$B/zephyr_build/zephyr/zephyr.elf" < /dev/null > "$OUT/qemu.out" 2>&1 &
sleep 2
python3 -I "$HERE/$CHECK" tcp:127.0.0.1:5760 "$SECS" 2>&1 | tail -40
echo "--- boot text"; strings -n 6 "$OUT/serial.log" | grep -E '^[A-Za-z*]' | grep -v '^MAV1_' | head -25
grep -a 'FATAL' "$OUT/serial.log" && echo "CRASHED" || echo "no FATAL in serial log"
