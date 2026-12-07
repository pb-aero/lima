/*
 * MAVLink -> AeroVault v2 rows. See vault_mav.h for what this ports and why
 * the arithmetic is written the way it is.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vault_mav.h"
#include "vault_mav_crc.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

const uint8_t vm_row_len[VM_N_STREAMS] = {12, 22, 6, 22, 9, 12, 14, 8, 10};
const char *const vm_stream_name[VM_N_STREAMS] = {
	"attitude", "gps_raw", "baro", "global_position", "vfr_hud",
	"vibration", "sys_status", "ekf_status", "health",
};
const double vm_rate_hz[VM_N_STREAMS] = {25, 5, 10, 5, 5, 2, 1, 1, 1};

/* mavlink_source.py constants */
#define MS_TO_KT 1.94384
static const double R2D = 180.0 / 3.14159265358979323846; /* CPython radToDeg */

/* ── frame parser ───────────────────────────────────────────────────────────── */
int vm_crc_extra(uint32_t msgid)
{
	uint32_t lo = 0, hi = VM_N_CRC;

	while (lo < hi) { /* vm_crc_table is sorted by id */
		uint32_t mid = (lo + hi) / 2;

		if (vm_crc_table[mid].id < msgid) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo < VM_N_CRC && vm_crc_table[lo].id == msgid ? vm_crc_table[lo].extra : -1;
}

uint16_t vm_x25(const uint8_t *p, size_t n, uint16_t crc)
{
	for (size_t i = 0; i < n; i++) {
		uint8_t t = p[i] ^ (uint8_t)(crc & 0xFF);

		t ^= (uint8_t)(t << 4);
		crc = (uint16_t)((crc >> 8) ^ ((uint16_t)t << 8) ^ ((uint16_t)t << 3) ^ (t >> 4));
	}
	return crc;
}

void vm_parser_init(struct vm_parser *p)
{
	memset(p, 0, sizeof(*p));
}

static void drop(struct vm_parser *p, uint16_t k)
{
	memmove(p->buf, p->buf + k, p->n - k);
	p->n -= k;
}

/* Take every complete frame at the front of the buffer. */
static void parse(struct vm_parser *p, vm_frame_fn fn, void *ctx)
{
	static struct vm_frame f; /* one parser per thread in practice; keeps 280 B off the stack */

	while (p->n > 0) {
		uint8_t stx = p->buf[0];

		if (stx != 0xFD && stx != 0xFE) {
			uint16_t k = 1;

			while (k < p->n && p->buf[k] != 0xFD && p->buf[k] != 0xFE) {
				k++;
			}
			p->junk_bytes += k;
			drop(p, k);
			continue;
		}
		bool v2 = stx == 0xFD;
		uint16_t hdr = v2 ? 10 : 6;

		if (p->n < hdr) {
			return;
		}
		uint8_t plen = p->buf[1];
		uint16_t total = (uint16_t)(hdr + plen + 2 + (v2 && (p->buf[2] & 1) ? 13 : 0));

		if (p->n < total) {
			return;
		}
		uint32_t msgid = v2 ? (uint32_t)p->buf[7] | ((uint32_t)p->buf[8] << 8) |
					      ((uint32_t)p->buf[9] << 16)
				    : p->buf[5];
		int extra = vm_crc_extra(msgid);

		if (extra < 0) { /* not ArduPilot's: unverifiable, so resync past its start byte */
			p->unknown++;
			drop(p, 1);
			continue;
		}
		uint16_t crc = vm_x25(&p->buf[1], hdr - 1 + plen, 0xFFFF);
		uint8_t ex = (uint8_t)extra;

		crc = vm_x25(&ex, 1, crc);
		if ((crc & 0xFF) != p->buf[hdr + plen] || (crc >> 8) != p->buf[hdr + plen + 1]) {
			p->bad_crc++;
			drop(p, 1);
			continue;
		}
		f.msgid = msgid;
		f.len = plen;
		if (v2) {
			f.seq = p->buf[4];
			f.sysid = p->buf[5];
			f.compid = p->buf[6];
		} else {
			f.seq = p->buf[2];
			f.sysid = p->buf[3];
			f.compid = p->buf[4];
		}
		memset(f.payload, 0, sizeof(f.payload));
		memcpy(f.payload, &p->buf[hdr], plen);
		p->frames++;
		drop(p, total);
		fn(ctx, &f);
	}
}

void vm_parser_feed(struct vm_parser *p, const uint8_t *data, size_t len, vm_frame_fn fn, void *ctx)
{
	while (len > 0) {
		size_t room = sizeof(p->buf) - p->n;
		size_t k = len < room ? len : room;

		memcpy(p->buf + p->n, data, k);
		p->n += (uint16_t)k;
		data += k;
		len -= k;
		parse(p, fn, ctx);
	}
}

/* ── Python arithmetic ─────────────────────────────────────────────────────── */
/*
 * round(x, nd): the double nearest the decimal x rounded to nd places, the tie
 * going to even on x's exact binary value (CPython float.__round__ -> dtoa mode 3).
 * The exact x * 10^nd is p + e (e from fma), so the tie is decided by e's sign.
 * Past 2^52 the result is returned unrounded: every row field clamps long
 * before that (the test feeds such values).
 */
double vm_pyround(double x, int nd)
{
	static const double p10[] = {1, 10, 100, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8};

	if (!isfinite(x) || nd < 0 || nd > 8) {
		return x;
	}
	double s = p10[nd];
	double p = x * s;

	if (fabs(p) >= 4503599627370496.0) {
		return x;
	}
	double e = fma(x, s, -p);
	double fl = floor(p);
	double fr = p - fl;
	double k;

	if (fr > 0.5) {
		k = fl + 1;
	} else if (fr < 0.5) {
		k = fl; /* x * 10^nd is below the half: |e| <= ulp(p)/2 cannot carry it past */
	} else if (e > 0) {
		k = fl + 1;
	} else if (e < 0) {
		k = fl;
	} else {
		k = fmod(fl, 2.0) == 0.0 ? fl : fl + 1;
	}
	return k == 0 ? copysign(0.0, x) : k / s; /* round(-0.004, 2) is -0.0 */
}

/* x % 360.0 (CPython float_rem: the result takes the divisor's sign) */
double vm_pymod360(double x)
{
	double m = fmod(x, 360.0);

	if (m != 0.0) {
		if (m < 0) {
			m += 360.0;
		}
	} else {
		m = 0.0; /* copysign(0, 360) */
	}
	return m;
}

/* vault2.pack_row's int(round(float(v) * scale)) clamped to the code's range, little-endian. */
struct packer {
	uint8_t *o;
	bool ok;
};

static void pk(struct packer *k, double v, double scale, char code)
{
	double y = v * scale;
	double lo, hi;
	int sz;

	if (!isfinite(y)) {
		k->ok = false; /* int(round(nan)) / round(inf): the Python raises */
		y = 0;
	}
	switch (code) {
	case 'h': lo = -32768; hi = 32767; sz = 2; break;
	case 'H': lo = 0; hi = 65535; sz = 2; break;
	case 'i': lo = -2147483648.0; hi = 2147483647.0; sz = 4; break;
	case 'I': lo = 0; hi = 4294967295.0; sz = 4; break;
	default: lo = 0; hi = 255; sz = 1; break; /* 'B' */
	}
	double r = rint(y);

	if (r < lo) {
		r = lo;
	}
	if (r > hi) {
		r = hi;
	}
	int64_t i = (int64_t)r;

	for (int b = 0; b < sz; b++) {
		*k->o++ = (uint8_t)((uint64_t)i >> (8 * b));
	}
}

static inline uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline int16_t i16(const uint8_t *p) { return (int16_t)u16(p); }
static inline uint32_t u32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline int32_t i32(const uint8_t *p) { return (int32_t)u32(p); }
static inline double f32(const uint8_t *p)
{
	uint32_t u = u32(p);
	float f;

	memcpy(&f, &u, 4);
	return (double)f;
}

int vm_stream_of(uint32_t msgid)
{
	switch (msgid) {
	case VM_MSG_ATTITUDE: return VM_ATTITUDE;
	case VM_MSG_GPS_RAW_INT: return VM_GPS_RAW;
	case VM_MSG_SCALED_PRESSURE: return VM_BARO;
	case VM_MSG_GLOBAL_POSITION_INT: return VM_GLOBAL_POSITION;
	case VM_MSG_VFR_HUD: return VM_VFR_HUD;
	case VM_MSG_VIBRATION: return VM_VIBRATION;
	case VM_MSG_SYS_STATUS: return VM_SYS_STATUS;
	case VM_MSG_EKF_STATUS_REPORT: return VM_EKF_STATUS;
	default: return -1;
	}
}

#define PR vm_pyround

int vm_row(const struct vm_frame *f, int *stream, uint8_t *out, struct vm_gps *gps)
{
	const uint8_t *m = f->payload;
	struct packer k = {out, true};
	int s = vm_stream_of(f->msgid);

	if (s < 0) {
		return 0;
	}
	switch (s) {
	case VM_ATTITUDE: /* _decode_attitude; pack_row's yaw % 360 again */
		pk(&k, PR(f32(m + 4) * R2D, 2), 100, 'h');
		pk(&k, PR(f32(m + 8) * R2D, 2), 100, 'h');
		pk(&k, vm_pymod360(PR(vm_pymod360(f32(m + 12) * R2D), 2)), 100, 'H');
		pk(&k, PR(f32(m + 16) * R2D, 2), 1000, 'h');
		pk(&k, PR(f32(m + 20) * R2D, 2), 1000, 'h');
		pk(&k, PR(f32(m + 24) * R2D, 2), 1000, 'h');
		break;
	case VM_GPS_RAW: { /* _decode_gps_raw: absent = None = 0 */
		int fix = m[28], sats = m[29];
		uint16_t vel = u16(m + 24), cog = u16(m + 26);
		uint32_t hacc = u32(m + 34), vacc = u32(m + 38);
		double alt = fix >= 3 ? PR(i32(m + 16) / 1000.0, 2) : 0;
		double kt = vel != 65535 ? PR((double)vel / 100.0 * MS_TO_KT, 2) : 0;
		double h = hacc != 0 ? PR(hacc / 1000.0, 2) : 0;

		if (gps) {
			gps->fix_type = fix;
			gps->satellites = sats;
			gps->has_alt = fix >= 3;
			gps->alt_msl_m = alt;
			gps->has_kt = vel != 65535;
			gps->gps_groundspeed_kt = kt;
			gps->has_hacc = hacc != 0;
			gps->h_acc_m = h;
		}
		pk(&k, fix >= 2 ? PR(i32(m + 8) / 1e7, 7) : 0, 1e7, 'i');
		pk(&k, fix >= 2 ? PR(i32(m + 12) / 1e7, 7) : 0, 1e7, 'i');
		pk(&k, alt, 1000, 'i');
		pk(&k, kt, 100, 'H');
		pk(&k, cog != 65535 ? PR(cog / 100.0, 1) : 0, 100, 'H');
		pk(&k, fix, 1, 'B');
		pk(&k, sats, 1, 'B');
		pk(&k, h, 100, 'H');
		pk(&k, vacc != 0 ? PR(vacc / 1000.0, 2) : 0, 100, 'H');
		break;
	}
	case VM_BARO: /* _decode_scaled_pressure */
		pk(&k, PR(f32(m + 4), 2), 1000, 'I');
		pk(&k, PR(i16(m + 12) / 100.0, 1), 100, 'h');
		break;
	case VM_GLOBAL_POSITION: /* _decode_global_position */
		pk(&k, PR(i32(m + 4) / 1e7, 7), 1e7, 'i');
		pk(&k, PR(i32(m + 8) / 1e7, 7), 1e7, 'i');
		pk(&k, PR(i32(m + 12) / 1000.0, 2), 1000, 'i');
		pk(&k, PR(i32(m + 16) / 1000.0, 2), 1000, 'i');
		pk(&k, PR(i16(m + 20) / 100.0, 2), 100, 'h');
		pk(&k, PR(i16(m + 22) / 100.0, 2), 100, 'h');
		pk(&k, PR(i16(m + 24) / 100.0, 2), 100, 'h');
		break;
	case VM_VFR_HUD: { /* _decode_vfr_hud + _sanitize's climb_ms (-60, 60) -> None */
		double climb = PR(f32(m + 12), 2);

		if (climb < -60.0 || climb > 60.0) {
			climb = 0;
		}
		pk(&k, PR(f32(m + 4) * MS_TO_KT, 2), 100, 'H');
		pk(&k, u16(m + 18), 1, 'B');
		pk(&k, climb, 100, 'h');
		pk(&k, PR(f32(m + 8), 2), 1000, 'i');
		break;
	}
	case VM_VIBRATION: /* _decode_vibration */
		pk(&k, PR(f32(m + 8), 3), 1000, 'H');
		pk(&k, PR(f32(m + 12), 3), 1000, 'H');
		pk(&k, PR(f32(m + 16), 3), 1000, 'H');
		pk(&k, u32(m + 20), 1, 'H');
		pk(&k, u32(m + 24), 1, 'H');
		pk(&k, u32(m + 28), 1, 'H');
		break;
	case VM_SYS_STATUS: /* _decode_sys_status */
		pk(&k, u32(m + 0), 1, 'I');
		pk(&k, u32(m + 4), 1, 'I');
		pk(&k, u32(m + 8), 1, 'I');
		pk(&k, PR(u16(m + 12) / 10.0, 1), 10, 'H');
		break;
	case VM_EKF_STATUS: /* _decode_ekf_status */
		pk(&k, u16(m + 20), 1, 'H');
		pk(&k, PR(f32(m + 0), 4), 1000, 'H');
		pk(&k, PR(f32(m + 4), 4), 1000, 'H');
		pk(&k, PR(f32(m + 8), 4), 1000, 'H');
		break;
	default:
		return 0;
	}
	*stream = s;
	return k.ok ? (int)(k.o - out) : -1;
}

int vm_health_row(uint8_t *out, const struct vm_health *h)
{
	struct packer k = {out, true};

	pk(&k, h->has_temp ? h->temp_c : 0, 100, 'h'); /* vault2_service.health_feed's dict, None -> 0 */
	pk(&k, h->has_cpu ? h->cpu_pct : 0, 10, 'H');
	pk(&k, h->has_ext5v ? h->ext5v_v : 0, 1000, 'H');
	pk(&k, h->throttled, 1, 'I');
	return k.ok ? (int)(k.o - out) : -1;
}

/* ── STATUSTEXT -> EVENT ───────────────────────────────────────────────────── */
static bool py_space(unsigned c)
{
	return c == ' ' || (c >= 0x09 && c <= 0x0d) || (c >= 0x1c && c <= 0x1f);
}

int vm_statustext_event(const struct vm_frame *f, char *out, size_t cap)
{
	const uint8_t *t = f->payload + 1;
	size_t n = 0, a = 0, o = 0;

	while (n < 50 && t[n] != 0) { /* pymavlink: up to the first NUL */
		n++;
	}
	while (a < n && py_space(t[a])) { /* str.strip(); non-ASCII bytes became U+FFFD, not space */
		a++;
	}
	while (n > a && py_space(t[n - 1])) {
		n--;
	}
	int w = snprintf(out, cap, "{\"kind\":\"statustext\",\"severity\":%u,\"text\":\"", f->payload[0]);

	if (w < 0 || (size_t)w >= cap) {
		return -1;
	}
	o = (size_t)w;
	for (size_t i = a; i < n; i++) {
		char e[8];
		uint8_t c = t[i];

		switch (c) {
		case '"': strcpy(e, "\\\""); break;
		case '\\': strcpy(e, "\\\\"); break;
		case '\b': strcpy(e, "\\b"); break;
		case '\f': strcpy(e, "\\f"); break;
		case '\n': strcpy(e, "\\n"); break;
		case '\r': strcpy(e, "\\r"); break;
		case '\t': strcpy(e, "\\t"); break;
		default:
			if (c >= 0x80) {
				strcpy(e, "\\ufffd"); /* decode("ascii", errors="replace") */
			} else if (c < 0x20 || c == 0x7f) { /* json ESCAPE_ASCII: all but ' '..'~' */
				snprintf(e, sizeof(e), "\\u%04x", c);
			} else {
				e[0] = (char)c;
				e[1] = 0;
			}
		}
		size_t el = strlen(e);

		if (o + el >= cap) {
			return -1;
		}
		memcpy(out + o, e, el);
		o += el;
	}
	w = snprintf(out + o, cap - o, "\",\"mav_seq\":%u}", f->seq);
	if (w < 0 || (size_t)w >= cap - o) {
		return -1;
	}
	return (int)(o + (size_t)w);
}

/* ── RateGate ──────────────────────────────────────────────────────────────── */
void vm_gate_init(struct vm_gate *g)
{
	memset(g, 0, sizeof(*g));
}

bool vm_gate_keep(struct vm_gate *g, int s, double now)
{
	double period = 1.0 / vm_rate_hz[s];

	if (g->has[s] && now < g->due[s] - 0.25 * period) {
		return false;
	}
	g->due[s] = g->has[s] && now - g->due[s] < period ? g->due[s] + period : now + period;
	g->has[s] = true;
	return true;
}

/* ── the path ──────────────────────────────────────────────────────────────── */
static void on_frame(void *ctx, const struct vm_frame *fr)
{
	struct vm_feed *f = ctx;
	double now = (double)f->now_us / 1e6;

	if (fr->msgid == VM_MSG_STATUSTEXT) { /* V2_RATES statustext: None = every message */
		char ev[VM_EVENT_MAX];
		int n = vm_statustext_event(fr, ev, sizeof(ev));

		if (n > 0) {
			f->put(f->ctx, VM_T_EVENT, f->now_us, (const uint8_t *)ev, (size_t)n);
			f->events++;
		}
		return;
	}
	int s = vm_stream_of(fr->msgid);

	if (s < 0) {
		f->other++;
		return;
	}
	if (!vm_gate_keep(&f->g, s, now)) {
		f->gated[s]++;
		return;
	}
	uint8_t row[VM_ROW_MAX];
	struct vm_gps gps;
	int st;
	int n = vm_row(fr, &st, row, &gps);

	if (s == VM_GPS_RAW && f->on_gps) { /* mqtt_feed: the landing lock sees the row before pack_row */
		f->on_gps(f->ctx, &gps, f->now_us);
	}
	if (n < 0) {
		f->nonfinite[s]++;
		return;
	}
	f->put(f->ctx, (uint8_t)(VM_T_ROWS0 + s), f->now_us, row, (size_t)n);
	f->kept[s]++;
}

void vm_feed_init(struct vm_feed *f, vm_put_fn put, vm_gps_fn on_gps, void *ctx)
{
	memset(f, 0, sizeof(*f));
	vm_parser_init(&f->p);
	vm_gate_init(&f->g);
	f->put = put;
	f->on_gps = on_gps;
	f->ctx = ctx;
}

void vm_feed_bytes(struct vm_feed *f, const uint8_t *data, size_t len, int64_t now_us)
{
	f->now_us = now_us;
	vm_parser_feed(&f->p, data, len, on_frame, f);
}

/* ── SET_MESSAGE_INTERVAL ──────────────────────────────────────────────────── */
size_t vm_interval_frame(uint8_t *out, uint32_t msgid, float interval_us, uint8_t seq,
			 uint8_t sysid, uint8_t compid, uint8_t target_sys, uint8_t target_comp)
{
	uint8_t pl[33] = {0};
	float p1 = (float)msgid;
	uint8_t len = sizeof(pl);

	memcpy(pl + 0, &p1, 4);
	memcpy(pl + 4, &interval_us, 4);
	pl[28] = 511 & 0xFF;
	pl[29] = 511 >> 8;
	pl[30] = target_sys;
	pl[31] = target_comp;
	while (len > 1 && pl[len - 1] == 0) { /* MAVLink 2 trims trailing zeros */
		len--;
	}
	out[0] = 0xFD;
	out[1] = len;
	out[2] = 0;
	out[3] = 0;
	out[4] = seq;
	out[5] = sysid;
	out[6] = compid;
	out[7] = VM_MSG_COMMAND_LONG;
	out[8] = 0;
	out[9] = 0;
	memcpy(out + 10, pl, len);
	uint16_t crc = vm_x25(out + 1, 9u + len, 0xFFFF);
	uint8_t ex = 152;

	crc = vm_x25(&ex, 1, crc);
	out[10 + len] = (uint8_t)crc;
	out[11 + len] = (uint8_t)(crc >> 8);
	return 12u + len;
}
