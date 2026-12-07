/*
 * Polled receiver for the Raspberry Pi RP1 I2S0 (Synopsys DesignWare I2S, clock producer), for Zephyr on the CM5 /
 * Pi 5: the AeroMic (DMM-4026) on GPIO18 BCLK / 19 WS / 20 SDI0, as Linux's i2s_clk_producer. Its protocol and the
 * RP1 audio clock setup are in i2s_rp1_core.c, host-tested against a register model (tests/i2s_rp1); this file is
 * the Zephyr glue. **Not yet run on a CM5.**
 *
 * Two register blocks: the I2S controller and rp1_clocks (the audio PLL and clk_i2s live there; Zephyr v4.5 has no
 * RP1 clock driver). As spi_rp1_poll.c and i2c_rp1_poll.c, init touches no register (a wrong address can fault the
 * CPU): rp1_i2s_rx_start does, when its caller asks.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT aerosense_rp1_i2s_rx_poll

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/sys/sys_io.h>

#include "i2s_rp1_core.h"
#include "i2s_rp1_poll.h"

struct rp1_i2s_config {
	DEVICE_MMIO_NAMED_ROM(i2s);
	DEVICE_MMIO_NAMED_ROM(clocks);
	const struct pinctrl_dev_config *pcfg;
};

struct rp1_i2s_data {
	DEVICE_MMIO_NAMED_RAM(i2s);
	DEVICE_MMIO_NAMED_RAM(clocks);
	struct rp1aud core;
};

#define DEV_CFG(dev)  ((const struct rp1_i2s_config *)(dev)->config)
#define DEV_DATA(dev) ((struct rp1_i2s_data *)(dev)->data)

static mm_reg_t base(const struct device *dev, int blk)
{
	return blk == RP1AUD_CLK ? DEVICE_MMIO_NAMED_GET(dev, clocks) : DEVICE_MMIO_NAMED_GET(dev, i2s);
}

static uint32_t io_rd(void *ctx, int blk, uint32_t off)
{
	return sys_read32(base(ctx, blk) + off);
}

static void io_wr(void *ctx, int blk, uint32_t off, uint32_t v)
{
	sys_write32(v, base(ctx, blk) + off);
}

static uint64_t io_now(void *ctx)
{
	(void)ctx;
	return k_cyc_to_us_floor64(k_cycle_get_64());
}

int rp1_i2s_rx_start(const struct device *dev)
{
	struct rp1aud *a = &DEV_DATA(dev)->core;
	int err;

	a->ctx = (void *)dev;
	a->rd = io_rd;
	a->wr = io_wr;
	a->now_us = io_now;
	err = rp1aud_clock_setup(a);
	return err ? err : rp1aud_rx_start(a);
}

size_t rp1_i2s_rx_read(const struct device *dev, int32_t *lr, size_t max)
{
	return rp1aud_rx_poll(&DEV_DATA(dev)->core, lr, max);
}

void rp1_i2s_rx_info(const struct device *dev, struct rp1_i2s_rx_info *out)
{
	const struct rp1aud *a = &DEV_DATA(dev)->core;

	out->depth = a->depth;
	out->th = a->th;
	out->overruns = a->overruns;
	out->frames = a->frames;
}

static int rp1_i2s_init(const struct device *dev)
{
	DEVICE_MMIO_NAMED_MAP(dev, i2s, K_MEM_CACHE_NONE);
	DEVICE_MMIO_NAMED_MAP(dev, clocks, K_MEM_CACHE_NONE);
	return pinctrl_apply_state(DEV_CFG(dev)->pcfg, PINCTRL_STATE_DEFAULT); /* no register touched (see top) */
}

#define RP1_I2S_INIT(n)                                                                            \
	PINCTRL_DT_INST_DEFINE(n);                                                                 \
	static const struct rp1_i2s_config rp1_i2s_cfg_##n = {                                     \
		DEVICE_MMIO_NAMED_ROM_INIT_BY_NAME(i2s, DT_DRV_INST(n)),                            \
		DEVICE_MMIO_NAMED_ROM_INIT_BY_NAME(clocks, DT_DRV_INST(n)),                         \
		.pcfg = PINCTRL_DT_INST_DEV_CONFIG_GET(n),                                         \
	};                                                                                         \
	static struct rp1_i2s_data rp1_i2s_data_##n;                                               \
	DEVICE_DT_INST_DEFINE(n, rp1_i2s_init, NULL, &rp1_i2s_data_##n, &rp1_i2s_cfg_##n,          \
			      POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEVICE, NULL);

DT_INST_FOREACH_STATUS_OKAY(RP1_I2S_INIT)
