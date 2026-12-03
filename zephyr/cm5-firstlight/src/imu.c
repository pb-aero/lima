/*
 * ICM-45686 over RP1 SPI0 — register-level bring-up probe.
 *
 * Deliberately not Zephyr's own icm45686 sensor driver: that one pulls in RTIO
 * and the TDK HAL, so a failure there could be any of five layers. This talks
 * to the chip with plain spi_transceive() so each step's failure names one
 * thing (bus, MISO, MOSI, chip, data path).
 *
 * Registers (TDK hal_tdk icm456xx inv_imu_regmap_le.h; ArduPilot
 * AP_InertialSensor_Invensensev3.cpp agrees on WHO_AM_I/PWR/CONFIG):
 *   0x00..0x0D  ACCEL X/Y/Z, GYRO X/Y/Z, TEMP — int16, little-endian
 *   0x10 PWR_MGMT0     [3:2] gyro mode, [1:0] accel mode (3 = low-noise)
 *   0x1B ACCEL_CONFIG0 [6:4] FS (1 = ±16 g), [3:0] ODR (9 = 100 Hz)
 *   0x1C GYRO_CONFIG0  [7:4] FS (1 = ±2000 dps), [3:0] ODR (9 = 100 Hz)
 *   0x72 WHO_AM_I      0xE9
 *   0x7F REG_MISC2     bit1 soft reset
 * SPI read = address | 0x80. Mode 0, as AeroNode runs it under Linux.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdlib.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/byteorder.h>

#include "imu.h"
#include "../drivers/spi_rp1_poll.h"

#define REG_DATA          0x00
#define REG_PWR_MGMT0     0x10
#define REG_ACCEL_CONFIG0 0x1B
#define REG_GYRO_CONFIG0  0x1C
#define REG_WHO_AM_I      0x72
#define REG_MISC2         0x7F
#define WHO_AM_I_ICM45686 0xE9
#define READ_BIT          0x80

#define PWR_LN_BOTH   0x0F               /* gyro LN, accel LN */
#define ACCEL_CFG     ((1 << 4) | 9)     /* ±16 g, 100 Hz */
#define GYRO_CFG      ((1 << 4) | 9)     /* ±2000 dps, 100 Hz */
#define ACCEL_LSB_PER_G 2048             /* 32768 / 16 */
#define GYRO_LSB_PER_DPS_X10 164         /* 32768 / 2000 = 16.4 */
#define TEMP_LSB_PER_C_X100 13248        /* Zephyr icm45686_temp_c(): 132.48 LSB/°C, +25 °C */
#define NO_DATA       (-32768)           /* 0x8000: sensor off / no sample yet */

#define IMU_NODE DT_NODELABEL(imu)

static const struct spi_dt_spec imu =
	SPI_DT_SPEC_GET(IMU_NODE, SPI_OP_MODE_CONTROLLER | SPI_WORD_SET(8) | SPI_TRANSFER_MSB);

static bool imu_ok;

static int reg_read(uint8_t reg, uint8_t *buf, size_t len)
{
	uint8_t cmd = reg | READ_BIT;
	const struct spi_buf txb = {.buf = &cmd, .len = 1};
	const struct spi_buf rxb[2] = {{.buf = NULL, .len = 1}, {.buf = buf, .len = len}};
	const struct spi_buf_set tx = {.buffers = &txb, .count = 1};
	const struct spi_buf_set rx = {.buffers = rxb, .count = 2};

	return spi_transceive_dt(&imu, &tx, &rx);
}

static int reg_write(uint8_t reg, uint8_t val)
{
	uint8_t b[2] = {reg & ~READ_BIT, val};
	const struct spi_buf txb = {.buf = b, .len = 2};
	const struct spi_buf_set tx = {.buffers = &txb, .count = 1};

	return spi_write_dt(&imu, &tx);
}

static const char *whoami_hint(uint8_t v)
{
	switch (v) {
	case WHO_AM_I_ICM45686:
		return "ICM-45686";
	case 0xFF:
		return "MISO idle high: nothing answering (power, CS on GPIO8, MISO on GPIO9?)";
	case 0x00:
		return "MISO stuck low (no SCLK on GPIO11? MISO shorted?)";
	default:
		return "unexpected: other InvenSense part, wrong SPI mode, or bit errors";
	}
}

static uint32_t isqrt64(uint64_t x)
{
	uint64_t r = 0, b = (uint64_t)1 << 62;

	while (b > x) {
		b >>= 2;
	}
	while (b) {
		if (x >= r + b) {
			x -= r + b;
			r = (r >> 1) + b;
		} else {
			r >>= 1;
		}
		b >>= 2;
	}
	return (uint32_t)r;
}

static void print_bus_info(void)
{
	const struct rp1_spi_info *in = rp1_spi_get_info(imu.bus);

	if (!in->probed) {
		/* If the console stops right here, the SSI register read stalled. */
		printk("spi0    : first read of SSI registers at 0x%lx ...\n",
		       (unsigned long)in->base);
		rp1_spi_hw_probe(imu.bus);
	}
	printk("spi0    : %s @ 0x%lx, IDR 0x%08x, SSI_VERSION 0x%08x\n",
	       in->ready ? "ready" : "NOT ready", (unsigned long)in->base, in->idr, in->version);
	printk("          CTRLR0 probe 0x%08x -> frame size at bit %u, TX FIFO depth %u\n",
	       in->ctrlr0_probe, in->dfs_shift, in->fifo_depth);
}

int imu_probe(void)
{
	uint8_t v[3] = {0};
	int err;

	imu_ok = false;

	if (!spi_is_ready_dt(&imu)) {
		printk("imu     : FAIL, SPI bus or CS GPIO not ready\n");
		return -ENODEV;
	}
	print_bus_info();

	/* Rung 1: WHO_AM_I. The first transaction also puts the chip in SPI mode. */
	for (int i = 0; i < 3; i++) {
		err = reg_read(REG_WHO_AM_I, &v[i], 1);
		if (err) {
			printk("imu     : FAIL, WHO_AM_I transfer error %d%s\n", err,
			       err == -ETIMEDOUT ? " (SSI FIFO timeout: block not clocked, or "
						   "held in reset?)" : "");
			return err;
		}
	}
	printk("whoami  : 0x%02x 0x%02x 0x%02x (want 0xe9) -> %s\n", v[0], v[1], v[2],
	       whoami_hint(v[2]));
	printk("          SCLK %u Hz if RP1 clk_sys is %u Hz\n",
	       rp1_spi_get_info(imu.bus)->sclk_hz, rp1_spi_get_info(imu.bus)->clock_hz);
	if (v[2] != WHO_AM_I_ICM45686) {
		return -ENODEV;
	}

	/* Rung 2: soft reset, then the chip must still answer. */
	reg_write(REG_MISC2, 0x02);
	k_msleep(2);
	reg_read(REG_WHO_AM_I, &v[0], 1);
	if (v[0] != WHO_AM_I_ICM45686) {
		printk("reset   : FAIL, WHO_AM_I 0x%02x after soft reset\n", v[0]);
		return -EIO;
	}

	/* Rung 3: writes land (MOSI works) — configure, then read back. */
	reg_write(REG_ACCEL_CONFIG0, ACCEL_CFG);
	reg_write(REG_GYRO_CONFIG0, GYRO_CFG);
	reg_write(REG_PWR_MGMT0, PWR_LN_BOTH);
	k_msleep(100); /* gyro start-up */

	uint8_t a, g, p;

	reg_read(REG_ACCEL_CONFIG0, &a, 1);
	reg_read(REG_GYRO_CONFIG0, &g, 1);
	reg_read(REG_PWR_MGMT0, &p, 1);
	bool wr_ok = (a == ACCEL_CFG) && (g == GYRO_CFG) && ((p & 0x0F) == PWR_LN_BOTH);

	printk("config  : ACCEL_CONFIG0 0x%02x GYRO_CONFIG0 0x%02x PWR_MGMT0 0x%02x -> %s\n", a, g,
	       p, wr_ok ? "write/read-back ok" : "FAIL, writes not landing (MOSI on GPIO10?)");
	if (!wr_ok) {
		return -EIO;
	}

	imu_ok = true;
	return imu_sample_print();
}

int imu_sample_print(void)
{
	uint8_t raw[14];
	int16_t s[7];
	int err;

	if (!imu_ok) {
		return -ENODEV;
	}
	err = reg_read(REG_DATA, raw, sizeof(raw));
	if (err) {
		printk("imu     : read error %d\n", err);
		return err;
	}
	for (int i = 0; i < 7; i++) {
		s[i] = (int16_t)sys_get_le16(&raw[2 * i]);
	}
	if (s[0] == NO_DATA || s[3] == NO_DATA) {
		printk("imu     : data registers read 0x8000 (sensor not running yet)\n");
		return -EAGAIN;
	}

	int32_t mg[3], mdps[3];

	for (int i = 0; i < 3; i++) {
		mg[i] = (int32_t)s[i] * 1000 / ACCEL_LSB_PER_G;
		mdps[i] = (int32_t)s[3 + i] * 10000 / GYRO_LSB_PER_DPS_X10;
	}
	int32_t c100 = (int32_t)s[6] * 100 * 100 / TEMP_LSB_PER_C_X100 + 2500;
	uint32_t amag = isqrt64((int64_t)mg[0] * mg[0] + (int64_t)mg[1] * mg[1] +
				(int64_t)mg[2] * mg[2]);

	printk("imu     : a[mg] %6d %6d %6d |a| %4u  g[mdps] %7d %7d %7d  T %d.%02d C\n", mg[0],
	       mg[1], mg[2], amag, mdps[0], mdps[1], mdps[2], c100 / 100, abs(c100 % 100));
	if (amag < 850 || amag > 1150) {
		printk("          |a| not ~1000 mg: moving, or scale/byte order wrong\n");
	}
	return 0;
}

/* ---- shell: imu probe | imu read | imu reg <addr> [value] | imu spi ---- */

static int cmd_probe(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(sh);
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	return imu_probe();
}

static int cmd_read(const struct shell *sh, size_t argc, char **argv)
{
	int n = (argc > 1) ? atoi(argv[1]) : 1;

	for (int i = 0; i < n; i++) {
		imu_sample_print();
		if (i + 1 < n) {
			k_msleep(100);
		}
	}
	return 0;
}

static int cmd_reg(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t reg = (uint8_t)strtoul(argv[1], NULL, 0);
	uint8_t v;
	int err;

	if (argc > 2) {
		err = reg_write(reg, (uint8_t)strtoul(argv[2], NULL, 0));
		if (err) {
			shell_error(sh, "write error %d", err);
			return err;
		}
	}
	err = reg_read(reg, &v, 1);
	if (err) {
		shell_error(sh, "read error %d", err);
		return err;
	}
	shell_print(sh, "reg 0x%02x = 0x%02x", reg, v);
	return 0;
}

static int cmd_spi(const struct shell *sh, size_t argc, char **argv)
{
	const struct rp1_spi_info *in = rp1_spi_get_info(imu.bus);

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	print_bus_info();
	shell_print(sh, "transfers %u, timeouts %u, last SCLK %u Hz", in->transfers, in->timeouts,
		    in->sclk_hz);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(imu_cmds,
	SHELL_CMD(probe, NULL, "Re-run the WHO_AM_I / reset / config ladder", cmd_probe),
	SHELL_CMD_ARG(read, NULL, "Print N samples, 100 ms apart: read [N]", cmd_read, 1, 1),
	SHELL_CMD_ARG(reg, NULL, "Read (or write then read) a register: reg <addr> [value]",
		      cmd_reg, 2, 1),
	SHELL_CMD(spi, NULL, "RP1 SPI0 controller info and counters", cmd_spi),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(imu, &imu_cmds, "ICM-45686 on RP1 SPI0", NULL);
