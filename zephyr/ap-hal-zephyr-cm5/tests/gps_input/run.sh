#!/bin/bash
# Host test of src/gps_input.c: build, grade with pymavlink, then the negative controls (each must FAIL).
set -u
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$HERE/../../src; FL=$HERE/../../../cm5-firstlight/src
OUT=${OUT:-$HERE/out}; mkdir -p "$OUT"
. ~/zephyrproject/.venv/bin/activate
build() { cc -std=c11 -O2 -Wall -Wextra -ffp-contract=off -I"$SRC" -I"$FL" "$@" -o "$OUT/t" "$HERE/test.c" "$SRC/gps_input.c" "$FL/gps_synth.c" "$FL/f10.c" -lm; }
build || exit 1
python3 -I "$HERE/check.py" "$OUT/t" ${N:-2000}; ok=$?
echo "== negative controls (each must be caught)"
caught=0; total=0
mutant() {   # name, sed expression on gps_input.c
  total=$((total+1)); sed "$2" "$SRC/gps_input.c" > "$OUT/mut.c"
  if cmp -s "$SRC/gps_input.c" "$OUT/mut.c"; then echo "  $1: STALE PATTERN (source unchanged)"; return; fi
  cc -std=c11 -O2 -w -ffp-contract=off -I"$SRC" -I"$FL" -o "$OUT/m" "$HERE/test.c" "$OUT/mut.c" "$FL/gps_synth.c" "$FL/f10.c" -lm || { echo "  $1: did not build"; return; }
  if python3 -I "$HERE/check.py" "$OUT/m" 300 > "$OUT/mut.log" 2>&1; then echo "  $1: MISSED"; else echo "  $1: caught"; caught=$((caught+1)); fi
}
mutant crc_extra      's/crc = crc_acc(crc, crc_extra);/crc = crc_acc(crc, crc_extra ^ 1);/'
mutant no_truncation  's/while (len > 1 \&\& payload\[len - 1\] == 0)/while (0)/'
# (GPS_LEAP_S 17 is an equivalent mutant: the week is rounded from GPS time - time of week, so a 1 s error never
#  moves it — by design, see gps_input.c)
mutant week_floor     's/llround((gps_s - r->itow_ms \/ 1000.0) \/ 604800.0)/(long long)(gps_s \/ 604800.0)/'
mutant fix4_as_nofix  's/(r->fix_type == 3 || r->fix_type == 4)/(r->fix_type == 3)/'
mutant no_fixok_gate  's/!r->fix_ok ? 1 : //'
mutant hdop_always    's/r->has_dop ? r->hdop : r->pdop/r->hdop/'
mutant lat_trunc      's/llround(r->lat \* 1e7)/(long)(r->lat * 1e7)/'
mutant swap_vn_ve     's/putf(p + 32, m->vn)/putf(p + 32, m->ve)/'
mutant no_week_clamp  's/(week > 0 \&\& week <= 0xffff) ? (uint16_t)week : 0/(uint16_t)week/'
mutant text_no_chunkseq 's/p\[53\] = chunk_seq;/p[53] = 0;/'
mutant text_49       's/n < STATUSTEXT_TEXT ? n : STATUSTEXT_TEXT/n < 49 ? n : 49/'
mutant time_week_off  's/put16(p + 58, m->time_week)/put16(p + 58, m->time_week + 1)/'
echo "negative controls: $caught/$total caught"
[ $ok -eq 0 ] && [ $caught -eq $total ]
