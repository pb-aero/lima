// CM5 (rpi_5/bcm2712/swd) for AP_HAL_Zephyr (LIMA).
// ICM-45686 on RP1 SPI0, BB2's own GPS (f10.c) as GPS1 over the loopback serial port, dummy baro,
// MAVLink on SERIAL0, no logging and no filesystem.
#pragma once

// ── feature defaults. ALL of these must come before the includes further down: AP_Math / AP_Mission pull in
//    AP_HAL_Boards.h and the *_config.h headers, which fix any default not already defined (measured: a GPS type
//    and HAL_MOUNT_ENABLED placed after them were silently ignored).

#define HAL_GCS_ENABLED 1
#define HAL_GYROFFT_ENABLED 0
#define AP_MATH_ALLOW_DOUBLE_FUNCTIONS 1
#define AP_SIM_ENABLED 0
#define DEFAULT_SERIAL0_PROTOCOL SerialProtocol_MAVLink2
#define DEFAULT_SERIAL0_BAUD 115
// SERIAL2 is the HAL's in-memory port: LIMA's gps_feed.c writes each f10.c fix into it as GPS_INPUT
#define HAL_ZEPHYR_LOOPBACK_SERIAL 2
#define DEFAULT_SERIAL2_PROTOCOL SerialProtocol_MAVLink2
#define HAL_GPS1_TYPE_DEFAULT 14      // AP_GPS::GPS_TYPE_MAV
#define AP_GPS_SBF_ENABLED 0          // picolibc lacks asprintf (as BVF)
#define HAL_MOUNT_ENABLED 0           // as BVF
#define AP_WINCH_ENABLED 0            // as BVF
// no storage device on this target: no filesystem, no dataflash logs, no terrain cache
#define HAL_LOGGING_ENABLED 0
#define AP_FILESYSTEM_POSIX_ENABLED 0
#define AP_TERRAIN_AVAILABLE 0

// {name, bus, cs, lowspeed, highspeed, mode}: bus 0 = DT alias ardupilot-spi0, cs 0 = its cs-gpios[0].
// 1 MHz both ways, as cm5-firstlight's imu.c (neither has run on a CM5 yet). The part takes 24 MHz; raise
// highspeed only after a measured run on the board.
#define HAL_ZEPHYR_SPI_DEVICES {"icm45686", 0, 0, 1000000, 1000000, 0},
// ROTATION_NONE until the IMU's mounting on the BB2 board is checked [assumed]
#define HAL_INS_PROBE_LIST ADD_BACKEND(AP_InertialSensor_Invensensev3::probe(*this, hal.spi->get_device("icm45686"), ROTATION_NONE))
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

// backend headers AFTER cbprintf.h: they pull AP_Common, whose template MAX breaks cbprintf's
// BUILD_ASSERT(Z_IS_POW2(CBPRINTF_PACKAGE_ALIGNMENT)) if it lands first
#ifdef __cplusplus
#include <AP_Baro/AP_Baro_Dummy.h>
#endif
