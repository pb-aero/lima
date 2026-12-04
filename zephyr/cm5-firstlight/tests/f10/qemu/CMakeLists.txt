# SPDX-License-Identifier: Apache-2.0
# tests/f10/qemu: test_f10.c + src/f10.c on Zephyr (picolibc, aarch64), scenarios compiled in from ${SCN_DIR}/scn.inc.
# Built and run by ../qemu.sh, which compares the traces with the Python's.
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(f10_qemu)
set(F10_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../../src)
target_sources(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../test_f10.c ${F10_SRC}/f10.c)
target_include_directories(app PRIVATE ${F10_SRC} ${SCN_DIR})
set_source_files_properties(${F10_SRC}/f10.c ${CMAKE_CURRENT_SOURCE_DIR}/../test_f10.c PROPERTIES COMPILE_OPTIONS
  "-ffp-contract=off")
