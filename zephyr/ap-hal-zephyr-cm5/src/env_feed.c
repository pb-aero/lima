/*
 * env_feed.c — the Blackbox board's slow I2C-1 sensors in the ArduPlane image, once a second (Peter 2026-12-07:
 * "Vault + GCS"): the CO channel (ADS1115 0x48), the charger's ADC (BQ25798 0x6B) and the BME690 (0x77), read by
 * cm5-firstlight src/env_sensors.c (tests/env: parity with co_logger.py / bq25798_logger.py and Bosch's BME690 API).
 *
 *   vault  one EVENT per reading, {"kind":"co"|"bq25798"|"bme690",...} (vault_feed_event); vault2 row schemas are
 *          unchanged. Plus {"kind":"env_status",...} when a sensor starts or stops answering, and the charger set-up.
 *   GCS    NAMED_VALUE_FLOAT through the HAL's loopback serial port, which ArduPlane routes on to its GCS links, from
 *          component 158 (MAV_COMP_ID_PERIPHERAL): CO_PPM; BAT_V BAT_A VBUS_V TDIE_C CHG_STAT; ENV_T ENV_RH
 *          ENV_HPA ENV_GAS_K (kOhm, only when the gas reading is valid and the hot plate was stable).
 *
 * The bus is ArduPilot's I2C bus 0 (DT alias ardupilot-i2c0 = RP1 I2C1, i2c_rp1_poll.c), shared with its BMP581 and
 * MMC5983MA: the driver serialises whole transactions. The RP1 FIFO depth is not known here: reads start at 32
 * bytes and halve on -EMSGSIZE (the driver refuses those before touching the bus).
 *
 * BQ25798 setup() as BB2's logger: ADC on, discharge sensing on, I2C watchdog OFF. Not ported: charge-current and
 * input-current limits, Quick Charge handling, SoC estimate, low-battery poweroff.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "env_sensors.h"

size_t ap_zephyr_loopback_inject(const uint8_t *buf, size_t len); /* AP_HAL_Zephyr LoopbackUART.h */
bool vault_feed_event(const char *json, size_t len);              /* vault_feed.c */

#define ENV_SYSID   1
#define ENV_COMPID  158 /* MAV_COMP_ID_PERIPHERAL */
#define ENV_START_S 5   /* after ArduPilot's own probes of the bus */
#define BME_RETRY_S 10

static const struct device *const i2c = DEVICE_DT_GET(DT_ALIAS(ardupilot_i2c0));
static uint8_t seq;

static int xfer(void *ctx, uint8_t addr, const uint8_t *w, size_t wn, uint8_t *r, size_t rn)
{
	(void)ctx;
	return rn ? i2c_write_read(i2c, addr, w, wn, r, rn) : i2c_write(i2c, w, wn, addr);
}

static void zz(void *ctx, uint32_t us)
{
	(void)ctx;
	k_usleep((int32_t)us);
}

static struct env_bus bus = {.xfer = xfer, .sleep_us = zz, .max_read = 32};

static void gcs(const char *name, float v)
{
	uint8_t fr[32];

	ap_zephyr_loopback_inject(fr, env_named_float_frame(fr, k_uptime_get_32(), name, v, seq++, ENV_SYSID,
							    ENV_COMPID));
}

static void ev(const char *json, int n)
{
	if (n > 0) {
		vault_feed_event(json, (size_t)n);
	}
}

/* a sensor's state change, once: {"kind":"env_status","sensor":..,"ok":..,"err":..} */
struct who {
	const char *name;
	int err;    /* the last result */
	bool known; /* a result was reported */
};

static void status(struct who *s, int err, char *buf, size_t cap)
{
	if (err == -EMSGSIZE && bus.max_read > 2) {
		bus.max_read /= 2; /* the FIFO is smaller than that: try again next second */
		return;
	}
	if (s->known && (err == 0) == (s->err == 0)) {
		s->err = err;
		return;
	}
	s->known = true;
	s->err = err;
	ev(buf, snprintf(buf, cap, "{\"kind\":\"env_status\",\"sensor\":\"%s\",\"ok\":%s,\"err\":%d,\"max_read\":%u}",
			 s->name, err ? "false" : "true", err, (unsigned)bus.max_read));
	printk("env_feed: %s %s (%d)\n", s->name, err ? "NOT answering" : "answering", err);
}

static void env_thread(void *a, void *b, void *c)
{
	(void)a;
	(void)b;
	(void)c;
	static char js[512];
	static struct env_bme bme;
	struct who s_co = {"ads1115_co"}, s_bq = {"bq25798"}, s_bme = {"bme690"};
	bool bq_set = false;
	int64_t bme_next = 0;

	k_sleep(K_SECONDS(ENV_START_S));
	if (!device_is_ready(i2c)) {
		printk("env_feed: I2C bus not ready: OFF\n");
		return;
	}
	int64_t next = k_uptime_get();

	for (;;) {
		next += 1000;
		int err;

		/* CO */
		struct env_co co;

		err = env_co_sample(&bus, &co);
		status(&s_co, err, js, sizeof(js));
		if (!err) {
			ev(js, env_co_json(js, sizeof(js), &co));
			gcs("CO_PPM", (float)co.co_ppm);
		}

		/* the charger */
		if (!bq_set) {
			uint8_t wrote[3];

			err = env_bq_setup(&bus, wrote);
			if (!err) {
				bq_set = true;
				ev(js, snprintf(js, sizeof(js),
						"{\"kind\":\"bq25798_setup\",\"adc_on\":%s,\"ibat_dis_on\":%s,\"watchdog_off\":%s}",
						wrote[0] ? "true" : "false", wrote[1] ? "true" : "false",
						wrote[2] ? "true" : "false"));
			}
		} else {
			struct env_bq q;

			err = env_bq_sample(&bus, &q);
			if (!err) {
				ev(js, env_bq_json(js, sizeof(js), &q));
				gcs("BAT_V", q.vbat_mv / 1000.0f);
				gcs("BAT_A", q.ibat_ma / 1000.0f);
				gcs("VBUS_V", q.vbus_mv / 1000.0f);
				gcs("TDIE_C", (float)q.tdie_c);
				gcs("CHG_STAT", (float)q.chg_code);
			}
		}
		status(&s_bq, err, js, sizeof(js));

		/* BME690 */
		if (!bme.up && k_uptime_get() >= bme_next) {
			err = env_bme_init(&bus, &bme);
			bme_next = k_uptime_get() + BME_RETRY_S * 1000;
			status(&s_bme, err, js, sizeof(js));
		}
		if (bme.up) {
			err = env_bme_sample(&bus, &bme);
			if (!err) {
				ev(js, env_bme_json(js, sizeof(js), &bme));
				gcs("ENV_T", bme.t_c);
				gcs("ENV_RH", bme.rh);
				gcs("ENV_HPA", bme.p_pa / 100.0f);
				if ((bme.status & 0x30) == 0x30) {
					gcs("ENV_GAS_K", bme.gas_ohm / 1000.0f);
				}
			} else if (err != -EAGAIN) {
				bme.up = false; /* set it up again: it may have been power-cycled */
			}
			status(&s_bme, err == -EAGAIN ? 0 : err, js, sizeof(js));
		}

		int64_t now = k_uptime_get();

		if (next > now) {
			k_msleep((int32_t)(next - now));
		} else {
			next = now; /* fell behind (a stuck bus): no catch-up burst */
		}
	}
}

K_THREAD_DEFINE(env_feed_tid, 8192, env_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(11), 0, 0);
