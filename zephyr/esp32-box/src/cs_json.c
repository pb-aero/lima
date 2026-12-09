/*
 * cs_json.c — see cs_json.h.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "cs_json.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct out {
	char *b;
	size_t cap, n;
	bool over;
};

static void put_c(struct out *o, char c)
{
	if (o->n + 1 < o->cap) {
		o->b[o->n] = c;
	} else {
		o->over = true;
	}
	o->n++;
}

static void put_s(struct out *o, const char *s)
{
	while (*s) {
		put_c(o, *s++);
	}
}

/* Python repr(float) (float_repr_style "short", Objects/floatobject.c -> PyOS_double_to_string(x, 'r', 0,
 * Py_DTSF_ADD_DOT_0)): shortest round-trip digits d1..dn with the point at decpt (value 0.d1..dn x 10^decpt); fixed
 * when -4 < decpt <= 16, else d1[.d2..dn]e+XX with at least two exponent digits. */
static void put_float(struct out *o, double x)
{
	char tmp[40], digits[20];
	int nd = 0, decpt = 0;

	if (isnan(x)) {
		put_s(o, "NaN");
		return;
	}
	if (isinf(x)) {
		put_s(o, x > 0 ? "Infinity" : "-Infinity");
		return;
	}
	if (signbit(x)) {
		put_c(o, '-');
		x = -x;
	}
	if (x == 0.0) {
		put_s(o, "0.0");
		return;
	}
	for (int p = 1; p <= 17; p++) {
		snprintf(tmp, sizeof(tmp), "%.*e", p - 1, x);
		if (strtod(tmp, NULL) == x || p == 17) {
			break;
		}
	}
	/* tmp = "d[.ddd]e[+-]XX" */
	const char *e = strchr(tmp, 'e');

	for (const char *c = tmp; c < e; c++) {
		if (*c >= '0' && *c <= '9') {
			digits[nd++] = *c;
		}
	}
	while (nd > 1 && digits[nd - 1] == '0') {
		nd--;
	}
	decpt = atoi(e + 1) + 1;

	if (decpt > -4 && decpt <= 16) {
		if (decpt <= 0) {
			put_s(o, "0.");
			for (int i = 0; i < -decpt; i++) {
				put_c(o, '0');
			}
			for (int i = 0; i < nd; i++) {
				put_c(o, digits[i]);
			}
		} else if (decpt < nd) {
			for (int i = 0; i < nd; i++) {
				if (i == decpt) {
					put_c(o, '.');
				}
				put_c(o, digits[i]);
			}
		} else {
			for (int i = 0; i < nd; i++) {
				put_c(o, digits[i]);
			}
			for (int i = nd; i < decpt; i++) {
				put_c(o, '0');
			}
			put_s(o, ".0");
		}
		return;
	}
	put_c(o, digits[0]);
	if (nd > 1) {
		put_c(o, '.');
		for (int i = 1; i < nd; i++) {
			put_c(o, digits[i]);
		}
	}
	int ex = decpt - 1;

	snprintf(tmp, sizeof(tmp), "e%c%02d", ex < 0 ? '-' : '+', ex < 0 ? -ex : ex);
	put_s(o, tmp);
}

/* json.dumps's ensure_ascii string: \" \\ \n \r \t \b \f, other controls, DEL and every non-ASCII code point as \uXXXX
 * (lower-case hex, UTF-16 surrogate pairs above U+FFFF). Malformed UTF-8 bytes are written as U+FFFD. */
static void put_u(struct out *o, unsigned u)
{
	char t[8];

	snprintf(t, sizeof(t), "\\u%04x", u);
	put_s(o, t);
}

static void put_str(struct out *o, const char *s)
{
	const unsigned char *p = (const unsigned char *)s;

	put_c(o, '"');
	while (*p) {
		unsigned c = *p;

		if (c < 0x80) {
			p++;
			switch (c) {
			case '"': put_s(o, "\\\""); break;
			case '\\': put_s(o, "\\\\"); break;
			case '\n': put_s(o, "\\n"); break;
			case '\r': put_s(o, "\\r"); break;
			case '\t': put_s(o, "\\t"); break;
			case '\b': put_s(o, "\\b"); break;
			case '\f': put_s(o, "\\f"); break;
			default:
				if (c < 0x20 || c == 0x7f) {   /* json's ESCAPE_ASCII: anything outside ' '..'~' */
					put_u(o, c);
				} else {
					put_c(o, (char)c);
				}
			}
			continue;
		}
		unsigned cp, need;

		if ((c & 0xE0) == 0xC0) {
			cp = c & 0x1F, need = 1;
		} else if ((c & 0xF0) == 0xE0) {
			cp = c & 0x0F, need = 2;
		} else if ((c & 0xF8) == 0xF0) {
			cp = c & 0x07, need = 3;
		} else {
			put_u(o, 0xFFFD);
			p++;
			continue;
		}
		p++;
		bool ok = true;

		for (unsigned i = 0; i < need; i++) {
			if ((p[i] & 0xC0) != 0x80) {
				ok = false;
				break;
			}
			cp = (cp << 6) | (p[i] & 0x3F);
		}
		if (!ok) {
			put_u(o, 0xFFFD);
			continue;
		}
		p += need;
		if (cp >= 0x10000) {
			cp -= 0x10000;
			put_u(o, 0xD800 + (cp >> 10));
			put_u(o, 0xDC00 + (cp & 0x3FF));
		} else {
			put_u(o, cp);
		}
	}
	put_c(o, '"');
}

static void put_obj(struct out *o, const struct cs_rec *r);

static void put_val(struct out *o, const struct cs_val *v)
{
	char t[24];

	switch (v->t) {
	case CS_NULL: put_s(o, "null"); break;
	case CS_BOOL: put_s(o, v->b ? "true" : "false"); break;
	case CS_INT:
		snprintf(t, sizeof(t), "%" PRId64, v->i);
		put_s(o, t);
		break;
	case CS_FLOAT: put_float(o, v->f); break;
	case CS_STR: put_str(o, v->s); break;
	case CS_OBJ: put_obj(o, v->o); break;
	}
}

static void put_obj(struct out *o, const struct cs_rec *r)
{
	put_c(o, '{');
	for (unsigned i = 0; i < r->n; i++) {
		if (i) {
			put_s(o, ", ");
		}
		put_str(o, r->f[i].key);
		put_s(o, ": ");
		put_val(o, &r->f[i].v);
	}
	put_c(o, '}');
}

static int finish(struct out *o)
{
	if (o->cap > 0) {
		o->b[o->n < o->cap ? o->n : o->cap - 1] = '\0';
	}
	return o->over ? -1 : (int)o->n;
}

int cs_float_repr(char *buf, size_t cap, double x)
{
	struct out o = {buf, cap, 0, false};

	put_float(&o, x);
	return finish(&o);
}

int cs_json_dumps(char *buf, size_t cap, const struct cs_rec *r)
{
	struct out o = {buf, cap, 0, false};

	put_obj(&o, r);
	return finish(&o);
}

/* days since 1970-01-01 -> civil date (Howard Hinnant's days_from_civil inverse) */
static void civil(int64_t z, int *y, unsigned *m, unsigned *d)
{
	z += 719468;
	int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	unsigned doe = (unsigned)(z - era * 146097);
	unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned mp = (5 * doy + 2) / 153;

	*d = doy - (153 * mp + 2) / 5 + 1;
	*m = mp < 10 ? mp + 3 : mp - 9;
	*y = (int)(yoe + era * 400) + (*m <= 2);
}

int cs_iso_utc_ms(char *buf, size_t cap, int64_t unix_ms)
{
	int64_t s = unix_ms >= 0 ? unix_ms / 1000 : -((-unix_ms + 999) / 1000);
	int ms = (int)(unix_ms - s * 1000);
	int64_t days = s >= 0 ? s / 86400 : -((-s + 86399) / 86400);
	int sod = (int)(s - days * 86400);
	int y;
	unsigned m, d;

	civil(days, &y, &m, &d);
	int n = snprintf(buf, cap, "%04d-%02u-%02uT%02d:%02d:%02d.%03d+00:00", y, m, d, sod / 3600, sod / 60 % 60,
			 sod % 60, ms);

	return n < 0 || (size_t)n >= cap ? -1 : n;
}
