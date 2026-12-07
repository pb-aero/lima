/*
 * The AeroVault landing lock, pure C (no Zephyr headers): the firmware and the
 * Mac host test (tests/landing/) build the same code.
 *
 * A port of ChrisAerosense/aeronode @450cc88 (read-only):
 *   scripts/vault2/landing.py   Landing (on_gps, on_impact, height, _fire) and Mean20
 *   scripts/gps_gate.py         usable_fix
 * Same constants, same order of tests, same Python truthiness (`x = x or now`
 * restarts on a 0.0 time, as the Python does). Times are double seconds on the
 * box's monotonic clock.
 *
 * Events and the fire come out as the JSON vault2_service would write:
 * events compact ({"kind":"landing_lock_fast","field_alt_m":123.4}, box.event),
 * the fire as the dict Landing._fire returns (the SEAL/LOCK body adds to it).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef LANDING_H_
#define LANDING_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vault_mav.h" /* struct vm_gps: a gps_raw row as the Python dict held it */

#define LD_KT                 0.514444
#define LD_AIRBORNE_SPEED_MS  15.4
#define LD_AIRBORNE_HOLD_S    10.0
#define LD_FIELD_SLOW_MS      3.0
#define LD_FIELD_WINDOW_S     300.0
#define LD_REFAST_S           30.0
#define LD_ARM_HEIGHT_M       100.0
#define LD_TOUCH_HEIGHT_M     15.0
#define LD_ALT_FRESH_S        3.0
#define LD_SLOW_MS            10.3
#define LD_SLOW_HOLD_S        5.0
#define LD_DISARM_STOP_S      60.0
#define LD_TOUCH_G            2.0
#define LD_IMPACT_MAX_KT      90.0
#define LD_IMPACT_WINDOW_S    0.020
#define LD_MIN_SATS           6
#define LD_MAX_H_ACC_M        10.0

/* 5 min of slow fixes at the vault's 5 Hz gps_raw is 1,500; past this the oldest goes (counted). */
#define LD_SLOW_MAX 2048
#define LD_JSON_MAX 320

/* gps_gate.usable_fix */
bool ld_usable_fix(const struct vm_gps *g);

enum ld_out { LD_EVENT, LD_FIRE };
typedef void (*ld_emit_fn)(void *ctx, enum ld_out what, const char *json, size_t len);

struct landing {
	double touchdown_g;
	bool fired;
	char fire_json[LD_JSON_MAX];
	bool has_alt;
	double alt_t, alt;
	double slow_t[LD_SLOW_MAX], slow_a[LD_SLOW_MAX];
	uint32_t slow_head, slow_n, slow_overflow;
	bool has_fast_since, fast;
	double fast_since;
	bool has_field;
	double field, max_h;
	bool armed;
	bool has_stop, has_slow;
	double stop_since, slow_since;
	double peak;
	bool has_gs;
	double gs_t, gs_kt;
};

void ld_init(struct landing *l, double touchdown_g);
/* Landing.on_gps: a gps_raw row (the rate gate already kept it) at now. */
void ld_on_gps(struct landing *l, const struct vm_gps *g, double now, ld_emit_fn emit, void *ctx);
/* Landing.on_impact: a 20 ms mean |a| peak (g) at now. */
void ld_on_impact(struct landing *l, double peak, double now, ld_emit_fn emit, void *ctx);

/* Mean20: the 20 ms running mean of |a| over the FULL-rate samples, restarted at a hole in the sample index. */
#define LD_MEAN_MAX 400 /* window samples: 20 ms up to 20 kHz */
struct ld_mean20 {
	double win[LD_MEAN_MAX];
	uint32_t have; /* samples since the last restart, capped at the window */
	uint32_t pos;
	bool has_next;
	uint32_t next;
};

void ld_mean20_init(struct ld_mean20 *m);
/*
 * Mean20.peak: acc is n samples of (x, y, z) counts. Returns true and *peak when
 * at least one full window ends in this block (the Python returns None otherwise).
 */
bool ld_mean20_peak(struct ld_mean20 *m, const int16_t (*acc)[3], uint32_t n, double lsb_per_g,
		    uint32_t first_index, double fs, double *peak);

/* repr(round(x, nd)) as json.dumps writes it (|x| < 1e15). Exposed for the tests. */
int ld_fmt_round(char *out, size_t cap, double x, int nd);

#endif /* LANDING_H_ */
