// QEMU virt Cortex-A53 boot test for AP_HAL_Zephyr (LIMA): same as cm5_zephyr + a MAVLink GPS.
// Mock IMU + dummy baro, MAVLink on SERIAL0, no logging and no filesystem.
#pragma once

// ── feature defaults. ALL of these must come before the includes further down: AP_Math / AP_Mission pull in
//    AP_HAL_Boards.h and the *_config.h headers, which fix any default not already defined (measured: a GPS type
//    and HAL_MOUNT_ENABLED placed after them were silently ignored).
// QEMU test only: GPS1 fed over MAVLink (GPS_INPUT) by the test script, so Plane's EKF3 gets its 3D fix
#define HAL_GPS1_TYPE_DEFAULT 14      // AP_GPS::GPS_TYPE_MAV
#define HAL_GCS_ENABLED 1
#define HAL_GYROFFT_ENABLED 0
#define AP_MATH_ALLOW_DOUBLE_FUNCTIONS 1
#define AP_SIM_ENABLED 0
#define DEFAULT_SERIAL0_PROTOCOL SerialProtocol_MAVLink2
#define DEFAULT_SERIAL0_BAUD 115
#define AP_GPS_SBF_ENABLED 0          // picolibc lacks asprintf (as BVF)
#define HAL_MOUNT_ENABLED 0           // as BVF
#define AP_WINCH_ENABLED 0            // as BVF
// no storage device on this target: no filesystem, no dataflash logs
#define HAL_LOGGING_ENABLED 0
#define AP_FILESYSTEM_POSIX_ENABLED 0
// AP_TERRAIN_AVAILABLE left at its default here: its errno path is the TLS fix's test

#define HAL_ZEPHYR_SPI_DEVICES
#define HAL_INS_PROBE_LIST ADD_BACKEND(AP_InertialSensor_Zephyr_Mock::probe(*this))
#define HAL_BARO_PROBE_LIST _add_backend(AP_Baro_Dummy::probe(*this))  // AP_Baro has no ADD_BACKEND
#define HAL_MAG_PROBE_LIST

// as the BVF hwdef.h: ARRAY_SIZE / MAX ordering between Zephyr and AP_Common
#undef ARRAY_SIZE
#define ARRAY_SIZE(_arr) (sizeof(_arr) / sizeof(_arr[0]))
#include <zephyr/sys/cbprintf.h>
#ifdef __cplusplus
#include <AP_InternalError/AP_InternalError.h>
#include <AP_Math/AP_Math.h>
#include <AP_Mission/AP_Mission.h>
#endif
#undef ARRAY_SIZE
#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))

// mock backends AFTER cbprintf.h: MockINS.h pulls AP_Common, whose template MAX breaks cbprintf's
// BUILD_ASSERT(Z_IS_POW2(CBPRINTF_PACKAGE_ALIGNMENT)) if it lands first
#ifdef __cplusplus
#include <AP_HAL_Zephyr/MockINS.h>
#include <AP_Baro/AP_Baro_Dummy.h>
#endif
