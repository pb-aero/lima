#!/bin/bash
# AeroNode GNSS test runner. Run on the board as root, from this folder:
#   sudo ./run_tests.sh check            # preflight only
#   sudo ./run_tests.sh T1               # one test (T1..T6), prompts before it starts
#   sudo ./run_tests.sh T4 --wait 90     # no prompt: starts after 90 s (for tests that cut your link)
#   sudo ./run_tests.sh custom NAME      # idle / load / idle under conditions you set up yourself
#   sudo ./run_tests.sh pack             # bundle results/ into one file to send back
# Every scan is read-only towards the receiver. The script restores anything it changes
# (CPU load, CPU frequency cap, GPIO34) on exit, including Ctrl-C.
set -u
cd "$(dirname "$0")"
PORT="${GNSS_PORT:-/dev/ttyAMA0}"
SECS="${SCAN_SECS:-12}"
RES="results"
HOST="$(hostname)"
WAIT=""
LOADPIDS=()
FREQ_SAVED=()
GPIO_TOUCHED=0

say() { echo "[$(date -u +%H:%M:%S)] $*" | tee -a "$RES/log.txt"; }

stop_load() {
  if [ ${#LOADPIDS[@]} -gt 0 ]; then kill "${LOADPIDS[@]}" 2>/dev/null; wait "${LOADPIDS[@]}" 2>/dev/null; fi
  LOADPIDS=()
}
restore() {
  stop_load
  for e in "${FREQ_SAVED[@]}"; do echo "${e#*=}" > "${e%%=*}" 2>/dev/null; done
  FREQ_SAVED=()
  if [ "$GPIO_TOUCHED" = 1 ]; then pinctrl set 34 op dl 2>/dev/null; GPIO_TOUCHED=0; say "GPIO34 set low again (internal antenna)"; fi
}
trap 'restore' EXIT
trap 'exit 130' INT TERM

state() {
  local t c th
  if command -v vcgencmd >/dev/null; then
    t=$(vcgencmd measure_temp | cut -d= -f2); c=$(( $(vcgencmd measure_clock arm | cut -d= -f2) / 1000000 ))
    th=$(vcgencmd get_throttled | cut -d= -f2)
  else
    t="$(( $(cat /sys/class/thermal/thermal_zone0/temp) / 1000 ))C"; c=$(( $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq) / 1000 )); th="n/a"
  fi
  echo "temp=$t arm=${c}MHz throttled=$th load1=$(cut -d' ' -f1 /proc/loadavg)"
}

scan() {   # scan LABEL
  local label="$1" out="$RES/$TEST"
  mkdir -p "$out"
  say "scan $label   before: $(state)"
  python3 gnss_scan.py --port "$PORT" --secs "$SECS" --label "$label" --out "$out" 2>&1 | tee "$out/${label}_summary.txt"
  say "scan $label   after:  $(state)"
}

load() {   # load NCORES: pure-CPU load (sha256 of zeros), warmed up 20 s before the scan
  local i
  for ((i = 0; i < $1; i++)); do sha256sum /dev/zero >/dev/null & LOADPIDS+=($!); done
  say "CPU load on $1 core(s), warming up 20 s"
  sleep 20
}

aba() {    # aba NCORES: idle, loaded, idle again
  scan A_idle
  load "$1"; scan "B_load${1}"; stop_load
  say "idle 20 s"; sleep 20
  scan C_idle
}

ready() {  # ready "instructions"
  echo; echo "=== $TEST: $1"
  if [ -n "$WAIT" ]; then
    say "$TEST starts in $WAIT s with no prompt; results go to $RES/$TEST"
    sleep "$WAIT"
  else
    read -r -p "When that is done, press Enter to start (Ctrl-C to abort) " _
  fi
  mkdir -p "$RES/$TEST"
  say "$TEST start on $HOST: $1"
}

preflight() {
  [ "$(id -u)" = 0 ] || { echo "Run as root: sudo $0 $*"; exit 1; }
  command -v python3 >/dev/null || { echo "python3 missing"; exit 1; }
  [ -e "$PORT" ] || { echo "$PORT not found. Set GNSS_PORT=/dev/... to the DAN-F10N UART."; exit 1; }
  if command -v fuser >/dev/null && fuser "$PORT" >/dev/null 2>&1; then
    echo "Something else holds $PORT:"; fuser -v "$PORT"
    echo "Stop it first (for example: systemctl stop <service>), then run this again."; exit 1
  fi
  if command -v rfkill >/dev/null; then say "rfkill: $(rfkill list 2>/dev/null | tr '\n' ' ')"; fi
  if command -v nmcli >/dev/null && [ "$(nmcli radio wifi 2>/dev/null)" = enabled ] && [ "${ALLOW_WIFI:-0}" != 1 ]; then
    echo "The Wi-Fi radio is on. The reference measurements were taken with Wi-Fi off, and a scanning"
    echo "radio next to the GNSS antenna can change the result. Turn it off:  sudo nmcli radio wifi off"
    echo "(back on afterwards with: sudo nmcli radio wifi on), or set ALLOW_WIFI=1 to test with it on."
    exit 1
  fi
  say "kernel $(uname -r); $(state)"
  python3 gnss_scan.py --port "$PORT" --check || exit 1
}

mkdir -p "$RES"
CMD="${1:-}"; shift || true
NAME=""
if [ "$CMD" = custom ]; then NAME="${1:-}"; shift || true; fi
if [ "${1:-}" = --wait ]; then WAIT="${2:-60}"; fi

case "$CMD" in
  check)
    TEST=check; preflight ;;
  T1)
    TEST=T1_baseline; preflight
    ready "Board outdoors in open sky, powered as you normally run it, Wi-Fi off, receiver has had a fix for 10+ minutes. Leave the board and every cable exactly where they are for all the tests."
    aba 4 ;;
  T2)
    TEST=T2_load_scaling; preflight
    ready "Same place and setup as T1."
    scan A_idle
    for n in 1 2 4; do load "$n"; scan "B_load$n"; stop_load; say "idle 20 s"; sleep 20; scan "C_idle_after$n"; done ;;
  T3)
    TEST=T3_low_clock; preflight
    lowest=$(tr ' ' '\n' < /sys/devices/system/cpu/cpufreq/policy0/scaling_available_frequencies 2>/dev/null | grep -v '^$' | sort -n | head -1)
    cur=$(cat /sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq)
    if [ -z "$lowest" ] || [ "$lowest" -ge "$cur" ]; then
      say "T3 skipped: no CPU frequency below the current maximum ($cur kHz) is available."; exit 0
    fi
    ready "Same place and setup as T1. The script caps the CPU at $((lowest / 1000)) MHz and restores ${cur} kHz afterwards."
    for p in /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq; do FREQ_SAVED+=("$p=$(cat "$p")"); echo "$lowest" > "$p"; done
    say "CPU capped at $((lowest / 1000)) MHz"
    aba 4 ;;
  T4)
    TEST=T4_on_battery; preflight
    ready "Battery charged. Unplug USB-C power so the board runs on battery (the charger stops switching). If USB-C is your link to the board, use --wait."
    aba 4 ;;
  T5)
    TEST=T5_no_ethernet; preflight
    ready "Ethernet cable unplugged (checks the spurs near multiples of 25 MHz). If Ethernet is your link, use --wait."
    aba 4 ;;
  T6)
    TEST=T6_external_antenna; preflight
    command -v pinctrl >/dev/null || { echo "pinctrl not found: set GPS_AntSel (GPIO34) high by hand and use: custom T6_external_antenna"; exit 1; }
    ready "Active L1+L5 antenna on J13 on a ~1 m cable, antenna at least 1 m from the board, in the same open sky. The script drives GPS_AntSel (GPIO34) high and sets it low again at the end."
    say "GPIO34 before: $(pinctrl get 34)"
    pinctrl set 34 op dh; GPIO_TOUCHED=1
    say "GPIO34 now: $(pinctrl get 34); waiting 120 s for the receiver to settle on the new antenna"
    sleep 120
    aba 4 ;;
  custom)
    [ -n "$NAME" ] || { echo "usage: $0 custom NAME [--wait N]"; exit 1; }
    TEST="custom_$NAME"; preflight
    ready "Your own condition '$NAME' is set up (for example: heater on, fan off)."
    aba 4 ;;
  pack)
    f="gnss_results_${HOST}_$(date -u +%Y%m%dT%H%MZ).tar.gz"
    tar czf "$f" "$RES" && echo "Send this file back: $(pwd)/$f" ;;
  *)
    sed -n '2,9p' "$0"; exit 1 ;;
esac
[ "$CMD" = pack ] || say "${TEST} done. Results in $RES/${TEST}/"
