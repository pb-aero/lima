/*
 * tests/env/test.c — drives src/env_sensors.c against fake ADS1115 / BQ25798 / BME690 register models and prints
 * each case (the scenario, what the C wrote, what it read and what it made of it) as one JSON line for ref.py.
 *
 *   ./t <seed> <cases> <max_read>
 *
 * The bus refuses (and counts) any read longer than max_read: the RP1 FIFO limit the readers must respect.
 */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "env_sensors.h"
#include "vault_mav.h"

static uint64_t rs;
static uint32_t rnd(void)
{
	rs ^= rs << 13;
	rs ^= rs >> 7;
	rs ^= rs << 17;
	return (uint32_t)(rs >> 11);
}
static int rint_(int lo, int hi) /* inclusive */
{
	return lo + (int)(rnd() % (uint32_t)(hi - lo + 1));
}
static double runif(double lo, double hi)
{
	return lo + (hi - lo) * (rnd() / 2097152.0 / 1024.0);
}

/* ── the fake bus ──────────────────────────────────────────────────────────────────────────────────────────────── */
#define NV 8
struct fake {
	size_t max_read;
	uint32_t over;        /* reads longer than max_read: refused */
	uint8_t bq[256], bme[256];
	/* ADS1115: each conversion takes the next volts[]; the config register reads busy[] times before OS = 1 */
	double volts[NV];
	int busy[NV];
	int k, poll_left;
	int polls; /* config-register reads: how long the reader waited for OS */
	int16_t conv;
	/* BME690: the first fresh[] field reads have new_data clear */
	int stale;
	char log[16384];
	size_t logn;
	uint64_t slept_us;
};

static const double ads_fsr[8] = {6.144, 4.096, 2.048, 1.024, 0.512, 0.256, 0.256, 0.256};

static void logf_(struct fake *f, const char *s)
{
	size_t n = strlen(s);

	if (f->logn + n + 1 < sizeof(f->log)) {
		memcpy(f->log + f->logn, s, n);
		f->logn += n;
		f->log[f->logn] = 0;
	}
}

static int xfer(void *ctx, uint8_t addr, const uint8_t *w, size_t wn, uint8_t *r, size_t rn)
{
	struct fake *f = ctx;
	char s[64];

	if (rn > f->max_read) {
		f->over++;
		return -EMSGSIZE;
	}
	if (rn == 0) { /* a write: register, values */
		snprintf(s, sizeof(s), "%s[%u,%u", f->logn ? "," : "", addr, w[0]);
		logf_(f, s);
		for (size_t i = 1; i < wn; i++) {
			snprintf(s, sizeof(s), ",%u", w[i]);
			logf_(f, s);
		}
		logf_(f, "]");
		if (addr == ENV_ADS_ADDR && w[0] == 0x01 && wn == 3) {
			int pga = (w[1] >> 1) & 7;
			double x = f->k < NV ? f->volts[f->k] : 0.0;
			double c = x / ads_fsr[pga] * 32768.0;
			long raw = (long)c; /* truncation, as the Python model's int() */

			raw = raw > 32767 ? 32767 : raw < -32768 ? -32768 : raw;
			f->conv = (int16_t)raw;
			f->poll_left = f->k < NV ? f->busy[f->k] : 0;
			f->k++;
		} else if (addr == ENV_BQ_ADDR) {
			memcpy(&f->bq[w[0]], w + 1, wn - 1);
		} else if (addr == ENV_BME_ADDR) {
			if (!(w[0] == 0xE0)) {
				memcpy(&f->bme[w[0]], w + 1, wn - 1);
			}
		}
		return 0;
	}
	if (wn != 1) {
		return -EINVAL;
	}
	uint8_t reg = w[0];

	if (addr == ENV_ADS_ADDR) {
		if (reg == 0x01) {
			f->polls++;
			r[0] = f->poll_left > 0 ? 0x05 : 0x85;
			if (f->poll_left > 0) {
				f->poll_left--;
			}
			if (rn > 1) {
				r[1] = 0x83;
			}
		} else if (reg == 0x00) {
			r[0] = (uint8_t)((uint16_t)f->conv >> 8);
			if (rn > 1) {
				r[1] = (uint8_t)f->conv;
			}
		} else {
			return -EIO;
		}
		return 0;
	}
	if (addr == ENV_BQ_ADDR) {
		memcpy(r, &f->bq[reg], rn);
		return 0;
	}
	if (addr == ENV_BME_ADDR) {
		memcpy(r, &f->bme[reg], rn);
		if (reg == 0x1D && f->stale > 0) {
			r[0] &= 0x7F;
			f->stale--;
		}
		return 0;
	}
	return -ENXIO;
}

static void zzz(void *ctx, uint32_t us)
{
	((struct fake *)ctx)->slept_us += us;
}

/* ── scenarios ─────────────────────────────────────────────────────────────────────────────────────────────────── */
static void gen_ads(struct fake *f)
{
	int kind = rint_(0, 5);

	for (int i = 0; i < NV; i++) {
		double x;

		switch (kind) {
		case 0: x = runif(-0.002, 0.012); break;                  /* clean air near the rail */
		case 1: x = runif(0.0, 0.3); break;                       /* a CO event, maybe over 0.256 V */
		case 2: x = runif(0.2, 2.5); break;                       /* past the middle range */
		case 3: x = runif(-5.0, 5.0); break;                      /* anything, clipped */
		case 4: x = (30000 + rint_(-3, 3)) * 0.256 / 32768.0; break; /* the 30000 boundary */
		default: x = runif(-0.05, 0.05); break;
		}
		f->volts[i] = x;
		f->busy[i] = rint_(0, 7) == 0 ? rint_(1, 25) : 0; /* sometimes slow, sometimes never ready */
	}
}

static void gen_bq(struct fake *f)
{
	for (int i = 0; i < 256; i++) {
		f->bq[i] = (uint8_t)rnd();
	}
	if (rint_(0, 2) == 0) {
		f->bq[0x2E] = 0x90;
	}
	if (rint_(0, 2) == 0) {
		f->bq[0x14] |= 0x20;
	}
	if (rint_(0, 2) == 0) {
		f->bq[0x10] &= ~0x07;
	}
}

/* a calibration and raw readings that give plausible weather; the register bytes are what the checks see */
static void gen_bme(struct fake *f)
{
	uint8_t *R = f->bme;
	struct env_bme_calib c;

	for (int i = 0; i < 256; i++) {
		R[i] = (uint8_t)rnd();
	}
	R[0xD0] = 0x61;
	R[0xF0] = (uint8_t)rint_(0, 2);
	c.par_t1 = (uint16_t)rint_(20000, 30000);
	c.par_t2 = (uint16_t)rint_(40000, 65535);
	c.par_t3 = (int8_t)rint_(-128, 127);
	c.par_p1 = (uint16_t)rint_(1000, 8000);
	c.par_p2 = (uint16_t)rint_(0, 2000);
	c.par_p3 = (int8_t)rint_(-128, 127);
	c.par_p4 = (int8_t)rint_(-128, 127);
	c.par_p5 = (int16_t)rint_(20000, 32767);
	c.par_p6 = (int16_t)rint_(16000, 17000);
	c.par_p7 = (int8_t)rint_(-128, 127);
	c.par_p8 = (int8_t)rint_(-128, 127);
	c.par_p9 = (int16_t)rint_(-2000, 2000);
	c.par_p10 = (int8_t)rint_(-128, 127);
	c.par_p11 = (int8_t)rint_(-128, 127);
	c.par_h1 = (int16_t)rint_(300, 1000);
	c.par_h2 = (int8_t)rint_(-128, 127);
	c.par_h3 = (uint8_t)rint_(0, 255);
	c.par_h4 = (int8_t)rint_(-128, 127);
	c.par_h5 = (int16_t)rint_(500, 2047);
	c.par_h6 = (uint8_t)rint_(0, 255);
	c.par_g1 = (int8_t)rint_(-128, 127);
	c.par_g2 = (int16_t)rint_(-32768, 32767);
	c.par_g3 = (int8_t)rint_(-128, 127);
	if (rint_(0, 3) == 0) { /* now and then a negative 12-bit humidity coefficient */
		c.par_h1 = (int16_t)rint_(-2048, -1);
		c.par_h5 = (int16_t)rint_(-2048, -1);
	}
	/* to the registers, by the datasheet's tables 13-16 */
	R[0x8A] = (uint8_t)c.par_t2; R[0x8B] = (uint8_t)(c.par_t2 >> 8); R[0x8C] = (uint8_t)c.par_t3;
	R[0xE9] = (uint8_t)c.par_t1; R[0xEA] = (uint8_t)(c.par_t1 >> 8);
	R[0x94] = (uint8_t)c.par_p1; R[0x95] = (uint8_t)(c.par_p1 >> 8);
	R[0x96] = (uint8_t)c.par_p2; R[0x97] = (uint8_t)(c.par_p2 >> 8);
	R[0x98] = (uint8_t)c.par_p3; R[0x99] = (uint8_t)c.par_p4;
	R[0x8E] = (uint8_t)c.par_p5; R[0x8F] = (uint8_t)((uint16_t)c.par_p5 >> 8);
	R[0x90] = (uint8_t)c.par_p6; R[0x91] = (uint8_t)((uint16_t)c.par_p6 >> 8);
	R[0x92] = (uint8_t)c.par_p7; R[0x93] = (uint8_t)c.par_p8;
	R[0x9C] = (uint8_t)c.par_p9; R[0x9D] = (uint8_t)((uint16_t)c.par_p9 >> 8);
	R[0x9E] = (uint8_t)c.par_p10; R[0x9F] = (uint8_t)c.par_p11;
	uint16_t h1 = (uint16_t)c.par_h1 & 0xFFF, h5 = (uint16_t)c.par_h5 & 0xFFF;

	R[0xE3] = (uint8_t)(h1 >> 4);
	R[0xE1] = (uint8_t)(h5 >> 4);
	R[0xE2] = (uint8_t)(((h5 & 0xF) << 4) | (h1 & 0xF));
	R[0xE4] = (uint8_t)c.par_h2; R[0xE6] = c.par_h3; R[0xE5] = (uint8_t)c.par_h4; R[0xE7] = c.par_h6;
	R[0xED] = (uint8_t)c.par_g1; R[0xEB] = (uint8_t)c.par_g2; R[0xEC] = (uint8_t)((uint16_t)c.par_g2 >> 8);
	R[0xEE] = (uint8_t)c.par_g3;
	R[0x00] = (uint8_t)rint_(-60, 127); /* res_heat_val: keeps res_heat inside a byte */
	/* raw readings aimed at T -20..60 C, P 30..110 kPa, RH 5..95 % (the cubic terms make them approximate) */
	double T = runif(-20, 60);
	double cf = T * 1073741824.0 / c.par_t2;
	long at = (long)c.par_t1 * 256 + (long)cf;
	double s = ((double)c.par_p5 - 16384.0) / 1048576.0;
	double P = runif(30000, 110000);
	long ap = (long)((P - c.par_p1 * 8.0 - c.par_p2 / 64.0 * T) / s);
	double x = T * 5120 - 76800;
	double RH = runif(5, 95);
	double sens = c.par_h5 / 65536.0 * (1 + c.par_h4 / 67108864.0 * x);
	long ah = (long)(RH / (sens != 0 ? sens : 1) + c.par_h1 * 64.0 + c.par_h2 / 16384.0 * x);

	at = at < 0 ? 0 : at > 0xFFFFFF ? 0xFFFFFF : at;
	ap = ap < 0 ? 0 : ap > 0xFFFFFF ? 0xFFFFFF : ap;
	ah = ah < 0 ? 0 : ah > 0xFFFF ? 0xFFFF : ah;
	if (rint_(0, 4) == 0) { /* and sometimes anything */
		at = rint_(0, 0xFFFFFF);
		ap = rint_(0, 0xFFFFFF);
		ah = rint_(0, 0xFFFF);
	}
	R[0x1D] = (uint8_t)(0x80 | rint_(0, 15));
	R[0x1F] = (uint8_t)(ap >> 16); R[0x20] = (uint8_t)(ap >> 8); R[0x21] = (uint8_t)ap;
	R[0x22] = (uint8_t)(at >> 16); R[0x23] = (uint8_t)(at >> 8); R[0x24] = (uint8_t)at;
	R[0x25] = (uint8_t)(ah >> 8); R[0x26] = (uint8_t)ah;
	f->stale = rint_(0, 3) == 0 ? rint_(1, 6) : 0;
}

/* ── output ────────────────────────────────────────────────────────────────────────────────────────────────────── */
static void hex(const char *k, const uint8_t *b, size_t n)
{
	printf("\"%s\":\"", k);
	for (size_t i = 0; i < n; i++) {
		printf("%02x", b[i]);
	}
	printf("\",");
}

int main(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr, "usage: t seed cases max_read\n");
		return 2;
	}
	rs = 0x9E3779B97F4A7C15ull ^ (uint64_t)strtoull(argv[1], NULL, 0) * 0x2545F4914F6CDD1Dull;
	int cases = atoi(argv[2]);
	size_t max_read = (size_t)atoi(argv[3]);
	static struct fake f;
	struct env_bus b = {.ctx = &f, .xfer = xfer, .sleep_us = zzz, .max_read = max_read};
	char js[1024];

	for (int i = 0; i < cases; i++) {
		memset(&f, 0, sizeof(f));
		f.max_read = max_read;
		gen_ads(&f);
		gen_bq(&f);
		gen_bme(&f);
		uint8_t bq0[256], bme0[256];

		memcpy(bq0, f.bq, 256);
		memcpy(bme0, f.bme, 256);
		printf("{\"case\":%d,", i);
		printf("\"volts\":[");
		for (int k = 0; k < NV; k++) {
			printf("%s%.17g", k ? "," : "", f.volts[k]);
		}
		printf("],\"busy\":[");
		for (int k = 0; k < NV; k++) {
			printf("%s%d", k ? "," : "", f.busy[k]);
		}
		printf("],\"stale\":%d,", f.stale);
		hex("bq", bq0, 256);
		hex("bme", bme0, 256);

		/* CO */
		struct env_co co;
		int err = env_co_sample(&b, &co);

		printf("\"co_err\":%d,", err);
		if (!err) {
			env_co_json(js, sizeof(js), &co);
			printf("\"co\":%s,\"co_v\":%.17g,", js, co.v);
		}
		printf("\"ads_writes\":[%s],\"ads_polls\":%d,", f.log, f.polls);
		f.logn = 0;
		f.log[0] = 0;

		/* BQ25798 */
		uint8_t wrote[3];
		struct env_bq q;

		err = env_bq_setup(&b, wrote);
		if (!err) {
			err = env_bq_sample(&b, &q);
		}
		printf("\"bq_err\":%d,", err);
		if (!err) {
			env_bq_json(js, sizeof(js), &q);
			printf("\"bq_out\":%s,", js);
		}
		printf("\"bq_writes\":[%s],", f.log);
		f.logn = 0;
		f.log[0] = 0;

		/* BME690 */
		struct env_bme e;

		memset(&e, 0, sizeof(e));
		err = env_bme_init(&b, &e);
		printf("\"bme_init\":%d,", err);
		if (!err) {
			err = env_bme_sample(&b, &e);
			printf("\"bme_err\":%d,", err);
			if (!err) {
				const struct env_bme_calib *c = &e.cal;

				printf("\"cal\":[%u,%u,%d,%u,%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u,%d,%d,%u,%d,%d,%d,%u,%d,%d],",
				       c->par_t1, c->par_t2, c->par_t3, c->par_p1, c->par_p2, c->par_p3, c->par_p4, c->par_p5,
				       c->par_p6, c->par_p7, c->par_p8, c->par_p9, c->par_p10, c->par_p11, c->par_h1, c->par_h2,
				       c->par_h3, c->par_h4, c->par_h5, c->par_h6, c->par_g1, c->par_g2, c->par_g3,
				       c->res_heat_range, c->res_heat_val, c->range_sw_err);
				printf("\"bme_f\":[\"%.9g\",\"%.9g\",\"%.9g\",\"%.9g\"],", e.t_c, e.p_pa, e.rh, e.gas_ohm);
				env_bme_json(js, sizeof(js), &e);
				printf("\"bme_out\":%s,", js);
			}
		}
		printf("\"bme_writes\":[%s],", f.log);
		f.logn = 0;
		f.log[0] = 0;

		/* NAMED_VALUE_FLOAT */
		uint8_t fr[40];
		char name[11];
		int nl = rint_(1, 10);

		for (int k = 0; k < nl; k++) {
			name[k] = (char)("ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789"[rint_(0, 36)]);
		}
		name[nl] = 0;
		float val = (float)runif(-1e5, 1e5);

		if (rint_(0, 5) == 0) {
			val = 0.0f;
		}
		uint32_t tb = rnd();
		size_t fn = env_named_float_frame(fr, tb, name, val, (uint8_t)i, 1, 155);

		printf("\"nvf\":{\"name\":\"%s\",\"value\":\"%.9g\",\"t\":%u,", name, val, tb);
		hex("frame", fr, fn);
		printf("\"seq\":%u},", (unsigned)(uint8_t)i);
		printf("\"over\":%u,\"slept_us\":%llu}\n", f.over, (unsigned long long)f.slept_us);
	}
	return 0;
}
