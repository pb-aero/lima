/*
 * cs_json.h — a collector record as Python's json.dumps writes it (default separators ", " and ": ",
 * ensure_ascii, floats as repr(), NaN/Infinity as Python writes them), so a box's session JSONL line is byte for byte
 * the collector's: `json.dumps({"ts": ..., "stream": ..., "data": ..., "ts_mono": ..., "boot_id": ...})`
 * (aeronode src/aeronode/collector.py on_message, @450cc88). Pure C.
 *
 * Floats: repr() is the shortest decimal string that reads back to the same double, fixed notation when the decimal
 * point falls within 16 digits, else exponent (Python's float_repr_style "short"). It is found here by asking
 * snprintf for 1..17 significant digits and keeping the first that strtod reads back exactly. That relies on the C
 * library rounding correctly: macOS's does; the firmware's (picolibc) is checked by the same test run in QEMU.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef CS_JSON_H_
#define CS_JSON_H_

#include <stddef.h>
#include <stdint.h>

#include "cs_rec.h"

/* repr(x) as json.dumps writes it (NaN, Infinity, -Infinity for the non-finite); returns its length, or -1 when cap is
 * too small. Always NUL-terminates when cap > 0. */
int cs_float_repr(char *buf, size_t cap, double x);

/* json.dumps(r) without a newline; returns the length, or -1 when cap is too small */
int cs_json_dumps(char *buf, size_t cap, const struct cs_rec *r);

/* the collector's _now_iso for a whole-millisecond UTC time: "YYYY-MM-DDTHH:MM:SS.mmm+00:00"
 * (datetime.fromtimestamp(ms / 1000, tz=timezone.utc).isoformat(timespec="milliseconds")); cap >= 30 */
int cs_iso_utc_ms(char *buf, size_t cap, int64_t unix_ms);

#endif
