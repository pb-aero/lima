/*
 * Bring-up diagnostics exported by the polled RP1 SPI driver.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SPI_RP1_POLL_H_
#define SPI_RP1_POLL_H_

#include <zephyr/device.h>
#include <stdbool.h>
#include <stdint.h>

struct rp1_spi_info {
	bool ready;          /* init ran: pinctrl + CS GPIO set, SSI registers untouched */
	bool probed;         /* rp1_spi_hw_probe() has read the SSI registers */
	uintptr_t base;      /* CPU physical address of the SSI block */
	uint32_t idr;        /* IDR (0x58) as read at init */
	uint32_t version;    /* SSI_VERSION_ID (0x5c) as read at init */
	uint32_t ctrlr0_probe; /* CTRLR0 read-back after writing all-ones */
	uint8_t dfs_shift;   /* 0 or 16: where the frame-size field lives */
	uint32_t fifo_depth; /* 0 = probe found no working TXFTLR */
	uint32_t clock_hz;   /* assumed SSI input clock (devicetree) */
	uint32_t sclk_hz;    /* SCLK of the last transfer, from that assumption */
	uint32_t transfers;
	uint64_t bytes;
	uint32_t timeouts;
};

const struct rp1_spi_info *rp1_spi_get_info(const struct device *dev);
/* Read the SSI ID / layout / FIFO depth registers once (first transfer does it too). */
void rp1_spi_hw_probe(const struct device *dev);
/* Print base/ID/FIFO lines (probing first, after saying so, if not yet probed). */
void rp1_spi_print_info(const struct device *dev, const char *label);

#endif
