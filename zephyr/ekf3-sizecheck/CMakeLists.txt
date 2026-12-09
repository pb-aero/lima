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
foreach(l ${AP_LIBS})
  file(GLOB s ${AP}/libraries/${l}/*.cpp)
  list(APPEND AP_SRCS ${s})
endforeach()

# Empty::Semaphore's give/take (see src/shim/AP_HAL/board/empty.h)
list(APPEND AP_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/src/shim/empty_semaphore.cpp)

# GCS_MAVLink.h includes the generated MAVLink headers even with HAL_GCS_ENABLED=0; waf writes them under
# build/<board>/libraries/GCS_MAVLink. Any board's copy will do (they are C headers); the baseline SITL build's is used.
set(AP_MAVLINK_GEN ${AP}/build/sitl/libraries/GCS_MAVLink)
if(NOT EXISTS ${AP_MAVLINK_GEN}/include/mavlink/v2.0/all/version.h)
  message(FATAL_ERROR "no generated MAVLink headers at ${AP_MAVLINK_GEN}: run the baseline waf build first (README)")
endif()

target_sources(app PRIVATE src/main.cpp ${AP_SRCS})
# the Xtensa link keeps callers that AArch64's --gc-sections drops: panic stubs for what they call (see the file)
if(CONFIG_XTENSA)
  target_sources(app PRIVATE src/shim/xtensa_unlinked.cpp)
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
  APM_BUILD_DIRECTORY=APM_BUILD_AP_DAL_Standalone
  AP_BUILD_TARGET_NAME="AP_DAL_Standalone"
  HAL_GCS_ENABLED=0
  AP_SCRIPTING_ENABLED=0
  HAL_NAVEKF2_AVAILABLE=0
)
target_compile_options(app PRIVATE
  # -fsingle-precision-constant: every ArduPilot hardware board (boards.py); AP_Common.cpp static_asserts it
  # SHELL: keeps "-include <file>" one option: CMake de-duplicates repeated options, and Espressif's SoC build adds its
  # own -include (zephyr_compat.h), which took our "-include" away and left both files as bare inputs
  $<$<COMPILE_LANGUAGE:CXX>:-fsigned-char -fsingle-precision-constant>
  "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/ap_config.h>")
