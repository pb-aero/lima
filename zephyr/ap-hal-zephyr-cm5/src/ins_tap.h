/*
 * ins_tap — ArduPilot's IMU instance 0 at the backend's full rate, for the AeroVault (vault_feed.c).
 * The fork calls ap_zephyr_ins_sample() (AP_HAL_Zephyr/InsTap.h) for every raw accel and gyro sample;
 * this pairs them (accel, then gyro, per FIFO sample) and keeps them in a lock-free ring, one producer
 * (the sensor's bus thread) and one consumer (the vault thread).
 *
 * Counts are the vault's IMU record units: accel 2048 LSB/g and gyro 16.4 LSB/(deg/s), the ICM-45686's
 * +-16 g / +-2000 dps int16 scales (what the BB boxes' sidecar wrote), from ArduPilot's m/s^2 and rad/s.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef INS_TAP_H_
#define INS_TAP_H_

#include <stddef.h>
#include <stdint.h>

#define INS_TAP_ACCEL_LSB_PER_G   2048.0
#define INS_TAP_GYRO_LSB_PER_DPS  16.4

struct ins_sample {
	uint32_t index;  /* every sample the backend produced; a gap = samples the ring had no room for */
	int64_t t_us;    /* the backend's sample time (AP_HAL::micros64 domain) */
	int16_t v[6];    /* ax ay az gx gy gz */
};

size_t ins_tap_take(struct ins_sample *out, size_t max);
uint32_t ins_tap_dropped(void);
uint32_t ins_tap_total(void);

#endif
