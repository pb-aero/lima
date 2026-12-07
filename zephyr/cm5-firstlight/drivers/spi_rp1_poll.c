/*
 * Polled SPI driver for the Raspberry Pi RP1 SPI controllers (Synopsys
 * DesignWare APB SSI), for Zephyr on the CM5 / Pi 5 (BCM2712 + RP1 over PCIe).
 *
 * Why not drivers/spi/spi_dw.c: that driver is interrupt-driven and its binding
 * requires `interrupts`; Zephyr 4.5's bcm2712.dtsi gives RP1 no interrupt
 * routing at all (the RP1 UARTs run polled for the same reason). So this one
 * busy-waits on the FIFO level registers.
 *
 * Scope (bring-up, not production):
 *   - controller mode, 8-bit frames, MSB first, single line, modes 0-3
 *   - chip select must be a GPIO: the SSI deasserts its own CS whenever the TX
 *     FIFO empties, which a one-byte-at-a-time loop does between every byte
 *   - up to FIFO-depth bytes in flight; every register access is a PCIe round
 *     trip, so the loop does one write and one read per byte and nothing else
 *   - optional minimum CS-high gap between transfers (cs-inactive-delay-us)
 *   - every FIFO wait has a timeout, so a dead controller returns -ETIMEDOUT
 *     instead of hanging. (A wrong base address can still fault the CPU; that
 *     is not catchable here.)
 *
 * Register layout: DW_apb_ssi databook / Linux drivers/spi/spi-dw.h.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT aerosense_rp1_spi_poll

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include "spi_rp1_poll.h"

#ifdef CONFIG_SPI_RTIO
/* Private Zephyr header (drivers/spi/); CMakeLists adds that include path. */
#include "spi_rtio.h"
#endif

/* DW APB SSI registers */
#define DW_CTRLR0  0x00
#define DW_SSIENR  0x08
#define DW_SER     0x10
#define DW_BAUDR   0x14
#define DW_TXFTLR  0x18
#define DW_RXFTLR  0x1c
#define DW_TXFLR   0x20
#define DW_RXFLR   0x24
#define DW_SR      0x28
#define DW_IMR     0x2c
#define DW_IDR     0x58
#define DW_VERSION 0x5c
#define DW_DR      0x60

/* CTRLR0 (APB SSI layout) */
#define CTRLR0_SCPH      BIT(6)
#define CTRLR0_SCPOL     BIT(7)
#define CTRLR0_TMOD_TXRX (0u << 8)

/* SR */
#define SR_BUSY BIT(0)
#define SR_TFNF BIT(1)
#define SR_TFE  BIT(2)

#define POLL_TIMEOUT_US 2000

#define MAX_CS 2

struct rp1_spi_config {
	DEVICE_MMIO_ROM;
	uint32_t clock_frequency;
	const struct pinctrl_dev_config *pcfg;
	struct gpio_dt_spec cs[MAX_CS];
	uint8_t num_cs;
	uint32_t cs_inactive_us; /* minimum CS-high time between transfers */
};

struct rp1_spi_data {
	DEVICE_MMIO_RAM;
	struct k_mutex lock;
	uint8_t dfs_shift; /* 0 (DFS in [3:0]) or 16 (DFS_32 in [20:16]) */
	uint32_t cs_released_cyc;
	bool cs_released_valid;
	struct rp1_spi_info info;
};

static inline uint32_t rd(const struct device *dev, uint32_t off)
{
	return sys_read32(DEVICE_MMIO_GET(dev) + off);
}

static inline void wr(const struct device *dev, uint32_t off, uint32_t val)
{
	sys_write32(val, DEVICE_MMIO_GET(dev) + off);
}

/* Walks a spi_buf_set one byte at a time; NULL set or NULL buf = no data. */
struct cursor {
	const struct spi_buf *buf;
	size_t count;
	size_t idx;
	size_t off;
};

static void cursor_init(struct cursor *c, const struct spi_buf_set *set)
{
	c->buf = set ? set->buffers : NULL;
	c->count = set ? set->count : 0;
	c->idx = 0;
	c->off = 0;
	while (c->idx < c->count && c->buf[c->idx].len == 0) {
		c->idx++;
	}
}

static size_t set_len(const struct spi_buf_set *set)
{
	size_t n = 0;

	for (size_t i = 0; set && i < set->count; i++) {
		n += set->buffers[i].len;
	}
	return n;
}

/* Returns the current byte slot (NULL if that buffer is a skip), then advances. */
static uint8_t *cursor_next(struct cursor *c)
{
	if (c->idx >= c->count) {
		return NULL;
	}
	uint8_t *p = c->buf[c->idx].buf ? (uint8_t *)c->buf[c->idx].buf + c->off : NULL;

	if (++c->off >= c->buf[c->idx].len) {
		c->off = 0;
		do {
			c->idx++;
		} while (c->idx < c->count && c->buf[c->idx].len == 0);
	}
	return p;
}

static int configure(const struct device *dev, const struct spi_config *cfg)
{
	const struct rp1_spi_config *dcfg = dev->config;
	struct rp1_spi_data *data = dev->data;
	uint32_t op = cfg->operation;

	if (SPI_OP_MODE_GET(op) != SPI_OP_MODE_CONTROLLER || (op & SPI_TRANSFER_LSB) ||
	    SPI_WORD_SIZE_GET(op) != 8 || (op & SPI_MODE_LOOP) ||
	    (IS_ENABLED(CONFIG_SPI_EXTENDED_MODES) && (op & SPI_LINES_MASK) != SPI_LINES_SINGLE)) {
		return -ENOTSUP;
	}
	if (!spi_cs_is_gpio(cfg) || cfg->frequency == 0) {
		return -EINVAL;
	}

	/* BAUDR: even divider, 2..65534. Round up so SCLK never exceeds the request. */
	uint32_t div = DIV_ROUND_UP(dcfg->clock_frequency, cfg->frequency);

	div = CLAMP(ROUND_UP(div, 2), 2, 65534);

	uint32_t cr0 = (7u << data->dfs_shift) | CTRLR0_TMOD_TXRX;

	if (op & SPI_MODE_CPHA) {
		cr0 |= CTRLR0_SCPH;
	}
	if (op & SPI_MODE_CPOL) {
		cr0 |= CTRLR0_SCPOL;
	}

	wr(dev, DW_SSIENR, 0);
	wr(dev, DW_IMR, 0);
	wr(dev, DW_CTRLR0, cr0);
	wr(dev, DW_BAUDR, div);
	wr(dev, DW_TXFTLR, 0);
	wr(dev, DW_RXFTLR, 0);
	/*
	 * The SSI only clocks out data while a slave-select bit is set. CS0's pad
	 * is muxed to GPIO, so the hardware CS goes nowhere; the GPIO is the CS.
	 */
	wr(dev, DW_SER, BIT(0));
	wr(dev, DW_SSIENR, 1);

	data->info.sclk_hz = dcfg->clock_frequency / div;
	return 0;
}

static int wait_bits(const struct device *dev, uint32_t reg, uint32_t mask, bool set)
{
	bool ok = WAIT_FOR(((rd(dev, reg) & mask) != 0) == set, POLL_TIMEOUT_US, k_busy_wait(1));

	return ok ? 0 : -ETIMEDOUT;
}

/*
 * Enforce the controller's minimum CS-high time between transfers. Measured on
 * the Pi 5 + W25N01GV flying-lead rig (linux/aerovault-spi/RESULTS-2026-09-16.md):
 * back-to-back short transactions read BUSY wrong and lost every other page
 * until Linux got spi-cs-inactive-delay-ns = 300 us. Timestamping the release
 * and waiting only for the remainder costs nothing when transfers are sparse.
 */
static void cs_gap_wait(const struct device *dev)
{
	const struct rp1_spi_config *dcfg = dev->config;
	struct rp1_spi_data *data = dev->data;

	if (dcfg->cs_inactive_us == 0 || !data->cs_released_valid) {
		return;
	}
	uint32_t since = k_cyc_to_us_ceil32(k_cycle_get_32() - data->cs_released_cyc);

	if (since < dcfg->cs_inactive_us) {
		k_busy_wait(dcfg->cs_inactive_us - since);
	}
}

/*
 * The chip select to drive: the caller's cs-gpio when it passes one (spi_dt_spec users such as
 * src/imu.c), else this controller's own cs-gpios entry number cfg->peripheral. ArduPilot's
 * AP_HAL_Zephyr builds its spi_config by hand with a zeroed cs and the CS index in .slave (a union
 * with .peripheral; SPIDevice.cpp build_spi_config), so without the fallback its first transfer
 * would hand gpio_pin_set_dt() a NULL port.
 */
static const struct gpio_dt_spec *cs_for(const struct device *dev, const struct spi_config *cfg)
{
	const struct rp1_spi_config *dcfg = dev->config;

	if (cfg->cs.gpio.port != NULL) {
		return &cfg->cs.gpio;
	}
	if (cfg->peripheral < dcfg->num_cs) {
		return &dcfg->cs[cfg->peripheral];
	}
	return NULL;
}

static int rp1_spi_transceive(const struct device *dev, const struct spi_config *cfg,
			      const struct spi_buf_set *tx_bufs, const struct spi_buf_set *rx_bufs)
{
	struct rp1_spi_data *data = dev->data;
	struct cursor tx, rx;
	int err;

	k_mutex_lock(&data->lock, K_FOREVER);
	rp1_spi_hw_probe(dev);

	const struct gpio_dt_spec *cs = cs_for(dev, cfg);

	if (cs == NULL) {
		err = -EINVAL;
		goto out;
	}

	err = configure(dev, cfg);
	if (err) {
		goto out;
	}

	/* Drain anything stale. */
	while (rd(dev, DW_RXFLR) != 0) {
		(void)rd(dev, DW_DR);
	}

	const size_t total = MAX(set_len(tx_bufs), set_len(rx_bufs));
	/*
	 * Bytes in flight (written to TX, not yet read from RX) never exceed the FIFO
	 * depth, so neither FIFO can overflow and TX needs no fullness check: one
	 * PCIe write per byte, one PCIe read per byte, plus one RXFLR read per batch.
	 */
	const size_t window = MAX(data->info.fifo_depth, 1);
	size_t sent = 0, got = 0;

	cursor_init(&tx, tx_bufs);
	cursor_init(&rx, rx_bufs);

	cs_gap_wait(dev);
	gpio_pin_set_dt(cs, 1);
	if (cfg->cs.delay) {
		k_busy_wait(cfg->cs.delay);
	}

	uint32_t last_progress = k_cycle_get_32();

	while (got < total) {
		while (sent < total && (sent - got) < window) {
			const uint8_t *tp = cursor_next(&tx);

			wr(dev, DW_DR, tp ? *tp : 0x00);
			sent++;
		}

		uint32_t n = rd(dev, DW_RXFLR);

		if (n == 0) {
			if (k_cyc_to_us_floor32(k_cycle_get_32() - last_progress) > POLL_TIMEOUT_US) {
				err = -ETIMEDOUT;
				break;
			}
			continue;
		}
		while (n-- && got < total) {
			uint8_t b = (uint8_t)rd(dev, DW_DR);
			uint8_t *rp = cursor_next(&rx);

			if (rp) {
				*rp = b;
			}
			got++;
		}
		last_progress = k_cycle_get_32();
	}

	if (!err) {
		err = wait_bits(dev, DW_SR, SR_BUSY, false);
	}

	if (cfg->cs.delay) {
		k_busy_wait(cfg->cs.delay);
	}
	if (!(cfg->operation & SPI_HOLD_ON_CS) || err) {
		gpio_pin_set_dt(cs, 0);
		data->cs_released_cyc = k_cycle_get_32();
		data->cs_released_valid = true;
	}

	data->info.transfers++;
	data->info.bytes += got;
	if (err) {
		data->info.timeouts++;
	}
	wr(dev, DW_SSIENR, 0);
out:
	k_mutex_unlock(&data->lock);
	return err;
}

static int rp1_spi_release(const struct device *dev, const struct spi_config *cfg)
{
	const struct gpio_dt_spec *cs = cs_for(dev, cfg);

	if (cs != NULL) {
		gpio_pin_set_dt(cs, 0);
	}
	return 0;
}

static DEVICE_API(spi, rp1_spi_api) = {
	.transceive = rp1_spi_transceive,
#ifdef CONFIG_SPI_RTIO
	/* Generic RTIO-over-transceive fallback, so RTIO users (e.g. the stock icm45686 driver) work. */
	.iodev_submit = spi_rtio_iodev_default_submit,
#endif
	.release = rp1_spi_release,
};

const struct rp1_spi_info *rp1_spi_get_info(const struct device *dev)
{
	struct rp1_spi_data *data = dev->data;

	return &data->info;
}

/*
 * First access to the SSI's own registers. Kept out of rp1_spi_init() on
 * purpose: if the block is unclocked or the address is wrong, the read can
 * stall or fault, and doing that before main() would also kill the console
 * banner that proves everything else. Called on first transfer, or by the app
 * right after it prints what it is about to touch.
 */
void rp1_spi_hw_probe(const struct device *dev)
{
	struct rp1_spi_data *data = dev->data;

	if (data->info.probed) {
		return;
	}

	/* Identify the block before touching anything else. */
	data->info.idr = rd(dev, DW_IDR);
	data->info.version = rd(dev, DW_VERSION);

	/*
	 * Where does the frame-size field live? With SSI_MAX_XFER_SIZE=32 the
	 * 4-bit DFS at [3:0] is read-only zero and DFS_32 sits at [20:16].
	 * Same probe Linux spi-dw-core.c uses.
	 */
	wr(dev, DW_SSIENR, 0);
	wr(dev, DW_CTRLR0, 0xffffffff);
	data->info.ctrlr0_probe = rd(dev, DW_CTRLR0);
	data->dfs_shift = (data->info.ctrlr0_probe & 0xf) ? 0 : 16;
	wr(dev, DW_CTRLR0, 0);

	/*
	 * FIFO depth: TXFTLR only holds values below the depth. Same write/read-back
	 * probe as Linux spi-dw-core.c; never puts data in the FIFO.
	 */
	uint32_t fifo;

	for (fifo = 1; fifo < 256; fifo++) {
		wr(dev, DW_TXFTLR, fifo);
		if (rd(dev, DW_TXFTLR) != fifo) {
			break;
		}
	}
	wr(dev, DW_TXFTLR, 0);
	data->info.fifo_depth = (fifo == 1) ? 0 : fifo;

	data->info.dfs_shift = data->dfs_shift;
	data->info.probed = true;
}

void rp1_spi_print_info(const struct device *dev, const char *label)
{
	struct rp1_spi_data *data = dev->data;
	const struct rp1_spi_info *in = &data->info;

	if (!in->probed) {
		/* If the console stops right here, the SSI register read stalled. */
		printk("%-8s: first read of SSI registers at 0x%lx ...\n", label,
		       (unsigned long)in->base);
		rp1_spi_hw_probe(dev);
	}
	printk("%-8s: %s @ 0x%lx, IDR 0x%08x, SSI_VERSION 0x%08x\n", label,
	       in->ready ? "ready" : "NOT ready", (unsigned long)in->base, in->idr, in->version);
	printk("          CTRLR0 probe 0x%08x -> frame size at bit %u, TX FIFO depth %u\n",
	       in->ctrlr0_probe, in->dfs_shift, in->fifo_depth);
}

static int rp1_spi_init(const struct device *dev)
{
	const struct rp1_spi_config *dcfg = dev->config;
	struct rp1_spi_data *data = dev->data;
	int err;

	k_mutex_init(&data->lock);
	DEVICE_MMIO_MAP(dev, K_MEM_CACHE_NONE);
	data->info.clock_hz = dcfg->clock_frequency;
	data->info.base = DEVICE_MMIO_ROM_PTR(dev)->phys_addr;

	/* Pads and CS live in RP1's GPIO block, the same one the console UART's pins use. */
	err = pinctrl_apply_state(dcfg->pcfg, PINCTRL_STATE_DEFAULT);
	if (err) {
		return err;
	}

	for (int i = 0; i < dcfg->num_cs; i++) {
		if (!gpio_is_ready_dt(&dcfg->cs[i])) {
			return -ENODEV;
		}
		err = gpio_pin_configure_dt(&dcfg->cs[i], GPIO_OUTPUT_INACTIVE);
		if (err) {
			return err;
		}
	}

	data->info.ready = true; /* SSI registers not touched yet: see rp1_spi_hw_probe() */
	return 0;
}

#define RP1_CS_ELEM(node_id, prop, idx) GPIO_DT_SPEC_GET_BY_IDX(node_id, prop, idx),

#define RP1_SPI_INIT(n)                                                                            \
	PINCTRL_DT_INST_DEFINE(n);                                                                 \
	BUILD_ASSERT(DT_INST_PROP_LEN(n, cs_gpios) <= MAX_CS, "at most 2 cs-gpios");              \
	static const struct rp1_spi_config rp1_spi_cfg_##n = {                                     \
		DEVICE_MMIO_ROM_INIT(DT_DRV_INST(n)),                                              \
		.clock_frequency = DT_INST_PROP(n, clock_frequency),                               \
		.pcfg = PINCTRL_DT_INST_DEV_CONFIG_GET(n),                                         \
		.cs = {DT_INST_FOREACH_PROP_ELEM(n, cs_gpios, RP1_CS_ELEM)},                       \
		.num_cs = DT_INST_PROP_LEN(n, cs_gpios),                                           \
		.cs_inactive_us = DT_INST_PROP(n, cs_inactive_delay_us),                           \
	};                                                                                         \
	static struct rp1_spi_data rp1_spi_data_##n;                                               \
	DEVICE_DT_INST_DEFINE(n, rp1_spi_init, NULL, &rp1_spi_data_##n, &rp1_spi_cfg_##n,          \
			      POST_KERNEL, CONFIG_SPI_INIT_PRIORITY, &rp1_spi_api);

DT_INST_FOREACH_STATUS_OKAY(RP1_SPI_INIT)
