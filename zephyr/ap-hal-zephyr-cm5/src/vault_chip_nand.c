/*
 * The W25N01GV on RP1 SPI3, through cm5-firstlight's vault.c ladder (raw ID/status checks, then Zephyr's
 * jedec,spi-nand driver) and the flash API, as cm5-firstlight's vault_ring.c drives it.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <stdio.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/sys/crc.h>

#include "vault.h"
#include "vault_chip.h"

#define VAULT_NODE DT_NODELABEL(vault)
#define PAGE_SIZE  DT_PROP(VAULT_NODE, write_block_size)
#define BLOCK_SIZE DT_PROP(VAULT_NODE, erase_block_size)
#define NUM_BLOCKS (DT_PROP(VAULT_NODE, size_bytes) / BLOCK_SIZE)

BUILD_ASSERT(PAGE_SIZE == AV_PAGE && BLOCK_SIZE == AV_PAGE * AV_PAGES_PER_BLOCK, "W25N geometry");

static struct av_guard guard;

static int f_erase(void *ctx, uint32_t b)
{
	(void)ctx;
	int err = flash_erase(vault_dev(), (off_t)b * BLOCK_SIZE, BLOCK_SIZE);

	if (!err) {
		av_guard_erased(&guard, b);
	}
	return err;
}

static int f_program(void *ctx, uint32_t page, const uint8_t *d)
{
	(void)ctx;
	int err = av_guard_check_program(&guard, page);

	return err ? err : flash_write(vault_dev(), (off_t)page * PAGE_SIZE, d, PAGE_SIZE);
}

static int f_read(void *ctx, uint32_t page, uint8_t *d)
{
	(void)ctx;
	return flash_read(vault_dev(), (off_t)page * PAGE_SIZE, d, PAGE_SIZE);
}

static uint32_t crc(const uint8_t *d, size_t n)
{
	return crc32_ieee(d, n);
}

static const struct av_nand fnand = {NULL, f_erase, f_program, f_read, crc};

int vault_chip_open(const struct av_nand **n, uint16_t *good, uint32_t *n_good, uint32_t max, char *desc, size_t cap)
{
	if (!vault_up()) {
		vault_probe();
	}
	if (!vault_up()) {
		snprintf(desc, cap, "W25N01GV on SPI3: not up (the ladder failed)");
		return -ENODEV;
	}
	av_guard_reset(&guard);
	*n_good = 0;
	uint32_t bad = 0;

	for (uint32_t b = 0; b < NUM_BLOCKS && *n_good < max; b++) {
		if (vault_block_is_bad(b)) {
			bad++;
		} else {
			good[(*n_good)++] = (uint16_t)b;
		}
	}
	*n = &fnand;
	snprintf(desc, cap, "W25N01GV on SPI3, %u blocks, %u bad", (unsigned)NUM_BLOCKS, bad);
	return 0;
}
