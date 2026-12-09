/*
 * box_ekf.h — the box's estimator: ArduPilot's EKF3 (through AP_DAL, as zephyr/ekf3-sizecheck runs it) fed a
 * synthetic IMU, and the MAVLink messages ArduPilot would send from it, filled the way ArduPilot fills them.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef BOX_EKF_H_
#define BOX_EKF_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cs_decode.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BOX_IMU_HZ 400

struct box_msgs {
	struct mv_attitude att;
	struct mv_attitude_q att_q;
	bool ekf_ok;                    /* AP_AHRS sends EKF_STATUS_REPORT only when status and variances are valid */
	struct mv_ekf_status ekf;
	struct mv_wind wind;
	struct mv_vfr_hud hud;
	struct mv_global_position gp;
	bool airspeed_ok;               /* the airspeed estimate exists (EKF3 wind states active): else hud.airspeed 0 */
};

/* the DAL's start frames; heap_free is what EKF3 is told it may allocate */
void box_ekf_begin(size_t heap_free);
/* one 400 Hz IMU frame of the synthetic motion at frame i (time 1 s + i / 400); returns true once EKF3 runs */
bool box_ekf_step(uint32_t i);
/* the messages ArduPilot would send now; boot_ms is the box's uptime */
void box_ekf_msgs(struct box_msgs *m, uint32_t boot_ms);
/* this frame's IMU sample for the vault: ax ay az gx gy gz at 2048 LSB/g and 16.4 LSB/dps */
void box_ekf_imu(int16_t v[6]);
/* the synthetic truth at frame i, degrees (what the attitude should settle to) */
void box_ekf_truth(uint32_t i, float *roll_deg, float *pitch_deg);

#ifdef __cplusplus
}
#endif
#endif
