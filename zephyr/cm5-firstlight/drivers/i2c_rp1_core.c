/*
 * Polled DesignWare APB I2C master: see i2c_rp1_core.h and i2c_rp1_poll.c.
 *
 * One rule shapes it: a DW I2C built without IC_EMPTYFIFO_HOLD_MASTER_EN sends a STOP by itself the moment its TX FIFO
 * runs empty, and which way RP1's was built is not documented anywhere we have read. So a transaction is never fed
 * piecemeal: every command of it (each written byte, each read request) goes into the TX FIFO in one go, with
 * interrupts off for those few register writes, and the last one carries the STOP. A transaction with more commands
 * than the TX FIFO holds, or more reads than the RX FIFO holds, is refused (-EMSGSIZE) rather than risked.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>

#include "i2c_rp1_core.h"

#define RD(off)    d->rd(d->ctx, (off))
#define WR(off, v) d->wr(d->ctx, (off), (v))

uint32_t dwi2c_hcnt(uint32_t ic_clk_khz, uint32_t t_high_ns, uint32_t tf_ns)
{
	return (uint32_t)(((uint64_t)ic_clk_khz * (t_high_ns + tf_ns) + 500000u) / 1000000u) - 3u;
}

uint32_t dwi2c_lcnt(uint32_t ic_clk_khz, uint32_t t_low_ns, uint32_t tf_ns)
{
	return (uint32_t)(((uint64_t)ic_clk_khz * (t_low_ns + tf_ns) + 500000u) / 1000000u) - 1u;
}

static int set_enable(struct dwi2c *d, bool on)
{
	uint64_t t0 = d->now_us(d->ctx);

	WR(DWI_ENABLE, on ? 1u : 0u);
	while ((RD(DWI_ENABLE_STATUS) & 1u) != (on ? 1u : 0u)) {
		if (d->now_us(d->ctx) - t0 > d->timeout_us) {
			d->timeouts++;
			return -ETIMEDOUT;
		}
	}
	return 0;
}

int dwi2c_setup(struct dwi2c *d, uint32_t ic_clk_hz, uint32_t bus_hz)
{
	if (RD(DWI_COMP_TYPE) != DWI_COMP_TYPE_VALUE) {
		return -ENODEV;
	}
	uint32_t p = RD(DWI_COMP_PARAM_1);

	d->rx_depth = ((p >> 8) & 0xffu) + 1u;
	d->tx_depth = ((p >> 16) & 0xffu) + 1u;
	d->tar = 0xffff;
	if (!d->timeout_us) {
		d->timeout_us = 20000;
	}
	uint32_t khz = ic_clk_hz / 1000u, con = DWI_CON_MASTER | DWI_CON_RESTART_EN | DWI_CON_SLAVE_DISABLE;
	int err = set_enable(d, false);

	if (err) {
		return err;
	}
	/* Linux i2c-designware-master.c timings; rp1.dtsi: i2c-scl-falling-time-ns 100, SDA falling time not given
	 * (Linux default 300 ns). Standard: tHIGH 4.0 us, tLOW 4.7 us. Fast: tHIGH 0.6 us, tLOW 1.3 us. */
	WR(DWI_SS_SCL_HCNT, dwi2c_hcnt(khz, 4000, 300));
	WR(DWI_SS_SCL_LCNT, dwi2c_lcnt(khz, 4700, 100));
	WR(DWI_FS_SCL_HCNT, dwi2c_hcnt(khz, 600, 300));
	WR(DWI_FS_SCL_LCNT, dwi2c_lcnt(khz, 1300, 100));
	if (bus_hz == 100000u) {
		con |= DWI_CON_SPEED_STD;
	} else if (bus_hz == 400000u) {
		con |= DWI_CON_SPEED_FAST;
	} else {
		return -EINVAL;
	}
	WR(DWI_CON, con);
	WR(DWI_INTR_MASK, 0); /* polled: no interrupts (RP1 has no interrupt routing in Zephyr) */
	WR(DWI_RX_TL, 0);
	WR(DWI_TX_TL, 0);
	(void)RD(DWI_CLR_INTR);
	return 0;
}

int dwi2c_xfer(struct dwi2c *d, uint16_t addr, struct dwi2c_msg *m, size_t n)
{
	uint32_t cmds = 0, reads = 0;

	if (n == 0) {
		return -EINVAL;
	}
	for (size_t i = 0; i < n; i++) {
		if (m[i].len == 0) {
			return -EINVAL; /* DW_apb_i2c cannot send an address with no data byte */
		}
		cmds += m[i].len;
		reads += m[i].read ? m[i].len : 0;
	}
	if (cmds > d->tx_depth || reads > d->rx_depth) {
		return -EMSGSIZE;
	}
	int err;

	if (addr != d->tar) { /* TAR is written with the controller off (IC_DYNAMIC_TAR_UPDATE not assumed) */
		err = set_enable(d, false);
		if (err) {
			return err;
		}
		WR(DWI_TAR, addr & 0x7fu);
		d->tar = addr;
	}
	err = set_enable(d, true);
	if (err) {
		return err;
	}
	(void)RD(DWI_CLR_INTR);

	/* queue the whole transaction */
	d->lock(d->ctx, true);
	for (size_t i = 0; i < n; i++) {
		bool rs = i > 0 && (m[i].restart || m[i].read != m[i - 1].read);
		bool last_msg = i == n - 1;

		for (uint32_t k = 0; k < m[i].len; k++) {
			uint32_t c = m[i].read ? DWI_CMD_READ : m[i].buf[k];

			if (k == 0 && rs) {
				c |= DWI_CMD_RESTART;
			}
			if (k == m[i].len - 1 && (last_msg || m[i].stop)) {
				c |= DWI_CMD_STOP;
			}
			WR(DWI_DATA_CMD, c);
		}
	}
	d->lock(d->ctx, false);

	/* wait for the STOP, or an abort */
	uint64_t t0 = d->now_us(d->ctx);
	uint32_t raw;

	for (;;) {
		raw = RD(DWI_RAW_INTR_STAT);
		if (raw & (DWI_INTR_STOP_DET | DWI_INTR_TX_ABRT)) {
			break;
		}
		if (d->now_us(d->ctx) - t0 > d->timeout_us) {
			d->timeouts++;
			(void)set_enable(d, false); /* flushes the FIFOs; the next transfer re-enables */
			d->tar = 0xffff;
			return -ETIMEDOUT;
		}
	}
	if (raw & DWI_INTR_TX_ABRT) {
		d->last_abort = RD(DWI_TX_ABRT_SOURCE);
		d->aborts++;
		(void)RD(DWI_CLR_TX_ABRT);
		while (!(RD(DWI_RAW_INTR_STAT) & DWI_INTR_STOP_DET) && d->now_us(d->ctx) - t0 <= d->timeout_us) {
		}
		(void)RD(DWI_CLR_INTR);
		return -EIO;
	}
	(void)RD(DWI_CLR_STOP_DET);

	/* the bytes read, in order */
	uint32_t have = RD(DWI_RXFLR);

	if (have != reads) {
		d->timeouts++;
		return -EIO;
	}
	for (size_t i = 0; i < n; i++) {
		if (m[i].read) {
			for (uint32_t k = 0; k < m[i].len; k++) {
				m[i].buf[k] = (uint8_t)RD(DWI_DATA_CMD);
			}
		}
	}
	return 0;
}
