/*
 * ins_tap — see ins_tap.h.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <math.h>
#include <stdbool.h>

#include "ins_tap.h"

#define RING 4096 /* 2.5 s at 1.6 kHz: the vault thread takes every 10 ms */
#define GRAVITY_MSS 9.80665
#define RAD_TO_DEG (180.0 / 3.14159265358979323846)

static struct ins_sample ring[RING];
static atomic_t head, tail; /* free-running counts; head written by the producer only, tail by the consumer */
static uint32_t next_index, dropped;
static float acc[3];
static bool have_acc;

static int16_t sat16(double x)
{
	double r = rint(x);

	return r > 32767 ? 32767 : r < -32768 ? -32768 : (int16_t)r;
}

void ap_zephyr_ins_sample(uint8_t instance, uint8_t kind, float x, float y, float z, uint64_t sample_us)
{
	if (instance != 0) {
		return;
	}
	if (kind == 0) { /* AP_ZEPHYR_INS_ACCEL */
		acc[0] = x;
		acc[1] = y;
		acc[2] = z;
		have_acc = true;
		return;
	}
	if (!have_acc) {
		return; /* a gyro sample with no accel before it: not a pair */
	}
	have_acc = false;
	uint32_t i = next_index++;
	uint32_t h = (uint32_t)atomic_get(&head);

	if (h - (uint32_t)atomic_get(&tail) >= RING) {
		dropped++; /* its index is used anyway: the consumer sees the hole */
		return;
	}
	struct ins_sample *s = &ring[h % RING];
	const double ka = INS_TAP_ACCEL_LSB_PER_G / GRAVITY_MSS, kg = RAD_TO_DEG * INS_TAP_GYRO_LSB_PER_DPS;

	s->index = i;
	s->t_us = (int64_t)sample_us;
	s->v[0] = sat16((double)acc[0] * ka);
	s->v[1] = sat16((double)acc[1] * ka);
	s->v[2] = sat16((double)acc[2] * ka);
	s->v[3] = sat16((double)x * kg);
	s->v[4] = sat16((double)y * kg);
	s->v[5] = sat16((double)z * kg);
	atomic_set(&head, (atomic_val_t)(h + 1)); /* publishes the sample (atomics are full barriers here) */
}

size_t ins_tap_take(struct ins_sample *out, size_t max)
{
	uint32_t t = (uint32_t)atomic_get(&tail), h = (uint32_t)atomic_get(&head);
	size_t n = 0;

	while (t != h && n < max) {
		out[n++] = ring[t % RING];
		t++;
	}
	atomic_set(&tail, (atomic_val_t)t);
	return n;
}

uint32_t ins_tap_dropped(void)
{
	return dropped;
}

uint32_t ins_tap_total(void)
{
	return next_index;
}
