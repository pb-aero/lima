// CM5 (rpi_5/bcm2712/swd) for AP_HAL_Zephyr (LIMA).
// ICM-45686 on RP1 SPI0, BB2's own GPS (f10.c) as GPS1 over the loopback serial port, BMP581 + MMC5983MA on RP1 I2C1,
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
// I2C bus 0 = DT alias ardupilot-i2c0 = RP1 I2C1 (GPIO2/3, LIMA's polled driver), 400 kHz, the AeroNode's I2C-1.
// BMP581 at 0x46 (BB3: CHIP_ID 0x50, 2026-11-17). If none answers, the dummy baro, so ArduPlane still boots (AP_Baro
// would otherwise stop it in config_error) and "PreArm: Baro: not healthy" says so; printk names it on the console.
#define HAL_BARO_PROBE_LIST probe_i2c_dev(AP_Baro_BMP581::probe, 0, 0x46); \
    if (_num_drivers == 0) { printk("AP_HAL_Zephyr: no BMP581 at I2C0 0x46: dummy baro\n"); \
                             _add_backend(AP_Baro_Dummy::probe(*this)); }
// MMC5983MA at 0x30 on the board (silent on BB3 so far: it may simply not be found). ROTATION_NONE [assumed].
#define HAL_MAG_PROBE_LIST probe_i2c_dev(DRIVER_MMC5XX3, AP_Compass_MMC5XX3::probe, 0, HAL_COMPASS_MMC5xx3_I2C_ADDR, \
                                         false, ROTATION_NONE)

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
#include <AP_Baro/AP_Baro_BMP581.h>
#include <AP_Compass/AP_Compass_MMC5xx3.h>
#endif
