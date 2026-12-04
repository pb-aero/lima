// CM5 build check: mock IMU + dummy baro (no sensor drivers on this target yet),
// MAVLink on SERIAL0 = RP1 UART0, no filesystem (no SD/eMMC driver in Zephyr's rpi_5).
#pragma once

#define HAL_ZEPHYR_SPI_DEVICES

#define HAL_INS_PROBE_LIST ADD_BACKEND(AP_InertialSensor_Zephyr_Mock::probe(*this))
#define HAL_BARO_PROBE_LIST _add_backend(AP_Baro_Dummy::probe(*this))  // AP_Baro has no ADD_BACKEND
#define HAL_MAG_PROBE_LIST

#ifndef HAL_GCS_ENABLED
#define HAL_GCS_ENABLED 1
#endif
#ifndef HAL_GYROFFT_ENABLED
#define HAL_GYROFFT_ENABLED 0
#endif
#ifndef AP_MATH_ALLOW_DOUBLE_FUNCTIONS
#define AP_MATH_ALLOW_DOUBLE_FUNCTIONS 1
#endif
#ifndef AP_SIM_ENABLED
#define AP_SIM_ENABLED 0
#endif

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

#ifndef DEFAULT_SERIAL0_PROTOCOL
#define DEFAULT_SERIAL0_PROTOCOL SerialProtocol_MAVLink2
#endif
#ifndef DEFAULT_SERIAL0_BAUD
#define DEFAULT_SERIAL0_BAUD 115
#endif

// as BVF: picolibc lacks asprintf; upstream Mount_Siyi / Winch_Daiwa miss includes
#ifndef AP_GPS_SBF_ENABLED
#define AP_GPS_SBF_ENABLED 0
#endif
#ifndef HAL_MOUNT_ENABLED
#define HAL_MOUNT_ENABLED 0
#endif
#ifndef AP_WINCH_ENABLED
#define AP_WINCH_ENABLED 0
#endif

// no storage device on this target: no filesystem, no dataflash logs
#ifndef HAL_LOGGING_ENABLED
#define HAL_LOGGING_ENABLED 0
#endif
#ifndef AP_FILESYSTEM_POSIX_ENABLED
#define AP_FILESYSTEM_POSIX_ENABLED 0
#endif
