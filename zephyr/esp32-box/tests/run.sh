#!/bin/bash
# Parity of the box's collector C and MAVLink frames with aeronode's own Python and pymavlink (tests/parity.py), the
# vault LAYOUT header against vault2's, then mutants that must FAIL.
# usage: tests/run.sh <aeronode checkout @450cc88> <mav sample .jsonl.gz>
#   sample: aeronode v1_gate_evidence/fan_sweep_20260731T100540Z/mav.jsonl.gz (raw MAVLink, decoded by aeronode's own
#   decoders into the records the collector would see)
set -u
AN=$1; SAMPLE=$2
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$HERE/../src
VM=$HERE/../../cm5-firstlight/src       # vault_mav.c: the X.25 CRC and CRC_EXTRA table the frames use
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
PY=${PYTHON:-python3}

$PY -I "$HERE/parity.py" gen "$AN/src" "$SAMPLE" "$AN/config.toml" "$W/cases.txt" "$W/expect.txt" || exit 2
# the vault's LAYOUT header is vault2.layout_payload()'s, regenerated here: a hand edit or a vault2 change fails
$PY -I "$HERE/gen_layout.py" "$AN/scripts/vault2" | diff -q - "$SRC/aerovault_layout_box.h" > /dev/null \
	&& echo "layout: src/aerovault_layout_box.h = gen_layout.py's" || { echo "layout: src/aerovault_layout_box.h is stale"; exit 1; }

build() {   # build [dir with mutated sources]
	local s=${1:-$SRC}
	cc -std=c11 -O1 -Wall -Wextra -Werror -ffp-contract=off -I"$s" "$s/cs_rec.c" "$s/cs_store.c" "$s/cs_json.c" "$s/cs_decode.c" "$s/box_mavlink.c" "$VM/vault_mav.c" -I"$VM" \
		"$HERE/parity_main.c" -lm -o "$W/parity" 2>"$W/cc.log" || { cat "$W/cc.log"; return 1; }
}

build || exit 1
"$W/parity" "$W/cases.txt" > "$W/got.txt" || exit 1
$PY -I "$HERE/parity.py" check "$W/expect.txt" "$W/got.txt"; rc=$?
[ $rc -eq 0 ] || exit 1

# negative controls: each mutant changes one rule the Python has; the parity check must FAIL on every one
mutants=(
	"cs_store.c~now - s->last_t < 0.95 / rate~now - s->last_t < 1.0 / rate~cap spacing 0.95"
	"cs_store.c~severity_of(data) <= cfg->st_keep_sev~severity_of(data) < cfg->st_keep_sev~keep severity <="
	"cs_store.c~return v->i ? (int)v->i : 7;~return (int)v->i;~severity 0 or 7"
	"cs_store.c~\"fc_boot_ms\", ~\"fc_boot_ms_x\", ~dedup ignores fc_boot_ms"
	"cs_store.c~\"mav_seq\", ~\"mav_seq_x\", ~dedup ignores mav_seq"
	"cs_store.c~if (st->n_texts > CS_STORE_MAX_TEXTS - 1) {~if (st->n_texts > CS_STORE_MAX_TEXTS - 2) {~table clear at > 512"
	"cs_store.c~if (!exempt) {~if (!exempt || exempt) {~exempt skips the cap"
	"cs_store.c~now - hit->t < cfg->st_dedupe_s~now - hit->t <= cfg->st_dedupe_s~statustext window <"
	"cs_store.c~now - s->last_t < cfg->heartbeat_s~now - s->last_t <= cfg->heartbeat_s~heartbeat <"
	"cs_store.c~if (!s->last_none && content_eq~if (content_eq~prev is None"
	"cs_store.c~	for (unsigned i = 0; i < st->n_streams; i++) {\n		st->s[i].have_last = false;~	for (unsigned i = 0; i < 0; i++) {\n		st->s[i].have_last = false;~new session resets"
	"cs_rec.c~return a->f == b->f;~return memcmp(&a->f, &b->f, sizeof(double)) == 0;~float == (-0.0, NaN)"
	"cs_rec.c~if (is_num(a) && is_num(b)) {~if (a->t == b->t && is_num(a)) {~1 == 1.0 == True"
	"cs_json.c~decpt > -4 && decpt <= 16~decpt > -4 && decpt <= 15~repr fixed up to 16"
	"cs_json.c~decpt > -4 && decpt <= 16~decpt > -5 && decpt <= 16~repr exponent below 1e-4"
	"cs_json.c~put_s(o, \", \");~put_s(o, \",\");~item separator"
	"cs_json.c~put_s(o, \": \");~put_s(o, \":\");~key separator"
	"cs_json.c~\"e%c%02d\"~\"e%c%d\"~exponent two digits"
	"cs_json.c~put_s(o, \"NaN\");~put_s(o, \"nan\");~NaN"
	"cs_json.c~\\\\u%04x~\\\\u%04X~lower-case hex"
	"cs_json.c~if (c < 0x20 || c == 0x7f) {~if (c < 0x20) {~DEL escaped"
	"cs_json.c~if (c < 0x20 || c == 0x7f) {~if (c < 0x1f || c == 0x7f) {~control chars"
	"cs_json.c~for (int p = 1; p <= 17; p++) {~for (int p = 2; p <= 17; p++) {~shortest digits"
	"cs_json.c~put_s(o, \"0.0\");~put_s(o, \"0\");~zero"
	"cs_decode.c~cs_pymod360(F(m->yaw) * rad_to_deg)~F(m->yaw) * rad_to_deg~attitude yaw % 360"
	"cs_decode.c~cs_put_float(r, \"q4\", cs_pyround(F(m->q4), 6));~cs_put_float(r, \"q4\", cs_pyround(F(m->q4), 5));~attitude_q round 6"
	"cs_decode.c~climb < -60.0 || climb > 60.0~climb <= -60.0 || climb > 60.0~vfr_hud climb clamp"
	"cs_decode.c~#define MS_TO_KT 1.94384~#define MS_TO_KT 1.943844~knots factor"
	"cs_decode.c~if (m->hdg != 65535) {~if (m->hdg != 65534) {~track_deg None at 65535"
	"box_mavlink.c~	w2(&w, &m->heading);\n	w2(&w, &m->throttle);~	w2(&w, &m->throttle);\n	w2(&w, &m->heading);~VFR_HUD wire order"
	"box_mavlink.c~	w4(&w, &m->airspeed_variance);  /* extension */~	w4(&w, &m->compass_variance);~EKF_STATUS extension field"
	"box_mavlink.c~	while (len > 1 && w->p[len - 1] == 0) {~	while (len > 1 && w->p[len - 1] == 1) {~MAVLink 2 zero trim"
	"box_mavlink.c~	crc = vm_x25(&ex, 1, crc);~	(void)ex;~CRC_EXTRA"
	"cs_decode.c~} else if (e > 0) {~} else if (e >= 0) {~round half by the exact error"
	"cs_decode.c~k = fmod(fl, 2.0) == 0.0 ? fl : fl + 1;~k = fl + 1;~round half to even"
	"cs_decode.c~return k == 0 ? copysign(0.0, x) : k / s;~return k / s;~round to -0.0"
	"cs_decode.c~		m = 0.0;        /* copysign(0, 360) */~		m = m + 0.0 * m;~% 360 of -0.0"
)
caught=0; total=0
for m in "${mutants[@]}"; do
	IFS='~' read -r file from to name <<< "$m"
	total=$((total + 1))
	rm -rf "$W/m"; cp -r "$SRC" "$W/m"
	if ! FROM="$from" TO="$to" $PY -I -c '
import os, sys
p = sys.argv[1]; s = open(p).read()
f = os.environ["FROM"].replace("\\n", "\n"); t = os.environ["TO"].replace("\\n", "\n")
if s.count(f) != 1: sys.exit(1)
open(p, "w").write(s.replace(f, t))' "$W/m/$file"; then
		echo "  MUTANT NOT APPLIED: $name"; continue
	fi
	if ! build "$W/m"; then echo "  mutant $name: does not build"; continue; fi
	"$W/parity" "$W/cases.txt" > "$W/got_m.txt" 2>/dev/null
	if $PY -I "$HERE/parity.py" check "$W/expect.txt" "$W/got_m.txt" > /dev/null; then
		echo "  MUTANT SURVIVED: $name"
	else
		caught=$((caught + 1))
	fi
done
echo "mutants: $caught/$total caught"
[ $caught -eq $total ] && echo "ALL PASS" || { echo "FAIL"; exit 1; }
