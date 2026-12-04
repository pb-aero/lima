/*
 * C side of the AeroVault ring parity test: runs a scenario (see ref.py)
 * through src/aerovault_ring.c on a RAM chip that enforces what vault2.py's
 * SimNand and MtdNand enforce, then writes the chip image, the chip-operation
 * log, the restart heads, and the records read back two ways (seq-sorted, as
 * vault2.read_ring does, and av_ring_walk's address-order walk).
 *
 * Usage: test_ring <scenario> <outdir>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crc32_zephyr.inc"
#include "aerovault_ring.h"

#define BLOCK_BYTES (AV_PAGE * AV_PAGES_PER_BLOCK)

static uint32_t crc(const uint8_t *d, size_t n)
{
	return crc32_ieee(d, n);
}

struct sim {
	uint8_t *img;
	uint32_t blocks;
	uint8_t bad[AV_MAX_BLOCKS];
	struct av_guard guard;
	FILE *ops;
	uint32_t last_page;
};

static int sim_erase(void *ctx, uint32_t b)
{
	struct sim *s = ctx;

	if (b >= s->blocks || s->bad[b]) {
		fprintf(stderr, "FAIL: erase of bad/out-of-range block %u\n", b);
		return -EIO;
	}
	memset(&s->img[(size_t)b * BLOCK_BYTES], 0xFF, BLOCK_BYTES);
	av_guard_erased(&s->guard, b);
	fprintf(s->ops, "E %u\n", b);
	return 0;
}

static int sim_program(void *ctx, uint32_t page, const uint8_t *d)
{
	struct sim *s = ctx;
	uint32_t b = page / AV_PAGES_PER_BLOCK;
	uint8_t *dst = &s->img[(size_t)page * AV_PAGE];
	int err;

	if (b >= s->blocks || s->bad[b]) {
		fprintf(stderr, "FAIL: program into bad/out-of-range block %u\n", b);
		return -EIO;
	}
	err = av_guard_check_program(&s->guard, page);
	if (err) {
		fprintf(stderr, "FAIL: guard refused page %u: %s\n", page,
			err == -EPERM ? "block not erased by this process" : "page programmed twice");
		return err;
	}
	if (!av_all_ff(dst, AV_PAGE)) {
		fprintf(stderr, "FAIL: page %u not erased before program\n", page);
		return -EIO;
	}
	memcpy(dst, d, AV_PAGE);
	fprintf(s->ops, "P %u\n", page);
	s->last_page = page;
	return 0;
}

static int sim_read(void *ctx, uint32_t page, uint8_t *d)
{
	struct sim *s = ctx;

	memcpy(d, &s->img[(size_t)page * AV_PAGE], AV_PAGE);
	return 0;
}

static void on_rec(void *ctx, uint8_t type, int64_t t, const uint8_t *p, uint16_t len)
{
	fprintf((FILE *)ctx, "%u %lld %u %08x\n", type, (long long)t, len, p ? crc(p, len) : 0u);
}

struct vsec {
	uint32_t seq;
	struct av_hdr h;
	const uint8_t *body;
};

static int by_seq(const void *a, const void *b)
{
	uint32_t x = ((const struct vsec *)a)->seq, y = ((const struct vsec *)b)->seq;

	return x < y ? -1 : x > y;
}

static int hexval(char c)
{
	return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10;
}

static FILE *out(const char *dir, const char *name)
{
	char p[1024];
	FILE *f;

	snprintf(p, sizeof(p), "%s/%s", dir, name);
	f = fopen(p, "w");
	if (!f) {
		perror(p);
		exit(2);
	}
	return f;
}

int main(int argc, char **argv)
{
	static char line[1 << 18];
	static uint8_t payload[1 << 17], page[AV_PAGE], cbuf[1 << 16];
	static uint16_t good[AV_MAX_BLOCKS];
	static struct sim sim;
	static struct av_writer w;
	struct av_nand nand = {&sim, sim_erase, sim_program, sim_read, crc};
	uint32_t n_good = 0, lo = 0, hi = 0;
	int err = 0, have_w = 0;

	if (argc != 3) {
		fprintf(stderr, "usage: %s <scenario> <outdir>\n", argv[0]);
		return 2;
	}
	FILE *in = fopen(argv[1], "r");

	if (!in) {
		perror(argv[1]);
		return 2;
	}
	sim.ops = out(argv[2], "c_ops.txt");
	FILE *heads = out(argv[2], "c_heads.txt");

	while (fgets(line, sizeof(line), in)) {
		char *s = line;

		if (s[0] == 'C') {
			char badlist[4096];

			sscanf(s, "C %u %u %u %4095s", &sim.blocks, &lo, &hi, badlist);
			sim.img = malloc((size_t)sim.blocks * BLOCK_BYTES);
			memset(sim.img, 0xFF, (size_t)sim.blocks * BLOCK_BYTES);
			if (strcmp(badlist, "-") != 0) {
				for (char *t = strtok(badlist, ","); t; t = strtok(NULL, ",")) {
					sim.bad[atoi(t)] = 1;
				}
			}
			for (uint32_t b = lo; b < hi; b++) {
				if (!sim.bad[b]) {
					good[n_good++] = (uint16_t)b;
				}
			}
		} else if (s[0] == 'X') {
			struct av_survey sv;

			err = av_survey_head(&nand, good, n_good, page, &sv);
			fprintf(heads, "%llu %u\n", (unsigned long long)sv.resume_k, sv.resume_seq);
			av_guard_reset(&sim.guard); /* a new process */
			err = err ? err : av_writer_init(&w, &nand, good, n_good, sv.resume_k, sv.resume_seq);
			have_w = 1;
		} else if (s[0] == 'A') {
			unsigned type;
			long long t, arr;
			char *hex = NULL;
			int n = 0;

			sscanf(s, "A %u %lld %lld %n", &type, &t, &arr, &n);
			hex = s + n;
			size_t len = 0;

			if (hex[0] != '-') {
				while (hex[2 * len] && hex[2 * len] != '\n') {
					payload[len] = (uint8_t)(hexval(hex[2 * len]) << 4 | hexval(hex[2 * len + 1]));
					len++;
				}
			}
			err = av_writer_add(&w, (uint8_t)type, t, payload, len, arr);
		} else if (s[0] == 'F') {
			long long t;

			sscanf(s, "F %lld", &t);
			err = av_writer_flush(&w, t);
		} else if (s[0] == 'G') {
			long long now, age;

			sscanf(s, "G %lld %lld", &now, &age);
			if (av_writer_age_reached(&w, now, age)) {
				err = av_writer_flush(&w, now);
			}
		} else if (s[0] == 'T') {
			unsigned off;

			sscanf(s, "T %u", &off);
			sim.img[(size_t)sim.last_page * AV_PAGE + off] ^= 0x5A;
		}
		if (err) {
			fprintf(stderr, "FAIL: writer error %d at: %.80s\n", err, line);
			return 1;
		}
	}
	(void)have_w;
	fclose(sim.ops);
	fclose(heads);

	FILE *f = out(argv[2], "c_image.bin");

	fwrite(sim.img, 1, (size_t)sim.blocks * BLOCK_BYTES, f);
	fclose(f);

	/* reader 1: every valid sector on the chip, sorted by seq (vault2.read_ring's way) */
	size_t n_sec = (size_t)sim.blocks * AV_SECTORS_PER_BLOCK, nv = 0;
	struct vsec *v = calloc(n_sec, sizeof(*v));

	for (size_t i = 0; i < n_sec; i++) {
		const uint8_t *sec = &sim.img[i * AV_SECTOR];

		if (av_parse(sec, &v[nv].h, crc) == AV_VALID) {
			v[nv].seq = v[nv].h.seq;
			v[nv].body = sec + AV_HDR;
			nv++;
		}
	}
	qsort(v, nv, sizeof(*v), by_seq);
	struct av_reader r;

	f = out(argv[2], "c_records_sorted.txt");
	av_reader_init(&r, cbuf, sizeof(cbuf), on_rec, f);
	for (size_t i = 0; i < nv; i++) {
		av_reader_sector(&r, &v[i].h, v[i].body);
	}
	fclose(f);
	printf("C reader (sorted): %u sectors, %u records, %u dropped partial, %u holes\n", r.sectors,
	       r.records, r.dropped_partial, r.holes);

	/* reader 2: the on-target walk, from the block after the head, no sorting */
	struct av_survey sv;
	struct av_walk_stats ws;

	av_survey_head(&nand, good, n_good, page, &sv);
	f = out(argv[2], "c_records_walk.txt");
	av_reader_init(&r, cbuf, sizeof(cbuf), on_rec, f);
	err = av_ring_walk(&nand, good, n_good, &sv, page, &r, &ws);
	fclose(f);
	printf("C ring walk: %u pages read, %u valid, %u bad CRC, %u records, %u holes, %u backwards\n",
	       ws.pages, ws.valid, ws.bad_crc, r.records, r.holes, r.backwards);
	printf("C writer stats (last run): records %u, sectors %u, pages %u, erases %u, flushes %u, "
	       "wraps %u, pad bytes %llu\n",
	       w.st.records, w.st.sectors, w.st.pages, w.st.erases, w.st.flushes, w.st.wraps,
	       (unsigned long long)w.st.pad_bytes);
	return err ? 1 : 0;
}
