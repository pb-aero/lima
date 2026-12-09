/*
 * box_selftest.c — repr() and round() on the target: the vectors are CPython's own (tests/gen_vectors.py, run by
 * the build), the code is the box's (cs_json.c, cs_decode.c), the C library under it is the firmware's.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdint.h>
#include <string.h>

#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include "box.h"
#include "cs_decode.h"
#include "cs_json.h"
#include "selftest_vectors.h"

static double d(uint64_t b)
{
	double x;

	memcpy(&x, &b, sizeof(x));
	return x;
}

int box_selftest(void)
{
	char buf[40];
	unsigned bad_r = 0, bad_n = 0;

	for (size_t i = 0; i < ARRAY_SIZE(repr_v); i++) {
		cs_float_repr(buf, sizeof(buf), d(repr_v[i].x));
		if (strcmp(buf, repr_v[i].repr) != 0) {
			if (bad_r++ < 5) {
				printk("  repr %016llx: python %s, box %s\n", (unsigned long long)repr_v[i].x,
				       repr_v[i].repr, buf);
			}
		}
	}
	for (size_t i = 0; i < ARRAY_SIZE(round_v); i++) {
		double r = cs_pyround(d(round_v[i].x), round_v[i].nd);
		uint64_t rb;

		memcpy(&rb, &r, sizeof(rb));
		if (rb != round_v[i].r) {
			if (bad_n++ < 5) {
				cs_float_repr(buf, sizeof(buf), r);
				printk("  round(%016llx, %d): python %016llx, box %s\n", (unsigned long long)round_v[i].x,
				       round_v[i].nd, (unsigned long long)round_v[i].r, buf);
			}
		}
	}
	printk("selftest: repr %u/%u, round %u/%u match CPython\n", (unsigned)(ARRAY_SIZE(repr_v) - bad_r),
	       (unsigned)ARRAY_SIZE(repr_v), (unsigned)(ARRAY_SIZE(round_v) - bad_n), (unsigned)ARRAY_SIZE(round_v));
	return (int)(bad_r + bad_n);
}
