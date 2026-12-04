/*
 * f10.c — BB2's own-GPS reader (DAN-F10N, UBX) in pure C. A port of aeronode scripts/sensors/f10_reader.py @450cc88;
 * host-tested against that file trace for trace (tests/f10). See f10.h.
 *
 * Where this differs from the Python, on purpose:
 *   - NAV-PVT with valid = 0x07 but an impossible calendar (second 60 in a leap second, month 0): the Python's
 *     datetime() raises and the reader dies; here the row just has no UTC.
 *   - One MGA-DBD dump is kept in F10_DUMP_CAP bytes; a bigger one is "overflow" and not saved (the Python keeps
 *     any size). The F10's own dumps are about 25 entries (tests/f10).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "f10.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ little-endian helpers */

static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t u32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int32_t i32(const uint8_t *p) { return (int32_t)u32(p); }
static void put16(uint8_t *p, uint16_t v) { p[0] = v & 0xff; p[1] = v >> 8; }
static void put32(uint8_t *p, uint32_t v)
{
	p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; p[2] = (v >> 16) & 0xff; p[3] = v >> 24;
}

/* ------------------------------------------------------------------ framer (UbxStream) */

void f10_checksum(const uint8_t *b, size_t n, uint8_t *a, uint8_t *c)
{
	uint8_t x = 0, y = 0;

	for (size_t i = 0; i < n; i++) {
		x = (uint8_t)(x + b[i]);
		y = (uint8_t)(y + x);
	}
	*a = x;
	*c = y;
}

void f10_stream_init(struct f10_stream *u)
{
	u->len = 0;
	u->bad = 0;
}

static void drop(struct f10_stream *u, size_t k)
{
	memmove(u->buf, u->buf + k, u->len - k);
	u->len -= k;
}

void f10_stream_feed(struct f10_stream *u, const uint8_t *d, size_t n, double mono, f10_frame_cb cb, void *ctx)
{
	if (n > F10_READ_MAX) {
		n = F10_READ_MAX;              /* the port never hands more (f10.h) */
	}
	memcpy(u->buf + u->len, d, n);     /* the leftover is < F10_FRAME_MAX, so this fits */
	u->len += n;
	for (;;) {
		size_t i = 0;

		while (i + 1 < u->len && !(u->buf[i] == 0xb5 && u->buf[i + 1] == 0x62)) {
			i++;
		}
		if (i + 1 >= u->len) {         /* no sync: keep the last byte */
			if (u->len > 1) {
				drop(u, u->len - 1);
			}
			return;
		}
		if (i) {
			drop(u, i);
		}
		if (u->len < 8) {
			return;
		}
		uint16_t ln = u16(u->buf + 4);

		if (ln > 1024) {
			u->bad++;
			drop(u, 2);
			continue;
		}
		if (u->len < 8u + ln) {
			return;
		}
		uint8_t a, c;

		f10_checksum(u->buf + 2, 4u + ln, &a, &c);
		if (a != u->buf[6 + ln] || c != u->buf[7 + ln]) {
			u->bad++;
			drop(u, 2);
			continue;
		}
		cb(ctx, u->buf[2], u->buf[3], u->buf + 6, ln, mono);
		drop(u, 8u + ln);
	}
}

/* ------------------------------------------------------------------ builders */

size_t f10_ubx(uint8_t *out, uint8_t cls, uint8_t id, const uint8_t *p, uint16_t n)
{
	out[0] = 0xb5;
	out[1] = 0x62;
	out[2] = cls;
	out[3] = id;
	put16(out + 4, n);
	if (n) {
		memmove(out + 6, p, n);
	}
	f10_checksum(out + 2, 4u + n, &out[6 + n], &out[7 + n]);
	return 8u + n;
}

/* days since 1970-01-01 of a proleptic Gregorian date (H. Hinnant's days_from_civil) */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
	y -= m <= 2;
	const int64_t era = (y >= 0 ? y : y - 399) / 400;
	const unsigned yoe = (unsigned)(y - era * 400);
	const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;

	return era * 146097 + (int64_t)doe - 719468;
}

struct civil { int year, mon, mday, hour, min, sec; };

static void civil_from_secs(int64_t t, struct civil *c)
{
	int64_t z = t >= 0 ? t / 86400 : (t - 86399) / 86400;
	int64_t sod = t - z * 86400;

	c->hour = (int)(sod / 3600);
	c->min = (int)(sod / 60 % 60);
	c->sec = (int)(sod % 60);
	z += 719468;
	const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	const unsigned doe = (unsigned)(z - era * 146097);
	const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const unsigned mp = (5 * doy + 2) / 153;

	c->mday = (int)(doy - (153 * mp + 2) / 5 + 1);
	c->mon = (int)(mp < 10 ? mp + 3 : mp - 9);
	c->year = (int)((int64_t)yoe + era * 400 + (c->mon <= 2));
}

size_t f10_mga_time_utc(uint8_t *out, double t, double acc_s, int leap)
{
	uint8_t p[24];
	struct civil g;

	civil_from_secs((int64_t)floor(t), &g);   /* time.gmtime(t) */
	p[0] = 0x10;
	p[1] = 0;
	p[2] = 0;
	p[3] = (uint8_t)(int8_t)leap;
	put16(p + 4, (uint16_t)g.year);
	p[6] = (uint8_t)g.mon;
	p[7] = (uint8_t)g.mday;
	p[8] = (uint8_t)g.hour;
	p[9] = (uint8_t)g.min;
	p[10] = (uint8_t)g.sec;
	p[11] = 0;
	put32(p + 12, (uint32_t)(fmod(t, 1.0) * 1e9));         /* int((t % 1) * 1e9) */
	put16(p + 16, (uint16_t)acc_s);
	put16(p + 18, 0);
	put32(p + 20, (uint32_t)(fmod(acc_s, 1.0) * 1e9));
	return f10_ubx(out, 0x13, 0x40, p, sizeof(p));
}

size_t f10_mga_pos_llh(uint8_t *out, double lat, double lon, double alt_m, double acc_m)
{
	uint8_t p[20];

	p[0] = 0x01;
	p[1] = 0;
	put16(p + 2, 0);
	put32(p + 4, (uint32_t)(int32_t)rint(lat * 1e7));      /* round(): half to even, as rint */
	put32(p + 8, (uint32_t)(int32_t)rint(lon * 1e7));
	put32(p + 12, (uint32_t)(int32_t)rint(alt_m * 100));
	put32(p + 16, (uint32_t)rint(acc_m * 100));
	return f10_ubx(out, 0x13, 0x40, p, sizeof(p));
}

size_t f10_valset_ram(uint8_t *out, uint32_t key, uint8_t value)
{
	uint8_t p[9] = {0, 0x01, 0, 0};

	put32(p + 4, key);
	p[8] = value;
	return f10_ubx(out, 0x06, 0x8a, p, sizeof(p));
}

size_t f10_cold_restart(uint8_t *out)
{
	const uint8_t p[4] = {0xff, 0xff, 0x02, 0};   /* navBbrMask 0xFFFF (cold), resetMode 0x02 (GNSS only) */

	return f10_ubx(out, 0x06, 0x04, p, sizeof(p));
}

/* ------------------------------------------------------------------ decoders */

static bool civil_ok(int y, int mo, int d, int h, int mi, int s)
{
	static const uint8_t mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

	if (y < 1 || y > 9999 || mo < 1 || mo > 12 || h > 23 || mi > 59 || s > 59 || d < 1) {
		return false;
	}
	int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;

	return d <= mdays[mo - 1] + (mo == 2 && leap);
}

bool f10_nav_pvt(const uint8_t *p, uint16_t n, struct f10_fix *r)
{
	if (n < 92) {
		return false;
	}
	memset(r, 0, sizeof(*r));
	uint8_t valid = p[11], flags = p[21];

	r->itow_ms = u32(p);
	r->fix_ok = flags & 0x01;
	r->fix_type = r->fix_ok ? p[20] : 0;
	r->satellites = p[23];
	r->lon = (double)i32(p + 24) * 1e-7;
	r->lat = (double)i32(p + 28) * 1e-7;
	r->alt_ellipsoid_m = (double)i32(p + 32) / 1000.0;
	r->alt_msl_m = (double)i32(p + 36) / 1000.0;
	r->h_acc_m = (double)u32(p + 40) / 1000.0;
	r->v_acc_m = (double)u32(p + 44) / 1000.0;
	r->vel_n = (double)i32(p + 48) / 1000.0;
	r->vel_e = (double)i32(p + 52) / 1000.0;
	r->vel_d = (double)i32(p + 56) / 1000.0;
	r->gps_groundspeed_kt = (double)i32(p + 60) / 1000.0 * 1.943844;
	r->cog_deg = (double)i32(p + 64) * 1e-5;
	r->s_acc_ms = (double)u32(p + 68) / 1000.0;
	r->pdop = (double)u16(p + 76) / 100.0;
	r->t_acc_ns = u32(p + 12);
	if ((valid & 0x07) == 0x07) {
		int y = u16(p + 4), mo = p[6], d = p[7], h = p[8], mi = p[9], s = p[10];

		if (civil_ok(y, mo, d, h, mi, s)) {
			int64_t secs = days_from_civil(y, (unsigned)mo, (unsigned)d) * 86400 + h * 3600 + mi * 60 + s;

			r->has_utc = true;
			r->utc = (double)secs + (double)i32(p + 16) * 1e-9;
		}
	}
	return true;
}

static const char *band_name(uint8_t id, char *tmp, size_t cap)
{
	if (id == 0) {
		return "l1";
	}
	if (id == 1) {
		return "l5";
	}
	snprintf(tmp, cap, "rf%u", id);
	return tmp;
}

void f10_mon_rf(const uint8_t *p, uint16_t n, struct f10_rf *rf)
{
	memset(rf, 0, sizeof(*rf));
	unsigned nb = p[1];

	for (unsigned k = 0; k < nb; k++) {
		const uint8_t *b = p + 4 + 24 * k;

		if (4 + 24 * (k + 1) > n) {
			break;
		}
		struct f10_rf_band v = {.id = b[0], .flags = b[1], .ant_status = b[2], .ant_power = b[3],
					.noise = u16(b + 12), .agc = u16(b + 14), .jam_ind = b[16]};
		int j;

		for (j = 0; j < rf->nband && rf->band[j].id != v.id; j++) {
		}
		if (j == rf->nband) {
			if (rf->nband == (int)(sizeof(rf->band) / sizeof(rf->band[0]))) {
				break;
			}
			rf->nband++;
		}
		rf->band[j] = v;
	}
}

void f10_nav_sat(const uint8_t *p, uint16_t n, struct f10_sat *s)
{
	unsigned ns = p[5];
	int cno[256], ncno = 0, nused = 0, sum_used = 0;

	memset(s, 0, sizeof(*s));
	for (unsigned k = 0; k < ns; k++) {
		unsigned o = 8 + 12 * k;

		if (o + 12 > n) {
			break;
		}
		int c = p[o + 2];

		if (c > 0) {
			cno[ncno++] = c;
		}
		if (u32(p + o + 8) & 0x08) {
			nused++;
			sum_used += c;
		}
	}
	/* sorted descending: only the top 4 and the max are needed */
	int top[4] = {0}, ntop = 0, ge30 = 0;

	for (int i = 0; i < ncno; i++) {
		int c = cno[i], j;

		ge30 += c >= 30;
		for (j = ntop < 4 ? ntop : 4; j > 0 && top[j - 1] < c; j--) {
			if (j < 4) {
				top[j] = top[j - 1];
			}
		}
		if (j < 4) {
			top[j] = c;
			if (ntop < 4) {
				ntop++;
			}
		}
	}
	int sum4 = 0;

	for (int i = 0; i < ntop; i++) {
		sum4 += top[i];
	}
	s->sats_tracked = ncno;
	s->sats_used = nused;
	s->cno_max = ntop ? top[0] : 0;
	s->cno_top4_mean = ntop ? f10_py_round((double)sum4 / ntop, 1) : 0.0;
	s->cno_used_mean = nused ? f10_py_round((double)sum_used / nused, 1) : 0.0;
	s->sats_cno_ge30 = ge30;
}

/* ------------------------------------------------------------------ formatting */

double f10_py_round(double x, int ndigits)
{
	char b[64];

	snprintf(b, sizeof(b), "%.*f", ndigits, x);   /* correctly rounded, as CPython's dtoa mode 3 */
	return strtod(b, NULL);
}

void f10_iso(char *out, size_t cap, double t)
{
	double ip, fp = modf(t, &ip) * 1e6;

	fp = rint(fp);                                 /* _PyTime_ROUND_HALF_EVEN */
	if (fp >= 1e6) {
		fp -= 1e6;
		ip += 1.0;
	} else if (fp < 0) {
		fp += 1e6;
		ip -= 1.0;
	}
	struct civil c;

	civil_from_secs((int64_t)ip, &c);
	snprintf(out, cap, "%04d-%02d-%02dT%02d:%02d:%02d.%03d+00:00", c.year, c.mon, c.mday, c.hour, c.min, c.sec,
		 (int)fp / 1000);
}

struct kv {
	char k[32];
	char v[48];
};

static int kv_cmp(const void *a, const void *b) { return strcmp(((const struct kv *)a)->k, ((const struct kv *)b)->k); }

static void kv_i(struct kv *e, int *n, const char *k, long long v)
{
	snprintf(e[*n].k, sizeof(e[0].k), "%s", k);
	snprintf(e[*n].v, sizeof(e[0].v), "%lld", v);
	(*n)++;
}
static void kv_f(struct kv *e, int *n, const char *k, double v)
{
	snprintf(e[*n].k, sizeof(e[0].k), "%s", k);
	snprintf(e[*n].v, sizeof(e[0].v), "f%.17g", v);
	(*n)++;
}
static void kv_s(struct kv *e, int *n, const char *k, const char *v)
{
	snprintf(e[*n].k, sizeof(e[0].k), "%s", k);
	snprintf(e[*n].v, sizeof(e[0].v), "\"%s\"", v);
	(*n)++;
}
static void kv_raw(struct kv *e, int *n, const char *k, const char *v)
{
	snprintf(e[*n].k, sizeof(e[0].k), "%s", k);
	snprintf(e[*n].v, sizeof(e[0].v), "%s", v);
	(*n)++;
}

static void kv_join(char *out, size_t cap, const char *head, struct kv *e, int n)
{
	size_t o = (size_t)snprintf(out, cap, "%s", head);

	qsort(e, (size_t)n, sizeof(e[0]), kv_cmp);
	for (int i = 0; i < n && o < cap; i++) {
		o += (size_t)snprintf(out + o, cap - o, " %s=%s", e[i].k, e[i].v);
	}
}

void f10_fmt_fix(char *out, size_t cap, const char *ts, const struct f10_fix *r)
{
	struct kv e[32];
	int n = 0;
	char head[64];

	kv_i(e, &n, "itow_ms", r->itow_ms);
	kv_i(e, &n, "fix_type", r->fix_type);
	kv_raw(e, &n, "fix_ok", r->fix_ok ? "true" : "false");
	kv_i(e, &n, "satellites", r->satellites);
	kv_f(e, &n, "lat", r->lat);
	kv_f(e, &n, "lon", r->lon);
	kv_f(e, &n, "alt_msl_m", r->alt_msl_m);
	kv_f(e, &n, "alt_ellipsoid_m", r->alt_ellipsoid_m);
	kv_f(e, &n, "h_acc_m", r->h_acc_m);
	kv_f(e, &n, "v_acc_m", r->v_acc_m);
	kv_f(e, &n, "vel_n", r->vel_n);
	kv_f(e, &n, "vel_e", r->vel_e);
	kv_f(e, &n, "vel_d", r->vel_d);
	kv_f(e, &n, "gps_groundspeed_kt", r->gps_groundspeed_kt);
	kv_f(e, &n, "cog_deg", r->cog_deg);
	kv_f(e, &n, "s_acc_ms", r->s_acc_ms);
	kv_f(e, &n, "pdop", r->pdop);
	if (r->has_utc) {
		kv_f(e, &n, "utc", r->utc);
	} else {
		kv_raw(e, &n, "utc", "null");
	}
	kv_i(e, &n, "t_acc_ns", r->t_acc_ns);
	if (r->has_dop) {
		kv_f(e, &n, "hdop", r->hdop);
		kv_f(e, &n, "vdop", r->vdop);
	}
	kv_f(e, &n, "mono", r->mono);
	kv_f(e, &n, "rx_unix", r->rx_unix);
	kv_s(e, &n, "receiver", "DAN-F10N");
	snprintf(head, sizeof(head), "own_gps %s", ts);
	kv_join(out, cap, head, e, n);
}

static const char *ant_status(uint8_t v, char *tmp)
{
	static const char *const s[] = {"init", "dontknow", "ok", "short", "open"};

	if (v < 5) {
		return s[v];
	}
	sprintf(tmp, "%u", v);
	return tmp;
}

static const char *ant_power(uint8_t v, char *tmp)
{
	static const char *const s[] = {"off", "on", "dontknow"};

	if (v < 3) {
		return s[v];
	}
	sprintf(tmp, "%u", v);
	return tmp;
}

static const char *const jam_state[] = {"unknown", "ok", "warning", "critical"};

void f10_fmt_rf(char *out, size_t cap, const char *ts, const struct f10_rf *rf)
{
	static struct kv e[48 * 7 + 8];
	int n = 0;
	char head[64], key[32], nm[8], tmp[8];

	for (int i = 0; i < rf->nband; i++) {
		const struct f10_rf_band *b = &rf->band[i];
		const char *band = band_name(b->id, nm, sizeof(nm));

		snprintf(key, sizeof(key), "agc_%s", band);
		kv_i(e, &n, key, b->agc);
		snprintf(key, sizeof(key), "agc_%s_pct", band);
		kv_f(e, &n, key, f10_py_round((double)b->agc / 8191.0 * 100, 1));
		snprintf(key, sizeof(key), "noise_%s", band);
		kv_i(e, &n, key, b->noise);
		snprintf(key, sizeof(key), "jam_ind_%s", band);
		kv_i(e, &n, key, b->jam_ind);
		snprintf(key, sizeof(key), "jam_state_%s", band);
		kv_s(e, &n, key, jam_state[b->flags & 0x03]);
		snprintf(key, sizeof(key), "ant_status_%s", band);
		kv_s(e, &n, key, ant_status(b->ant_status, tmp));
		snprintf(key, sizeof(key), "ant_power_%s", band);
		kv_s(e, &n, key, ant_power(b->ant_power, tmp));
	}
	if (rf->has_sat) {
		kv_i(e, &n, "sats_tracked", rf->sat.sats_tracked);
		kv_i(e, &n, "sats_used", rf->sat.sats_used);
		kv_i(e, &n, "cno_max", rf->sat.cno_max);
		kv_f(e, &n, "cno_top4_mean", rf->sat.cno_top4_mean);
		kv_f(e, &n, "cno_used_mean", rf->sat.cno_used_mean);
		kv_i(e, &n, "sats_cno_ge30", rf->sat.sats_cno_ge30);
	}
	kv_f(e, &n, "mono", rf->mono);
	snprintf(head, sizeof(head), "own_gps_rf %s", ts);
	kv_join(out, cap, head, e, n);
}

/* ------------------------------------------------------------------ the reader */

static void say(struct f10 *f, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#include <stdarg.h>
static void say(struct f10 *f, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(f->line, sizeof(f->line), fmt, ap);
	va_end(ap);
	f->port.print(f->port.ctx, f->line);
}

static void publish_fix(struct f10 *f, const struct f10_fix *r)
{
	char ts[40];

	if (f->port.on_fix) {
		f->port.on_fix(f->port.ctx, r);
	}
	f10_iso(ts, sizeof(ts), (r->has_utc && r->utc != 0.0) ? r->utc : f->port.wall(f->port.ctx));
	f10_fmt_fix(f->line, sizeof(f->line), ts, r);
	f->port.publish(f->port.ctx, f->line);
}

static void write_frame(struct f10 *f, const uint8_t *b, size_t n) { f->port.write(f->port.ctx, b, n); }

/* restore(): the receiver's acknowledgements, counted as they come */
static void restore_frame(void *ctx, uint8_t cls, uint8_t id, const uint8_t *p, uint16_t n, double mono)
{
	struct f10 *f = ctx;
	struct f10_restore_st *st = &f->rst;

	(void)mono;
	if (cls != 0x13 || id != 0x60 || n < 4) {
		return;
	}
	if (p[3] == 0x40) {                            /* MGA-INI (time / position) */
		bool is_time = st->time == F10_ACK_SENT;
		enum f10_ack *k = is_time ? &st->time : &st->pos;
		int *code = is_time ? &st->time_code : &st->pos_code;

		*k = p[0] == 1 ? F10_ACK_ACCEPTED : F10_ACK_REFUSED;
		*code = p[2];
	} else if (p[0] == 1) {
		st->accepted++;
	} else {
		st->refused++;
	}
}

static void drain(struct f10 *f, double secs)
{
	struct f10_port *pt = &f->port;
	double end = pt->mono(pt->ctx) + secs;

	for (;;) {
		size_t n = pt->read_now(pt->ctx, f->rbuf, sizeof(f->rbuf));

		if (!n) {
			pt->sleep(pt->ctx, 0.002);
		} else {
			f10_stream_feed(&f->u, f->rbuf, n, pt->mono(pt->ctx), restore_frame, f);
		}
		if (pt->mono(pt->ctx) >= end) {
			return;
		}
	}
}

static int ack_repr(char *o, size_t cap, enum f10_ack a, int code)
{
	switch (a) {
	case F10_ACK_NONE: return snprintf(o, cap, "None");
	case F10_ACK_SENT: return snprintf(o, cap, "'sent'");
	case F10_ACK_ACCEPTED: return snprintf(o, cap, "'accepted'");
	default: return snprintf(o, cap, "'refused %d'", code);
	}
}

static void restore(struct f10 *f)
{
	struct f10_port *pt = &f->port;
	struct f10_restore_st *st = &f->rst;
	uint8_t fr[64];
	double acc = 0;
	const char *why = NULL;
	int have_acc = pt->time_acc(pt->ctx, &acc, &why);

	memset(st, 0, sizeof(*st));
	write_frame(f, fr, f10_valset_ram(fr, F10_ACKAIDING, 1));
	drain(f, 0.2);
	if (have_acc) {
		st->time = F10_ACK_SENT;
		write_frame(f, fr, f10_mga_time_utc(fr, pt->wall(pt->ctx), acc, 18));
		drain(f, 0.3);
		st->has_time_source = true;
		snprintf(st->time_source, sizeof(st->time_source), "+-%g s, %s", acc, why);
	}
	const uint8_t *blob = NULL;
	size_t len = 0;
	bool has_meta = false;
	struct f10_db_meta meta;

	memset(&meta, 0, sizeof(meta));
	if (!pt->db_load(pt->ctx, &blob, &len, &has_meta, &meta)) {
		len = 0;
	}
	if (has_meta && meta.has_pos) {
		st->pos = F10_ACK_SENT;
		write_frame(f, fr, f10_mga_pos_llh(fr, meta.lat, meta.lon, meta.alt_m, 50000.0));
		drain(f, 0.3);
	}
	for (size_t i = 0; i + 8 <= len;) {              /* split_frames() */
		size_t fl = 8u + u16(blob + i + 4);

		if (i + fl > len) {
			fl = len - i;
		}
		write_frame(f, blob + i, fl);
		st->sent++;
		drain(f, 0.01);
		i += 8u + u16(blob + i + 4);
	}
	drain(f, 1.5);
	if (has_meta && meta.utc[0]) {
		st->has_db_utc = true;
		snprintf(st->db_utc, sizeof(st->db_utc), "%s", meta.utc);
	}
	write_frame(f, fr, f10_valset_ram(fr, F10_ACKAIDING, 0));
}

void f10_start(struct f10 *f, const struct f10_port *port)
{
	memset(f, 0, sizeof(*f));
	f->port = *port;
	f10_stream_init(&f->u);
	struct f10_port *pt = &f->port;

	f->t_stat = pt->mono(pt->ctx);
	f->t_start = pt->mono(pt->ctx);
	say(f, "[f10] %s at %d, %.1f s after power-up", pt->port_name, pt->baud, pt->uptime(pt->ctx));
	if (pt->db_load) {
		double t0 = pt->mono(pt->ctx);
		char b[512];
		int o = 0;
		struct f10_restore_st *st = &f->rst;

		restore(f);
		o += snprintf(b + o, sizeof(b) - o, "{'time': ");
		o += ack_repr(b + o, sizeof(b) - o, st->time, st->time_code);
		o += snprintf(b + o, sizeof(b) - o, ", 'pos': ");
		o += ack_repr(b + o, sizeof(b) - o, st->pos, st->pos_code);
		o += snprintf(b + o, sizeof(b) - o, ", 'sent': %d, 'accepted': %d, 'refused': %d", st->sent, st->accepted,
			      st->refused);
		if (st->has_time_source) {
			o += snprintf(b + o, sizeof(b) - o, ", 'time_source': '%s'", st->time_source);
		}
		if (st->has_db_utc) {
			snprintf(b + o, sizeof(b) - o, ", 'db_utc': '%s'}", st->db_utc);
		} else {
			snprintf(b + o, sizeof(b) - o, ", 'db_utc': None}");
		}
		say(f, "[f10] warm start in %.1f s: %s", pt->mono(pt->ctx) - t0, b);
	}
}

void f10_request_stop(struct f10 *f) { f->stop = true; }

static bool keeper_due(const struct f10 *f, double now)
{
	if (!f->has_first_ok) {
		return false;
	}
	if (!f->has_last_dump) {
		return now - f->first_ok >= F10_FIRST_DUMP_S;
	}
	return now - f->last_dump >= F10_DUMP_EVERY_S;
}

/* DbdDump.state(): NULL while it goes on */
static const char *dump_state(const struct f10 *f, double now)
{
	if (now - f->dump_t0 > F10_DUMP_MAX_S) {
		return "timeout";
	}
	if (!f->dump_entries) {
		return now - f->dump_t0 > 5.0 ? "empty" : NULL;
	}
	if (now - f->dump_last >= F10_DUMP_QUIET_S) {
		if (f->dump_overflow) {
			return "overflow";
		}
		return f->dump_entries >= F10_MIN_ENTRIES ? "whole" : "too few";
	}
	return NULL;
}

static void coarse_pos(struct f10 *f, const struct f10_fix *r)
{
	char b[64];

	if (!r->fix_ok || !(0 < r->h_acc_m && r->h_acc_m < 50) || !f->port.coarse_save) {
		return;
	}
	snprintf(b, sizeof(b), "%.1f %.1f 20000\n", f10_py_round(r->lat, 1), f10_py_round(r->lon, 1));
	f->port.coarse_save(f->port.ctx, b);
}

static void on_pvt(struct f10 *f, const uint8_t *p, uint16_t n, double m, double mono, double rx_unix)
{
	struct f10_port *pt = &f->port;
	struct f10_fix r;

	f10_nav_pvt(p, n, &r);
	bool dop_first = f->dop_seen && f->dop_itow == r.itow_ms;

	if (dop_first) {
		r.has_dop = true;
		r.hdop = f->dop_h;
		r.vdop = f->dop_v;
	}
	r.mono = f10_py_round(m, 6);
	r.rx_unix = f10_py_round(rx_unix - (mono - m), 6);
	if (r.fix_ok && !f->has_first_ok) {
		say(f, "[f10] first valid fix: %.1f s after power-up, %.1f s after this reader started, %d satellites, "
		    "hAcc %.0f m", pt->uptime(pt->ctx), m - f->t_start, r.satellites, r.h_acc_m);
	}
	if (r.fix_ok && !f->usable_said && 0 < r.h_acc_m && r.h_acc_m < F10_USABLE_HACC_M) {
		f->usable_said = true;
		say(f, "[f10] first usable fix (hAcc < %g m): %.1f s after power-up, %.1f s after this reader started, "
		    "%d satellites, hAcc %.1f m", F10_USABLE_HACC_M, pt->uptime(pt->ctx), m - f->t_start, r.satellites,
		    r.h_acc_m);
	}
	if (r.fix_ok) {                                  /* Keeper.on_pvt */
		f->last_ok = r;
		f->has_last_ok = true;
		if (!f->has_first_ok) {
			f->has_first_ok = true;
			f->first_ok = m;
		}
	}
	if (r.fix_ok && 0 < r.h_acc_m && r.h_acc_m < 50 && (!f->has_t_pos || m - f->t_pos >= 600)) {
		f->has_t_pos = true;
		f->t_pos = m;
		coarse_pos(f, &r);
	}
	if (dop_first) {
		publish_fix(f, &r);
		f->n++;
	} else {                                          /* DopJoin.pvt(): hold it for its NAV-DOP */
		bool had = f->held;
		struct f10_fix prev = f->held_row;

		f->held = true;
		f->held_row = r;
		f->held_mono = m;
		if (had) {
			publish_fix(f, &prev);
			f->n++;
		}
	}
}

struct loop_ctx {
	struct f10 *f;
	double mono, rx_unix;
};

static void loop_frame(void *ctx, uint8_t cls, uint8_t id, const uint8_t *p, uint16_t n, double m)
{
	struct loop_ctx *lc = ctx;
	struct f10 *f = lc->f;

	if (f->dumping && cls == 0x13 && id == 0x80) {    /* DbdDump.feed */
		if (f->dump_len + 8u + n <= sizeof(f->dump)) {
			f->dump_len += f10_ubx(f->dump + f->dump_len, cls, id, p, n);
		} else {
			f->dump_overflow = true;
		}
		f->dump_entries++;
		f->dump_last = m;
		return;
	}
	if (cls == 0x01 && id == 0x35 && n >= 8) {
		f10_nav_sat(p, n, &f->sat);
		f->has_sat = true;
		f->sat_mono = m;
		return;
	}
	if (cls == 0x0a && id == 0x38 && n >= 4) {
		struct f10_rf *rf = &f->rf_last;
		char ts[40];

		f10_mon_rf(p, n, rf);
		if (f->has_sat && m - f->sat_mono < F10_RF_EVERY_S + 1) {
			rf->has_sat = true;
			rf->sat = f->sat;
		}
		rf->mono = f10_py_round(m, 6);
		f->has_rf_last = true;
		f10_iso(ts, sizeof(ts), f->port.wall(f->port.ctx));
		f10_fmt_rf(f->line, sizeof(f->line), ts, rf);
		f->port.publish(f->port.ctx, f->line);
		return;
	}
	if (cls == 0x01 && id == 0x04 && n >= 18) {
		uint32_t itow = u32(p);
		double hd = (double)u16(p + 12) / 100.0, vd = (double)u16(p + 10) / 100.0;

		f->dop_seen = true;
		f->dop_itow = itow;
		f->dop_h = hd;
		f->dop_v = vd;
		if (f->held && f->held_row.itow_ms == itow) {  /* DopJoin.dop */
			f->held_row.has_dop = true;
			f->held_row.hdop = hd;
			f->held_row.vdop = vd;
			f->held = false;
			publish_fix(f, &f->held_row);
			f->n++;
		}
	} else if (cls == 0x01 && id == 0x07 && n >= 92) {
		on_pvt(f, p, n, m, lc->mono, lc->rx_unix);
	}
}

static void stuck_check(struct f10 *f, double mono)
{
	const struct f10_rf *rf = &f->rf_last;
	uint8_t fr[16];

	if (!f->has_rf_last) {
		return;
	}
	bool dead = !(rf->has_sat && rf->sat.sats_tracked) && !(rf->has_sat && rf->sat.cno_max);

	if (!dead) {
		f->stuck_has_since = false;
		return;
	}
	if (!f->stuck_has_since) {
		f->stuck_has_since = true;
		f->stuck_since = mono;
	}
	if (mono - f->stuck_since >= F10_STUCK_S && (!f->stuck_has_last || mono - f->stuck_last >= F10_STUCK_RETRY_S)) {
		f->stuck_has_last = true;
		f->stuck_last = mono;
		f->stuck_has_since = false;
		write_frame(f, fr, f10_cold_restart(fr));
		say(f, "[f10] RECEIVER TRACKS NOTHING for %.0f s (C/N0 0, 0 satellites): GNSS cold restart sent "
		    "(UBX-CFG-RST, 1 Dec 2026 BB2 fix); again at most every %.0f s", F10_STUCK_S, F10_STUCK_RETRY_S);
	}
}

/* rf.get(key) as the stats line prints it */
static const struct f10_rf_band *band_of(const struct f10_rf *rf, uint8_t id)
{
	for (int i = 0; i < rf->nband; i++) {
		if (rf->band[i].id == id) {
			return &rf->band[i];
		}
	}
	return NULL;
}

static void stats(struct f10 *f, double mono)
{
	char t[400];

	if (f->has_rf_last) {
		const struct f10_rf *rf = &f->rf_last;
		const struct f10_rf_band *l1 = band_of(rf, 0), *l5 = band_of(rf, 1);
		char a[12] = "None", pc[16] = "None", no[12] = "None", ji[12] = "None", as[12] = "None", a5[12] = "None";
		char mx[12] = "None", t4[16] = "None", us[12] = "None", tr[12] = "None", tmp[8];

		if (l1) {
			snprintf(a, sizeof(a), "%u", l1->agc);
			snprintf(pc, sizeof(pc), "%.1f", f10_py_round((double)l1->agc / 8191.0 * 100, 1));
			snprintf(no, sizeof(no), "%u", l1->noise);
			snprintf(ji, sizeof(ji), "%u", l1->jam_ind);
			snprintf(as, sizeof(as), "%s", ant_status(l1->ant_status, tmp));
		}
		if (l5) {
			snprintf(a5, sizeof(a5), "%u", l5->agc);
		}
		if (rf->has_sat) {
			snprintf(mx, sizeof(mx), "%d", rf->sat.cno_max);
			snprintf(t4, sizeof(t4), "%.1f", rf->sat.cno_top4_mean);
			snprintf(us, sizeof(us), "%d", rf->sat.sats_used);
			snprintf(tr, sizeof(tr), "%d", rf->sat.sats_tracked);
		}
		snprintf(t, sizeof(t), "; RF L1 agc %s (%s %%) noise %s jam %s ant %s, L5 agc %s; C/N0 max %s top4 %s, "
			 "used %s/%s", a, pc, no, ji, as, a5, mx, t4, us, tr);
	} else {
		snprintf(t, sizeof(t), "; RF: no MON-RF yet");
	}
	say(f, "[f10] %.1f fixes/s, bad frames %u%s", (double)f->n / (mono - f->t_stat), (unsigned)f->u.bad, t);
	f->n = 0;
	f->t_stat = mono;
	stuck_check(f, mono);
}

int f10_loop_once(struct f10 *f)
{
	struct f10_port *pt = &f->port;
	uint8_t fr[32];
	int n = pt->read(pt->ctx, f->rbuf, F10_READ_MAX);

	if (n < 0) {
		return -1;
	}
	double mono = pt->mono(pt->ctx), rx_unix = pt->wall(pt->ctx);
	bool db = pt->db_load != NULL;

	if (!f->dumping && !f->stop && mono - f->t_rf >= F10_RF_EVERY_S) {
		size_t k;

		f->t_rf = mono;
		k = f10_ubx(fr, 0x01, 0x35, NULL, 0);
		k += f10_ubx(fr + k, 0x0a, 0x38, NULL, 0);
		write_frame(f, fr, k);
	}
	if (db && !f->dumping && (keeper_due(f, mono) || (f->stop && f->has_first_ok))) {
		f->dumping = true;
		f->dump_overflow = false;
		f->dump_t0 = f->dump_last = mono;
		f->dump_entries = 0;
		f->dump_len = 0;
		write_frame(f, fr, f10_ubx(fr, 0x13, 0x80, NULL, 0));
	}
	if (f->dumping) {
		const char *state = dump_state(f, mono);

		if (state) {
			if (!strcmp(state, "whole")) {
				struct f10_db_meta meta;
				double now = pt->wall(pt->ctx);
				struct civil c;

				memset(&meta, 0, sizeof(meta));
				civil_from_secs((int64_t)floor(now), &c);
				snprintf(meta.utc, sizeof(meta.utc), "%04d-%02d-%02dT%02d:%02d:%02dZ", c.year, c.mon, c.mday,
					 c.hour, c.min, c.sec);
				meta.entries = f->dump_entries;
				meta.bytes = f->dump_len;
				if (f->has_last_ok) {
					meta.has_pos = true;
					meta.lat = f->last_ok.lat;
					meta.lon = f->last_ok.lon;
					meta.alt_m = f->last_ok.alt_ellipsoid_m;
					meta.hacc_m = f->last_ok.h_acc_m;
				}
				pt->db_save(pt->ctx, f->dump, f->dump_len, &meta);
				say(f, "[f10] database saved: %d entries, %zu B", meta.entries, meta.bytes);
			} else {
				say(f, "[f10] database NOT saved (%s, %d entries); the last one stays", state,
				    f->dump_entries);
			}
			f->has_last_dump = true;
			f->last_dump = mono;
			f->dumping = false;
			if (f->stop) {
				say(f, "[f10] stopped");
				return 1;
			}
		}
	}
	if (f->stop && !f->dumping) {
		say(f, db ? "[f10] stopped (no valid fix this run: the saved database stays)" : "[f10] stopped");
		return 1;
	}
	if (n > 0) {
		struct loop_ctx lc = {.f = f, .mono = mono, .rx_unix = rx_unix};

		f10_stream_feed(&f->u, f->rbuf, (size_t)n, mono, loop_frame, &lc);
	}
	if (f->held && pt->mono(pt->ctx) - f->held_mono > F10_DOP_HOLD_S) {   /* DopJoin.stale */
		f->held = false;
		publish_fix(f, &f->held_row);
		f->n++;
	}
	if (mono - f->t_stat >= 10.0) {
		stats(f, mono);
	}
	return 0;
}
