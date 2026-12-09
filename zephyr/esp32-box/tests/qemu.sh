#!/bin/bash
# Build the box image for QEMU, run it (one 20 s session, the file printed to the console; the AeroVault from boot,
# reopened for 2 s, its chip file printed), and check both with aeronode's own code (tests/check_file.py,
# tests/check_vault.py).
# usage: tests/qemu.sh <aeronode checkout @450cc88> [build dir]
#   needs ZEPHYR_BASE, ARDUPILOT, ZEPHYR_SDK_INSTALL_DIR and west (README)
set -u
AN=$1
HERE=$(cd "$(dirname "$0")" && pwd); APP=$HERE/..
B=${2:-$APP/build-qemu}
PY=${PYTHON:-python3}
LOG=$B/qemu.log

west build -b qemu_cortex_a53 -d "$B" "$APP" > "$B.build.log" 2>&1 || { tail -30 "$B.build.log"; exit 1; }
: > "$LOG"
west build -d "$B" -t run > "$LOG" 2>&1 &
# QEMU does not end when main() returns: watch for the box's last line (or a fault), then stop it
# (poll the file: a `tail -f | grep -q` pipeline waits for output that never comes once QEMU is quiet)
timeout 1200 bash -c "until grep -q -e 'BOX RUN DONE' -e 'FATAL ERROR' '$LOG'; do sleep 1; done"
pkill -f "qemu-system-aarch64.*$(basename "$B")" 2>/dev/null
grep -v '^{"ts"' "$LOG" | grep -v -E '^[0-9a-f]{128}$|^P [0-9]+$' | grep -v -e '^\[' -e '^ninja' -e '^FATAL ERROR: command exited' -e 'terminating on signal'
grep -q 'BOX RUN DONE' "$LOG" || { echo "the run did not finish"; exit 1; }
grep -q 'selftest: PASS' "$LOG" || { echo "on-target selftest failed"; exit 1; }
$PY -I "$HERE/check_file.py" "$AN" "$LOG" "$APP/src/box_config.c" || exit 1
$PY -I "$HERE/check_vault.py" "$AN" "$LOG"
