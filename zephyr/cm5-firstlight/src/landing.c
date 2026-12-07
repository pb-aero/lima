/*
 * The AeroVault landing lock. See landing.h for what this ports.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "landing.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool ld_usable_fix(const struct vm_gps *g)
{
	if (g->fix_type < 3) {
		return false;
	}
	if (g->satellites < LD_MIN_SATS) {
		return false;
	}
	if (g->has_hacc && g->h_acc_m > LD_MAX_H_ACC_M) {
		return false;
	}
	return true;
}

/*
 * repr(round(x, nd)): the value is the double nearest k / 10^nd, and below 1e15
 * that decimal (trailing zeros trimmed, at least one digit after the point) is
 * its shortest round-trip form, which is what repr gives.
 */
int ld_fmt_round(char *out, size_t cap, double x, int nd)
{
	if (!isfinite(x)) { /* json.dumps: NaN, Infinity, -Infinity */
		return snprintf(out, cap, "%s", isnan(x) ? "NaN" : x > 0 ? "Infinity" : "-Infinity");
	}
	static const double p10[] = {1, 10, 100, 1e3, 1e4};
	double s = p10[nd];
	long long k = (long long)rint(fabs(vm_pyround(x, nd)) * s);
	long long ip = k / (long long)s, fp = k % (long long)s;
	char frac[8];
	int fd = nd;

	snprintf(frac, sizeof(frac), "%0*lld", nd, fp);
	while (fd > 1 && frac[fd - 1] == '0') {
		fd--;
	}
	if (nd == 0) {
		frac[0] = '0';
		fd = 1;
	}
	frac[fd] = 0;
	return snprintf(out, cap, "%s%lld.%s", signbit(x) ? "-" : "", ip, frac);
}

static void init_state(struct landing *l)
{
	l->has_fast_since = l->fast = false;
	l->has_field = false;
	l->has_stop = l->has_slow = false;
	l->slow_head = l->slow_n = 0;
}

void ld_init(struct landing *l, double touchdown_g)
{
	memset(l, 0, sizeof(*l));
	l->touchdown_g = touchdown_g;
	init_state(l);
}

static void slow_push(struct landing *l, double t, double a)
{
	if (l->slow_n == LD_SLOW_MAX) {
		l->slow_head = (l->slow_head + 1) % LD_SLOW_MAX;
		l->slow_n--;
		l->slow_overflow++;
	}
	uint32_t i = (l->slow_head + l->slow_n) % LD_SLOW_MAX;

	l->slow_t[i] = t;
	l->slow_a[i] = a;
	l->slow_n++;
}

static int cmp_d(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y;
}

/* float(np.median(...)): the middle value, or the mean of the two middle values */
static double slow_median(const struct landing *l)
{
	static double v[LD_SLOW_MAX];

	for (uint32_t i = 0; i < l->slow_n; i++) {
		v[i] = l->slow_a[(l->slow_head + i) % LD_SLOW_MAX];
	}
	qsort(v, l->slow_n, sizeof(double), cmp_d);
	uint32_t h = l->slow_n / 2;

	return l->slow_n % 2 ? v[h] : (v[h - 1] + v[h]) / 2.0;
}

/* `x = x or now`: a 0.0 time is falsy in the Python, so it restarts */
static void since(bool *has, double *t, double now)
{
	if (!*has || *t == 0.0) {
		*t = now;
	}
	*has = true;
}

static void reset_to(struct landing *l, double now, double alt)
{
	init_state(l);
	slow_push(l, now, alt);
}

static void event2(ld_emit_fn emit, void *ctx, const char *kind, const char *k1, double v1, const char *k2,
		   double v2)
{
	char j[LD_JSON_MAX], a[40], b[40];
	int n;

	ld_fmt_round(a, sizeof(a), v1, 1);
	if (k2) {
		ld_fmt_round(b, sizeof(b), v2, 1);
		n = snprintf(j, sizeof(j), "{\"kind\":\"%s\",\"%s\":%s,\"%s\":%s}", kind, k1, a, k2, b);
	} else {
		n = snprintf(j, sizeof(j), "{\"kind\":\"%s\",\"%s\":%s}", kind, k1, a);
	}
	emit(ctx, LD_EVENT, j, (size_t)n);
}

/* Landing._fire: {"reason", "touchdown_g", "field_alt_m", "max_height_m", **extra} (json.dumps defaults) */
static void fire(struct landing *l, const char *how, const char *extra, ld_emit_fn emit, void *ctx)
{
	char fa[40] = "null", mh[40] = "null", g[40];

	if (l->has_field) {
		ld_fmt_round(fa, sizeof(fa), l->field, 1);
		ld_fmt_round(mh, sizeof(mh), l->max_h, 1);
	}
	for (int p = 1; p <= 17; p++) { /* repr: the shortest form that reads back as the same double */
		snprintf(g, sizeof(g), "%.*g", p, l->touchdown_g);
		if (strtod(g, NULL) == l->touchdown_g) {
			break;
		}
	}
	if (!strpbrk(g, ".enN")) {
		strcat(g, ".0");
	}
	int n = snprintf(l->fire_json, sizeof(l->fire_json),
			 "{\"reason\": \"landing lock (pseudo-crash): %s\", \"touchdown_g\": %s, \"field_alt_m\": %s, "
			 "\"max_height_m\": %s, %s}",
			 how, g, fa, mh, extra);
	l->fired = true;
	emit(ctx, LD_FIRE, l->fire_json, (size_t)n);
}

void ld_on_gps(struct landing *l, const struct vm_gps *d, double now, ld_emit_fn emit, void *ctx)
{
	if (l->fired || !ld_usable_fix(d)) {
		return;
	}
	if (!d->has_alt || !d->has_kt) {
		return;
	}
	double alt = d->alt_msl_m, kt = d->gps_groundspeed_kt, gs = kt * LD_KT;

	l->has_alt = true;
	l->alt_t = now;
	l->alt = alt;
	l->has_gs = true;
	l->gs_t = now;
	l->gs_kt = kt;
	if (!l->fast) {
		if (gs < LD_FIELD_SLOW_MS) {
			slow_push(l, now, alt);
		}
		while (l->slow_n && l->slow_t[l->slow_head] < now - LD_FIELD_WINDOW_S) {
			l->slow_head = (l->slow_head + 1) % LD_SLOW_MAX;
			l->slow_n--;
		}
		if (gs > LD_AIRBORNE_SPEED_MS) {
			since(&l->has_fast_since, &l->fast_since, now);
			if (now - l->fast_since >= LD_AIRBORNE_HOLD_S && l->slow_n) {
				l->fast = true;
				l->field = slow_median(l);
				l->has_field = true;
				l->max_h = alt - l->field;
				event2(emit, ctx, "landing_lock_fast", "field_alt_m", l->field, NULL, 0);
			}
		} else {
			l->has_fast_since = false;
		}
		return;
	}
	double h = alt - l->field;

	if (h > l->max_h) { /* max(self.max_h, h) */
		l->max_h = h;
	}
	if (!l->armed) {
		if (h > LD_ARM_HEIGHT_M) {
			l->armed = true;
			l->has_stop = false;
			event2(emit, ctx, "landing_lock_armed", "height_m", h, "field_alt_m", l->field);
		} else if (gs < LD_FIELD_SLOW_MS) {
			since(&l->has_stop, &l->stop_since, now);
			if (now - l->stop_since >= LD_REFAST_S) {
				reset_to(l, now, alt);
			}
		} else {
			l->has_stop = false;
		}
		return;
	}
	if (h <= LD_TOUCH_HEIGHT_M && gs < LD_SLOW_MS) {
		since(&l->has_slow, &l->slow_since, now);
		if (now - l->slow_since >= LD_SLOW_HOLD_S) {
			char ex[200], hh[40], k[40], g[40];

			ld_fmt_round(hh, sizeof(hh), h, 1);
			ld_fmt_round(k, sizeof(k), kt, 1);
			snprintf(g, sizeof(g), "%g", l->touchdown_g);
			snprintf(ex, sizeof(ex),
				 "\"height_m\": %s, \"groundspeed_kt\": %s, \"note\": \"no touchdown impact over %s g was seen\"",
				 hh, k, g);
			fire(l, "rollout", ex, emit, ctx);
			return;
		}
	} else {
		l->has_slow = false;
	}
	if (gs < LD_FIELD_SLOW_MS) {
		since(&l->has_stop, &l->stop_since, now);
		if (now - l->stop_since >= LD_DISARM_STOP_S) {
			event2(emit, ctx, "landing_lock_disarmed", "height_m", h, "field_alt_m", l->field);
			l->armed = false;
			reset_to(l, now, alt);
		}
	} else {
		l->has_stop = false;
	}
}

void ld_on_impact(struct landing *l, double peak, double now, ld_emit_fn emit, void *ctx)
{
	if (peak > l->peak) { /* max(self.peak, peak) */
		l->peak = peak;
	}
	if (l->fired || !l->armed || peak <= l->touchdown_g) {
		return;
	}
	if (!l->has_field || !l->has_alt || now - l->alt_t > LD_ALT_FRESH_S) { /* height(now) is None */
		return;
	}
	double h = l->alt - l->field;

	if (h > LD_TOUCH_HEIGHT_M) {
		return;
	}
	if (!l->has_gs || now - l->gs_t > LD_ALT_FRESH_S || l->gs_kt >= LD_IMPACT_MAX_KT) {
		return;
	}
	char ex[192], p[40], hh[40], k[40];

	ld_fmt_round(p, sizeof(p), peak, 2);
	ld_fmt_round(hh, sizeof(hh), h, 1);
	ld_fmt_round(k, sizeof(k), l->gs_kt, 1);
	snprintf(ex, sizeof(ex), "\"mean20_g\": %s, \"height_m\": %s, \"groundspeed_kt\": %s", p, hh, k);
	fire(l, "touchdown impact", ex, emit, ctx);
}

/* ── Mean20 ────────────────────────────────────────────────────────────────── */
void ld_mean20_init(struct ld_mean20 *m)
{
	memset(m, 0, sizeof(*m));
}

bool ld_mean20_peak(struct ld_mean20 *m, const int16_t (*acc)[3], uint32_t n, double lsb_per_g,
		    uint32_t first_index, double fs, double *peak)
{
	double w = rint(LD_IMPACT_WINDOW_S * fs); /* round(): half to even */
	uint32_t win = w < 1 ? 1 : (uint32_t)w;
	bool any = false;
	double best = 0;

	if (win > LD_MEAN_MAX) {
		win = LD_MEAN_MAX;
	}
	if (m->has_next && first_index != m->next) {
		m->have = 0; /* a hole in the sample index: never average across it */
		m->pos = 0;
	}
	m->has_next = true;
	m->next = first_index + n;
	for (uint32_t i = 0; i < n; i++) {
		double x = acc[i][0], y = acc[i][1], z = acc[i][2];

		m->win[m->pos] = sqrt(x * x + y * y + z * z) / lsb_per_g;
		m->pos = (m->pos + 1) % win;
		if (m->have < win) {
			m->have++;
		}
		if (m->have == win) {
			double s = 0;

			for (uint32_t j = 0; j < win; j++) {
				s += m->win[j] * (1.0 / win);
			}
			if (!any || s > best) {
				best = s;
			}
			any = true;
		}
	}
	if (any) {
		*peak = best;
	}
	return any;
}
