#!/usr/bin/env bash
# Parity test of src/env_sensors.c (CO, charger, BME690, NAMED_VALUE_FLOAT) — see ref.py for what each is checked
# against — over several seeds and RP1 FIFO sizes, then the negative controls (each must FAIL).
#   ./run.sh            needs ~/zephyrproject/.venv (python3 with numpy and pymavlink) and cc
# The CO and charger references are BB2's own scripts in this repo: linux/aeronode-cm5-image/scripts.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../../src"
SCRIPTS="${ENV_SCRIPTS:-$HERE/../../../../linux/aeronode-cm5-image/scripts}"
. ~/zephyrproject/.venv/bin/activate
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
python3 -c 'import sys; assert sys.version_info >= (3, 12), "sum() of floats must be CPython >= 3.12 (as trixie)"' || exit 1
build() { cc -std=c11 -O2 ${3:--Wall -Wextra -Werror} -ffp-contract=off -I"$SRC" -o "$2" "$HERE/test.c" "$1" "$SRC/vault_mav.c" -lm; }
runs() {   # binary [v] -> 0 if every run passes
  local b=$1 ok=0 out
  # max_read 2 and 3: the smallest FIFOs; 7 and 8: a DW default; 32: big enough for one-shot reads
  for args in "1 3000 8" "2 3000 2" "3 3000 3" "4 3000 7" "5 3000 32"; do
    set -- $args
    out=$(python3 -I "$HERE/ref.py" "$SCRIPTS" "$b" "$1" "$2" "$3" 2>&1) || ok=1
    [ "${V:-}" = v ] && echo "  $out"
  done
  return $ok
}
build "$SRC/env_sensors.c" "$T/t" || exit 1
fails=0
V=v runs "$T/t" && echo "PASS" || { echo "FAIL"; fails=1; }

echo "== negative controls (each must be caught)"
caught=0; total=0
mutant() {
  total=$((total+1)); sed "$2" "$SRC/env_sensors.c" > "$T/m.c"
  if cmp -s "$SRC/env_sensors.c" "$T/m.c"; then echo "  $1: STALE PATTERN"; return; fi
  if ! build "$T/m.c" "$T/m" -w 2>/dev/null; then echo "  $1: does not build"; return; fi
  if V= runs "$T/m"; then echo "  $1: MISSED"; else echo "  $1: caught"; caught=$((caught+1)); fi
}
mutant plain_sum      's/if (comp != 0.0 \&\& isfinite(comp)) {/if (0) {/'
mutant range_edge     's/if (abs(raw) < 30000) {/if (abs(raw) <= 30000) {/'
mutant last_range     's/i = 2; \/\* Python/i = 0; \/* Python/'
mutant poll_ignored   's/if (s\[0\] \& 0x80) {/if (s[0] \& 0x40) {/'
mutant ppm_negative   's/vm_pyround(ppm > 0.0 ? ppm : 0.0, 1)/vm_pyround(ppm, 1)/'
mutant ibat_unsigned  's/q->ibat_ma = s16(a + 2);/q->ibat_ma = u16(a + 2);/'
mutant vbus_3bit      's/q->vbus_code = (st\[1\] >> 1) \& 0xF;/q->vbus_code = (st[1] >> 1) \& 0x7;/'
mutant watchdog_bits  's/(uint8_t)(r \& ~0x07)/(uint8_t)(r \& ~0x03)/'
mutant ts_scale       's/0\.0976563, 1)/0.0976562, 1)/'
mutant fifo_ignored   's/size_t m = n - off < chunk ? n - off : chunk;/size_t m = n - off;/'
mutant h1_unsigned    's/if (c->par_h1 > 2047) {/if (c->par_h1 > 4095) {/'
mutant p1_bytes       's/I_O_L = 10, I_O_M = 11/I_O_L = 11, I_O_M = 10/'
mutant hum_datasheet  's/(1 + (tk1sh \* temp_comp) + (tk1sh \* tk2sh \* temp_comp \* temp_comp))/((1 + tk1sh * temp_comp) * (1 + tk2sh * temp_comp))/'
mutant hum_in_double  's/(t \* 5120) - 76800;/((double)t * 5120) - 76800;/'
mutant temp_sum_float 's/return (float)(temp1 + temp2);/return (float)temp1 + (float)temp2;/'
mutant gas_range_3bit 's/e->gas_range = b\[16\] \& 0x0F;/e->gas_range = b[16] \& 0x07;/'
mutant run_gas_bme68x 's/0x71, 0x20)/0x71, 0x10)/'
mutant gas_valid_only 's/bool gas_ok = (e->status \& 0x30) == 0x30;/bool gas_ok = (e->status \& 0x20) != 0;/'
mutant one_try        's/for (int tries = 5; tries > 0; tries--)/for (int tries = 1; tries > 0; tries--)/'
mutant crc_extra      's/uint8_t ex = 170;/uint8_t ex = 171;/'
mutant json_int       's/!strpbrk(out, ".eEni")/0/'
echo "negative controls: $caught/$total caught"
# Not mutated: the 2-byte alignment of the charger's block read. With max_read odd it keeps each 16-bit ADC value in
# one transaction; the register model is static, so a torn value cannot show here (it would only on live silicon).
[ $fails -eq 0 ] && [ $caught -eq $total ] && echo "ALL PASS" || { echo "FAILED"; exit 1; }
