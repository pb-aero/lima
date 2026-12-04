/*
 * av_decode — read a box's AeroVault v2 dump (vault2_service.py dump: a JSON
 * header line, then (u32 page, 2048 bytes) records) through the firmware's own
 * C reader, src/aerovault_ring.c, on the Mac.
 *
 * Two readings of the same chip, which must agree:
 *   sorted: every valid sector, ordered by seq (vault2.read_ring's way);
 *   walk:   survey + find_head, then av_ring_walk from the block after the head
 *           (exactly what `ring read` does on the CM5).
 * Then a decode of the records: per type, IMU index continuity, CLOCK
 * (realtime - monotonic), audio blocks, events.
 *
 * Usage: av_decode <dump> <outdir>   (writes <outdir>/c_dump_sorted.txt, c_dump_walk.txt)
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

static uint8_t *img;
static uint32_t blocks;

static uint32_t crc(const uint8_t *d, size_t n)
{
	return crc32_ieee(d, n);
}

static int rd(void *ctx, uint32_t page, uint8_t *d)
{
	(void)ctx;
	if (page >= blocks * AV_PAGES_PER_BLOCK) {
		return -EINVAL;
	}
	memcpy(d, &img[(size_t)page * AV_PAGE], AV_PAGE);
	return 0;
}

static int no_erase(void *ctx, uint32_t b)
{
	(void)ctx;
	(void)b;
	return -EPERM;
}

static int no_prog(void *ctx, uint32_t p, const uint8_t *d)
{
	(void)ctx;
	(void)p;
	(void)d;
	return -EPERM;
}

/* ---- the header: just the fields we need, from one JSON line ---- */

static long jnum(const char *j, const char *key, long dflt)
{
	char k[64];
	const char *p;

	snprintf(k, sizeof(k), "\"%s\":", key);
	p = strstr(j, k);
	return p ? strtol(p + strlen(k), NULL, 10) : dflt;
}

static int jarr(const char *j, const char *key, long *out, int max)
{
	char k[64];
	const char *p;
	int n = 0;

	snprintf(k, sizeof(k), "\"%s\":", key);
	p = strstr(j, k);
	if (!p || !(p = strchr(p, '['))) {
		return 0;
	}
	p++;
	while (*p && *p != ']' && n < max) {
		char *e;
		long v = strtol(p, &e, 10);

		if (e == p) {
			p++;
			continue;
		}
		out[n++] = v;
		p = e;
	}
	return n;
}

/* ---- decode statistics ---- */

#define MAX_CLOCK 20000

static struct {
	uint32_t n[256];
	uint64_t bytes[256];
	int64_t t_first, t_last;
	int any;
	uint32_t imu_samples, imu_gaps, imu_bad, imu_next;
	int imu_have;
	uint32_t audio_ch[4], audio_codec[4], audio_samples;
	uint32_t layout_ok;
	double clk[MAX_CLOCK];
	uint32_t nclk;
	uint32_t ev_shown;
	FILE *f;
	int decode;
} st;

static int cmp_d(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y;
}

static void on_rec(void *ctx, uint8_t type, int64_t t, const uint8_t *p, uint16_t len)
{
	(void)ctx;
	fprintf(st.f, "%u %lld %u %08x\n", type, (long long)t, len, p ? crc(p, len) : 0u);
	if (!st.decode) {
		return;
	}
	st.n[type]++;
	st.bytes[type] += AV_RHDR + len;
	if (!st.any || t < st.t_first) {
		st.t_first = t;
	}
	if (!st.any || t > st.t_last) {
		st.t_last = t;
	}
	st.any = 1;
	if (!p) {
		return;
	}
	if (type == AV_T_IMU) {
		uint16_t n = len >= 8 ? av_le16(&p[6]) : 0;

		if (len < 8 || len != 8u + n * 12u) {
			st.imu_bad++;
			return;
		}
		uint32_t first = av_le32(p);

		if (st.imu_have && first != st.imu_next) {
			st.imu_gaps++;
		}
		st.imu_next = first + n * av_le16(&p[4]);
		st.imu_have = 1;
		st.imu_samples += n;
	} else if (type == AV_T_CLOCK && len == 16 && st.nclk < MAX_CLOCK) {
		int64_t mono = (int64_t)((uint64_t)av_le32(p) | (uint64_t)av_le32(p + 4) << 32);
		int64_t utc = (int64_t)((uint64_t)av_le32(p + 8) | (uint64_t)av_le32(p + 12) << 32);

		st.clk[st.nclk++] = (double)(utc - mono) / 1e6;
	} else if (type == AV_T_AUDIO && len >= 10) {
		st.audio_ch[p[0] & 3]++;
		st.audio_codec[p[1] & 3]++;
		st.audio_samples += av_le16(&p[8]);
	} else if (type == AV_T_LAYOUT) {
		st.layout_ok += len > 30 && memcmp(p, "{\"format\":\"aerovault-v2-proto\"", 30) == 0;
	} else if ((type == AV_T_EVENT || type == AV_T_SEAL || type == AV_T_LOCK) && st.ev_shown < 6) {
		st.ev_shown++;
		printf("    %s @ %.6f s: %.*s\n",
		       type == AV_T_EVENT ? "EVENT" : type == AV_T_SEAL ? "SEAL " : "LOCK ",
		       (double)t / 1e6, len < 150 ? len : 150, p);
	}
}

struct vsec {
	struct av_hdr h;
	const uint8_t *body;
};

static int by_seq(const void *a, const void *b)
{
	uint32_t x = ((const struct vsec *)a)->h.seq, y = ((const struct vsec *)b)->h.seq;

	return x < y ? -1 : x > y;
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
	static char head[1 << 16];
	static uint8_t page[AV_PAGE], cbuf[1 << 16];
	static uint16_t good[AV_MAX_BLOCKS];
	long bad[AV_MAX_BLOCKS], region[2] = {0, 0};
	struct av_nand nand = {NULL, no_erase, no_prog, rd, crc};

	if (argc != 3) {
		fprintf(stderr, "usage: %s <dump> <outdir>\n", argv[0]);
		return 2;
	}
	FILE *in = fopen(argv[1], "rb");

	if (!in || !fgets(head, sizeof(head), in)) {
		perror(argv[1]);
		return 2;
	}
	if (!strstr(head, "\"vault2-dump-1\"")) {
		fprintf(stderr, "not a vault2-dump-1 file\n");
		return 2;
	}
	blocks = (uint32_t)jnum(head, "blocks", 1024);
	long pg = jnum(head, "page", AV_PAGE);
	int nbad = jarr(head, "bad", bad, AV_MAX_BLOCKS);

	if (jarr(head, "region", region, 2) != 2) {
		region[0] = 0;
		region[1] = blocks;
	}
	if (pg != AV_PAGE || blocks == 0 || blocks > AV_MAX_BLOCKS) {
		fprintf(stderr, "unexpected geometry: page %ld, blocks %u\n", pg, blocks);
		return 2;
	}
	img = malloc((size_t)blocks * BLOCK_BYTES);
	memset(img, 0xFF, (size_t)blocks * BLOCK_BYTES);

	uint32_t pages = 0, outside = 0, dup = 0;
	uint8_t hdr4[4];
	static uint8_t seen[AV_MAX_BLOCKS * AV_PAGES_PER_BLOCK];

	while (fread(hdr4, 1, 4, in) == 4) {
		uint32_t p = av_le32(hdr4);

		if (fread(page, 1, AV_PAGE, in) != AV_PAGE) {
			fprintf(stderr, "truncated page record after %u pages\n", pages);
			break;
		}
		if (p >= blocks * AV_PAGES_PER_BLOCK) {
			outside++;
			continue;
		}
		dup += seen[p];
		seen[p] = 1;
		memcpy(&img[(size_t)p * AV_PAGE], page, AV_PAGE);
		pages++;
	}
	fclose(in);

	char *hn = strchr(head, '\n');

	if (hn) {
		*hn = 0;
	}
	printf("dump: %s\n  header: %.300s\n", argv[1], head);
	printf("  %u pages loaded (%u outside the chip, %u repeated); chip %u blocks, %d bad, "
	       "region %ld:%ld\n", pages, outside, dup, blocks, nbad, region[0], region[1]);

	/* sector census */
	size_t nsec = (size_t)blocks * AV_SECTORS_PER_BLOCK, nv = 0;
	uint32_t c_bad = 0, c_other = 0, c_erased_in_pages = 0;
	struct vsec *v = calloc(nsec, sizeof(*v));

	for (size_t i = 0; i < nsec; i++) {
		const uint8_t *s = &img[i * AV_SECTOR];

		if (!seen[i / AV_SECTORS_PER_PAGE]) {
			continue;
		}
		switch (av_parse(s, &v[nv].h, crc)) {
		case AV_VALID:
			v[nv++].body = s + AV_HDR;
			break;
		case AV_BAD_CRC:
			c_bad++;
			break;
		case AV_OTHER:
			c_other++;
			break;
		case AV_ERASED:
			c_erased_in_pages++;
			break;
		}
	}
	qsort(v, nv, sizeof(*v), by_seq);
	printf("  sectors in the dumped pages: %zu valid, %u erased, %u failing CRC, %u no sync\n", nv,
	       c_erased_in_pages, c_bad, c_other);
	if (nv) {
		printf("  seq %u .. %u; skipped:", v[0].h.seq, v[nv - 1].h.seq);
		uint32_t gaps = 0;

		for (size_t i = 1; i < nv; i++) {
			if (v[i].h.seq != v[i - 1].h.seq + 1) {
				if (gaps++ < 12) {
					printf(" %u after %u;", v[i].h.seq - v[i - 1].h.seq - 1,
					       v[i - 1].h.seq);
				}
			}
		}
		printf("%s (%u gaps)\n", gaps ? "" : " none", gaps);
	}

	/* reading 1: sorted by seq, with the full decode */
	struct av_reader r;

	st.f = out(argv[2], "c_dump_sorted.txt");
	st.decode = 1;
	av_reader_init(&r, cbuf, sizeof(cbuf), on_rec, NULL);
	for (size_t i = 0; i < nv; i++) {
		av_reader_sector(&r, &v[i].h, v[i].body);
	}
	fclose(st.f);
	printf("  C reader, seq-sorted: %u records; %u records cut by a hole; %u too big; %u holes\n",
	       r.records, r.dropped_partial, r.too_big, r.holes);
	uint32_t sorted_records = r.records;

	/* reading 2: the CM5's `ring read` path */
	uint32_t ng = 0;

	for (long b = region[0]; b < region[1]; b++) {
		int isbad = 0;

		for (int i = 0; i < nbad; i++) {
			isbad |= bad[i] == b;
		}
		if (!isbad) {
			good[ng++] = (uint16_t)b;
		}
	}
	struct av_survey sv;
	struct av_walk_stats ws;

	av_survey_head(&nand, good, ng, page, &sv);
	printf("  survey: %u good blocks: v2 %u, erased %u, other %u; newest block %u, top seq %u -> "
	       "a writer would resume at block %u with seq %u\n", ng, sv.blocks[AV_BLK_V2],
	       sv.blocks[AV_BLK_ERASED], sv.blocks[AV_BLK_OTHER], sv.best_block, sv.top_seq,
	       sv.found ? good[(sv.best_gi + 1) % ng] : 0, sv.resume_seq);
	st.f = out(argv[2], "c_dump_walk.txt");
	st.decode = 0;
	av_reader_init(&r, cbuf, sizeof(cbuf), on_rec, NULL);
	av_ring_walk(&nand, good, ng, &sv, page, &r, &ws);
	fclose(st.f);
	printf("  C ring walk (ring read): %u pages, %u valid, %u failing CRC, %u records, %u holes, "
	       "%u out of order\n", ws.pages, ws.valid, ws.bad_crc, r.records, r.holes, r.backwards);
	if (r.records != sorted_records) {
		printf("  NOTE: walk and sorted readings differ in count\n");
	}

	/* decode */
	static const char *const tn[8] = {"?", "LAYOUT", "CLOCK", "EVENT", "SEAL", "LOCK", "IMU",
					  "AUDIO"};
	uint64_t total = 0;

	for (int t = 0; t < 256; t++) {
		total += st.bytes[t];
	}
	double span = (double)(st.t_last - st.t_first) / 1e6;

	printf("  decode: monotonic span %.3f .. %.3f s (%.1f s)\n", (double)st.t_first / 1e6,
	       (double)st.t_last / 1e6, span);
	for (int t = 0; t < 256; t++) {
		if (st.n[t]) {
			char name[16];

			if (t < 8) {
				snprintf(name, sizeof(name), "%s", tn[t]);
			} else {
				snprintf(name, sizeof(name), "ROWS%d", t);
			}
			printf("    %-7s %8u records %10llu B (%4.1f%%)\n", name, st.n[t],
			       (unsigned long long)st.bytes[t], total ? 100.0 * st.bytes[t] / total : 0);
		}
	}
	printf("  IMU: %u samples, %u index gaps (restarts or lost sectors), %u malformed\n",
	       st.imu_samples, st.imu_gaps, st.imu_bad);
	printf("  AUDIO: %u blocks (ch0 %u, ch1 %u), codecs pcm16 %u mulaw %u adpcm %u flac %u, "
	       "%u samples\n", st.n[AV_T_AUDIO], st.audio_ch[0], st.audio_ch[1], st.audio_codec[0],
	       st.audio_codec[1], st.audio_codec[2], st.audio_codec[3], st.audio_samples);
	printf("  LAYOUT: %u, %u with the aerovault-v2-proto header\n", st.n[AV_T_LAYOUT],
	       st.layout_ok);
	if (st.nclk) {
		qsort(st.clk, st.nclk, sizeof(double), cmp_d);
		printf("  CLOCK: %u records; realtime - monotonic median %.6f s; min..max range %.3f ms; "
		       "p1..p99 %.3f ms\n", st.nclk, st.clk[st.nclk / 2],
		       (st.clk[st.nclk - 1] - st.clk[0]) * 1e3,
		       (st.clk[st.nclk * 99 / 100] - st.clk[st.nclk / 100]) * 1e3);
	}
	return 0;
}
