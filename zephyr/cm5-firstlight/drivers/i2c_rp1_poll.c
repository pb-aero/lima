/*
 * Polled I2C driver for the Raspberry Pi RP1 I2C controllers (Synopsys DesignWare APB I2C), for Zephyr on the CM5 /
 * Pi 5 (BCM2712 + RP1 over PCIe). The AeroNode's I2C-1 (Linux `dtparam=i2c_arm`) is RP1 I2C1 on GPIO2/3: the BMP581,
 * MMC5983MA, BQ25798, ADS1115, BME690 and LP5815.
 *
 * Why not drivers/i2c/i2c_dw.c: it is interrupt-driven, and Zephyr 4.5's bcm2712.dtsi gives RP1 no interrupt routing
 * (the RP1 UARTs and spi_rp1_poll.c are polled for the same reason). The protocol is in i2c_rp1_core.c, host-tested
 * against a register model (tests/i2c_rp1); this file is the Zephyr glue. **Not yet run on a CM5.**
 *
 * Like spi_rp1_poll.c, init touches no controller register: a wrong base address can fault the CPU, so the first
 * transfer probes (COMP_TYPE) and sets the controller up, and a failed probe is an error, not a boot hang.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT aerosense_rp1_i2c_poll

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/irq.h>

#include "i2c_rp1_core.h"

struct rp1_i2c_config {
	DEVICE_MMIO_ROM;
	uint32_t input_clock_hz;
	uint32_t bitrate;
	const struct pinctrl_dev_config *pcfg;
};

struct rp1_i2c_data {
	DEVICE_MMIO_RAM;
	struct k_mutex lock;
	struct dwi2c core;
	uint32_t dev_config;
	bool up;
	int up_err;
	unsigned int irq_key;
};

static uint32_t io_rd(void *ctx, uint32_t off)
{
	const struct device *dev = ctx;

	return sys_read32(DEVICE_MMIO_GET(dev) + off);
}

static void io_wr(void *ctx, uint32_t off, uint32_t v)
{
	const struct device *dev = ctx;

	sys_write32(v, DEVICE_MMIO_GET(dev) + off);
}

static uint64_t io_now(void *ctx)
{
	(void)ctx;
	return k_cyc_to_us_floor64(k_cycle_get_64());
}

static void io_lock(void *ctx, bool on)
{
	const struct device *dev = ctx;
	struct rp1_i2c_data *data = dev->data;

	if (on) {
		data->irq_key = irq_lock();
	} else {
		irq_unlock(data->irq_key);
	}
}

static int bring_up(const struct device *dev)
{
	const struct rp1_i2c_config *cfg = dev->config;
	struct rp1_i2c_data *data = dev->data;
	uint32_t hz = I2C_SPEED_GET(data->dev_config) == I2C_SPEED_STANDARD ? 100000u : 400000u;

	data->core.ctx = (void *)dev;
	data->core.rd = io_rd;
	data->core.wr = io_wr;
	data->core.now_us = io_now;
	data->core.lock = io_lock;
	data->up_err = dwi2c_setup(&data->core, cfg->input_clock_hz, hz);
	data->up = data->up_err == 0;
	return data->up_err;
}

static int rp1_i2c_configure(const struct device *dev, uint32_t dev_config)
{
	struct rp1_i2c_data *data = dev->data;
	uint32_t s = I2C_SPEED_GET(dev_config);

	if (!(dev_config & I2C_MODE_CONTROLLER) || (s != I2C_SPEED_STANDARD && s != I2C_SPEED_FAST)) {
		return -ENOTSUP;
	}
	k_mutex_lock(&data->lock, K_FOREVER);
	data->dev_config = dev_config;
	int err = bring_up(dev);

	k_mutex_unlock(&data->lock);
	return err;
}

static int rp1_i2c_get_config(const struct device *dev, uint32_t *dev_config)
{
	struct rp1_i2c_data *data = dev->data;

	*dev_config = data->dev_config;
	return 0;
}

#define MAX_MSGS 8

static int rp1_i2c_transfer(const struct device *dev, struct i2c_msg *msgs, uint8_t num_msgs, uint16_t addr)
{
	struct rp1_i2c_data *data = dev->data;
	struct dwi2c_msg m[MAX_MSGS];

	if (num_msgs == 0) {
		return 0;
	}
	if (num_msgs > MAX_MSGS) {
		return -ENOTSUP;
	}
	uint8_t probe;

	if (num_msgs == 1 && msgs[0].len == 0) {
		/* an address probe (Zephyr's `i2c scan`): DW_apb_i2c cannot send an address with no data byte, so it
		 * becomes a 1-byte read, as Linux `i2cdetect -r` probes */
		struct dwi2c_msg p = {&probe, 1, true, true, false};

		k_mutex_lock(&data->lock, K_FOREVER);
		int err = data->up ? 0 : bring_up(dev);

		if (!err) {
			err = dwi2c_xfer(&data->core, addr, &p, 1);
		}
		k_mutex_unlock(&data->lock);
		return err;
	}
	for (uint8_t i = 0; i < num_msgs; i++) {
		if (msgs[i].flags & I2C_MSG_ADDR_10_BITS) {
			return -ENOTSUP;
		}
		m[i].buf = msgs[i].buf;
		m[i].len = msgs[i].len;
		m[i].read = (msgs[i].flags & I2C_MSG_RW_MASK) == I2C_MSG_READ;
		m[i].stop = (msgs[i].flags & I2C_MSG_STOP) != 0;
		m[i].restart = (msgs[i].flags & I2C_MSG_RESTART) != 0;
	}
	k_mutex_lock(&data->lock, K_FOREVER);
	int err = data->up ? 0 : bring_up(dev);

	if (!err) {
		err = dwi2c_xfer(&data->core, addr, m, num_msgs);
	}
	k_mutex_unlock(&data->lock);
	return err;
}

static DEVICE_API(i2c, rp1_i2c_api) = {
	.configure = rp1_i2c_configure,
	.get_config = rp1_i2c_get_config,
	.transfer = rp1_i2c_transfer,
};

static int rp1_i2c_init(const struct device *dev)
{
	const struct rp1_i2c_config *cfg = dev->config;
	struct rp1_i2c_data *data = dev->data;

	k_mutex_init(&data->lock);
	DEVICE_MMIO_MAP(dev, K_MEM_CACHE_NONE);
	data->dev_config = I2C_MODE_CONTROLLER |
			   I2C_SPEED_SET(cfg->bitrate <= 100000u ? I2C_SPEED_STANDARD : I2C_SPEED_FAST);
	return pinctrl_apply_state(cfg->pcfg, PINCTRL_STATE_DEFAULT); /* no controller register touched (see top) */
}

#define RP1_I2C_INIT(n)                                                                            \
	PINCTRL_DT_INST_DEFINE(n);                                                                 \
	static const struct rp1_i2c_config rp1_i2c_cfg_##n = {                                     \
		DEVICE_MMIO_ROM_INIT(DT_DRV_INST(n)),                                              \
		.input_clock_hz = DT_INST_PROP(n, input_clock_frequency),                          \
		.bitrate = DT_INST_PROP(n, clock_frequency),                                       \
		.pcfg = PINCTRL_DT_INST_DEV_CONFIG_GET(n),                                         \
	};                                                                                         \
	static struct rp1_i2c_data rp1_i2c_data_##n;                                               \
	I2C_DEVICE_DT_INST_DEFINE(n, rp1_i2c_init, NULL, &rp1_i2c_data_##n, &rp1_i2c_cfg_##n,      \
				  POST_KERNEL, CONFIG_I2C_INIT_PRIORITY, &rp1_i2c_api);

DT_INST_FOREACH_STATUS_OKAY(RP1_I2C_INIT)
