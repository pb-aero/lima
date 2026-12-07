/*
 * A RAM chip for QEMU: VAULT_RAM_BLOCKS blocks of the W25N01GV's geometry (64 pages of 2 KiB), erased to 0xFF,
 * programmed by AND as NAND does. `vault_ram` is a global, so a debugger can dump it (qemu/vault_dump.sh) and
 * vault2.py's own reader can read the result.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/sys/crc.h>

#include "vault_chip.h"

#ifndef VAULT_RAM_BLOCKS
#define VAULT_RAM_BLOCKS 64 /* 8 MiB: a few minutes with mic_feed's AUDIO (16 blocks, 2 MiB, held rows + IMU only) */
#endif
#define BLK (AV_PAGE * AV_PAGES_PER_BLOCK)

uint8_t vault_ram[VAULT_RAM_BLOCKS * BLK];
const uint32_t vault_ram_blocks = VAULT_RAM_BLOCKS;
static struct av_guard guard;

static int r_erase(void *ctx, uint32_t b)
{
	(void)ctx;
	if (b >= VAULT_RAM_BLOCKS) {
		return -EINVAL;
	}
	memset(&vault_ram[(size_t)b * BLK], 0xFF, BLK);
	av_guard_erased(&guard, b);
	return 0;
}

static int r_program(void *ctx, uint32_t page, const uint8_t *d)
{
	(void)ctx;
	if (page >= VAULT_RAM_BLOCKS * AV_PAGES_PER_BLOCK) {
		return -EINVAL;
	}
	int err = av_guard_check_program(&guard, page);

	if (err) {
		return err;
	}
	uint8_t *p = &vault_ram[(size_t)page * AV_PAGE];

	for (int i = 0; i < AV_PAGE; i++) {
		p[i] &= d[i];
	}
	return 0;
}

static int r_read(void *ctx, uint32_t page, uint8_t *d)
{
	(void)ctx;
	if (page >= VAULT_RAM_BLOCKS * AV_PAGES_PER_BLOCK) {
		return -EINVAL;
	}
	memcpy(d, &vault_ram[(size_t)page * AV_PAGE], AV_PAGE);
	return 0;
}

static uint32_t crc(const uint8_t *d, size_t n)
{
	return crc32_ieee(d, n);
}

static const struct av_nand ram_nand = {NULL, r_erase, r_program, r_read, crc};

int vault_chip_open(const struct av_nand **n, uint16_t *good, uint32_t *n_good, uint32_t max, char *desc, size_t cap)
{
	static bool init;

	if (!init) {
		memset(vault_ram, 0xFF, sizeof(vault_ram)); /* a new chip: erased */
		av_guard_reset(&guard);
		init = true;
	}
	*n_good = 0;
	for (uint32_t b = 0; b < VAULT_RAM_BLOCKS && *n_good < max; b++) {
		good[(*n_good)++] = (uint16_t)b;
	}
	*n = &ram_nand;
	snprintf(desc, cap, "RAM chip, %u blocks of 128 KiB (QEMU)", VAULT_RAM_BLOCKS);
	return 0;
}
