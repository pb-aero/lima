/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VAULT_H_
#define VAULT_H_

/*
 * W25N01GV ladder: SPI3 info, JEDEC ID, status/BUF, device_init of Zephyr's
 * SPI-NAND driver, bad blocks, one timed read-only page. Writes nothing to the
 * array (the driver's init does unlock the block-protect bits, as Linux does).
 */
int vault_probe(void);

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/device.h>

/* For src/vault_ring.c: the NAND once the ladder passed, and the driver's bad-block table. */
bool vault_up(void);
const struct device *vault_dev(void);
bool vault_block_is_bad(uint32_t block);

#endif
