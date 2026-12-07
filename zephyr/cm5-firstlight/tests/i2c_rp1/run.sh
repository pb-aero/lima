#!/usr/bin/env bash
# Host test of drivers/i2c_rp1_core.c (the polled RP1 I2C driver's protocol) against a DW_apb_i2c register model,
# then the negative controls (each must FAIL). The model is our reading of the databook and of Linux
# i2c-designware, not RP1 silicon: this proves the driver keeps its own rules, not that RP1 behaves so.
#   ./run.sh
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../../drivers"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
build() { cc -std=c11 -O2 -Wall -Wextra -Werror -I"$SRC" -o "$2" "$HERE/test.c" "$1"; }
runs() {   # binary -> 0 if every run passes and the SCL counts are Linux's
  local b=$1 out ok=0
  for args in "1 20000" "2 20000" "3 20000" "4 20000 64 64 20" "5 20000 8 8 50"; do
    out=$("$b" $args 2>&1) || ok=1
    [ "${2:-}" = v ] && echo "  $out"
    # Linux i2c_dw_scl_hcnt/lcnt at 200 MHz: fast 0.6/1.3 us + 300/100 ns -> 177/279; standard 4.0/4.7 us -> 857/959
    grep -q 'FS HCNT/LCNT 177/279, SS 857/959, CON 0x65' <<<"$out" || ok=1
  done
  return $ok
}
build "$SRC/i2c_rp1_core.c" "$T/t" || exit 1
fails=0
runs "$T/t" v && echo "PASS" || { echo "FAIL"; fails=1; }

echo "== negative controls (each must be caught)"
caught=0; total=0
mutant() {
  total=$((total+1)); sed "$2" "$SRC/i2c_rp1_core.c" > "$T/m.c"
  if cmp -s "$SRC/i2c_rp1_core.c" "$T/m.c"; then echo "  $1: STALE PATTERN"; return; fi
  if ! cc -std=c11 -O2 -w -I"$SRC" -o "$T/m" "$HERE/test.c" "$T/m.c" 2>/dev/null; then echo "  $1: does not build"; return; fi
  if runs "$T/m"; then echo "  $1: MISSED"; else echo "  $1: caught"; caught=$((caught+1)); fi
}
mutant no_irq_lock   's/d->lock(d->ctx, true);//'
mutant no_stop       's/c |= DWI_CMD_STOP;//'
mutant stop_each_msg 's/(last_msg || m\[i\].stop)/1/'
mutant tar_enabled   's/err = set_enable(d, false);\n\t\tif (err) {/X/; /if (addr != d->tar)/,/WR(DWI_TAR/ s/err = set_enable(d, false);/err = 0;/'
mutant no_size_check 's/if (cmds > d->tx_depth || reads > d->rx_depth) {/if (0) {/'
mutant abort_ignored 's/if (raw \& DWI_INTR_TX_ABRT) {/if (0) {/'
mutant tar_cached    's/if (addr != d->tar) {/if (d->tar == 0xffff) {/'
mutant hcnt_off      's/+ 500000u) \/ 1000000u) - 3u;/+ 500000u) \/ 1000000u) - 2u;/'
mutant lcnt_sda_tf   's/dwi2c_lcnt(khz, 1300, 100)/dwi2c_lcnt(khz, 1300, 300)/'
mutant fast_as_std   's/con |= DWI_CON_SPEED_FAST;/con |= DWI_CON_SPEED_STD;/'
mutant rx_reversed   's/m\[i\].buf\[k\] = (uint8_t)RD(DWI_DATA_CMD);/m[i].buf[m[i].len - 1 - k] = (uint8_t)RD(DWI_DATA_CMD);/'
echo "negative controls: $caught/$total caught"
# Not mutated: the RESTART bit before a message flagged restart. Between two reads of a register-pointer device
# a repeated START changes nothing the model (or a real BMP581) can see: an equivalent mutant here.
[ $fails -eq 0 ] && [ $caught -eq $total ] && echo "ALL PASS" || { echo "FAILED"; exit 1; }
