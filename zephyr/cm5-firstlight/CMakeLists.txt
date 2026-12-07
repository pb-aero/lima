# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(cm5_firstlight)
target_sources(app PRIVATE
  src/main.c
  src/imu.c
  src/vault.c
  src/vault_ring.c         # `ring` shell: the v2 writer/reader on the NAND
  src/aerovault_ring.c     # pure-C port of vault2.py (host-tested: tests/aerovault_ring)
  drivers/spi_rp1_poll.c   # out-of-tree polled RP1 SPI (DW APB SSI) driver
  drivers/i2c_rp1_poll.c   # out-of-tree polled RP1 I2C (DW APB I2C) driver: Zephyr glue
  drivers/i2c_rp1_core.c   # its protocol core (host-tested: tests/i2c_rp1)
  src/vgsa.c               # pure-C port of vgsa_callouts.py + stall_recovery.py (host-tested: tests/vgsa)
  src/f10.c                # pure-C port of f10_reader.py, BB2's own GPS (host-tested: tests/f10)
  src/gps.c                # `gps` shell: f10.c on the chosen aerosense,gps-uart (polled RP1 UART)
)
# vgsa.c must round like the Python it was ported from: no fused multiply-add, and no sin+cos merged into one
# sincos call (clang does that at -O2 and its sincos rounds differently — measured, tests/vgsa/README.md).
set_source_files_properties(src/vgsa.c PROPERTIES COMPILE_OPTIONS
  "-ffp-contract=off;-fno-builtin-sin;-fno-builtin-cos")
# f10.c too: its UTC and unit conversions must not be fused into FMAs (the Python rounds each step).
set_source_files_properties(src/f10.c PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
# spi_rtio.h (generic RTIO fallback) is private to Zephyr's drivers/spi.
target_include_directories(app PRIVATE ${ZEPHYR_BASE}/drivers/spi)
