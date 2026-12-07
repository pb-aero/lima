#!/usr/bin/env bash
# Parity test of src/mic_audio.c (48 -> 16 kHz decimation, 1024-sample blocks, FLAC, AHDR) against BB2's own audio
# path in aeronode (aerovault_service.Decimator, vault2_service.audio_feed's loop, vault2.encode/decode_audio), then
# the negative controls (each must FAIL).
#
#   AERONODE=<read-only clone of ChrisAerosense/aeronode> ./run.sh
#
# Needs ~/zephyrproject/.venv with numpy, scipy and soundfile (libsndfile), and cc.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../../src"
PIN="${VAULT2_COMMIT:-450cc88}"
: "${AERONODE:?set AERONODE to a clone of ChrisAerosense/aeronode}"
. ~/zephyrproject/.venv/bin/activate
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
mkdir -p "$T/ref/scripts/vault2"
get() { git -C "$AERONODE" show "$PIN:$1" > "$T/ref/$2" || { echo "cannot read $1 at $PIN"; exit 1; }; }
for f in aerovault_service aerovault_store aerovault gps_gate; do get "scripts/$f.py" "scripts/$f.py"; done
for f in vault2 vault2_service; do get "scripts/vault2/$f.py" "scripts/vault2/$f.py"; done
echo "reference: aeronode@$PIN"

fails=0
python3 -I "$HERE/gen_fir.py" > "$T/fir.h"
if cmp -s "$T/fir.h" "$SRC/mic_fir.h"; then echo "mic_fir.h: current";
else echo "mic_fir.h: STALE or hand-edited; regenerate with gen_fir.py"; fails=1; fi

build() { cc -std=c11 -O2 ${3:--Wall -Wextra -Werror} -ffp-contract=off -I"$SRC" -o "$2" "$HERE/test.c" "$1" -lm; }
runs() {
  local b=$1 ok=0 out
  for seed in ${SEEDS:-1 2 3}; do
    mkdir -p "$T/w"
    out=$(python3 -I "$HERE/ref.py" "$T/ref" "$b" "$seed" "$T/w" 2>&1) || ok=1
    [ "${V:-}" = v ] && echo "  $out"
  done
  return $ok
}
build "$SRC/mic_audio.c" "$T/t" || exit 1
V=v runs "$T/t" && echo "PASS" || { echo "FAIL"; fails=1; }

echo "== negative controls (each must be caught)"
caught=0; total=0
mutant() {
  total=$((total+1)); sed "$2" "$SRC/mic_audio.c" > "$T/m.c"
  if cmp -s "$SRC/mic_audio.c" "$T/m.c"; then echo "  $1: STALE PATTERN"; return; fi
  if ! build "$T/m.c" "$T/m" -w 2>/dev/null; then echo "  $1: does not build"; return; fi
  if SEEDS="1 2" V= runs "$T/m"; then echo "  $1: MISSED"; else echo "  $1: caught"; caught=$((caught+1)); fi
}
mutant top_15_bits    's/(double)(s32 >> 16)/(double)(s32 >> 15)/'
mutant wrong_phase    's/bool out = d->n % 3u == 0;/bool out = d->n % 3u == 1;/'
mutant short_filter   's/for (unsigned k = 0; k < MIC_TAPS; k++) {/for (unsigned k = 0; k + 2 < MIC_TAPS; k++) {/'
mutant no_clip        's/r = r < -32768.0 ? -32768.0 : r > 32767.0 ? 32767.0 : r;//'
mutant trunc_not_round 's/double r = rint(acc);/double r = trunc(acc);/'
mutant zigzag         's/(uint32_t)(e >> 31);/(uint32_t)(e < 0);/'
mutant order4_coef    's/+ 6 \* x\[i - 2\] - 4 \* x\[i - 3\]/+ 6 * x[i - 2] - 3 * x[i - 3]/'
mutant first_part     's/(n >> b_p) - (i == 0 ? order : 0)/(n >> b_p)/'
mutant crc16_poly     's/(c << 1) ^ 0x8005/(c << 1) ^ 0x8001/'
mutant crc8_poly      's/(c << 1) ^ 0x07/(c << 1) ^ 0x05/'
mutant bs_code        's/n == 1024 ? 10 :/n == 1024 ? 11 :/'
mutant rice2_never    's/\*rice2 = kmax > 14;/*rice2 = false;/'
mutant always_verbatim 's/if (b_order < 0) {/if (1) {/'
mutant ahdr_rate      's/uint16_t sr = MIC_FS \/ 10,/uint16_t sr = MIC_FS \/ 8,/'
mutant no_flush       's/if (c->have) {/if (0) {/'
echo "negative controls: $caught/$total caught"
# Not mutated: dropping only the LAST tap, or a zigzag that differs only below -2^30: firwin's end taps are
# ~1e-18 and no residual of 16-bit audio is that large: equivalent mutants (found, and replaced by the ones above).
# Nor rint (half to even) against round (half away). A tie needs an output exactly k + 0.5; with these
# taps and integer inputs none occurs in practice, so the mutant is equivalent here (np.round's rule is kept anyway).
[ $fails -eq 0 ] && [ $caught -eq $total ] && echo "ALL PASS" || { echo "FAILED"; exit 1; }
