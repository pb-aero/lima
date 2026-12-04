/* SPDX-License-Identifier: Apache-2.0 */
#ifndef IMU_H_
#define IMU_H_

#include <stdint.h>

/* Run the bring-up ladder: bus info, WHO_AM_I, soft reset, config read-back, one sample. */
int imu_probe(void);
/* Print one accel/gyro/temp sample (after a successful probe). */
int imu_sample_print(void);
/* Raw ax ay az gx gy gz (int16, ±16 g / ±2000 dps); -ENODEV if the probe didn't pass. */
int imu_read_raw(int16_t v[6]);

#endif
