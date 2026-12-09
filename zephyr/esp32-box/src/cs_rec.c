/*
 * cs_rec.c — see cs_rec.h.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "cs_rec.h"

#include <math.h>
#include <string.h>

static bool put(struct cs_rec *r, const char *k, struct cs_val v)
{
	if (r->n >= CS_MAX_FIELDS) {
		return false;
	}
	r->f[r->n].key = k;
	r->f[r->n].v = v;
	r->n++;
	return true;
}

bool cs_put_null(struct cs_rec *r, const char *k)
{
	return put(r, k, (struct cs_val){.t = CS_NULL});
}
bool cs_put_bool(struct cs_rec *r, const char *k, bool b)
{
	return put(r, k, (struct cs_val){.t = CS_BOOL, .b = b});
}
bool cs_put_int(struct cs_rec *r, const char *k, int64_t i)
{
	return put(r, k, (struct cs_val){.t = CS_INT, .i = i});
}
bool cs_put_float(struct cs_rec *r, const char *k, double f)
{
	return put(r, k, (struct cs_val){.t = CS_FLOAT, .f = f});
}
bool cs_put_str(struct cs_rec *r, const char *k, const char *s)
{
	return put(r, k, (struct cs_val){.t = CS_STR, .s = s});
}
bool cs_put_obj(struct cs_rec *r, const char *k, const struct cs_rec *o)
{
	return put(r, k, (struct cs_val){.t = CS_OBJ, .o = o});
}

const struct cs_val *cs_get(const struct cs_rec *r, const char *k)
{
	for (unsigned i = 0; i < r->n; i++) {
		if (strcmp(r->f[i].key, k) == 0) {
			return &r->f[i].v;
		}
	}
	return NULL;
}

static bool is_num(const struct cs_val *v)
{
	return v->t == CS_BOOL || v->t == CS_INT || v->t == CS_FLOAT;
}

/* Python's int == float is exact (no rounding of the int): compare in long double only where that is exact; an int
 * beyond 2^53 is compared by converting the float, which is exact when the float is integral and in range. */
static bool num_eq(const struct cs_val *a, const struct cs_val *b)
{
	if (a->t != CS_FLOAT && b->t != CS_FLOAT) {
		int64_t x = a->t == CS_BOOL ? a->b : a->i;
		int64_t y = b->t == CS_BOOL ? b->b : b->i;

		return x == y;
	}
	if (a->t == CS_FLOAT && b->t == CS_FLOAT) {
		return a->f == b->f;
	}
	const struct cs_val *fv = a->t == CS_FLOAT ? a : b;
	const struct cs_val *iv = a->t == CS_FLOAT ? b : a;
	int64_t i = iv->t == CS_BOOL ? iv->b : iv->i;
	double f = fv->f;

	if (!isfinite(f) || f != floor(f) || f < -9223372036854775808.0 || f >= 9223372036854775808.0) {
		return false;
	}
	return (int64_t)f == i;
}

bool cs_val_eq(const struct cs_val *a, const struct cs_val *b)
{
	if (is_num(a) && is_num(b)) {
		return num_eq(a, b);
	}
	if (a->t != b->t) {
		return false;
	}
	switch (a->t) {
	case CS_NULL:
		return true;
	case CS_STR:
		return strcmp(a->s, b->s) == 0;
	case CS_OBJ: {
		if (a->o->n != b->o->n) {
			return false;
		}
		for (unsigned i = 0; i < a->o->n; i++) {
			const struct cs_val *w = cs_get(b->o, a->o->f[i].key);

			if (w == NULL || !cs_val_eq(&a->o->f[i].v, w)) {
				return false;
			}
		}
		return true;
	}
	default:
		return false;
	}
}
