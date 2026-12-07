/*
 * Host test for drivers/i2c_rp1_core.c: the real driver core against a register-level model of a DesignWare APB I2C
 * master (DW_apb_i2c databook semantics, as Linux i2c-designware drives it) with register-file devices on the bus.
 *
 * The model is strict where the hardware is unforgiving and the driver must never go:
 *   - TAR written while the controller is enabled, DATA_CMD written while it is disabled: protocol errors;
 *   - TX or RX FIFO overflow: errors;
 *   - the TX FIFO running empty in the middle of a transaction: the controller sends a STOP by itself (no
 *     IC_EMPTYFIFO_HOLD_MASTER_EN), which splits the transaction: an error;
 *   - while the driver does NOT hold its interrupt lock, a "preemption" may stall it for a long time (the bus keeps
 *     going), which is what lets the previous rule bite a driver that feeds the FIFO piecemeal.
 * The bus moves one step per register access (the PCIe round trip being much shorter than an I2C byte, BYTE_STEPS
 * accesses a byte).
 *
 * Each random transfer is graded against a shadow copy of the devices: return code, bytes read, device state.
 *   ./test <seed> <n> [tx_depth rx_depth]  -> prints a summary; exit 1 on any mismatch or model error.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i2c_rp1_core.h"

#define BYTE_STEPS 20
#define NDEV 3
static const uint8_t dev_addr[NDEV] = {0x46, 0x6b, 0x77};

struct slave {
	uint8_t reg[256];
	uint8_t ptr;
	bool first; /* the next written byte is the register pointer */
};

static struct {
	uint32_t con, tar, enable, intr, abrt_src, tx_depth, rx_depth, ss_h, ss_l, fs_h, fs_l;
	uint32_t txf[256], rxf[256];
	uint32_t txn, rxn;
	int in_xfer;       /* 0 idle; 1 in a transaction */
	int dir_read;
	int target;        /* device index, -1 none (NACKed) */
	int step;          /* accesses into the current byte */
	struct slave s[NDEV];
	bool locked;
	unsigned long errors, premature_stops, preempts;
	uint64_t clock;    /* model time, us: one access = 1 us */
	unsigned rng;
} M;

static unsigned rnd(void)
{
	M.rng = M.rng * 1103515245u + 12345u;
	return (M.rng >> 8) & 0xffffff;
}

static void merr(const char *what)
{
	if (M.errors < 5) {
		fprintf(stderr, "  MODEL ERROR: %s\n", what);
	}
	M.errors++;
}

static int find(uint32_t a)
{
	for (int i = 0; i < NDEV; i++) {
		if (dev_addr[i] == a) {
			return i;
		}
	}
	return -1;
}

static void stop_now(void)
{
	M.in_xfer = 0;
	M.intr |= DWI_INTR_STOP_DET;
}

static void abort_now(uint32_t src)
{
	M.abrt_src = src;
	M.intr |= DWI_INTR_TX_ABRT;
	M.txn = 0; /* the databook: TX FIFO flushed on an abort */
	stop_now();
}

/* one byte on the bus: the head of the TX FIFO */
static void bus_byte(void)
{
	uint32_t c = M.txf[0];

	memmove(M.txf, M.txf + 1, (M.txn - 1) * sizeof(M.txf[0]));
	M.txn--;
	int rd = (c & DWI_CMD_READ) != 0;

	if (!M.in_xfer || (c & DWI_CMD_RESTART) || rd != M.dir_read) { /* START or RESTART + address */
		M.in_xfer = 1;
		M.dir_read = rd;
		M.target = find(M.tar & 0x7f);
		if (M.target < 0) {
			abort_now(1u << 0); /* ABRT_7B_ADDR_NOACK */
			return;
		}
		if (!rd) {
			M.s[M.target].first = true;
		}
	}
	struct slave *s = &M.s[M.target];

	if (rd) {
		if (M.rxn >= M.rx_depth) {
			merr("RX FIFO overflow");
		} else {
			M.rxf[M.rxn++] = s->reg[s->ptr++];
		}
	} else if (s->first) {
		s->ptr = (uint8_t)c;
		s->first = false;
	} else {
		s->reg[s->ptr++] = (uint8_t)c;
	}
	if (c & DWI_CMD_STOP) {
		stop_now();
	}
}

static void bus_step(void)
{
	M.clock++;
	if (!(M.enable & 1)) {
		return;
	}
	if (M.txn == 0) {
		if (M.in_xfer) { /* empty FIFO mid-transaction: this controller STOPs by itself */
			M.premature_stops++;
			merr("TX FIFO ran empty mid-transaction (the controller would STOP here)");
			stop_now();
		}
		M.step = 0;
		return;
	}
	if (++M.step >= BYTE_STEPS) {
		M.step = 0;
		bus_byte();
	}
}

static int preempt_pct;

static uint32_t m_rd(void *ctx, uint32_t off)
{
	(void)ctx;
	bus_step();
	switch (off) {
	case DWI_COMP_TYPE:
		return DWI_COMP_TYPE_VALUE;
	case DWI_COMP_PARAM_1:
		return ((M.tx_depth - 1) << 16) | ((M.rx_depth - 1) << 8);
	case DWI_ENABLE_STATUS:
		return M.enable & 1;
	case DWI_RAW_INTR_STAT:
		return M.intr;
	case DWI_CLR_INTR:
		M.intr = 0;
		return 0;
	case DWI_CLR_TX_ABRT:
		M.intr &= ~DWI_INTR_TX_ABRT;
		return 0;
	case DWI_CLR_STOP_DET:
		M.intr &= ~DWI_INTR_STOP_DET;
		return 0;
	case DWI_TX_ABRT_SOURCE:
		return M.abrt_src;
	case DWI_RXFLR:
		return M.rxn;
	case DWI_TXFLR:
		return M.txn;
	case DWI_STATUS:
		return M.in_xfer ? DWI_STATUS_MST_ACTIVITY : 0;
	case DWI_DATA_CMD: {
		if (!M.rxn) {
			merr("DATA_CMD read with the RX FIFO empty");
			return 0;
		}
		uint32_t v = M.rxf[0];

		memmove(M.rxf, M.rxf + 1, (M.rxn - 1) * sizeof(M.rxf[0]));
		M.rxn--;
		return v;
	}
	default:
		return 0;
	}
}

static void m_wr(void *ctx, uint32_t off, uint32_t v)
{
	(void)ctx;
	bus_step();
	switch (off) {
	case DWI_ENABLE:
		if (!(v & 1)) { /* disabling flushes the FIFOs and ends any transaction */
			M.txn = M.rxn = 0;
			M.in_xfer = 0;
		}
		M.enable = v;
		break;
	case DWI_TAR:
		if (M.enable & 1) {
			merr("TAR written while enabled");
		}
		M.tar = v;
		break;
	case DWI_CON:
		if (M.enable & 1) {
			merr("CON written while enabled");
		}
		M.con = v;
		break;
	case DWI_SS_SCL_HCNT: M.ss_h = v; break;
	case DWI_SS_SCL_LCNT: M.ss_l = v; break;
	case DWI_FS_SCL_HCNT: M.fs_h = v; break;
	case DWI_FS_SCL_LCNT: M.fs_l = v; break;
	case DWI_DATA_CMD:
		if (!(M.enable & 1)) {
			merr("DATA_CMD written while disabled");
			break;
		}
		if (M.txn >= M.tx_depth) {
			merr("TX FIFO overflow");
			break;
		}
		M.txf[M.txn++] = v;
		if (!M.locked && (int)(rnd() % 100) < preempt_pct) { /* an interrupt, a higher-priority thread */
			M.preempts++;
			for (int i = 0; i < 40 * BYTE_STEPS; i++) {
				bus_step();
			}
		}
		break;
	default:
		break;
	}
}

static uint64_t m_now(void *ctx)
{
	(void)ctx;
	return M.clock;
}

static void m_lock(void *ctx, bool on)
{
	(void)ctx;
	M.locked = on;
}

/* the shadow: what an ideal I2C transaction does to the devices */
static int shadow(struct slave *sh, uint16_t addr, struct dwi2c_msg *m, size_t n, uint8_t (*want)[256],
		  uint32_t txd, uint32_t rxd)
{
	uint32_t cmds = 0, reads = 0;

	for (size_t i = 0; i < n; i++) {
		if (!m[i].len) {
			return -EINVAL;
		}
		cmds += m[i].len;
		reads += m[i].read ? m[i].len : 0;
	}
	if (cmds > txd || reads > rxd) {
		return -EMSGSIZE;
	}
	int t = find(addr);

	if (t < 0) {
		return -EIO;
	}
	struct slave *s = &sh[t];

	for (size_t i = 0; i < n; i++) {
		if (m[i].read) {
			for (uint32_t k = 0; k < m[i].len; k++) {
				want[i][k] = s->reg[s->ptr++];
			}
		} else {
			if (i == 0 || m[i - 1].read || m[i].restart) {
				s->ptr = m[i].buf[0];
				for (uint32_t k = 1; k < m[i].len; k++) {
					s->reg[s->ptr++] = m[i].buf[k];
				}
			} else {
				for (uint32_t k = 0; k < m[i].len; k++) {
					s->reg[s->ptr++] = m[i].buf[k];
				}
			}
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	unsigned seed = argc > 1 ? (unsigned)atoi(argv[1]) : 1;
	int n = argc > 2 ? atoi(argv[2]) : 5000;

	M.tx_depth = argc > 3 ? (uint32_t)atoi(argv[3]) : 16;
	M.rx_depth = argc > 4 ? (uint32_t)atoi(argv[4]) : 16;
	preempt_pct = argc > 5 ? atoi(argv[5]) : 5;
	M.rng = seed * 7919u + 1;

	static struct slave sh[NDEV];

	for (int i = 0; i < NDEV; i++) {
		for (int r = 0; r < 256; r++) {
			M.s[i].reg[r] = sh[i].reg[r] = (uint8_t)rnd();
		}
	}
	struct dwi2c d = {.rd = m_rd, .wr = m_wr, .now_us = m_now, .lock = m_lock};
	int err = dwi2c_setup(&d, 200000000u, 400000u);

	if (err || d.tx_depth != M.tx_depth || d.rx_depth != M.rx_depth) {
		printf("setup failed: %d, depths %u/%u\n", err, d.tx_depth, d.rx_depth);
		return 1;
	}
	int bad = 0, by_rc[4] = {0};

	for (int it = 0; it < n; it++) {
		static uint8_t bufs[4][256], want[4][256];
		struct dwi2c_msg m[4];
		size_t nm;
		uint16_t addr = rnd() % 8 == 0 ? (uint16_t)(0x08 + rnd() % 0x70) : dev_addr[rnd() % NDEV];
		unsigned kind = rnd() % 6;
		uint32_t big = M.tx_depth + 4;

		if (kind <= 2) { /* register read: write the pointer, RESTART, read */
			nm = 2;
			bufs[0][0] = (uint8_t)rnd();
			m[0] = (struct dwi2c_msg){bufs[0], 1, false, false, false};
			m[1] = (struct dwi2c_msg){bufs[1], 1 + rnd() % (rnd() % 10 == 0 ? big : 12), true, false, false};
		} else if (kind == 3) { /* register write */
			nm = 1;
			uint32_t len = 1 + rnd() % (rnd() % 10 == 0 ? big : 8);

			for (uint32_t k = 0; k < len; k++) {
				bufs[0][k] = (uint8_t)rnd();
			}
			m[0] = (struct dwi2c_msg){bufs[0], len, false, false, false};
		} else if (kind == 4) { /* a bare read from where the pointer is */
			nm = 1;
			m[0] = (struct dwi2c_msg){bufs[0], 1 + rnd() % 6, true, false, false};
		} else { /* pointer write, two reads, the second after an explicit RESTART; or an empty message */
			nm = 3;
			bufs[0][0] = (uint8_t)rnd();
			m[0] = (struct dwi2c_msg){bufs[0], rnd() % 20 == 0 ? 0u : 1u, false, false, false};
			m[1] = (struct dwi2c_msg){bufs[1], 1 + rnd() % 4, true, false, false};
			m[2] = (struct dwi2c_msg){bufs[2], 1 + rnd() % 4, true, false, true};
		}
		struct dwi2c_msg ms[4];

		memcpy(ms, m, sizeof(m));
		int want_rc = shadow(sh, addr, ms, nm, want, M.tx_depth, M.rx_depth);
		/* the explicit RESTART before m[2] re-addresses the device; reads continue from its pointer either way */
		int rc = dwi2c_xfer(&d, addr, m, nm);

		by_rc[rc == 0 ? 0 : rc == -EIO ? 1 : rc == -EMSGSIZE ? 2 : 3]++;
		bool ok = rc == want_rc;

		for (size_t i = 0; ok && rc == 0 && i < nm; i++) {
			if (m[i].read && memcmp(m[i].buf, want[i], m[i].len) != 0) {
				ok = false;
			}
		}
		if (!ok) {
			if (bad < 5) {
				printf("  MISMATCH it %d addr 0x%02x kind %u: rc %d want %d\n", it, addr, kind, rc, want_rc);
			}
			bad++;
		}
	}
	for (int i = 0; i < NDEV; i++) {
		if (memcmp(M.s[i].reg, sh[i].reg, 256) != 0) {
			printf("  device 0x%02x registers differ from the shadow\n", dev_addr[i]);
			bad++;
		}
	}
	printf("seed %u: %d transfers (ok %d, NACK %d, too big %d, other %d), %d mismatches, model errors %lu "
	       "(premature STOPs %lu), preemptions %lu, aborts %u, timeouts %u; FS HCNT/LCNT %u/%u, SS %u/%u, CON 0x%x\n",
	       seed, n, by_rc[0], by_rc[1], by_rc[2], by_rc[3], bad, M.errors, M.premature_stops, M.preempts, d.aborts,
	       d.timeouts, M.fs_h, M.fs_l, M.ss_h, M.ss_l, M.con);
	return bad || M.errors ? 1 : 0;
}
