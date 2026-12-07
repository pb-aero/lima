/*
 * The protocol core of the polled RP1 I2C driver (Synopsys DesignWare APB I2C), with no Zephyr in it, so
 * tests/i2c_rp1 can run it on the Mac against a register-level model of the controller.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef I2C_RP1_CORE_H_
#define I2C_RP1_CORE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* DW_apb_i2c registers (databook; Linux drivers/i2c/busses/i2c-designware-core.h) */
#define DWI_CON            0x00
#define DWI_TAR            0x04
#define DWI_DATA_CMD       0x10
#define DWI_SS_SCL_HCNT    0x14
#define DWI_SS_SCL_LCNT    0x18
#define DWI_FS_SCL_HCNT    0x1c
#define DWI_FS_SCL_LCNT    0x20
#define DWI_INTR_MASK      0x30
#define DWI_RAW_INTR_STAT  0x34
#define DWI_RX_TL          0x38
#define DWI_TX_TL          0x3c
#define DWI_CLR_INTR       0x40
#define DWI_CLR_TX_ABRT    0x54
#define DWI_CLR_STOP_DET   0x60
#define DWI_ENABLE         0x6c
#define DWI_STATUS         0x70
#define DWI_TXFLR          0x74
#define DWI_RXFLR          0x78
#define DWI_TX_ABRT_SOURCE 0x80
#define DWI_ENABLE_STATUS  0x9c
#define DWI_COMP_PARAM_1   0xf4
#define DWI_COMP_VERSION   0xf8
#define DWI_COMP_TYPE      0xfc

#define DWI_COMP_TYPE_VALUE 0x44570140u /* "DW" + 0x0140 */

#define DWI_CON_MASTER        (1u << 0)
#define DWI_CON_SPEED_STD     (1u << 1)
#define DWI_CON_SPEED_FAST    (2u << 1)
#define DWI_CON_RESTART_EN    (1u << 5)
#define DWI_CON_SLAVE_DISABLE (1u << 6)

#define DWI_CMD_READ    (1u << 8)
#define DWI_CMD_STOP    (1u << 9)
#define DWI_CMD_RESTART (1u << 10)

#define DWI_INTR_TX_ABRT  (1u << 6)
#define DWI_INTR_STOP_DET (1u << 9)

#define DWI_STATUS_MST_ACTIVITY (1u << 5)

struct dwi2c {
	void *ctx;
	uint32_t (*rd)(void *ctx, uint32_t off);
	void (*wr)(void *ctx, uint32_t off, uint32_t v);
	uint64_t (*now_us)(void *ctx);
	void (*lock)(void *ctx, bool on); /* interrupts off while a transaction is queued (see dwi2c_xfer) */
	uint32_t tx_depth, rx_depth;      /* from COMP_PARAM_1 */
	uint32_t timeout_us;
	uint16_t tar;                     /* the address the controller holds; 0xffff: none yet */
	uint32_t last_abort;              /* TX_ABRT_SOURCE of the last abort */
	uint32_t aborts, timeouts;
};

struct dwi2c_msg {
	uint8_t *buf;
	uint32_t len;
	bool read;
	bool stop;    /* a STOP after this message (the last one always ends with one) */
	bool restart; /* a RESTART before it (a change of direction gets one anyway) */
};

/* Probe COMP_TYPE, read the FIFO depths, program master mode at bus_hz (100 or 400 kHz) from the controller's
 * clock ic_clk_hz. 0, or -ENODEV (not a DW I2C), -EINVAL (speed). */
int dwi2c_setup(struct dwi2c *d, uint32_t ic_clk_hz, uint32_t bus_hz);

/* One I2C transaction to 7-bit addr: 0, -EIO (NACK / arbitration: TX_ABRT), -ETIMEDOUT, -EMSGSIZE (it does not fit
 * the FIFOs), -EINVAL (an empty message). */
int dwi2c_xfer(struct dwi2c *d, uint16_t addr, struct dwi2c_msg *m, size_t n);

/* SCL high/low counts, Linux i2c_dw_scl_hcnt/lcnt (cond 0, offset 0): kHz clock, ns times. */
uint32_t dwi2c_hcnt(uint32_t ic_clk_khz, uint32_t t_high_ns, uint32_t tf_ns);
uint32_t dwi2c_lcnt(uint32_t ic_clk_khz, uint32_t t_low_ns, uint32_t tf_ns);

#endif
