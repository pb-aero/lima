#!/usr/bin/env bash
# Host test of drivers/i2s_rp1_core.c (RP1 audio clocks + the polled DesignWare I2S receiver) against a register
# model, then the negative controls (each must FAIL). The model is our reading of Linux rpi-6.12.y clk-rp1.c and
# dwc-i2s.c, not RP1 silicon: this proves the driver keeps its own rules and gets 48 kHz from the registers it
# writes, not that RP1 behaves so. FIFO depth on RP1 is read from COMP_PARAM_1 at run time; the model tries 2..16.
#   ./run.sh
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../../drivers"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
CC() { cc -std=gnu11 -O2 "$@" -I"$SRC" "$HERE/test.c" -lm; }
runs() {   # binary [v] -> 0 if every scenario passes and each overrun class occurred somewhere
  local b=$1 out ok=0 all=""
  # seed, poll period us, poll jitter us, seconds
  for args in "1 100 50 2" "2 1500 500 1" "3 20 0 1" "4 250 100 1" "5 120 80 2"; do
    out=$("$b" $args 2>&1) || ok=1
    [ "${2:-}" = v ] && echo "  [$args] $(tail -1 <<<"$out")"
    all+="$out"$'\n'
  done
  for c in "[1-9][0-9]* must not overrun" "[1-9][0-9]* must overrun" "[1-9][0-9]* either"; do
    grep -Eq "PASS.*$c" <<<"$all" || { [ "${2:-}" = v ] && echo "  no scenario had: $c"; ok=1; }
  done
  [ "${2:-}" = v ] && grep -m1 "^run 0:" <<<"$all" | sed 's/^/  /'
  return $ok
}
CC -Wall -Wextra -Werror -o "$T/t" "$SRC/i2s_rp1_core.c" || exit 1
fails=0
runs "$T/t" v && echo "PASS" || { echo "FAIL"; fails=1; }

echo "== negative controls (each must be caught)"
caught=0; total=0
mutant() {
  total=$((total+1)); sed "$2" "$SRC/i2s_rp1_core.c" > "$T/m.c"
  if cmp -s "$SRC/i2s_rp1_core.c" "$T/m.c"; then echo "  $1: STALE PATTERN"; return; fi
  if ! CC -w -o "$T/m" "$T/m.c" 2>/dev/null; then echo "  $1: does not build"; return; fi
  if runs "$T/m"; then echo "  $1: MISSED"; else echo "  $1: caught"; caught=$((caught+1)); fi
}
mutant pll_not_down     's/WR(RP1AUD_CLK, RP1C_PLL_AUDIO_PWR, RP1C_PLL_PWR_MASK);//'
mutant no_lock_wait     's/while (!(RD(RP1AUD_CLK, RP1C_PLL_AUDIO_CS) \& RP1C_PLL_CS_LOCK))/while (0)/'
mutant dsmpd_inverted   's/WR(RP1AUD_CLK, RP1C_PLL_AUDIO_PWR, ff ? 0u : RP1C_PLL_PWR_DSMPD);/WR(RP1AUD_CLK, RP1C_PLL_AUDIO_PWR, ff ? RP1C_PLL_PWR_DSMPD : 0u);/'
mutant frac_truncated   's/div_fp64 += 1u << (32 - 24 - 1);//'
mutant locked_not_reuse 's/RD(RP1AUD_CLK, RP1C_PLL_AUDIO_FBDIV_INT) == fi \&\&/1 \&\&/'
mutant sec_not_reset    's/sec |= RP1C_PLL_SEC_RST;//'
mutant sec_left_reset   's/sec \&= ~RP1C_PLL_SEC_RST;//'
mutant sec_div_off      's/(RP1_AUDIO_SEC_DIV << RP1C_PLL_SEC_DIV_SHIFT)/((RP1_AUDIO_SEC_DIV + 1) << RP1C_PLL_SEC_DIV_SHIFT)/'
mutant clk_not_stopped  's/RD(RP1AUD_CLK, RP1C_CLK_I2S_CTRL) \& ~RP1C_CLK_CTRL_ENABLE;/RD(RP1AUD_CLK, RP1C_CLK_I2S_CTRL);/'
mutant clk_from_primary 's/(RP1_I2S_AUX_SEC << RP1C_CLK_CTRL_AUXSRC_SHIFT)/(1u << RP1C_CLK_CTRL_AUXSRC_SHIFT)/'
mutant depth_misread    's/((a->comp1 >> 2) \& 3u)/((a->comp1 >> 1) \& 3u)/'
mutant th_half          's/a->th = a->depth >= 4 ? a->depth \/ 4 : 1;/a->th = a->depth \/ 2;/'
mutant frame_32         's/WR(RP1AUD_I2S, DWI2S_CCR, DWI2S_CCR_64);/WR(RP1AUD_I2S, DWI2S_CCR, 0);/'
mutant word_16          's/WR(RP1AUD_I2S, DWI2S_RCR(0), DWI2S_RCR_32BIT);/WR(RP1AUD_I2S, DWI2S_RCR(0), 2);/'
mutant cfg_enabled      's/WR(RP1AUD_I2S, DWI2S_IER, 0);//'
mutant rx_before_lock   's/^int rp1aud_clock_setup(struct rp1aud \*a)$/int rp1aud_clock_setup(struct rp1aud *a) { return 0; }\nint unused_setup(struct rp1aud *a)/'
mutant r_before_l       '/lr\[2 \* n\] = /{N;s/lr\[2 \* n\] = \(.*\)LRBR\(.*\)\n\(.*\)lr\[2 \* n + 1\] = \(.*\)RRBR/lr[2 * n + 1] = \1RRBR\2\n\3lr[2 * n] = \4LRBR/;}'
mutant ror_not_read     's/(void)RD(RP1AUD_I2S, DWI2S_ROR(0)); \/\* read to clear \*\///'
mutant overrun_uncount  's/a->overruns++;//'
mutant no_room_check    's/|| max - n < a->th) {/) {/'
mutant frames_uncount   's/a->frames += n;//'
echo "negative controls: $caught/$total caught"
# Not mutated (equivalent in this model): the IMPL check on pll_audio_sec (the model always has it), RXFFR at start
# (the FIFO is empty when the receiver is first enabled), and reading one frame per ISR check instead of th (correct,
# only slower at 1 us a register read).
[ $fails -eq 0 ] && [ $caught -eq $total ] && echo "ALL PASS" || { echo "FAILED"; exit 1; }
