#!/usr/bin/env bash
# VGSA parity: src/vgsa.c against aeronode's own scripts/cues/vgsa_callouts.py + stall_recovery.py, taken with
# `git show` at the pinned commit from a clone of ChrisAerosense/aeronode (read-only; nothing is written there).
# The deck's real clip durations come from that commit's WAVs. Each scenario runs through both, and the traces
# (clips started, gates, smoothed attitude and quaternion to %.17g, arbiter notes, recovery, DSMA events) must be
# byte-identical.
#
#   AERONODE=<clone> [SEEDS=20] [CFLAGS_EXTRA=...] [VGSA_SRC=<dir with vgsa.c>] ./run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="${VGSA_SRC:-$HERE/../../src}"
PIN="${VGSA_COMMIT:-9cb11b7}"
SEEDS="${SEEDS:-20}"
: "${AERONODE:?set AERONODE to a clone of ChrisAerosense/aeronode}"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT

mkdir -p "$T/py" "$T/clips"
for f in vgsa_callouts.py stall_recovery.py; do
  git -C "$AERONODE" show "$PIN:scripts/cues/$f" > "$T/py/$f"
done
for k in roll_left roll_right pitch_up pitch_down dsma_caution_15 dsma_caution_10 dsma_caution_5 dsma_stall; do
  git -C "$AERONODE" show "$PIN:deploy/audio/vgsa_callouts/$k.wav" > "$T/clips/$k.wav"
done
echo "vgsa_callouts.py $(shasum -a 256 "$T/py/vgsa_callouts.py" | cut -c1-12)  stall_recovery.py $(shasum -a 256 "$T/py/stall_recovery.py" | cut -c1-12)  @ $PIN"

cc -std=c11 -O2 -Wall -Wextra -Werror ${FPFLAGS--ffp-contract=off -fno-builtin-sin -fno-builtin-cos} ${CFLAGS_EXTRA:-} -I "$SRC" -o "$T/test_vgsa" \
   "$HERE/test_vgsa.c" "$SRC/vgsa.c" -lm

pass=0; fail=0; lines=0; clips=0
for kind in flight edges; do
  for seed in $(seq 1 "$SEEDS"); do
    s="$T/$kind-$seed"
    python3 -I "$HERE/ref.py" gen "$T/clips" "$T/py" "$s.scn" "$kind" "$seed"
    python3 -I "$HERE/ref.py" py "$T/py" "$s.scn" "$s.py.txt"
    "$T/test_vgsa" "$s.scn" "$s.c.txt"
    if cmp -s "$s.py.txt" "$s.c.txt"; then
      pass=$((pass+1))
    else
      fail=$((fail+1))
      echo "MISMATCH $kind seed $seed:"; diff "$s.py.txt" "$s.c.txt" | head -6 || true
    fi
    lines=$((lines + $(wc -l < "$s.py.txt")))
    clips=$((clips + $(grep -c 'started=\[[^]]' "$s.py.txt" || true)))
  done
done
# what the scenarios reached (counted in the Python's own traces)
cov() { printf '  %6d  %s\n' "$(cat "$T"/*.py.txt | grep -c -E "$1" || true)" "$2"; }
echo "coverage (trace lines):"
cov 'gate=signal_lost' "ticks gated SIGNAL_LOST"; cov 'gate=no_data' "ticks gated NO_DATA"; cov 'gate=ground' "ticks gated GROUND"
cov 'started=\[(roll|pitch)' "ticks that started a VGSA word"; cov 'started=\[dsma:' "ticks that started a DSMA word"
cov '^N held ' "DSMA words held"; cov '^N replaced ' "held words replaced"; cov '^N dropped .*"red ' "cautions dropped behind a held STALL"
cov '^N dropped .*"channel busy for' "cautions dropped after 1.5 s"; cov '^N dropped .*"output muted' "words dropped by a hard mute"
cov '^M .*ev=\[beep' "ABOUT TO STALL beeps"; cov '^S ' "stall events"
cov '^B .*rec=0,.*,[0-9.e+-]+,cap 20 s' "ticks after a recovery ended at the cap"
cov '^B .*rec=0,.*,[0-9.e+-]+,nose dropped' "ticks after a recovery ended nose-level"
cov '^B .*rec=0,.*,[0-9.e+-]+,the nose never' "ticks after a recovery ended with no drop"
echo "scenarios: $pass identical, $fail mismatched; $lines trace lines, $clips ticks that started a clip"
[ "$fail" -eq 0 ] && echo "ALL PASS" || { echo "FAIL"; exit 1; }
