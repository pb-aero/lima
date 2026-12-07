/*
 * env_sensors.c — see env_sensors.h. Plain C (no Zephyr): tests/env runs it on the host against the Python.
 * Build with -ffp-contract=off: the BME690 arithmetic is checked operation by operation.
 */
#include "env_sensors.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vault_mav.h" /* vm_pyround (Python's round), vm_x25 */

/* ── the bus ──────────────────────────────────────────────────────────────────────────────────────────────────── */
int env_read(const struct env_bus *b, uint8_t addr, uint8_t reg, uint8_t *buf, size_t n, size_t align)
{
	size_t chunk = b->max_read;

	if (align == 2) {
		chunk &= ~(size_t)1;
	}
	if (chunk == 0) {
		return -EINVAL;
	}
	for (size_t off = 0; off < n; off += chunk) {
		uint8_t r = (uint8_t)(reg + off);
		size_t m = n - off < chunk ? n - off : chunk;
		int err = b->xfer(b->ctx, addr, &r, 1, buf + off, m);

		if (err) {
			return err;
		}
	}
	return 0;
}

int env_write(const struct env_bus *b, uint8_t addr, uint8_t reg, const uint8_t *val, size_t n)
{
	uint8_t w[8];

	if (n + 1 > sizeof(w)) {
		return -EINVAL;
	}
	w[0] = reg;
	memcpy(w + 1, val, n);
	return b->xfer(b->ctx, addr, w, n + 1, NULL, 0);
}

static int wr1(const struct env_bus *b, uint8_t addr, uint8_t reg, uint8_t v)
{
	return env_write(b, addr, reg, &v, 1);
}

/*
 * A JSON number that json.loads turns back into the same double, for values already rounded to a few decimals;
 * whole numbers keep a ".0", as Python's json.dumps writes a float.
 */
static int num(char *out, size_t cap, double x)
{
	int n = snprintf(out, cap, "%.15g", x);

	if (n > 0 && (size_t)n + 2 < cap && !strpbrk(out, ".eEni")) {
		memcpy(out + n, ".0", 3);
		n += 2;
	}
	return n;
}

/* ── ADS1115, CO: co_logger.py ────────────────────────────────────────────────────────────────────────────────── */
int env_ads_read_ain0(const struct env_bus *b, int pga, double fsr, double *v, int *raw)
{
	unsigned cfg = 0x8000u | (4u << 12) | ((unsigned)pga << 9) | 0x0100u | (4u << 5) | 0x0003u;
	uint8_t c[2] = {(uint8_t)(cfg >> 8), (uint8_t)(cfg & 0xFF)};
	uint8_t s[2];
	int err = env_write(b, ENV_ADS_ADDR, 0x01, c, 2);

	if (err) {
		return err;
	}
	b->sleep_us(b->ctx, 9000);
	for (int i = 0; i < 20; i++) {
		err = env_read(b, ENV_ADS_ADDR, 0x01, s, 2, 1);
		if (err) {
			return err;
		}
		if (s[0] & 0x80) {
			break;
		}
		b->sleep_us(b->ctx, 2000);
	}
	err = env_read(b, ENV_ADS_ADDR, 0x00, s, 2, 1);
	if (err) {
		return err;
	}
	int r = (s[0] << 8) | s[1];

	r = (r & 0x8000) ? r - 65536 : r;
	*raw = r;
	*v = (double)r * fsr / 32768.0;
	return 0;
}

int env_co_read_auto(const struct env_bus *b, int n, double *v, double *fsr)
{
	static const struct {
		int pga;
		double fsr;
	} ranges[] = {{5, 0.256}, {2, 2.048}, {1, 4.096}}; /* finest first */
	size_t i;
	double v0 = 0;
	int raw = 0, err;

	for (i = 0; i < 3; i++) {
		err = env_ads_read_ain0(b, ranges[i].pga, ranges[i].fsr, &v0, &raw);
		if (err) {
			return err;
		}
		if (abs(raw) < 30000) {
			break;
		}
	}
	if (i == 3) {
		i = 2; /* Python's loop variables keep the last range */
	}
	/*
	 * sum(vals) / len(vals). BB2 runs Debian 13 trixie's Python 3.13, whose sum() of floats is compensated
	 * (Neumaier; CPython >= 3.12, bltinmodule.c builtin_sum_impl): that, not a plain running sum.
	 */
	double sum = v0, comp = 0.0;
	int cnt = 1;

	for (int k = 0; k < n - 1; k++) {
		double x;

		err = env_ads_read_ain0(b, ranges[i].pga, ranges[i].fsr, &x, &raw);
		if (err) {
			return err;
		}
		double t = sum + x;

		if (fabs(sum) >= fabs(x)) {
			comp += (sum - t) + x;
		} else {
			comp += (x - t) + sum;
		}
		sum = t;
		cnt++;
	}
	if (comp != 0.0 && isfinite(comp)) {
		sum += comp;
	}
	*v = sum / cnt;
	*fsr = ranges[i].fsr;
	return 0;
}

int env_co_sample(const struct env_bus *b, struct env_co *c)
{
	int err = env_co_read_auto(b, ENV_CO_AVG, &c->v, &c->fsr);

	if (err) {
		return err;
	}
	double mv = c->v * 1e3;
	double ppm = (mv - ENV_CO_ZERO_MV) / ENV_CO_MV_PER_PPM;

	c->railed = mv < ENV_CO_RAIL_MV;
	c->valid = !c->railed;
	c->co_ppm = vm_pyround(ppm > 0.0 ? ppm : 0.0, 1);
	c->co_mv = vm_pyround(mv, 2);
	return 0;
}

int env_co_json(char *out, size_t cap, const struct env_co *c)
{
	char a[32], m[32], f[32], k[32], z[32];

	num(a, sizeof(a), c->co_ppm);
	num(m, sizeof(m), c->co_mv);
	num(f, sizeof(f), c->fsr);
	num(k, sizeof(k), ENV_CO_MV_PER_PPM);
	num(z, sizeof(z), ENV_CO_ZERO_MV);
	return snprintf(out, cap,
			"{\"kind\":\"co\",\"co_ppm\":%s,\"co_mv\":%s,\"range_v\":%s,\"railed\":%s,\"valid\":%s,"
			"\"calibrated\":false,\"mv_per_ppm\":%s,\"zero_mv\":%s}",
			a, m, f, c->railed ? "true" : "false", c->valid ? "true" : "false", k, z);
}

/* ── BQ25798: bq25798_logger.py ───────────────────────────────────────────────────────────────────────────────── */
static const char *const chg_stat[8] = {"not charging", "trickle", "pre-charge", "fast (CC)",
					"taper (CV)", "reserved", "top-off", "done"};

static const char *vbus_stat(unsigned code)
{
	static const char *const s[] = {"no input", "USB SDP", "USB CDP", "USB DCP", "HVDCP", "unknown adapter",
					"non-standard adapter", "OTG", "not qualified"};

	if (code < sizeof(s) / sizeof(s[0])) {
		return s[code];
	}
	return code == 0xB ? "powered from VBUS" : NULL;
}

static int s16(const uint8_t *b)
{
	int v = (b[0] << 8) | b[1];

	return (v & 0x8000) ? v - 0x10000 : v;
}

static int u16(const uint8_t *b)
{
	return (b[0] << 8) | b[1];
}

int env_bq_setup(const struct env_bus *b, uint8_t wrote[3])
{
	uint8_t r;
	int err;

	wrote[0] = wrote[1] = wrote[2] = 0;
	if ((err = env_read(b, ENV_BQ_ADDR, 0x2E, &r, 1, 1))) {
		return err;
	}
	if (r != 0x90) {
		if ((err = wr1(b, ENV_BQ_ADDR, 0x2E, 0x90))) {
			return err;
		}
		wrote[0] = 1;
	}
	if ((err = env_read(b, ENV_BQ_ADDR, 0x14, &r, 1, 1))) {
		return err;
	}
	if (!(r & 0x20)) {
		if ((err = wr1(b, ENV_BQ_ADDR, 0x14, (uint8_t)(r | 0x20)))) {
			return err;
		}
		wrote[1] = 1;
	}
	if ((err = env_read(b, ENV_BQ_ADDR, 0x10, &r, 1, 1))) {
		return err;
	}
	if (r & 0x07) { /* WATCHDOG_2:0 -> 0 (disabled); other bits kept */
		if ((err = wr1(b, ENV_BQ_ADDR, 0x10, (uint8_t)(r & ~0x07)))) {
			return err;
		}
		wrote[2] = 1;
	}
	return 0;
}

int env_bq_sample(const struct env_bus *b, struct env_bq *q)
{
	uint8_t a[18], st[5], f[2], adc;
	int err;

	if ((err = env_read(b, ENV_BQ_ADDR, 0x31, a, 18, 2)) || /* IBUS IBAT VBUS VAC1 VAC2 VBAT VSYS TS TDIE */
	    (err = env_read(b, ENV_BQ_ADDR, 0x1B, st, 5, 1)) || /* Charger_Status_0..4 */
	    (err = env_read(b, ENV_BQ_ADDR, 0x20, f, 2, 1)) ||  /* FAULT_Status_0..1 */
	    (err = env_read(b, ENV_BQ_ADDR, 0x2E, &adc, 1, 1))) {
		return err;
	}
	q->ibus_ma = s16(a + 0);
	q->ibat_ma = s16(a + 2);
	q->vbus_mv = u16(a + 4);
	q->vac1_mv = u16(a + 6);
	q->vac2_mv = u16(a + 8);
	q->vbat_mv = u16(a + 10);
	q->vsys_mv = u16(a + 12);
	q->ts_pct = vm_pyround(u16(a + 14) * 0.0976563, 1);
	q->tdie_c = s16(a + 16) * 0.5;
	q->chg_code = (st[1] >> 5) & 7;
	q->vbus_code = (st[1] >> 1) & 0xF;
	q->chg_stat = chg_stat[q->chg_code];
	q->vbus_stat = vbus_stat(q->vbus_code);
	q->pg = (st[0] & 0x08) ? 1 : 0;
	snprintf(q->faults, sizeof(q->faults), "%02X%02X", f[0], f[1]);
	q->adc_en = (adc & 0x80) != 0;
	return 0;
}

int env_bq_json(char *out, size_t cap, const struct env_bq *q)
{
	char ts[32], td[32], vs[32];

	num(ts, sizeof(ts), q->ts_pct);
	num(td, sizeof(td), q->tdie_c);
	if (q->vbus_stat) {
		snprintf(vs, sizeof(vs), "%s", q->vbus_stat);
	} else {
		snprintf(vs, sizeof(vs), "code %u", q->vbus_code);
	}
	return snprintf(out, cap,
			"{\"kind\":\"bq25798\",\"ibus_ma\":%d,\"ibat_ma\":%d,\"vbus_mv\":%d,\"vac1_mv\":%d,\"vac2_mv\":%d,"
			"\"vbat_mv\":%d,\"vsys_mv\":%d,\"ts_pct\":%s,\"tdie_c\":%s,\"chg_stat\":\"%s\",\"vbus_stat\":\"%s\","
			"\"pg\":%d,\"faults\":\"%s\",\"_adc_en\":%s}",
			q->ibus_ma, q->ibat_ma, q->vbus_mv, q->vac1_mv, q->vac2_mv, q->vbat_mv, q->vsys_mv, ts, td,
			q->chg_stat, vs, q->pg, q->faults, q->adc_en ? "true" : "false");
}

/* ── BME690: Bosch BME690_SensorAPI v1.1.0 (BSD-3-Clause, Copyright (c) 2025 Bosch Sensortec GmbH) ──────────────── */
#define CONCAT(msb, lsb) ((uint16_t)(((uint16_t)(msb) << 8) | (uint16_t)(lsb)))
/* bme69x_defs.h BME69X_IDX_* : offsets into 0x8A[23] | 0xE1[14] | 0x00[5] */
enum {
	I_DTK1_L = 0, I_DTK1_M = 1, I_DTK2 = 2, I_S_L = 4, I_S_M = 5, I_TK1S_L = 6, I_TK1S_M = 7, I_TK2S = 8, I_TK3S = 9,
	I_O_L = 10, I_O_M = 11, I_TK10_L = 12, I_TK10_M = 13, I_TK20 = 14, I_TK30 = 15, I_NLS_L = 18, I_NLS_M = 19,
	I_TKNLS = 20, I_NLS3 = 21, I_S_H_M = 23, I_S_H_L = 24, I_O_H_L = 24, I_O_H_M = 25, I_TK10H = 26, I_H4 = 27,
	I_H3 = 28, I_HLIN2 = 29, I_DO_L = 31, I_DO_M = 32, I_TKR_L = 33, I_TKR_M = 34, I_RO = 35, I_TAMB = 36,
	I_RHV = 37, I_RHR = 39, I_RSERR = 41,
};

void env_bme_parse_calib(struct env_bme_calib *c, const uint8_t k[42])
{
	c->par_t1 = CONCAT(k[I_DO_M], k[I_DO_L]);
	c->par_t2 = CONCAT(k[I_DTK1_M], k[I_DTK1_L]);
	c->par_t3 = (int8_t)k[I_DTK2];
	c->par_p5 = (int16_t)CONCAT(k[I_S_M], k[I_S_L]);
	c->par_p6 = (int16_t)CONCAT(k[I_TK1S_M], k[I_TK1S_L]);
	c->par_p7 = (int8_t)k[I_TK2S];
	c->par_p8 = (int8_t)k[I_TK3S];
	c->par_p1 = (uint16_t)(int16_t)CONCAT(k[I_O_M], k[I_O_L]);
	c->par_p2 = CONCAT(k[I_TK10_M], k[I_TK10_L]);
	c->par_p3 = (int8_t)k[I_TK20];
	c->par_p4 = (int8_t)k[I_TK30];
	c->par_p9 = (int16_t)CONCAT(k[I_NLS_M], k[I_NLS_L]);
	c->par_p10 = (int8_t)k[I_TKNLS];
	c->par_p11 = (int8_t)k[I_NLS3];
	c->par_h5 = (int16_t)(((int16_t)k[I_S_H_M] << 4) | (k[I_S_H_L] >> 4));
	if (c->par_h5 > 2047) {
		c->par_h5 = (int16_t)(c->par_h5 - 4096);
	}
	c->par_h1 = (int16_t)(((int16_t)k[I_O_H_M] << 4) | (k[I_O_H_L] & 0x0F));
	if (c->par_h1 > 2047) {
		c->par_h1 = (int16_t)(c->par_h1 - 4096);
	}
	c->par_h2 = (int8_t)k[I_TK10H];
	c->par_h4 = (int8_t)k[I_H4];
	c->par_h3 = (uint8_t)k[I_H3];
	c->par_h6 = (uint8_t)k[I_HLIN2];
	c->par_g1 = (int8_t)k[I_RO];
	c->par_g2 = (int16_t)CONCAT(k[I_TKR_M], k[I_TKR_L]);
	c->par_g3 = (int8_t)k[I_TAMB];
	c->res_heat_range = (uint8_t)((k[I_RHR] & 0x30) >> 4);
	c->res_heat_val = (int8_t)k[I_RHV];
	c->range_sw_err = (int8_t)(((int8_t)(k[I_RSERR] & 0xF0)) / 16);
}

float env_bme_temp(const struct env_bme_calib *c, uint32_t temp_adc)
{
	int32_t do1 = (int32_t)c->par_t1 << 8;
	double dtk1 = (double)c->par_t2 / (double)(1ULL << 30);
	double dtk2 = (double)c->par_t3 / (double)(1ULL << 48);
	double cf = (double)temp_adc - (double)do1;
	double temp1 = (double)(cf * dtk1);
	double temp2 = (double)cf * (double)cf * dtk2;

	return (float)(temp1 + temp2);
}

float env_bme_press(const struct env_bme_calib *c, uint32_t pres_adc, float tf)
{
	double t = (double)tf; /* the API multiplies its float comp_temperature into doubles: the same, said aloud */
	uint32_t o = (uint32_t)c->par_p1 * (uint32_t)(1ULL << 3);
	double tk10 = (double)c->par_p2 / (double)(1ULL << 6);
	double tk20 = (double)c->par_p3 / (double)(1ULL << 8);
	double tk30 = (double)c->par_p4 / (double)(1ULL << 15);
	double s = ((double)c->par_p5 - (double)(1ULL << 14)) / (double)(1ULL << 20);
	double tk1s = ((double)c->par_p6 - (double)(1ULL << 14)) / (double)(1ULL << 29);
	double tk2s = (double)c->par_p7 / (double)(1ULL << 32);
	double tk3s = (double)c->par_p8 / (double)(1ULL << 37);
	double nls = (double)c->par_p9 / (double)(1ULL << 48);
	double tknls = (double)c->par_p10 / (double)(1ULL << 48);
	double nls3 = (double)c->par_p11 / ((double)(1ULL << 35) * (double)(1ULL << 30)); /* / 2^65 */
	double tmp1 = (double)o + (tk10 * t) + (tk20 * t * t) + (tk30 * t * t * t);
	double tmp2 = (double)pres_adc * ((double)s + (tk1s * t) + (tk2s * t * t) + (tk3s * t * t * t));
	double tmp3 = (double)pres_adc * (double)pres_adc * (nls + (tknls * t));
	double tmp4 = (double)pres_adc * (double)pres_adc * (double)pres_adc * nls3;

	return (float)(tmp1 + tmp2 + tmp3 + tmp4);
}

/*
 * The API's form. The datasheet's floating-point humidity (DS001-04 §3.5.3) multiplies (1 + h4 x)(1 + h3 x), which
 * differs; its integer form agrees with the API (tests/env checks against that integer form).
 */
float env_bme_hum(const struct env_bme_calib *c, uint16_t hum_adc, float t)
{
	double temp_comp = (t * 5120) - 76800; /* float arithmetic, as the API */
	double oh = (double)c->par_h1 * (double)(1ULL << 6);
	double sh = (double)c->par_h5 / (double)(1ULL << 16);
	double tk10h = (double)c->par_h2 / (double)(1ULL << 14);
	double tk1sh = (double)c->par_h4 / (double)(1ULL << 26);
	double tk2sh = (double)c->par_h3 / (double)(1ULL << 26);
	double hlin2 = (double)c->par_h6 / (double)(1ULL << 19);
	double hoff = (double)hum_adc - (oh + tk10h * temp_comp);
	double hsens = hoff * sh * (1 + (tk1sh * temp_comp) + (tk1sh * tk2sh * temp_comp * temp_comp));
	double h = hsens * (1 - hlin2 * hsens);

	if (h < 0.0) {
		h = 0.0;
	} else if (h >= 100.00) {
		h = 100.0;
	}
	return (float)h;
}

float env_bme_gas(uint16_t gas_res_adc, uint8_t gas_range)
{
	uint32_t var1 = UINT32_C(262144) >> gas_range;
	int32_t var2 = (int32_t)gas_res_adc - INT32_C(512);

	var2 *= INT32_C(3);
	var2 = INT32_C(4096) + var2;
	return 1000000.0f * (float)var1 / (float)var2;
}

uint8_t env_bme_res_heat(const struct env_bme_calib *c, uint16_t temp, int amb)
{
	if (temp > 400) {
		temp = 400;
	}
	float var1 = (((float)c->par_g1 / (16.0f)) + 49.0f);
	float var2 = ((((float)c->par_g2 / (32768.0f)) * (0.0005f)) + 0.00235f);
	float var3 = ((float)c->par_g3 / (1024.0f));
	float var4 = (var1 * (1.0f + (var2 * (float)temp)));
	float var5 = (var4 + (var3 * (float)amb));

	return (uint8_t)(3.4f * ((var5 * (4 / (4 + (float)c->res_heat_range)) *
				  (1 / (1 + ((float)c->res_heat_val * 0.002f)))) - 25));
}

uint8_t env_bme_gas_wait(uint16_t dur)
{
	uint8_t factor = 0;

	if (dur >= 0xfc0) {
		return 0xff;
	}
	while (dur > 0x3F) {
		dur = dur / 4;
		factor += 1;
	}
	return (uint8_t)(dur + (factor * 64));
}

void env_bme_decode(struct env_bme *e, const uint8_t b[17])
{
	e->status = b[0] & 0x80;
	e->adc_p = ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 8) | (uint32_t)b[4];
	e->adc_t = ((uint32_t)b[5] << 16) | ((uint32_t)b[6] << 8) | (uint32_t)b[7];
	e->adc_h = (uint16_t)(((uint32_t)b[8] << 8) | (uint32_t)b[9]);
	e->adc_g = (uint16_t)(((uint16_t)b[15] << 2) | ((uint16_t)b[16] >> 6));
	e->gas_range = b[16] & 0x0F;
	e->status |= b[16] & 0x20; /* gas_valid_r */
	e->status |= b[16] & 0x10; /* heat_stab_r */
	if (e->status & 0x80) {
		e->t_c = env_bme_temp(&e->cal, e->adc_t);
		e->p_pa = env_bme_press(&e->cal, e->adc_p, e->t_c);
		e->rh = env_bme_hum(&e->cal, e->adc_h, e->t_c);
		e->gas_ohm = env_bme_gas(e->adc_g, e->gas_range);
	}
}

/* settings: the datasheet's forced-mode quick start (DS001-04 §3.2): osrs_h 1x, osrs_t 2x, osrs_p 16x, no filter */
#define OSRS_H 1
#define OSRS_T 2
#define OSRS_P 5
/* bme69x_get_meas_dur: cycles {0,1,2,4,8,16}[osrs] * 1963 us + 477 us * 4 (TPH) + 477 us * 5 (gas) + 1000 us wake */
#define MEAS_US ((1 + 2 + 16) * 1963 + 477 * 4 + 477 * 5 + 1000)

int env_bme_init(const struct env_bus *b, struct env_bme *e)
{
	uint8_t id, k[42];
	int err;

	e->up = false;
	if ((err = env_read(b, ENV_BME_ADDR, 0xD0, &id, 1, 1))) {
		return err;
	}
	if (id != ENV_BME_CHIP_ID) {
		return -ENODEV;
	}
	if ((err = wr1(b, ENV_BME_ADDR, 0xE0, 0xB6))) { /* soft reset */
		return err;
	}
	b->sleep_us(b->ctx, 10000);
	if ((err = env_read(b, ENV_BME_ADDR, 0xD0, &id, 1, 1)) ||
	    (err = env_read(b, ENV_BME_ADDR, 0xF0, &e->variant, 1, 1)) ||
	    (err = env_read(b, ENV_BME_ADDR, 0x8A, k, 23, 1)) || (err = env_read(b, ENV_BME_ADDR, 0xE1, k + 23, 14, 1)) ||
	    (err = env_read(b, ENV_BME_ADDR, 0x00, k + 37, 5, 1))) {
		return err;
	}
	if (id != ENV_BME_CHIP_ID) {
		return -ENODEV;
	}
	env_bme_parse_calib(&e->cal, k);
	if ((err = wr1(b, ENV_BME_ADDR, 0x72, OSRS_H)) ||
	    (err = wr1(b, ENV_BME_ADDR, 0x74, (OSRS_T << 5) | (OSRS_P << 2))) || /* sleep mode */
	    (err = wr1(b, ENV_BME_ADDR, 0x75, 0x00)) ||                          /* IIR filter off */
	    (err = wr1(b, ENV_BME_ADDR, 0x5A, env_bme_res_heat(&e->cal, ENV_BME_HEATR_C, ENV_BME_AMB_C))) ||
	    (err = wr1(b, ENV_BME_ADDR, 0x64, env_bme_gas_wait(ENV_BME_HEATR_MS))) ||
	    (err = wr1(b, ENV_BME_ADDR, 0x70, 0x00)) || /* heat_off 0 */
	    (err = wr1(b, ENV_BME_ADDR, 0x71, 0x20))) { /* run_gas<5> 1, nb_conv 0: heater step 0 */
		return err;
	}
	e->up = true;
	return 0;
}

int env_bme_sample(const struct env_bus *b, struct env_bme *e)
{
	uint8_t f[17];
	int err;

	if ((err = wr1(b, ENV_BME_ADDR, 0x74, (OSRS_T << 5) | (OSRS_P << 2) | 0x01))) { /* forced */
		return err;
	}
	b->sleep_us(b->ctx, MEAS_US + ENV_BME_HEATR_MS * 1000u);
	for (int tries = 5; tries > 0; tries--) { /* read_field_data: 5 tries, BME69X_PERIOD_POLL 10 ms apart */
		if ((err = env_read(b, ENV_BME_ADDR, 0x1D, f, sizeof(f), 1))) {
			return err;
		}
		if (f[0] & 0x80) {
			env_bme_decode(e, f);
			return 0;
		}
		b->sleep_us(b->ctx, 10000);
	}
	e->status = 0;
	return -EAGAIN;
}

int env_bme_json(char *out, size_t cap, const struct env_bme *e)
{
	char t[32], p[32], h[32], g[32];
	bool gas_ok = (e->status & 0x30) == 0x30;

	num(t, sizeof(t), vm_pyround(e->t_c, 2));
	num(p, sizeof(p), vm_pyround(e->p_pa, 1));
	num(h, sizeof(h), vm_pyround(e->rh, 2));
	if (gas_ok) {
		num(g, sizeof(g), vm_pyround(e->gas_ohm, 0));
	} else {
		snprintf(g, sizeof(g), "null");
	}
	return snprintf(out, cap,
			"{\"kind\":\"bme690\",\"t_c\":%s,\"p_pa\":%s,\"rh_pct\":%s,\"gas_ohm\":%s,\"gas_valid\":%s,"
			"\"heat_stab\":%s,\"heatr_c\":%d,\"heatr_ms\":%d,\"variant\":%u}",
			t, p, h, g, (e->status & 0x20) ? "true" : "false", (e->status & 0x10) ? "true" : "false",
			ENV_BME_HEATR_C, ENV_BME_HEATR_MS, e->variant);
}

/* ── NAMED_VALUE_FLOAT ────────────────────────────────────────────────────────────────────────────────────────── */
size_t env_named_float_frame(uint8_t *out, uint32_t time_boot_ms, const char *name, float value, uint8_t seq,
			     uint8_t sysid, uint8_t compid)
{
	uint8_t pl[18] = {0};
	uint8_t len = sizeof(pl);

	memcpy(pl + 0, &time_boot_ms, 4);
	memcpy(pl + 4, &value, 4);
	for (unsigned i = 0; i < 10 && name[i]; i++) { /* char[10], not terminated when full */
		pl[8 + i] = (uint8_t)name[i];
	}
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
	out[7] = 251;
	out[8] = 0;
	out[9] = 0;
	memcpy(out + 10, pl, len);
	uint16_t crc = vm_x25(out + 1, 9u + len, 0xFFFF);
	uint8_t ex = 170; /* CRC_EXTRA of NAMED_VALUE_FLOAT */

	crc = vm_x25(&ex, 1, crc);
	out[10 + len] = (uint8_t)crc;
	out[11 + len] = (uint8_t)(crc >> 8);
	return 12u + len;
}
