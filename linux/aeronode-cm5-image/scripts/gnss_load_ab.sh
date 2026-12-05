#!/bin/bash
# A/B/A GPS check under CPU load: idle scan, 4-core load scan, idle scan. Read-only towards the receiver.
# Load = 4 x sha256sum /dev/zero (pure CPU), always killed on exit. ArduPlane is paused per scan by gnss_rf_run.sh.
L=()
cleanup() { [ ${#L[@]} -gt 0 ] && kill "${L[@]}" 2>/dev/null; wait 2>/dev/null; }
trap cleanup EXIT
state() { echo "  state: $(vcgencmd measure_temp) arm=$(( $(vcgencmd measure_clock arm | cut -d= -f2) / 1000000 ))MHz $(vcgencmd get_throttled) load=$(cut -d' ' -f1 /proc/loadavg)"; }
scan() { echo "=== $1"; state; /home/node/gnss_rf_run.sh 38400 2>&1 | grep -v -E '^\s+peak'; cp /home/node/ubx_rf_spectrum.csv "/home/node/ubx_rf_spectrum_$1.csv"; state; }
scan A_idle
for i in 1 2 3 4; do sha256sum /dev/zero >/dev/null & L+=($!); done
sleep 20
scan B_load
cleanup; L=()
sleep 20
scan C_idle
