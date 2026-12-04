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
)
# spi_rtio.h (generic RTIO fallback) is private to Zephyr's drivers/spi.
target_include_directories(app PRIVATE ${ZEPHYR_BASE}/drivers/spi)
