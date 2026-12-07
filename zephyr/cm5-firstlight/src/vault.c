/*
 * W25N01GV AeroVault NAND over RP1 SPI3 — bring-up probe and shell.
 *
 * The NAND driver itself is Zephyr's upstream drivers/flash/spi_nand.c
 * (compatible jedec,spi-nand), running over the polled RP1 SPI driver. This
 * file only:
 *   1. talks to the chip over raw SPI first (JEDEC ID, status registers, the
 *      BUF read-mode bit) so a dead or wrong part is named precisely;
 *   2. then calls device_init() on the deferred NAND device (reset, ONFI
 *      parameter page, unlock, bad-block table scan of all 1024 blocks);
 *   3. reports bad blocks and what the chip holds — read-only;
 *   4. offers an opt-in destructive self-test that refuses any block that is
 *      not fully erased, so it can never overwrite AeroVault flight data.
 *
 * W25N01GV facts used here (Winbond datasheet rev L; measured on the Flash 5
 * Click 2026-09-16, linux/aerovault-spi/RESULTS-2026-09-16.md):
 *   9Fh + dummy -> EF AA 21.  0Fh <addr> reads, 1Fh <addr> <val> writes a
 *   status register: A0h protection (0x7C = all blocks locked, the power-up
 *   default), B0h config (OTP-L 7, OTP-E 6, SR1-L 5, ECC-E 4, BUF 3), C0h
 *   status (LUT-F 6, ECC-1 5, ECC-0 4, P-FAIL 3, E-FAIL 2, WEL 1, BUSY 0).
 *   BUF=1 is buffer-read mode (IG parts' default, and what Zephyr's driver
 *   assumes: its reads send a column address); BUF=0 is continuous-read mode
 *   (IT parts' default), where the column address is ignored.
 *
 * AeroVault v2 layout: src/aerovault_fmt.h, taken from ChrisAerosense/aeronode
 * scripts/vault2/vault2.py (sync EB 90, seq, base time, first-record offset,
 * 492-byte body, zlib CRC32 over bytes 0..507), host-tested in
 * tests/aerovault_fmt/. Sectors are judged exactly as the boxes judge them:
 * survey() per block, sector_header() (sync + CRC) per sector, find_head().
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/shell/shell.h>
#include <stdarg.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/crc.h>

#include "vault.h"
#include "vault_ring.h"
#include "aerovault_fmt.h"
#include "../drivers/spi_rp1_poll.h"

#define VAULT_NODE DT_NODELABEL(vault)

/*
 * Every line this file prints goes through vault_print_hook(), whole lines only. The default prints it on the
 * console; the ArduPlane image (ap-hal-zephyr-cm5 vault_feed.c), whose console is MAVLink, sends it as STATUSTEXT
 * instead (a printk there would land inside MAVLink frames).
 */
__weak void vault_print_hook(const char *line)
{
	printk("%s\n", line);
}

static void vlog(const char *fmt, ...)
{
	static char line[200];
	static size_t n;
	char tmp[200];
	va_list ap;

	va_start(ap, fmt);
	int k = vsnprintk(tmp, sizeof(tmp), fmt, ap);

	va_end(ap);
	for (int i = 0; i < k && i < (int)sizeof(tmp) - 1; i++) {
		if (tmp[i] == '\n' || n == sizeof(line) - 1) {
			line[n] = 0;
			vault_print_hook(line);
			n = 0;
			if (tmp[i] == '\n') {
				continue;
			}
		}
		line[n++] = tmp[i];
	}
}

#define PAGE_SIZE      DT_PROP(VAULT_NODE, write_block_size)
#define BLOCK_SIZE     DT_PROP(VAULT_NODE, erase_block_size)
#define FLASH_SIZE     DT_PROP(VAULT_NODE, size_bytes)
#define PAGES_PER_BLK  (BLOCK_SIZE / PAGE_SIZE)
#define NUM_BLOCKS     (FLASH_SIZE / BLOCK_SIZE)

#define CMD_READ_ID    0x9F
#define CMD_GET_FEAT   0x0F
#define CMD_SET_FEAT   0x1F
#define REG_PROT       0xA0
#define REG_CONF       0xB0
#define REG_STAT       0xC0
#define CONF_BUF       BIT(3)
#define CONF_ECC_E     BIT(4)
#define CONF_OTP_E     BIT(6)

static const struct spi_dt_spec raw =
	SPI_DT_SPEC_GET(VAULT_NODE, SPI_OP_MODE_CONTROLLER | SPI_WORD_SET(8) | SPI_TRANSFER_MSB);
static const struct device *const nand = DEVICE_DT_GET(VAULT_NODE);

static uint8_t page_a[PAGE_SIZE];
static uint8_t page_b[PAGE_SIZE] __maybe_unused; /* the shell's self-test only */
static bool vault_ok;

/* ---- raw SPI, before (and beside) the NAND driver ---- */

static int raw_read(const uint8_t *cmd, size_t cmd_len, uint8_t *out, size_t out_len)
{
	const struct spi_buf txb = {.buf = (void *)cmd, .len = cmd_len};
	const struct spi_buf rxb[2] = {{.buf = NULL, .len = cmd_len}, {.buf = out, .len = out_len}};
	const struct spi_buf_set tx = {.buffers = &txb, .count = 1};
	const struct spi_buf_set rx = {.buffers = rxb, .count = 2};

	return spi_transceive_dt(&raw, &tx, &rx);
}

static int get_feat(uint8_t reg, uint8_t *val)
{
	const uint8_t cmd[2] = {CMD_GET_FEAT, reg};

	return raw_read(cmd, sizeof(cmd), val, 1);
}

static int set_feat(uint8_t reg, uint8_t val)
{
	uint8_t cmd[3] = {CMD_SET_FEAT, reg, val};
	const struct spi_buf txb = {.buf = cmd, .len = sizeof(cmd)};
	const struct spi_buf_set tx = {.buffers = &txb, .count = 1};

	return spi_write_dt(&raw, &tx);
}

static int read_status_regs(uint8_t sr[3])
{
	int err = get_feat(REG_PROT, &sr[0]);

	err = err ? err : get_feat(REG_CONF, &sr[1]);
	return err ? err : get_feat(REG_STAT, &sr[2]);
}

static void print_status_regs(const char *when, const uint8_t sr[3])
{
	vlog("status  : %s SR-1(A0) 0x%02x%s  SR-2(B0) 0x%02x [BUF=%d ECC-E=%d OTP-E=%d]  "
	       "SR-3(C0) 0x%02x [BUSY=%d LUT-F=%d]\n",
	       when, sr[0], sr[0] == 0x7C ? " (all locked)" : (sr[0] == 0 ? " (unlocked)" : ""),
	       sr[1], !!(sr[1] & CONF_BUF), !!(sr[1] & CONF_ECC_E), !!(sr[1] & CONF_OTP_E), sr[2],
	       sr[2] & 1, !!(sr[2] & BIT(6)));
}

/* ---- helpers on top of the NAND driver ---- */

static bool block_is_bad(uint32_t blk)
{
	off_t off = (off_t)blk * BLOCK_SIZE;
	enum flash_block_status st = FLASH_BLOCK_GOOD;

	if (flash_ex_op(nand, FLASH_EX_OP_IS_BAD_BLOCK, (uintptr_t)&off, &st) != 0) {
		return true; /* can't tell -> treat as bad, never write it */
	}
	return st == FLASH_BLOCK_BAD;
}

static uint32_t count_bad(bool list)
{
	uint32_t n = 0;

	for (uint32_t b = 0; b < NUM_BLOCKS; b++) {
		if (block_is_bad(b)) {
			if (list) {
				vlog("%s%u", n ? ", " : "          bad: ", b);
			}
			n++;
		}
	}
	if (list && n) {
		vlog("\n");
	}
	return n;
}

static const char *const sect_name[] = {"erased", "v2-ok", "v2-BAD-CRC", "other"};
static const char *const blk_name[] = {"erased", "v2", "other"};

static enum av_kind parse_sector(const uint8_t *sec, struct av_hdr *h)
{
	return av_parse(sec, h, crc32_ieee);
}

static __maybe_unused bool all_ff(const uint8_t *p, size_t n) /* the shell only */
{
	for (size_t i = 0; i < n; i++) {
		if (p[i] != 0xFF) {
			return false;
		}
	}
	return true;
}

static uint32_t us_since(uint32_t cyc0)
{
	return k_cyc_to_us_floor32(k_cycle_get_32() - cyc0);
}

/* ---- boot-time probe ---- */

int vault_probe(void)
{
	uint8_t id[3] = {0}, sr[3] = {0};
	int err;

	vault_ok = false;

	if (!spi_is_ready_dt(&raw)) {
		vlog("vault   : FAIL, SPI3 bus or CS GPIO not ready\n");
		return -ENODEV;
	}
	rp1_spi_print_info(raw.bus, "spi3");

	/* Rung 1: JEDEC ID over raw SPI. */
	const uint8_t rdid[2] = {CMD_READ_ID, 0x00};

	err = raw_read(rdid, sizeof(rdid), id, sizeof(id));
	if (err) {
		vlog("vault   : FAIL, READ ID transfer error %d\n", err);
		return err;
	}
	bool id_ok = id[0] == 0xEF && id[1] == 0xAA && id[2] == 0x21;

	vlog("jedec   : %02x %02x %02x (want ef aa 21) -> %s\n", id[0], id[1], id[2],
	       id_ok ? "Winbond W25N01GV"
	       : (id[0] == 0xFF && id[1] == 0xFF) ? "MISO idle high: nothing answering "
						    "(power, CS pin 7, MISO pin 29?)"
	       : (id[0] == 0 && id[1] == 0) ? "MISO stuck low (SCLK pin 26? short?)"
					    : "wrong part, or bit errors");
	if (!id_ok) {
		return -ENODEV;
	}

	/* Rung 2: status registers, and the read mode Zephyr's driver depends on. */
	err = read_status_regs(sr);
	if (err) {
		vlog("vault   : FAIL, status read error %d\n", err);
		return err;
	}
	print_status_regs("boot ", sr);
	if (!(sr[1] & CONF_BUF)) {
		vlog("          BUF=0: continuous-read (IT-type) part. Setting BUF=1, because "
		       "Zephyr's driver sends column addresses.\n");
		set_feat(REG_CONF, sr[1] | CONF_BUF);
	}

	/* Rung 3: hand the part to Zephyr's SPI-NAND driver. */
	vlog("nand    : device_init (reset, ONFI page, unlock, bad-block scan of %u blocks) ...\n",
	       NUM_BLOCKS);
	uint32_t t0 = k_cycle_get_32();

	err = device_init(nand);
	uint32_t init_ms = us_since(t0) / 1000;

	if (err) {
		vlog("nand    : FAIL, device_init %d after %u ms (%s)\n", err, init_ms,
		       err == -ENOSPC ? "no valid ONFI parameter page"
		       : err == -EINVAL ? "JEDEC ID mismatch at driver reset"
		       : err == -ETIMEDOUT ? "chip stayed BUSY / SPI timeout"
					  : "see driver log above");
		return err;
	}
	vlog("nand    : ready in %u ms, %u MiB, %u-byte pages, %u-KiB blocks\n", init_ms,
	       FLASH_SIZE >> 20, PAGE_SIZE, BLOCK_SIZE >> 10);

	/* The driver resets the chip; make sure buffer mode and normal array access survived. */
	read_status_regs(sr);
	print_status_regs("after", sr);
	if (!(sr[1] & CONF_BUF) || (sr[1] & CONF_OTP_E)) {
		vlog("          FAIL: BUF=0 or OTP-E=1 after init — the bad-block table and every "
		       "read are suspect. IT-type parts are not supported by this probe.\n");
		return -EIO;
	}

	/* Rung 4: bad blocks (from the driver's cached table). */
	uint32_t bad = count_bad(true);

	vlog("bad     : %u of %u blocks (datasheet allows up to 20; spare pool is the margin)\n",
	       bad, NUM_BLOCKS);

	/* Rung 5: read one page of the first good block, timed; say what's on it. */
	uint32_t blk = 0;

	while (blk < NUM_BLOCKS && block_is_bad(blk)) {
		blk++;
	}
	t0 = k_cycle_get_32();
	err = flash_read(nand, (off_t)blk * BLOCK_SIZE, page_a, PAGE_SIZE);
	uint32_t rd_us = us_since(t0);

	if (err) {
		vlog("read    : FAIL, block %u page 0 error %d%s\n", blk, err,
		       err == -EBADMSG ? " (uncorrectable ECC)" : "");
		return err;
	}
	struct av_hdr h0 = {0};
	bool have_h0 = false;
	enum av_kind k[AV_SECTORS_PER_PAGE];

	for (int i = 0; i < AV_SECTORS_PER_PAGE; i++) {
		struct av_hdr h;

		k[i] = parse_sector(&page_a[i * AV_SECTOR], &h);
		if (k[i] == AV_VALID && !have_h0) {
			h0 = h;
			have_h0 = true;
		}
	}
	vlog("read    : block %u page 0 in %u us (%u KiB/s); block is %s; sectors: %s %s %s %s\n",
	       blk, rd_us, rd_us ? (uint32_t)((uint64_t)PAGE_SIZE * 1000000 / rd_us / 1024) : 0,
	       blk_name[av_survey_page(page_a)], sect_name[k[0]], sect_name[k[1]], sect_name[k[2]],
	       sect_name[k[3]]);
	if (have_h0) {
		vlog("          first valid sector: seq %u, base %lld us, first-record offset %u\n",
		       h0.seq, (long long)h0.base_us, h0.first);
	}

	vault_ok = true;
	return 0;
}

bool vault_up(void)
{
	return vault_ok;
}

const struct device *vault_dev(void)
{
	return nand;
}

bool vault_block_is_bad(uint32_t block)
{
	return block_is_bad(block);
}

#ifdef CONFIG_SHELL
/* ---- shell ---- */

static int cmd_info(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t sr[3];
	const struct rp1_spi_info *in = rp1_spi_get_info(raw.bus);

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	rp1_spi_print_info(raw.bus, "spi3");
	shell_print(sh, "transfers %u, bytes %llu, timeouts %u, last SCLK %u Hz", in->transfers,
		    (unsigned long long)in->bytes, in->timeouts, in->sclk_hz);
	if (read_status_regs(sr) == 0) {
		print_status_regs("now  ", sr);
	}
	if (!device_is_ready(nand)) {
		shell_print(sh, "nand driver not ready ('vault probe' to retry the ladder)");
		return 0;
	}
	shell_print(sh, "bad blocks: %u", count_bad(true));
	return 0;
}

static int cmd_probe(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(sh);
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (device_is_ready(nand)) {
		shell_print(sh, "nand already initialised; re-run of the raw rungs only is not "
				"implemented — reboot to repeat the full ladder");
		return 0;
	}
	return vault_probe();
}

/*
 * The boxes' own start-up view of the whole chip, read-only: survey + find_head,
 * now through the same host-tested code the ring writer uses (src/aerovault_ring.c,
 * via vault_ring.c). `ring head <lo>:<hi>` does the same for one region.
 */
static int cmd_scan(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	return vault_ring_head(sh, 0, NUM_BLOCKS);
}

static int cmd_dump(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t page = strtoul(argv[1], NULL, 0);
	uint32_t off = argc > 2 ? strtoul(argv[2], NULL, 0) : 0;
	uint32_t len = argc > 3 ? strtoul(argv[3], NULL, 0) : 64;
	int err;

	if (!vault_ok || page >= FLASH_SIZE / PAGE_SIZE || off >= PAGE_SIZE) {
		shell_error(sh, "vault not up, or page/offset out of range");
		return -EINVAL;
	}
	len = MIN(len, PAGE_SIZE - off);
	err = flash_read(nand, (off_t)page * PAGE_SIZE, page_a, PAGE_SIZE);
	if (err) {
		shell_error(sh, "read error %d%s", err, err == -EBADMSG ? " (uncorrectable ECC)" : "");
		return err;
	}
	shell_hexdump(sh, &page_a[off], len);
	return 0;
}

static void fill_pattern(uint8_t *p, uint32_t blk, uint32_t pg)
{
	/* Different on every page and block, so a page landing in the wrong place shows. */
	uint32_t x = 0x9E3779B9u ^ (blk << 8) ^ pg;

	for (int i = 0; i < PAGE_SIZE; i++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		p[i] = (uint8_t)x;
	}
}

/*
 * vault selftest <block> [count] yes
 * Per block: refuse unless good AND every page reads fully erased; erase;
 * verify erased (scar: "erase OK but non-0xFF left"); program all 64 pages;
 * read back and compare (scar: every odd page silently skipped); erase again.
 * A smoke test, not acceptance: the 2026-09-16 lesson is that 64 pages passed
 * at settings that later corrupted data — acceptance is thousands of pages
 * with the bad-block count checked either side.
 */
static int cmd_selftest(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t first = strtoul(argv[1], NULL, 0);
	uint32_t count = 1;

	if (argc == 4) {
		count = strtoul(argv[2], NULL, 0);
	}
	if (strcmp(argv[argc - 1], "yes") != 0) {
		shell_error(sh, "destructive: append 'yes'  (vault selftest <block> [count] yes)");
		return -EINVAL;
	}
	if (!vault_ok || first >= NUM_BLOCKS || count == 0 || first + count > NUM_BLOCKS) {
		shell_error(sh, "vault not up, or block range out of range");
		return -EINVAL;
	}

	uint32_t bad_before = count_bad(false);
	uint32_t tested = 0, refused = 0, failed = 0;
	uint64_t er_us = 0, pr_us = 0, rd_us = 0;

	for (uint32_t b = first; b < first + count; b++) {
		const off_t base = (off_t)b * BLOCK_SIZE;
		uint32_t t0, mism = 0, odd = 0;
		int err = 0;

		if (block_is_bad(b)) {
			shell_print(sh, "block %u: bad, skipped", b);
			refused++;
			continue;
		}
		/* Never touch data: every page must already be erased. */
		bool erased = true;

		for (uint32_t pg = 0; pg < PAGES_PER_BLK && erased; pg++) {
			err = flash_read(nand, base + pg * PAGE_SIZE, page_a, PAGE_SIZE);
			erased = (err == 0) && all_ff(page_a, PAGE_SIZE);
		}
		if (!erased) {
			shell_print(sh, "block %u: REFUSED, holds data (or read error %d) — pick an "
				    "erased block ('vault scan')", b, err);
			refused++;
			continue;
		}

		t0 = k_cycle_get_32();
		err = flash_erase(nand, base, BLOCK_SIZE);
		er_us += us_since(t0);
		for (uint32_t pg = 0; pg < PAGES_PER_BLK && !err; pg++) {
			err = flash_read(nand, base + pg * PAGE_SIZE, page_a, PAGE_SIZE);
			if (!err && !all_ff(page_a, PAGE_SIZE)) {
				shell_print(sh, "block %u: erase returned OK but page %u not 0xFF", b, pg);
				err = -EIO;
			}
		}
		for (uint32_t pg = 0; pg < PAGES_PER_BLK && !err; pg++) {
			fill_pattern(page_b, b, pg);
			t0 = k_cycle_get_32();
			err = flash_write(nand, base + pg * PAGE_SIZE, page_b, PAGE_SIZE);
			pr_us += us_since(t0);
		}
		for (uint32_t pg = 0; pg < PAGES_PER_BLK && !err; pg++) {
			fill_pattern(page_b, b, pg);
			t0 = k_cycle_get_32();
			err = flash_read(nand, base + pg * PAGE_SIZE, page_a, PAGE_SIZE);
			rd_us += us_since(t0);
			if (!err && memcmp(page_a, page_b, PAGE_SIZE) != 0) {
				mism++;
				odd += pg & 1;
				if (all_ff(page_a, PAGE_SIZE)) {
					shell_print(sh, "block %u page %u: still erased (write lost)", b,
						    pg);
				}
			}
		}
		int err2 = flash_erase(nand, base, BLOCK_SIZE); /* leave it clean */

		tested++;
		if (err || mism || err2) {
			failed++;
			shell_print(sh, "block %u: FAIL err %d, %u/%u pages wrong (%u odd), "
				    "final erase %d", b, err, mism, PAGES_PER_BLK, odd, err2);
		} else {
			shell_print(sh, "block %u: ok, %u pages", b, PAGES_PER_BLK);
		}
	}

	uint32_t bad_after = count_bad(false);
	uint64_t pages = (uint64_t)tested * PAGES_PER_BLK;

	shell_print(sh, "tested %u, failed %u, refused/skipped %u; bad blocks %u -> %u (cached "
		    "table: the driver does not mark blocks bad on its own)",
		    tested, failed, refused, bad_before, bad_after);
	if (pages) {
		shell_print(sh, "erase avg %llu us/block; program %llu KiB/s; read %llu KiB/s",
			    er_us / tested, pr_us ? pages * PAGE_SIZE * 1000000 / pr_us / 1024 : 0,
			    rd_us ? pages * PAGE_SIZE * 1000000 / rd_us / 1024 : 0);
	}
	return failed ? -EIO : 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(vault_cmds,
	SHELL_CMD(info, NULL, "SPI3 controller, status registers, bad blocks", cmd_info),
	SHELL_CMD(probe, NULL, "Run the boot ladder (if the NAND driver isn't up yet)", cmd_probe),
	SHELL_CMD(scan, NULL, "The boxes' survey + find_head, read-only: v2/erased/other, CRC, head",
		  cmd_scan),
	SHELL_CMD_ARG(dump, NULL, "Hexdump a page: dump <page> [offset] [len]", cmd_dump, 2, 2),
	SHELL_CMD_ARG(selftest, NULL,
		      "DESTRUCTIVE erase/program/verify on erased blocks only: "
		      "selftest <block> [count] yes",
		      cmd_selftest, 3, 1),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(vault, &vault_cmds, "W25N01GV AeroVault NAND on RP1 SPI3", NULL);
#endif /* CONFIG_SHELL */
