/*
 * AeroVault v2 ring on the CM5: src/aerovault_ring.c (the host-tested port of
 * vault2.py's page_mode Writer, find_head and read_ring) on Zephyr's
 * jedec,spi-nand driver, plus the `ring` shell command.
 *
 *   ring head [lo:hi]                    survey + find_head, read-only
 *   ring rec <lo:hi> <seconds> [append] yes
 *                                        DESTRUCTIVE within the region: record a
 *                                        v2 run (LAYOUT, start/stop EVENTs, IMU
 *                                        at 100 Hz in 20 ms records), exactly as
 *                                        vault2_service's writer loop drives a
 *                                        Writer: 250 ms age flush, flush at stop
 *   ring read [lo:hi]                    walk the ring in order and decode it
 *
 * `ring rec` keeps vault2_service's refusals: fewer than 4 good blocks; any
 * block that is neither erased nor v2 ("other": v1's rings, a self-test
 * pattern, anything); an earlier v2 run unless 'append' (it then continues
 * after it, as --append does, and overwrites the oldest block when it wraps).
 * Programs go through av_guard: never into a block this run did not erase,
 * never a page twice (vault2_nand.MtdNand's refusals).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include "vault.h"
#include "vault_ring.h"
#include "imu.h"
#include "aerovault_ring.h"
#include "aerovault_layout.h"

#define VAULT_NODE    DT_NODELABEL(vault)
#define PAGE_SIZE     DT_PROP(VAULT_NODE, write_block_size)
#define BLOCK_SIZE    DT_PROP(VAULT_NODE, erase_block_size)
#define NUM_BLOCKS    (DT_PROP(VAULT_NODE, size_bytes) / BLOCK_SIZE)
BUILD_ASSERT(PAGE_SIZE == AV_PAGE && BLOCK_SIZE / PAGE_SIZE == AV_PAGES_PER_BLOCK,
	     "AeroVault v2 needs 2 KiB pages, 64 a block (W25N01GV / W25N02KV)");
BUILD_ASSERT(NUM_BLOCKS <= AV_MAX_BLOCKS);

#define FLUSH_AGE_US    250000  /* vault2_service FLUSH_AGE_S = 0.25 */
#define IMU_HZ          100
#define IMU_BLOCK       2       /* samples a record: 20 ms, vault2_service's IMU block */
#define STATUS_EVERY_US 5000000
#define MIN_GOOD        4       /* vault2_service.parse_region */

static struct av_guard guard;
static struct av_writer w;
static uint16_t good[NUM_BLOCKS];
static uint8_t ring_page[AV_PAGE];
static uint8_t carry[4096];

static struct {
	uint32_t erases, programs;
	uint64_t erase_us, prog_us;
	uint32_t erase_max_us, prog_max_us;
} fst;

static int64_t now_us(void)
{
	return (int64_t)k_cyc_to_us_floor64(k_cycle_get_64());
}

static uint32_t crc(const uint8_t *d, size_t n)
{
	return crc32_ieee(d, n);
}

/* ---- the chip, as aerovault_ring.c sees it ---- */

static int f_erase(void *ctx, uint32_t b)
{
	int64_t t0 = now_us();
	int err = flash_erase(vault_dev(), (off_t)b * BLOCK_SIZE, BLOCK_SIZE);
	uint32_t us = (uint32_t)(now_us() - t0);

	ARG_UNUSED(ctx);
	fst.erases++;
	fst.erase_us += us;
	fst.erase_max_us = MAX(fst.erase_max_us, us);
	if (!err) {
		av_guard_erased(&guard, b);
	}
	return err;
}

static int f_program(void *ctx, uint32_t page, const uint8_t *d)
{
	int err = av_guard_check_program(&guard, page);

	ARG_UNUSED(ctx);
	if (err) {
		return err;
	}
	int64_t t0 = now_us();

	err = flash_write(vault_dev(), (off_t)page * PAGE_SIZE, d, PAGE_SIZE);
	uint32_t us = (uint32_t)(now_us() - t0);

	fst.programs++;
	fst.prog_us += us;
	fst.prog_max_us = MAX(fst.prog_max_us, us);
	return err;
}

static int f_read(void *ctx, uint32_t page, uint8_t *d)
{
	ARG_UNUSED(ctx);
	return flash_read(vault_dev(), (off_t)page * PAGE_SIZE, d, PAGE_SIZE);
}

static const struct av_nand fnand = {NULL, f_erase, f_program, f_read, crc};

/* ---- region, survey ---- */

static int parse_region(const struct shell *sh, const char *s, uint32_t *lo, uint32_t *hi)
{
	char *end;

	*lo = strtoul(s, &end, 0);
	if (*end != ':') {
		shell_error(sh, "region is <lo>:<hi> in blocks, e.g. 1000:1008");
		return -EINVAL;
	}
	*hi = strtoul(end + 1, NULL, 0);
	if (*lo >= *hi || *hi > NUM_BLOCKS) {
		shell_error(sh, "region %u:%u outside 0:%u", *lo, *hi, NUM_BLOCKS);
		return -EINVAL;
	}
	return 0;
}

static uint32_t build_good(uint32_t lo, uint32_t hi, uint32_t *bad)
{
	uint32_t n = 0;

	*bad = 0;
	for (uint32_t b = lo; b < hi; b++) {
		if (vault_block_is_bad(b)) {
			(*bad)++;
		} else {
			good[n++] = (uint16_t)b;
		}
	}
	return n;
}

static int survey(const struct shell *sh, uint32_t lo, uint32_t hi, uint32_t *n_good,
		  struct av_survey *sv)
{
	uint32_t bad;
	int64_t t0 = now_us();
	int err;

	*n_good = build_good(lo, hi, &bad);
	if (*n_good == 0) {
		shell_error(sh, "no good blocks in %u:%u", lo, hi);
		return -ENODEV;
	}
	err = av_survey_head(&fnand, good, *n_good, ring_page, sv);
	shell_print(sh, "survey %u:%u (%u good, %u bad; first pages in %u ms): v2 %u, erased %u, "
		    "other %u, read errors %u", lo, hi, *n_good, bad,
		    (uint32_t)((now_us() - t0) / 1000), sv->blocks[AV_BLK_V2],
		    sv->blocks[AV_BLK_ERASED], sv->blocks[AV_BLK_OTHER], sv->read_errors);
	shell_print(sh, "first-page sectors: %u valid, %u failing CRC (torn or damaged)", sv->valid,
		    sv->bad_crc);
	if (!sv->found) {
		shell_print(sh, "head: no valid v2 sector -> an empty ring (writer starts at index 0, "
				"seq 0)");
	} else {
		shell_print(sh, "head: newest block %u (its first sector: seq %u, base %lld us); top "
				"seq %u; a v2 writer resumes at block %u (ring index %llu) with seq %u",
			    sv->best_block, sv->best_seq, (long long)sv->best_base, sv->top_seq,
			    good[(sv->best_gi + 1) % *n_good], (unsigned long long)sv->resume_k,
			    sv->resume_seq);
	}
	return err;
}

int vault_ring_head(const struct shell *sh, uint32_t lo, uint32_t hi)
{
	struct av_survey sv;
	uint32_t n;

	if (!vault_up()) {
		shell_error(sh, "vault not up");
		return -ENODEV;
	}
	return survey(sh, lo, hi, &n, &sv);
}

static int region_arg(const struct shell *sh, size_t argc, char **argv, uint32_t *lo,
		      uint32_t *hi)
{
	if (argc < 2) {
		*lo = 0;
		*hi = NUM_BLOCKS;
		return 0;
	}
	return parse_region(sh, argv[1], lo, hi);
}

static int cmd_head(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t lo, hi;
	int err = region_arg(sh, argc, argv, &lo, &hi);

	return err ? err : vault_ring_head(sh, lo, hi);
}

/* ---- ring rec ---- */

static void synth_imu(int16_t v[6], uint32_t i)
{
	/* vault2_service.synthetic_feed's shape: a 30 Hz wiggle on x, 1 g (at ±16 g) on z */
	static const int16_t s[10] = {0, 118, 190, 190, 118, 0, -118, -190, -190, -118};

	memset(v, 0, 6 * sizeof(int16_t));
	v[0] = s[(i * 3) % 10];
	v[2] = 2048;
}

static int cmd_rec(const struct shell *sh, size_t argc, char **argv)
{
	bool append = argc == 5 && strcmp(argv[3], "append") == 0;
	uint32_t lo, hi, n_good, secs;
	struct av_survey sv;
	int err;

	if (strcmp(argv[argc - 1], "yes") != 0 || (argc == 5 && !append)) {
		shell_error(sh, "writes the region: ring rec <lo>:<hi> <seconds> [append] yes");
		return -EINVAL;
	}
	if (!vault_up()) {
		shell_error(sh, "vault not up");
		return -ENODEV;
	}
	err = parse_region(sh, argv[1], &lo, &hi);
	if (err) {
		return err;
	}
	secs = strtoul(argv[2], NULL, 0);
	if (secs == 0 || secs > 3600) {
		shell_error(sh, "seconds: 1..3600");
		return -EINVAL;
	}

	/* vault2_service.cmd_run's refusals, in its order */
	err = survey(sh, lo, hi, &n_good, &sv);
	if (n_good < MIN_GOOD) {
		shell_error(sh, "REFUSING: fewer than %u good blocks in %u:%u", MIN_GOOD, lo, hi);
		return -EINVAL;
	}
	if (err || sv.read_errors) {
		shell_error(sh, "REFUSING: read errors during the survey (%d)", err);
		return -EIO;
	}
	if (sv.blocks[AV_BLK_OTHER]) {
		shell_error(sh, "REFUSING: %u blocks of the region hold data that is not v2, first "
				"block %u. Pick another region ('ring head').",
			    sv.blocks[AV_BLK_OTHER], sv.first_other);
		return -EPERM;
	}
	if (sv.blocks[AV_BLK_V2] && !append) {
		shell_error(sh, "REFUSING: %u blocks hold an earlier v2 run. 'append' continues after "
				"it (the ring overwrites its oldest block when it wraps).",
			    sv.blocks[AV_BLK_V2]);
		return -EPERM;
	}
	uint64_t k0 = sv.found ? sv.resume_k : 0;
	uint32_t seq0 = sv.found ? sv.resume_seq : 0;

	av_guard_reset(&guard);
	memset(&fst, 0, sizeof(fst));
	err = av_writer_init(&w, &fnand, good, n_good, k0, seq0);
	if (err) {
		shell_error(sh, "writer init %d", err);
		return err;
	}

	int16_t v[6];
	bool live = imu_read_raw(v) == 0;
	char ev[256];
	int64_t t = now_us();

	shell_print(sh, "rec: %u s into %u:%u from ring index %llu, seq %u; IMU %s at %u Hz, "
			"%u-sample records; age flush %u ms", secs, lo, hi, (unsigned long long)k0,
		    seq0, live ? "ICM-45686 (live)" : "SYNTHETIC (no IMU)", IMU_HZ, IMU_BLOCK,
		    FLUSH_AGE_US / 1000);
	av_writer_add(&w, AV_T_LAYOUT, t, av_layout_json, AV_LAYOUT_LEN, t);
	snprintf(ev, sizeof(ev),
		 "{\"kind\":\"v2_start\",\"writer\":\"zephyr cm5-firstlight\",\"imu\":\"%s\","
		 "\"region\":[%u,%u],\"good_blocks\":%u,\"resume_k\":%llu,\"seq\":%u}",
		 live ? "icm45686" : "synthetic", lo, hi, n_good, (unsigned long long)k0, seq0);
	av_writer_add(&w, AV_T_EVENT, t, ev, strlen(ev), t);

	uint8_t rec[8 + IMU_BLOCK * 12];
	uint32_t idx = 0, nblk = 0, imu_err = 0, late_max = 0, add_max = 0;
	int64_t blk_t = 0, next = t, end = t + (int64_t)secs * 1000000;
	int64_t next_status = t + STATUS_EVERY_US;

	while (!w.err) {
		int64_t now = now_us();

		if (now >= end) {
			break;
		}
		if (now >= next) {
			late_max = MAX(late_max, (uint32_t)(now - next));
			if (!live) {
				synth_imu(v, idx + nblk);
			} else if (imu_read_raw(v) != 0) {
				imu_err++;
				memset(v, 0, sizeof(v));
			}
			if (nblk == 0) {
				blk_t = now;
			}
			for (int i = 0; i < 6; i++) {
				sys_put_le16((uint16_t)v[i], &rec[8 + nblk * 12 + i * 2]);
			}
			if (++nblk == IMU_BLOCK) {
				sys_put_le32(idx, &rec[0]);
				sys_put_le16(1, &rec[4]);
				sys_put_le16(nblk, &rec[6]);
				int64_t a0 = now_us();

				av_writer_add(&w, AV_T_IMU, blk_t, rec, sizeof(rec), now);
				add_max = MAX(add_max, (uint32_t)(now_us() - a0));
				idx += nblk;
				nblk = 0;
			}
			next += 1000000 / IMU_HZ;
			if (now - next > 1000000) {
				next = now; /* a second behind: resynchronise (late_max shows it) */
			}
		}
		now = now_us();
		if (av_writer_age_reached(&w, now, FLUSH_AGE_US)) {
			av_writer_flush(&w, now);
		}
		if (now >= next_status) {
			next_status += STATUS_EVERY_US;
			shell_print(sh, "rec: %llu s, %u records, %u pages, %u erases, %u wraps",
				    (unsigned long long)((now - t) / 1000000), w.st.records,
				    w.st.pages, w.st.erases, w.st.wraps);
		}
		int64_t sl = next - now_us();

		if (sl > 0) {
			k_usleep((int32_t)sl);
		}
	}
	if (!w.err) {
		int64_t now = now_us();

		snprintf(ev, sizeof(ev),
			 "{\"kind\":\"v2_stop\",\"imu_samples\":%u,\"imu_read_errors\":%u}", idx,
			 imu_err);
		av_writer_add(&w, AV_T_EVENT, now, ev, strlen(ev), now);
		av_writer_flush(&w, now); /* writer_loop's flush at Stop */
	}

	uint64_t chip = (uint64_t)w.st.pages * AV_PAGE;

	shell_print(sh, "rec: %s. records %u (%llu B), sectors %u, pages %u (fill %llu%%), erases %u, "
			"flushes %u, wraps %u, IMU samples %u (read errors %u)",
		    w.err ? "STOPPED BY A CHIP ERROR" : "done", w.st.records,
		    (unsigned long long)w.st.bytes_in, w.st.sectors, w.st.pages,
		    chip ? w.st.bytes_in * 100 / chip : 0, w.st.erases, w.st.flushes, w.st.wraps,
		    idx, imu_err);
	shell_print(sh, "rec: erase avg %llu / max %u us; page program avg %llu / max %u us; "
			"slowest add %u us; sampling up to %u us late",
		    fst.erases ? fst.erase_us / fst.erases : 0, fst.erase_max_us,
		    fst.programs ? fst.prog_us / fst.programs : 0, fst.prog_max_us, add_max,
		    late_max);
	if (w.err) {
		shell_error(sh, "chip error %d%s", w.err,
			    w.err == -EPERM ? " (guard: block not erased by this run)"
			    : w.err == -EEXIST ? " (guard: page programmed twice)"
					       : "");
		return w.err;
	}
	return vault_ring_head(sh, lo, hi);
}

/* ---- ring read ---- */

struct rd {
	const struct shell *sh;
	uint32_t by_type[26]; /* 0..24, [25] = anything else */
	int64_t t_first, t_last;
	bool any;
	uint32_t imu_samples, imu_gaps, imu_bad, imu_next, layouts, events_shown;
	bool imu_have;
};

static void on_record(void *ctx, uint8_t type, int64_t t, const uint8_t *p, uint16_t len)
{
	struct rd *r = ctx;

	r->by_type[type <= 24 ? type : 25]++;
	if (!r->any || t < r->t_first) {
		r->t_first = t;
	}
	if (!r->any || t > r->t_last) {
		r->t_last = t;
	}
	r->any = true;
	if (!p) {
		return; /* bigger than the carry buffer: counted, not decoded */
	}
	if (type == AV_T_IMU) {
		uint16_t n = len >= 8 ? sys_get_le16(&p[6]) : 0;

		if (len < 8 || len != 8 + n * 12) {
			r->imu_bad++;
			return;
		}
		uint32_t first = sys_get_le32(p);

		if (r->imu_have && first != r->imu_next) {
			r->imu_gaps++;
		}
		r->imu_next = first + n * sys_get_le16(&p[4]);
		r->imu_have = true;
		r->imu_samples += n;
	} else if (type == AV_T_LAYOUT) {
		r->layouts += len > 30 && memcmp(p, "{\"format\":\"aerovault-v2-proto\"", 30) == 0;
	} else if (type == AV_T_EVENT && r->events_shown < 12) {
		r->events_shown++;
		shell_print(r->sh, "  event @ %lld us: %.*s", (long long)t, MIN(len, 160), p);
	}
}

static int cmd_read(const struct shell *sh, size_t argc, char **argv)
{
	static struct rd r;
	struct av_survey sv;
	struct av_reader rr;
	struct av_walk_stats ws;
	uint32_t lo, hi, n_good;
	int err = region_arg(sh, argc, argv, &lo, &hi);

	if (err) {
		return err;
	}
	if (!vault_up()) {
		shell_error(sh, "vault not up");
		return -ENODEV;
	}
	survey(sh, lo, hi, &n_good, &sv);
	if (!sv.found) {
		return 0;
	}
	memset(&r, 0, sizeof(r));
	r.sh = sh;
	int64_t t0 = now_us();

	av_reader_init(&rr, carry, sizeof(carry), on_record, &r);
	err = av_ring_walk(&fnand, good, n_good, &sv, ring_page, &rr, &ws);
	shell_print(sh, "read: %u pages in %u ms; sectors %u valid, %u failing CRC; read errors %u",
		    ws.pages, (uint32_t)((now_us() - t0) / 1000), ws.valid, ws.bad_crc,
		    ws.read_errors);
	shell_print(sh, "read: %u records; %u seq holes (restarts, lost sectors), %u records cut "
			"by a hole, %u out of seq order, %u too big to decode here",
		    rr.records, rr.holes, rr.dropped_partial, rr.backwards, rr.too_big);
	shell_print(sh, "read: LAYOUT %u (%u valid) CLOCK %u EVENT %u SEAL %u LOCK %u IMU %u AUDIO "
			"%u rows %u other %u",
		    r.by_type[AV_T_LAYOUT], r.layouts, r.by_type[AV_T_CLOCK], r.by_type[AV_T_EVENT],
		    r.by_type[AV_T_SEAL], r.by_type[AV_T_LOCK], r.by_type[AV_T_IMU],
		    r.by_type[AV_T_AUDIO],
		    r.by_type[16] + r.by_type[17] + r.by_type[18] + r.by_type[19] + r.by_type[20] +
			    r.by_type[21] + r.by_type[22] + r.by_type[23] + r.by_type[24],
		    r.by_type[0] + r.by_type[8] + r.by_type[9] + r.by_type[10] + r.by_type[11] +
			    r.by_type[12] + r.by_type[13] + r.by_type[14] + r.by_type[15] +
			    r.by_type[25]);
	shell_print(sh, "read: IMU %u samples, %u index gaps, %u malformed; times %lld .. %lld us "
			"(%lld s)",
		    r.imu_samples, r.imu_gaps, r.imu_bad, (long long)r.t_first, (long long)r.t_last,
		    (long long)((r.t_last - r.t_first) / 1000000));
	return err;
}

SHELL_STATIC_SUBCMD_SET_CREATE(ring_cmds,
	SHELL_CMD_ARG(head, NULL, "survey + find_head, read-only: head [lo:hi]", cmd_head, 1, 1),
	SHELL_CMD_ARG(rec, NULL,
		      "WRITES the region: record a v2 run: rec <lo:hi> <seconds> [append] yes",
		      cmd_rec, 4, 1),
	SHELL_CMD_ARG(read, NULL, "walk and decode the ring, read-only: read [lo:hi]", cmd_read,
		      1, 1),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(ring, &ring_cmds, "AeroVault v2 ring (vault2.py port) on the W25N01GV", NULL);
