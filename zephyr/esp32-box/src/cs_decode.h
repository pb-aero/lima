/*
 * cs_decode.h — the collector's decoders for the box's streams, in C.
 *
 * The box has no flight controller: its own EKF3 fills the MAVLink messages ArduPilot would send (box_streams.cpp)
 * and these turn each into the record aeronode's collector stores, as aeronode @450cc88 (read-only)
 * src/aeronode/sensors/mavlink_source.py _decode_attitude, _decode_attitude_quaternion, _decode_ekf_status,
 * _decode_wind, _decode_vfr_hud and _decode_global_position do, then _sanitize, then mav_seq: the same keys in the same
 * order, the same Python round() and % 360. A MAVLink float is a float32 that pymavlink widens to a double, as here.
 * Checked against the Python decoders themselves by tests/run.sh. Pure C.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef CS_DECODE_H_
#define CS_DECODE_H_

#include <stdint.h>

#include "cs_rec.h"

/* MAVLink common.xml / ardupilotmega.xml field sets (the fields the decoders read) */
struct mv_attitude {
	uint32_t time_boot_ms;
	float roll, pitch, yaw, rollspeed, pitchspeed, yawspeed;
};
struct mv_attitude_q {
	uint32_t time_boot_ms;
	float q1, q2, q3, q4, rollspeed, pitchspeed, yawspeed;
};
struct mv_ekf_status {
	uint16_t flags;
	float velocity_variance, pos_horiz_variance, pos_vert_variance, compass_variance, terrain_alt_variance,
		airspeed_variance;
};
struct mv_wind {
	float direction, speed, speed_z;
};
struct mv_vfr_hud {
	float airspeed, groundspeed;
	int16_t heading;
	uint16_t throttle;
	float alt, climb;
};
struct mv_global_position {
	uint32_t time_boot_ms;
	int32_t lat, lon, alt, relative_alt;
	int16_t vx, vy, vz;
	uint16_t hdg;
};

/* each fills r (cleared first) and appends mav_seq */
void cs_dec_attitude(struct cs_rec *r, const struct mv_attitude *m, int mav_seq);
void cs_dec_attitude_q(struct cs_rec *r, const struct mv_attitude_q *m, int mav_seq);
void cs_dec_ekf_status(struct cs_rec *r, const struct mv_ekf_status *m, int mav_seq);
void cs_dec_wind(struct cs_rec *r, const struct mv_wind *m, int mav_seq);
void cs_dec_vfr_hud(struct cs_rec *r, const struct mv_vfr_hud *m, int mav_seq);
void cs_dec_global_position(struct cs_rec *r, const struct mv_global_position *m, int mav_seq);

/* Python's round(x, nd) for 0 <= nd <= 8, and x % 360.0. From zephyr/cm5-firstlight/src/vault_mav.c, plus the range
 * that one returns unrounded: x * 10^nd at or past 2^52 (see cs_pyround) */
double cs_pyround(double x, int nd);
double cs_pymod360(double x);

#endif
