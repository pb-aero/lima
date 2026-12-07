/*
 * The chip the ArduPlane image's AeroVault writes: the W25N01GV on RP1 SPI3 (vault_chip_nand.c, the CM5) or a
 * RAM chip of the same geometry (vault_chip_ram.c, QEMU). Both hand aerovault_ring.c an av_nand with
 * vault2_nand.MtdNand's refusals (program only blocks this boot erased, each page once per erase).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef VAULT_CHIP_H_
#define VAULT_CHIP_H_

#include <stddef.h>
#include <stdint.h>

#include "aerovault_ring.h"

/* Opens the chip (the CM5: firstlight's vault_probe ladder, which can take seconds). Fills the good blocks
 * of the whole chip, ascending; desc names the chip. 0 or a negative errno. */
int vault_chip_open(const struct av_nand **n, uint16_t *good, uint32_t *n_good, uint32_t max, char *desc, size_t cap);

#endif
