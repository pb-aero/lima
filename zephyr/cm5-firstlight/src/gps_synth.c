/*
 * gps_synth.c — a generated u-blox F10 (see gps_synth.h). Pure C, no Zephyr: the host test builds it too.
 *
 * Only what f10.c and ArduPilot need is filled in: NAV-PVT's time, validity, fix, position, accuracies, velocity and
 * pDOP, and NAV-SAT's per-satellite C/N0 and svUsed flag. Everything else is zero. The receiver's configuration
 * writes (VALSET, MGA, resets) are ignored by gps.c's port in GPS_SYNTH builds.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "gps_synth.h"

#include <string.h>

static void w16(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; }
static void w32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

size_t gps_synth_ubx(uint8_t *out, uint8_t cls, uint8_t id, const uint8_t *payload, uint16_t n)
{
	uint8_t a = 0, b = 0;

	out[0] = 0xB5;
	out[1] = 0x62;
	out[2] = cls;
	out[3] = id;
	w16(out + 4, n);
	memcpy(out + 6, payload, n);
	for (size_t i = 2; i < 6u + n; i++) {
		a += out[i];
		b += a;
	}
	out[6 + n] = a;
	out[7 + n] = b;
	return 8u + n;
}

/* civil date of days since 1970-01-01 (H. Hinnant's civil_from_days) */
static void civil(int64_t z, int *y, int *m, int *d)
{
	z += 719468;
	const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	const unsigned doe = (unsigned)(z - era * 146097);
	const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const unsigned mp = (5 * doy + 2) / 153;

	*d = (int)(doy - (153 * mp + 2) / 5 + 1);
	*m = (int)(mp < 10 ? mp + 3 : mp - 9);
	*y = (int)(yoe + era * 400 + (*m <= 2));
}

void gps_synth_pvt(uint8_t p[92], uint64_t t_us)
{
	const int64_t ms = (int64_t)(t_us / 1000);
	const int64_t unix_s = GPS_SYNTH_UTC0 + ms / 1000;
	/* GPS time = UTC + 18 s since 2017 (no leap second since); GPS epoch 1980-01-06 = Unix 315964800 */
	const int64_t gps_ms = (unix_s - 315964800 + 18) * 1000 + ms % 1000;
	int y, mo, d;

	memset(p, 0, 92);
	civil(unix_s / 86400, &y, &mo, &d);
	w32(p + 0, (uint32_t)(gps_ms % (604800LL * 1000)));
	w16(p + 4, (uint32_t)y);
	p[6] = mo;
	p[7] = d;
	p[8] = (unix_s % 86400) / 3600;
	p[9] = (unix_s % 3600) / 60;
	p[10] = unix_s % 60;
	p[11] = 0x07;                              /* validDate, validTime, fullyResolved */
	w32(p + 12, 30);                           /* tAcc 30 ns */
	w32(p + 16, (uint32_t)((ms % 1000) * 1000000));   /* nano */
	p[20] = 3;                                 /* 3D */
	p[21] = 0x01;                              /* gnssFixOK */
	p[23] = 12;                                /* numSV */
	w32(p + 24, (uint32_t)GPS_SYNTH_LON_E7);
	w32(p + 28, (uint32_t)GPS_SYNTH_LAT_E7);
	w32(p + 32, GPS_SYNTH_HMSL_MM + 20000);    /* height above ellipsoid: geoid +20 m */
	w32(p + 36, GPS_SYNTH_HMSL_MM);
	w32(p + 40, 800);                          /* hAcc 0.8 m */
	w32(p + 44, 1200);                         /* vAcc 1.2 m */
	w32(p + 68, 150);                          /* sAcc 0.15 m/s */
	w16(p + 76, 120);                          /* pDOP 1.20 */
}

size_t gps_synth_sat(uint8_t *p, size_t cap, uint64_t t_us)
{
	const unsigned ns = 12;
	const size_t n = 8 + 12 * ns;

	if (cap < n) {
		return 0;
	}
	uint8_t pvt[92];

	gps_synth_pvt(pvt, t_us);
	memset(p, 0, n);
	memcpy(p, pvt, 4);                         /* the same iTOW */
	p[4] = 1;                                  /* version */
	p[5] = ns;
	for (unsigned k = 0; k < ns; k++) {
		uint8_t *s = p + 8 + 12 * k;

		s[0] = 0;                              /* GPS */
		s[1] = 1 + k;                          /* svId */
		s[2] = 40;                             /* C/N0 dBHz */
		s[3] = 45;                             /* elevation */
		w32(s + 8, 0x08 | 0x07);               /* svUsed, quality 7 */
	}
	return n;
}

/* ---- the byte stream ---- */

static uint8_t pend[512];
static size_t pend_n, pend_at;
static uint64_t next_pvt_us, next_sat_us;

size_t gps_synth_bytes(uint8_t *buf, size_t cap, uint64_t now_us)
{
	if (pend_at == pend_n) {
		pend_n = pend_at = 0;
		if (now_us >= next_pvt_us) {
			uint8_t p[92];
			const uint64_t t = now_us - now_us % 200000;   /* on the 5 Hz epoch */

			gps_synth_pvt(p, t);
			pend_n += gps_synth_ubx(pend + pend_n, 0x01, 0x07, p, sizeof(p));
			if (now_us >= next_sat_us) {
				uint8_t s[8 + 12 * 12];
				size_t sn = gps_synth_sat(s, sizeof(s), t);

				pend_n += gps_synth_ubx(pend + pend_n, 0x01, 0x35, s, (uint16_t)sn);
				next_sat_us = now_us - now_us % 1000000 + 1000000;
			}
			next_pvt_us = t + 200000;
		}
	}
	size_t k = pend_n - pend_at;

	if (k > cap) {
		k = cap;
	}
	memcpy(buf, pend + pend_at, k);
	pend_at += k;
	return k;
}
