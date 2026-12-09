/*
 * cs_rec.h — a collector record ({stream, data}) in C: the Python dict the collector passes around, as an ordered
 * list of key/value pairs. Pure C (no Zephyr headers): the box firmware and the Mac parity tests (tests/run.sh)
 * build the same code.
 *
 * Values are the JSON types the collector's dicts hold: None, bool, int, float, str, and a nested dict.
 * Key order is kept: Python dicts keep insertion order and json.dumps writes them in it.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef CS_REC_H_
#define CS_REC_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CS_MAX_FIELDS 24

enum cs_type { CS_NULL, CS_BOOL, CS_INT, CS_FLOAT, CS_STR, CS_OBJ };

struct cs_rec;

struct cs_val {
	enum cs_type t;
	union {
		bool b;
		int64_t i;
		double f;
		const char *s;          /* UTF-8, NUL-terminated; not owned */
		const struct cs_rec *o;
	};
};

struct cs_field {
	const char *key;                /* not owned */
	struct cs_val v;
};

struct cs_rec {
	unsigned n;
	struct cs_field f[CS_MAX_FIELDS];
};

/* builders: append one field; return false when the record is full */
bool cs_put_null(struct cs_rec *r, const char *k);
bool cs_put_bool(struct cs_rec *r, const char *k, bool b);
bool cs_put_int(struct cs_rec *r, const char *k, int64_t i);
bool cs_put_float(struct cs_rec *r, const char *k, double f);
bool cs_put_str(struct cs_rec *r, const char *k, const char *s);
bool cs_put_obj(struct cs_rec *r, const char *k, const struct cs_rec *o);

/* the value under key k, or NULL */
const struct cs_val *cs_get(const struct cs_rec *r, const char *k);

/* Python ==, for two values as the collector's dicts hold them: int/float/bool compare by number (1 == 1.0 == True),
 * None only equals None, str by bytes, dicts by key set and values; NaN equals nothing. */
bool cs_val_eq(const struct cs_val *a, const struct cs_val *b);

#endif
