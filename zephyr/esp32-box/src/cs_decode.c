/*
 * cs_decode.c — see cs_decode.h. Each decoder quotes the Python it follows.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "cs_decode.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI_PY 3.141592653589793                /* Py_MATH_PI */
static const double rad_to_deg = 180.0 / PI_PY; /* math.degrees(x) is x * (180.0 / pi) (Modules/mathmodule.c) */
#define MS_TO_KT 1.94384                        /* _MS_TO_KT */

double cs_pyround(double x, int nd)
{
	static const double p10[] = {1, 10, 100, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8};

	if (!isfinite(x) || nd < 0 || nd > 8) {
		return x;
	}
	double s = p10[nd];
	double p = x * s;

	if (fabs(x) >= 4503599627370496.0) {
		return x;       /* 2^52 and up: x is an integer, which round() returns as it is */
	}
	if (fabs(p) >= 4503599627370496.0) {
		/* x * 10^nd past 2^52 (|x| > 4.5e7 for nd 8, 4.5e13 for nd 2): the product is not exact enough to decide
		 * the digit, so do what CPython does (dtoa mode 3, then strtod): print x's exact binary value rounded to nd
		 * places, half to even, and read it back. That needs a correctly rounding printf: the host's is; the
		 * firmware's is checked by the on-target self-test (box_selftest.c). No real reading gets here. */
		char b[400];

		snprintf(b, sizeof(b), "%.*f", nd, x);
		return strtod(b, NULL);
	}
	double e = fma(x, s, -p);       /* the exact error of x * s: decides a product that rounded onto .5 */
	double fl = floor(p);
	double fr = p - fl;
	double k;

	if (fr > 0.5) {
		k = fl + 1;
	} else if (fr < 0.5) {
		k = fl;
	} else if (e > 0) {
		k = fl + 1;
	} else if (e < 0) {
		k = fl;
	} else {
		k = fmod(fl, 2.0) == 0.0 ? fl : fl + 1;   /* an exact half: to even */
	}
	return k == 0 ? copysign(0.0, x) : k / s;    /* round(-0.004, 2) is -0.0 */
}

double cs_pymod360(double x)
{
	double m = fmod(x, 360.0);

	if (m != 0.0) {
		if (m < 0) {
			m += 360.0;
		}
	} else {
		m = 0.0;        /* copysign(0, 360) */
	}
	return m;
}

#define F(x) ((double)(x))      /* the float32 pymavlink hands the decoder, as a double */

static void begin(struct cs_rec *r)
{
	r->n = 0;
}

static void seq(struct cs_rec *r, int mav_seq)
{
	cs_put_int(r, "mav_seq", mav_seq);   /* data["mav_seq"] = msg.get_seq() */
}

void cs_dec_attitude(struct cs_rec *r, const struct mv_attitude *m, int mav_seq)
{
	begin(r);
	cs_put_float(r, "roll", cs_pyround(F(m->roll) * rad_to_deg, 2));
	cs_put_float(r, "pitch", cs_pyround(F(m->pitch) * rad_to_deg, 2));
	cs_put_float(r, "yaw", cs_pyround(cs_pymod360(F(m->yaw) * rad_to_deg), 2));
	cs_put_float(r, "rollspeed", cs_pyround(F(m->rollspeed) * rad_to_deg, 2));
	cs_put_float(r, "pitchspeed", cs_pyround(F(m->pitchspeed) * rad_to_deg, 2));
	cs_put_float(r, "yawspeed", cs_pyround(F(m->yawspeed) * rad_to_deg, 2));
	cs_put_int(r, "fc_boot_ms", m->time_boot_ms);
	seq(r, mav_seq);
}

void cs_dec_attitude_q(struct cs_rec *r, const struct mv_attitude_q *m, int mav_seq)
{
	begin(r);
	cs_put_float(r, "q1", cs_pyround(F(m->q1), 6));
	cs_put_float(r, "q2", cs_pyround(F(m->q2), 6));
	cs_put_float(r, "q3", cs_pyround(F(m->q3), 6));
	cs_put_float(r, "q4", cs_pyround(F(m->q4), 6));
	cs_put_float(r, "rollspeed", cs_pyround(F(m->rollspeed), 4));
	cs_put_float(r, "pitchspeed", cs_pyround(F(m->pitchspeed), 4));
	cs_put_float(r, "yawspeed", cs_pyround(F(m->yawspeed), 4));
	cs_put_int(r, "fc_boot_ms", m->time_boot_ms);
	seq(r, mav_seq);
}

void cs_dec_ekf_status(struct cs_rec *r, const struct mv_ekf_status *m, int mav_seq)
{
	begin(r);
	cs_put_int(r, "flags", m->flags);
	cs_put_float(r, "velocity_variance", cs_pyround(F(m->velocity_variance), 4));
	cs_put_float(r, "pos_horiz_variance", cs_pyround(F(m->pos_horiz_variance), 4));
	cs_put_float(r, "pos_vert_variance", cs_pyround(F(m->pos_vert_variance), 4));
	cs_put_float(r, "compass_variance", cs_pyround(F(m->compass_variance), 4));
	cs_put_float(r, "terrain_alt_variance", cs_pyround(F(m->terrain_alt_variance), 4));
	cs_put_float(r, "airspeed_variance", cs_pyround(F(m->airspeed_variance), 4));
	seq(r, mav_seq);
}

void cs_dec_wind(struct cs_rec *r, const struct mv_wind *m, int mav_seq)
{
	begin(r);
	cs_put_float(r, "direction_deg", cs_pyround(F(m->direction), 1));
	cs_put_float(r, "speed_kt", cs_pyround(F(m->speed) * MS_TO_KT, 2));
	cs_put_float(r, "speed_z_ms", cs_pyround(F(m->speed_z), 2));
	seq(r, mav_seq);
}

void cs_dec_vfr_hud(struct cs_rec *r, const struct mv_vfr_hud *m, int mav_seq)
{
	begin(r);
	cs_put_float(r, "airspeed_kt", cs_pyround(F(m->airspeed) * MS_TO_KT, 2));
	cs_put_float(r, "groundspeed_kt", cs_pyround(F(m->groundspeed) * MS_TO_KT, 2));
	cs_put_int(r, "heading", m->heading);
	cs_put_int(r, "throttle", m->throttle);
	cs_put_float(r, "alt_msl_m", cs_pyround(F(m->alt), 2));
	double climb = cs_pyround(F(m->climb), 2);

	/* _FIELD_CLAMPS ("vfr_hud", "climb_ms"): (-60.0, 60.0) -> None outside (a NaN compares false: kept) */
	if (climb < -60.0 || climb > 60.0) {
		cs_put_null(r, "climb_ms");
	} else {
		cs_put_float(r, "climb_ms", climb);
	}
	seq(r, mav_seq);
}

void cs_dec_global_position(struct cs_rec *r, const struct mv_global_position *m, int mav_seq)
{
	begin(r);
	cs_put_float(r, "lat", cs_pyround((double)m->lat / 1e7, 7));
	cs_put_float(r, "lon", cs_pyround((double)m->lon / 1e7, 7));
	cs_put_float(r, "alt_msl_m", cs_pyround((double)m->alt / 1000.0, 2));
	cs_put_float(r, "rel_alt_m", cs_pyround((double)m->relative_alt / 1000.0, 2));
	cs_put_float(r, "vel_n_ms", cs_pyround((double)m->vx / 100.0, 2));
	cs_put_float(r, "vel_e_ms", cs_pyround((double)m->vy / 100.0, 2));
	cs_put_float(r, "vel_d_ms", cs_pyround((double)m->vz / 100.0, 2));
	if (m->hdg != 65535) {
		cs_put_float(r, "track_deg", cs_pyround((double)m->hdg / 100.0, 1));
	} else {
		cs_put_null(r, "track_deg");
	}
	cs_put_int(r, "fc_boot_ms", m->time_boot_ms);
	seq(r, mav_seq);
}
