# SPDX-License-Identifier: Apache-2.0
# The aeronode collector box, phase 1 test image (README.md): ArduPilot's EKF3 on a synthetic IMU, the collector's
# decoders, store gate and session JSONL in C, on a FAT disk. EKF3 builds as zephyr/ekf3-sizecheck builds it (its
# shim and ap_config.h are used from there), from an ArduPilot checkout named by $ARDUPILOT.
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(esp32_box)

if(NOT DEFINED ENV{ARDUPILOT})
  message(FATAL_ERROR "set ARDUPILOT=<path to an ArduPilot checkout>")
endif()
set(AP $ENV{ARDUPILOT})
set(SIZECHECK ${CMAKE_CURRENT_SOURCE_DIR}/../ekf3-sizecheck)

set(AP_LIBS AP_NavEKF AP_NavEKF3 AP_Common AP_Math AP_DAL AP_InternalError AP_Declination AP_RTC)
foreach(l ${AP_LIBS})
  file(GLOB s ${AP}/libraries/${l}/*.cpp)
  list(APPEND AP_SRCS ${s})
endforeach()
list(APPEND AP_SRCS ${SIZECHECK}/src/shim/empty_semaphore.cpp)
if(CONFIG_XTENSA)
  list(APPEND AP_SRCS ${SIZECHECK}/src/shim/xtensa_unlinked.cpp)
endif()
set(AP_MAVLINK_GEN ${AP}/build/sitl/libraries/GCS_MAVLink)
if(NOT EXISTS ${AP_MAVLINK_GEN}/include/mavlink/v2.0/all/version.h)
  message(FATAL_ERROR "no generated MAVLink headers at ${AP_MAVLINK_GEN}: see zephyr/ekf3-sizecheck/README.md")
endif()

# the collector in C (host-tested by tests/run.sh) and the app
target_sources(app PRIVATE src/cs_rec.c src/cs_json.c src/cs_store.c src/cs_decode.c
  src/box_config.c src/box_session.c src/box_main.c src/box_ekf.cpp ${AP_SRCS})
if(CONFIG_BOX_VAULT)
  # the AeroVault ring and its MAVLink row path from cm5-firstlight, unchanged (host-tested there and by tests/run.sh)
  set(FIRSTLIGHT ${CMAKE_CURRENT_SOURCE_DIR}/../cm5-firstlight/src)
  target_sources(app PRIVATE src/box_vault.c src/box_mavlink.c ${FIRSTLIGHT}/aerovault_ring.c ${FIRSTLIGHT}/vault_mav.c)
  target_include_directories(app PRIVATE ${FIRSTLIGHT})
endif()
if(CONFIG_BOX_SELFTEST)
  # CPython's own repr() / round() answers, generated at build time
  set(VEC ${CMAKE_CURRENT_BINARY_DIR}/gen/selftest_vectors.h)
  add_custom_command(OUTPUT ${VEC}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/gen
    COMMAND ${PYTHON_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/gen_vectors.py ${VEC}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/gen_vectors.py)
  add_custom_target(selftest_vectors DEPENDS ${VEC})
  add_dependencies(app selftest_vectors)
  target_sources(app PRIVATE src/box_selftest.c)
  target_include_directories(app PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)
endif()
if(CONFIG_BOX_HTTP)
  target_sources(app PRIVATE src/box_http.c)
  zephyr_linker_sources(SECTIONS src/sections-rom.ld)
endif()

target_include_directories(app PRIVATE src ${SIZECHECK}/src/shim ${AP}/libraries ${AP}/libraries/AP_Common/missing
  ${AP_MAVLINK_GEN})
# as zephyr/ekf3-sizecheck (the defines waf gives tool/AP_DAL_Standalone, on ArduPilot's HAL_BOARD_EMPTY)
target_compile_definitions(app PRIVATE
  ARDUPILOT_BUILD
  __AP_LINE__=__LINE__
  CONFIG_HAL_BOARD=HAL_BOARD_EMPTY
  CONFIG_HAL_BOARD_SUBTYPE=HAL_BOARD_SUBTYPE_NONE
  HAL_GCS_ENABLED=0
  AP_SCRIPTING_ENABLED=0
  HAL_NAVEKF2_AVAILABLE=0
  APM_BUILD_DIRECTORY=APM_BUILD_AP_DAL_Standalone
  AP_BUILD_TARGET_NAME="AP_DAL_Standalone"
)
target_compile_options(app PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-fsigned-char -fsingle-precision-constant>
  "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${SIZECHECK}/src/ap_config.h>"
  # the collector's C computes in IEEE double exactly as written (no fused multiply-add), as Python does
  $<$<COMPILE_LANGUAGE:C>:-ffp-contract=off>)
