/* Host test for src/aerovault_fmt.h, with Zephyr's own crc32_ieee (subsys/crc/crc32_sw.c) compiled in. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include "../../src/aerovault_fmt.h"
#include "crc32_zephyr.inc"

static const char *kname[] = {"ERASED", "VALID", "BAD_CRC", "OTHER"};
static const char *bname[] = {"ERASED", "V2", "OTHER"};

int main(int argc, char **argv)
{
	char path[1024], line[256];
	int fail = 0, n = 0;
	uint8_t s[AV_PAGE];

	if (argc != 2) {
		fprintf(stderr, "usage: %s VECTOR_DIR\n", argv[0]);
		return 2;
	}

	snprintf(path, sizeof(path), "%s/sectors.bin", argv[1]);
	FILE *fb = fopen(path, "rb");
	snprintf(path, sizeof(path), "%s/expected.txt", argv[1]);
	FILE *ft = fopen(path, "r");
	while (fread(s, 1, AV_SECTOR, fb) == AV_SECTOR && fgets(line, sizeof(line), ft)) {
		char kind[16];
		unsigned long long seq;
		long long base;
		unsigned first;
		sscanf(line, "%15s %llu %lld %u", kind, &seq, &base, &first);
		struct av_hdr h = {0};
		enum av_kind k = av_parse(s, &h, crc32_ieee);
		int ok = strcmp(kname[k], kind) == 0;
		if (ok && k == AV_VALID) {
			ok = h.seq == seq && h.base_us == base && h.first == first;
		}
		if (!ok) {
			printf("FAIL sector %d: got %s seq %" PRIu32 " base %" PRId64 " first %u, want %s",
			       n, kname[k], h.seq, h.base_us, h.first, line);
			fail++;
		}
		n++;
	}
	printf("sectors: %d checked, %d failed\n", n, fail);

	int np = 0, pfail = 0;
	snprintf(path, sizeof(path), "%s/pages.bin", argv[1]);
	FILE *pb = fopen(path, "rb");
	snprintf(path, sizeof(path), "%s/pages_expected.txt", argv[1]);
	FILE *pt = fopen(path, "r");
	while (fread(s, 1, AV_PAGE, pb) == AV_PAGE && fgets(line, sizeof(line), pt)) {
		line[strcspn(line, "\n")] = 0;
		enum av_block_kind k = av_survey_page(s);
		if (strcmp(bname[k], line) != 0) {
			printf("FAIL page %d: got %s want %s\n", np, bname[k], line);
			pfail++;
		}
		np++;
	}
	printf("pages: %d checked, %d failed\n", np, pfail);

	/* CRC identity on random lengths: Zephyr crc32_ieee vs a fresh zlib run is done in run.sh. */
	return (fail || pfail || n == 0 || np == 0) ? 1 : 0;
}
