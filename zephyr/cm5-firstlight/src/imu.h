/* SPDX-License-Identifier: Apache-2.0 */
#ifndef IMU_H_
#define IMU_H_

/* Run the bring-up ladder: bus info, WHO_AM_I, soft reset, config read-back, one sample. */
int imu_probe(void);
/* Print one accel/gyro/temp sample (after a successful probe). */
int imu_sample_print(void);

#endif
