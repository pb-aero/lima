# SPDX-License-Identifier: Apache-2.0
# EKF3 build check: ArduPilot's NavEKF3 + AP_DAL, with no vehicle code and no HAL port, as a Zephyr app.
# This is the library set of ArduPilot's own libraries/AP_DAL/examples/AP_DAL_Standalone (minus EKF2), compiled from
# an ArduPilot checkout named by $ARDUPILOT. Nothing from ArduPilot is copied into this repo.
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(ekf3_sizecheck)

if(NOT DEFINED ENV{ARDUPILOT})
  message(FATAL_ERROR "set ARDUPILOT=<path to an ArduPilot checkout>")
endif()
set(AP $ENV{ARDUPILOT})

# AP_DAL_Standalone's wscript list, without AP_NavEKF2
set(AP_LIBS AP_NavEKF AP_NavEKF3 AP_Common AP_Math AP_DAL AP_InternalError AP_Declination AP_RTC)
# -DAHRS=ON: the ESP32-S3 box's ArduPilot side instead (src/ahrs_main.cpp): AP_AHRS (EKF3 + DCM, wind-synthetic
# airspeed) over the sensor front-ends, on ArduPilot's Empty HAL
option(AHRS "build AP_AHRS + sensor front-ends (src/ahrs_main.cpp) instead of the EKF3-only check" OFF)
if(AHRS)
  list(APPEND AP_LIBS AP_AHRS AP_InertialSensor AP_Baro AP_Compass AP_GPS AP_Param AP_HAL AP_HAL/utility
    AP_BoardConfig AP_CustomRotations Filter AP_SerialManager StorageManager AP_AccelCal)
endif()
foreach(l ${AP_LIBS})
  file(GLOB s ${AP}/libraries/${l}/*.cpp)
  list(APPEND AP_SRCS ${s})
endforeach()

# Empty::Semaphore's give/take (see src/shim/AP_HAL/board/empty.h)
list(APPEND AP_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/src/shim/empty_semaphore.cpp)
if(AHRS)
  # our shim declares Empty::Semaphore (src/shim/AP_HAL/board/empty.h); AP_HAL_Empty's own would redefine it
  # simulator backends: AP_SIM_ENABLED is 0 on every hardware board
  list(FILTER AP_SRCS EXCLUDE REGEX "_SITL\\.cpp$")
endif()

# GCS_MAVLink.h includes the generated MAVLink headers even with HAL_GCS_ENABLED=0; waf writes them under
# build/<board>/libraries/GCS_MAVLink. Any board's copy will do (they are C headers); the baseline SITL build's is used.
set(AP_MAVLINK_GEN ${AP}/build/sitl/libraries/GCS_MAVLink)
if(NOT EXISTS ${AP_MAVLINK_GEN}/include/mavlink/v2.0/all/version.h)
  message(FATAL_ERROR "no generated MAVLink headers at ${AP_MAVLINK_GEN}: run the baseline waf build first (README)")
endif()

if(AHRS)
  target_sources(app PRIVATE src/ahrs_main.cpp ${AP_SRCS})
else()
  target_sources(app PRIVATE src/main.cpp ${AP_SRCS})
endif()
# the Xtensa link keeps callers that AArch64's --gc-sections drops: panic stubs for what they call (see the file)
if(CONFIG_XTENSA AND NOT AHRS)
  target_sources(app PRIVATE src/shim/xtensa_unlinked.cpp)
endif()
# the ESP32-S3 box's RAM-check layers (esp32/*.conf, emmc.overlay): eMMC + FAT, Wi-Fi + HTTP, TLS, Bluetooth LE
if(CONFIG_FILE_SYSTEM OR CONFIG_WIFI OR CONFIG_BT)
  target_sources(app PRIVATE esp32/layers.c)
endif()
if(CONFIG_HTTP_SERVER)
  zephyr_linker_sources(SECTIONS esp32/sections-rom.ld)
endif()
target_include_directories(app PRIVATE src/shim src ${AP}/libraries ${AP}/libraries/AP_Common/missing
  ${AP_MAVLINK_GEN})
# the defines waf gives these files for tool/AP_DAL_Standalone (build/sitl/compile_commands.json), with the board
# switched from SITL to ArduPilot's own HAL_BOARD_EMPTY and EKF2 off
target_compile_definitions(app PRIVATE
  ARDUPILOT_BUILD
  __AP_LINE__=__LINE__
  CONFIG_HAL_BOARD=HAL_BOARD_EMPTY
  CONFIG_HAL_BOARD_SUBTYPE=HAL_BOARD_SUBTYPE_NONE
  HAL_GCS_ENABLED=0
  AP_SCRIPTING_ENABLED=0
  HAL_NAVEKF2_AVAILABLE=0
)
if(AHRS)
  # as an ArduPlane build (the plane code paths in AP_AHRS: fly-forward, synthetic airspeed), with every feature
  # off that the box does not have: no pitot (Peter 2026-12-09: airspeed estimated from the wind), no logging or
  # GCS in ArduPilot (the box records itself), no mission, terrain, mount, rangefinder, flow, beacon, external AHRS
  target_compile_definitions(app PRIVATE
    APM_BUILD_DIRECTORY=APM_BUILD_ArduPlane
    AP_BUILD_TARGET_NAME="ArduPlane"
    HAL_LOGGING_ENABLED=0
    AP_AIRSPEED_ENABLED=0
    AP_EXTERNAL_AHRS_ENABLED=0
    AP_MISSION_ENABLED=0
    AP_AHRS_SIM_ENABLED=0
    AP_TERRAIN_AVAILABLE=0
    HAL_MOUNT_ENABLED=0
    AP_MODULE_SUPPORTED=0
    AP_BEACON_ENABLED=0
    HAL_VISUALODOM_ENABLED=0
    AP_RANGEFINDER_ENABLED=0
    AP_OPTICALFLOW_ENABLED=0
    HAL_INS_TEMPERATURE_CAL_ENABLE=0
    AP_INERTIALSENSOR_HARMONICNOTCH_ENABLED=0
    AP_GPS_BACKEND_DEFAULT_ENABLED=0
    AP_GPS_UBLOX_ENABLED=1
    COMPASS_CAL_ENABLED=0
    AP_COMPASS_CALIBRATION_FIXED_YAW_ENABLED=0
    COMPASS_MOT_ENABLED=0
    HAL_INS_ACCELCAL_ENABLED=0
    HAL_GYROFFT_ENABLED=0
    AP_BATTERY_ENABLED=0
    AP_RCPROTOCOL_ENABLED=0
    AP_VEHICLE_ENABLED=0
  )
else()
  target_compile_definitions(app PRIVATE
    APM_BUILD_DIRECTORY=APM_BUILD_AP_DAL_Standalone
    AP_BUILD_TARGET_NAME="AP_DAL_Standalone"
  )
endif()
target_compile_options(app PRIVATE
  # -fsingle-precision-constant: every ArduPilot hardware board (boards.py); AP_Common.cpp static_asserts it
  # SHELL: keeps "-include <file>" one option: CMake de-duplicates repeated options, and Espressif's SoC build adds its
  # own -include (zephyr_compat.h), which took our "-include" away and left both files as bare inputs
  $<$<COMPILE_LANGUAGE:CXX>:-fsigned-char -fsingle-precision-constant>
  "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/ap_config.h>")
