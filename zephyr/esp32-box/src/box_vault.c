/*
 * box_vault.c — see box_vault.h. The record logic follows zephyr/ap-hal-zephyr-cm5 src/vault_feed.c (itself
 * vault2_service's), without what the box does not have yet: no CLOCK (no UTC until a GPS), no landing lock (it needs
 * gps_raw rows), no audio, no ArduPilot to ask rates of (the box sends its streams at the collector's rates, above
 * V2_RATES, and the gate picks).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "box_vault.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/printk.h>

#include "aerovault_layout_box.h"
#include "aerovault_ring.h"
#include "vault_mav.h"

#define BLK            (AV_PAGE * AV_PAGES_PER_BLOCK)  /* 128 KiB */
#define FLUSH_AGE_US   250000                          /* vault2_service FLUSH_AGE_S */
#define LAYOUT_EVERY_S 600
#define IMU_HZ         400
#define IMU_PER_REC    32                              /* 392-byte records: under one sector body */
#define MIN_GOOD       4                               /* vault2_service.parse_region */

/* ── the chip: a file, as vault2_nand.FileNand ─────────────────────────────────────────────────────────────── */
static struct fs_file_t cf;
static char cpath[64];
static uint32_t nblocks;
static struct av_guard guard;   /* vault2_nand.MtdNand's refusals: program only what this boot erased, each page once */
static uint8_t ffpage[AV_PAGE];

static int at(uint64_t off)
{
	return fs_seek(&cf, (off_t)off, FS_SEEK_SET);
}

static int f_erase(void *ctx, uint32_t b)
{
	(void)ctx;
	if (b >= nblocks) {
		return -EINVAL;
	}
	int err = at((uint64_t)b * BLK);

	for (int p = 0; !err && p < AV_PAGES_PER_BLOCK; p++) {   /* FileNand.erase: 0xFF over the block */
		err = fs_write(&cf, ffpage, AV_PAGE) == AV_PAGE ? 0 : -EIO;
	}
	if (!err) {
		av_guard_erased(&guard, b);
	}
	return err;
}

static int f_program(void *ctx, uint32_t page, const uint8_t *d)
{
	(void)ctx;
	if (page >= nblocks * AV_PAGES_PER_BLOCK) {
		return -EINVAL;
	}
	int err = av_guard_check_program(&guard, page);

	if (err) {
		return err;
	}
	err = at((uint64_t)page * AV_PAGE);
	if (!err) {
		err = fs_write(&cf, d, AV_PAGE) == AV_PAGE ? 0 : -EIO;
	}
	if (!err) {
		err = fs_sync(&cf);     /* a programmed page is on the card: the ring is the copy that survives a cut */
	}
	return err;
}

static int f_read(void *ctx, uint32_t page, uint8_t *d)
{
	(void)ctx;
	if (page >= nblocks * AV_PAGES_PER_BLOCK) {
		return -EINVAL;
	}
	int err = at((uint64_t)page * AV_PAGE);

	if (!err) {
		ssize_t n = fs_read(&cf, d, AV_PAGE);

		if (n < 0) {
			return (int)n;
		}
		memset(d + n, 0xFF, AV_PAGE - (size_t)n);       /* FileNand.read_page: ljust with 0xFF */
	}
	return err;
}

static uint32_t crc(const uint8_t *d, size_t n)
{
	return crc32_ieee(d, n);
}

static const struct av_nand file_nand = {NULL, f_erase, f_program, f_read, crc};

/* the file exists with the right size, or is created erased (FileNand's create); another size is refused */
static int chip_open(const char *root)
{
	char dir[48];
	struct fs_dirent e;

	nblocks = CONFIG_BOX_VAULT_BLOCKS;
	memset(ffpage, 0xFF, sizeof(ffpage));
	snprintf(dir, sizeof(dir), "%s/vault", root);
	fs_mkdir(dir);
	snprintf(cpath, sizeof(cpath), "%s/chip.bin", dir);
	bool exists = fs_stat(cpath, &e) == 0;

	if (exists && e.size != (size_t)nblocks * BLK) {
		printk("vault: %s is %u B, not %u blocks of %u B: refusing it\n", cpath, (unsigned)e.size, nblocks, BLK);
		return -EFBIG;
	}
	fs_file_t_init(&cf);
	int err = fs_open(&cf, cpath, FS_O_CREATE | FS_O_RDWR);

	if (err) {
		return err;
	}
	if (!exists) {
		printk("vault: creating %s, %u blocks (%u KiB) erased\n", cpath, nblocks, nblocks * BLK / 1024);
		for (uint32_t p = 0; p < nblocks * AV_PAGES_PER_BLOCK; p++) {
			if (fs_write(&cf, ffpage, AV_PAGE) != AV_PAGE) {
				fs_close(&cf);
				return -EIO;
			}
		}
		fs_sync(&cf);
	}
	av_guard_reset(&guard);
	return 0;
}

/* ── the writer ─────────────────────────────────────────────────────────────────────────────────────────────── */
static struct av_writer w;
static uint16_t good[CONFIG_BOX_VAULT_BLOCKS];      /* a file has no bad blocks: 0..n-1 */
static uint32_t n_good;
static uint8_t page_buf[AV_PAGE];
static struct vm_feed mav;
static bool on, failed_said;
static char run_json[600];
static int64_t next_s, t_layout;

static void put(uint8_t type, int64_t t_us, const void *p, size_t len)
{
	if (!on) {
		return;
	}
	if (av_writer_add(&w, type, t_us, p, len, t_us) && !failed_said) {
		failed_said = true;
		printk("vault: WRITER FAILED (err %d): nothing more is written\n", w.err);
	}
}

static void event(const char *json, int64_t t_us)
{
	put(AV_T_EVENT, t_us, json, strlen(json));
}

static void on_row(void *ctx, uint8_t rtype, int64_t t_us, const uint8_t *p, size_t len)
{
	(void)ctx;
	put(rtype, t_us, p, len);
}

static void layout(int64_t now)
{
	static char l[AV_BOX_LAYOUT_HEAD_LEN + sizeof(run_json) + 100];
	int n = snprintf(l, sizeof(l), "%s,\"run\":%s,\"clock\":\"zephyr: the box's sensor time, microseconds\"}",
			 av_box_layout_head, run_json);

	put(AV_T_LAYOUT, now, l, (size_t)n);
}

/* ── IMU: records of up to 32 samples on the 400 Hz grid (step 1), contiguous ───────────────────────────────── */
static uint8_t rec[8 + IMU_PER_REC * 12];
static uint32_t rec_n, rec_first;
static int64_t rec_t;

static void imu_close(void)
{
	if (rec_n) {
		uint16_t step = 1, n = (uint16_t)rec_n;

		memcpy(rec, &rec_first, 4);     /* <IHH, little-endian */
		memcpy(rec + 4, &step, 2);
		memcpy(rec + 6, &n, 2);
		put(AV_T_IMU, rec_t, rec, 8 + rec_n * 12);
		rec_n = 0;
	}
}

void box_vault_imu(uint32_t index, const int16_t v[6], int64_t t_us)
{
	if (!on) {
		return;
	}
	if (rec_n && index != rec_first + rec_n) {
		imu_close();    /* a hole: a record's samples are contiguous on the grid */
	}
	if (!rec_n) {
		rec_first = index;
		rec_t = t_us;
	}
	memcpy(&rec[8 + rec_n * 12], v, 12);
	if (++rec_n == IMU_PER_REC) {
		imu_close();
	}
}

void box_vault_mavlink(const uint8_t *frames, size_t len, int64_t now_us)
{
	if (on) {
		vm_feed_bytes(&mav, frames, len, now_us);
	}
}

void box_vault_tick(int64_t now)
{
	if (!on) {
		return;
	}
	if (now >= next_s) {
		next_s += 1000000;
		if (now - t_layout >= LAYOUT_EVERY_S * 1000000LL) {
			t_layout = now;
			layout(now);
		}
		struct vm_health h = {0};       /* temp, cpu, 5 V, throttled: none on the box yet -> None -> 0 */
		uint8_t row[VM_ROW_MAX];
		int n = vm_health_row(row, &h);

		if (n > 0) {
			put(VM_T_ROWS0 + VM_HEALTH, now, row, (size_t)n);
		}
	}
	if (av_writer_age_reached(&w, now, FLUSH_AGE_US)) {
		imu_close();
		if (av_writer_flush(&w, now) && !failed_said) {
			failed_said = true;
			printk("vault: WRITER FAILED (flush %d)\n", w.err);
		}
	}
}

int box_vault_open(const char *root, int64_t now)
{
	static struct av_survey sv;
	int err = chip_open(root);

	if (err) {
		printk("vault: OFF, chip %s: %d\n", cpath, err);
		return err;
	}
	n_good = nblocks;       /* a file has no bad blocks */
	for (uint32_t b = 0; b < n_good; b++) {
		good[b] = (uint16_t)b;
	}
	if (n_good < MIN_GOOD || n_good > AV_MAX_BLOCKS) {
		printk("vault: OFF, %u blocks (needs %u..%u)\n", n_good, MIN_GOOD, AV_MAX_BLOCKS);
		fs_close(&cf);
		return -EINVAL;
	}
	err = av_survey_head(&file_nand, good, n_good, page_buf, &sv);
	if (err || sv.read_errors) {
		printk("vault: OFF, survey failed (%d, %u read errors)\n", err, sv.read_errors);
		fs_close(&cf);
		return err ? err : -EIO;
	}
	if (sv.blocks[AV_BLK_OTHER]) {
		printk("vault: REFUSING %s: %u blocks hold data that is not v2 (first %u)\n", cpath,
		       sv.blocks[AV_BLK_OTHER], sv.first_other);
		fs_close(&cf);
		return -EEXIST;
	}
	uint64_t k0 = sv.found ? sv.resume_k : 0;
	uint32_t s0 = sv.found ? sv.resume_seq : 0;

	err = av_writer_init(&w, &file_nand, good, n_good, k0, s0);
	if (err) {
		printk("vault: OFF, writer init %d\n", err);
		fs_close(&cf);
		return err;
	}
	snprintf(run_json, sizeof(run_json),
		 "{\"id\":\"box-%08x\",\"source\":\"box (synthetic IMU, EKF3)\",\"region\":[0,%u],\"start_sector\":%llu,"
		 "\"start_seq\":%u,\"append\":%s,\"imu_hz\":%d,\"flush_age_s\":0.25,\"chip\":\"file %s\",\"good_blocks\":%u,"
		 "\"writer\":\"esp32-box box_vault.c\"}",
		 s0, n_good, (unsigned long long)k0, s0, sv.found ? "true" : "false", IMU_HZ, cpath, n_good);
	vm_feed_init(&mav, on_row, NULL, NULL);
	rec_n = 0;
	failed_said = false;
	on = true;
	layout(now);
	char ev[sizeof(run_json) + 32];

	snprintf(ev, sizeof(ev), "{\"kind\":\"v2_start\",%s", run_json + 1);
	event(ev, now);
	event("{\"kind\":\"imu_header\",\"rate_hz\":400.0,\"step\":1,\"kept_hz\":400.000,\"accel_lsb_per_g\":2048,"
	      "\"gyro_lsb_per_dps\":16.4,\"rate_from\":\"the synthetic feed's own 400 Hz\"}", now);
	next_s = now + 1000000;
	t_layout = now;
	printk("vault: recording to %s, %u blocks, seq %u%s\n", cpath, n_good, s0, sv.found ? " (appending)" : "");
	return 0;
}

int box_vault_close(int64_t now)
{
	if (!on) {
		return -EALREADY;
	}
	imu_close();
	int err = av_writer_flush(&w, now);

	on = false;
	err |= fs_sync(&cf);
	err |= fs_close(&cf);
	return err;
}

bool box_vault_on(void)
{
	return on;
}
const char *box_vault_path(void)
{
	return cpath;
}
uint32_t box_vault_blocks(void)
{
	return nblocks;
}
void box_vault_stats(uint32_t *records, uint32_t *pages, uint32_t *seq, int *err)
{
	*records = w.st.records;
	*pages = w.st.pages;
	*seq = w.seq;
	*err = w.err;
}
