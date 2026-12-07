/*
 * env_sensors.h — the Blackbox board's slow I2C-1 sensors, read once a second, as plain C over any I2C bus:
 *
 *   ADS1115 0x48  the CO channel   a port of linux/aeronode-cm5-image/scripts/co_logger.py (read_ain0, read_auto and
 *                                   the data dict), parity-tested against that Python (tests/env)
 *   BQ25798 0x6B  the charger ADC  a port of bq25798_logger.py's setup() and sample(); NOT its charge limits, Quick
 *                                   Charge handling, SoC estimate or low-battery poweroff
 *   BME690  0x77  T / P / RH / gas  forced mode, from Bosch's BME690_SensorAPI v1.1.0 (BSD-3-Clause): get_calib_data,
 *                                   read_field_data and the floating-point calc_* functions, transcribed. There is no
 *                                   BB2 Python for it; tests/env checks it against a Python transcription of the
 *                                   same API AND against the datasheet's (BST-BME690-DS001-04) integer formulas.
 *
 * Each reading becomes a vault EVENT (JSON, {"kind":"co"|"bq25798"|"bme690",...}) and a few MAVLink
 * NAMED_VALUE_FLOAT frames for the GCS (Peter 2026-12-07: "Vault + GCS").
 *
 * The bus: one write-then-read transaction per call (repeated start, as smbus2's read_i2c_block_data), reads cut to
 * max_read bytes because the RP1 DesignWare controller cannot do more than its FIFO in one go (i2c_rp1_core.c).
 */
#ifndef ENV_SENSORS_H_
#define ENV_SENSORS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct env_bus {
	void *ctx;
	/* write wn bytes, then (rn > 0) read rn bytes after a repeated start. 0 or a negative errno. */
	int (*xfer)(void *ctx, uint8_t addr, const uint8_t *w, size_t wn, uint8_t *r, size_t rn);
	void (*sleep_us)(void *ctx, uint32_t us);
	size_t max_read; /* bytes per read transaction, >= 2 */
};

/* reg..reg+n-1 in transactions of at most max_read bytes (rounded down to a multiple of align, 1 or 2) */
int env_read(const struct env_bus *b, uint8_t addr, uint8_t reg, uint8_t *buf, size_t n, size_t align);
int env_write(const struct env_bus *b, uint8_t addr, uint8_t reg, const uint8_t *val, size_t n);

/* ── ADS1115, CO ─────────────────────────────────────────────────────────────────────────────────────────────── */
#define ENV_ADS_ADDR 0x48
#define ENV_CO_AVG 4         /* --avg */
#define ENV_CO_ZERO_MV 5.0   /* --zero-mv */
#define ENV_CO_MV_PER_PPM 2.0 /* --mv-per-ppm */
#define ENV_CO_RAIL_MV 1.0   /* --rail-mv */

struct env_co {
	double v, fsr; /* read_auto's (volts, full-scale V) */
	double co_ppm, co_mv; /* rounded as co_logger.py's data dict: 1 and 2 decimals */
	bool railed, valid;
};

int env_ads_read_ain0(const struct env_bus *b, int pga, double fsr, double *v, int *raw);
int env_co_read_auto(const struct env_bus *b, int n, double *v, double *fsr);
int env_co_sample(const struct env_bus *b, struct env_co *c);
int env_co_json(char *out, size_t cap, const struct env_co *c);

/* ── BQ25798, the charger's ADC ──────────────────────────────────────────────────────────────────────────────── */
#define ENV_BQ_ADDR 0x6B

struct env_bq {
	int ibus_ma, ibat_ma, vbus_mv, vac1_mv, vac2_mv, vbat_mv, vsys_mv;
	double ts_pct, tdie_c;
	uint8_t chg_code, vbus_code;
	const char *chg_stat, *vbus_stat; /* vbus_stat NULL: an unlisted code ("code N") */
	int pg;
	char faults[5];
	bool adc_en;
};

/* setup(): ADC on (REG2E 0x90), discharge-current sensing on (REG14 bit 5), I2C watchdog off (REG10 bits 2:0). */
int env_bq_setup(const struct env_bus *b, uint8_t wrote[3]);
int env_bq_sample(const struct env_bus *b, struct env_bq *q);
int env_bq_json(char *out, size_t cap, const struct env_bq *q);

/* ── BME690 ──────────────────────────────────────────────────────────────────────────────────────────────────── */
#define ENV_BME_ADDR 0x77
#define ENV_BME_CHIP_ID 0x61
#define ENV_BME_HEATR_C 300  /* forced-mode hot plate target, deg C (the datasheet's quick-start example) */
#define ENV_BME_HEATR_MS 100 /* its heating time: gas_wait_0 0x59, the datasheet's example */
#define ENV_BME_AMB_C 25     /* ambient used for res_heat, as the Bosch API's default amb_temp */

struct env_bme_calib {
	int16_t par_h1;
	int8_t par_h2;
	uint8_t par_h3;
	int8_t par_h4;
	int16_t par_h5;
	uint8_t par_h6;
	int8_t par_g1;
	int16_t par_g2;
	int8_t par_g3;
	uint16_t par_t1, par_t2;
	int8_t par_t3;
	int16_t par_p5, par_p6;
	int8_t par_p7, par_p8;
	uint16_t par_p1, par_p2;
	int8_t par_p3, par_p4;
	int16_t par_p9;
	int8_t par_p10, par_p11;
	uint8_t res_heat_range;
	int8_t res_heat_val;
	int8_t range_sw_err;
};

struct env_bme {
	struct env_bme_calib cal;
	uint8_t variant;
	bool up;
	/* the last reading */
	uint8_t status; /* new_data 0x80 | gas_valid 0x20 | heat_stab 0x10 */
	uint32_t adc_t, adc_p;
	uint16_t adc_h, adc_g;
	uint8_t gas_range;
	float t_c, p_pa, rh, gas_ohm;
};

void env_bme_parse_calib(struct env_bme_calib *c, const uint8_t coeff[42]);
float env_bme_temp(const struct env_bme_calib *c, uint32_t adc);
float env_bme_press(const struct env_bme_calib *c, uint32_t adc, float t);
float env_bme_hum(const struct env_bme_calib *c, uint16_t adc, float t);
float env_bme_gas(uint16_t adc, uint8_t range);
uint8_t env_bme_res_heat(const struct env_bme_calib *c, uint16_t temp, int amb);
uint8_t env_bme_gas_wait(uint16_t ms);
void env_bme_decode(struct env_bme *e, const uint8_t field[17]);

int env_bme_init(const struct env_bus *b, struct env_bme *e);  /* chip id, soft reset, calibration, settings */
int env_bme_sample(const struct env_bus *b, struct env_bme *e); /* one forced measurement; -EAGAIN: no new data */
int env_bme_json(char *out, size_t cap, const struct env_bme *e);

/* ── to the GCS ──────────────────────────────────────────────────────────────────────────────────────────────── */
/* MAVLink 2 NAMED_VALUE_FLOAT (251). name: at most 10 characters. Returns the frame length (<= 30). */
size_t env_named_float_frame(uint8_t *out, uint32_t time_boot_ms, const char *name, float value, uint8_t seq,
			     uint8_t sysid, uint8_t compid);

#endif /* ENV_SENSORS_H_ */
