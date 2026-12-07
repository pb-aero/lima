/*
 * Host driver for src/vault_mav.c (graded by ref.py against aeronode's own Python).
 *   test feed  < chunks   chunks: repeated [i64 t_us][u32 len][len bytes]
 *                         prints  R <t_us> <rtype> <hex>      a record the vault would write
 *                                 G <t_us> <fix> <sats> <alt|-> <kt|-> <hacc|->   what the landing lock is handed
 *                                 S <name> <value>            counters
 *   test round < lines    "x nd" per line (x as %a hex float) -> vm_pyround(x, nd) as %a
 *   test interval msgid interval_us seq sys comp tsys tcomp   -> hex of the frame
 *   test health < lines   "has_temp temp has_cpu cpu has_ext5v ext5v throttled" -> hex of vm_health_row, or ERR
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vault_mav.h"

static void put(void *ctx, uint8_t rtype, int64_t t_us, const uint8_t *p, size_t n)
{
	(void)ctx;
	printf("R %lld %u ", (long long)t_us, rtype);
	for (size_t i = 0; i < n; i++) {
		printf("%02x", p[i]);
	}
	printf("\n");
}

static void opt(int has, double v)
{
	if (has) {
		printf(" %a", v);
	} else {
		printf(" -");
	}
}

static void gps(void *ctx, const struct vm_gps *g, int64_t t_us)
{
	(void)ctx;
	printf("G %lld %d %d", (long long)t_us, g->fix_type, g->satellites);
	opt(g->has_alt, g->alt_msl_m);
	opt(g->has_kt, g->gps_groundspeed_kt);
	opt(g->has_hacc, g->h_acc_m);
	printf("\n");
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "feed")) {
		static struct vm_feed f;
		static uint8_t buf[1 << 16];

		vm_feed_init(&f, put, gps, NULL);
		for (;;) {
			int64_t t;
			uint32_t n;

			if (fread(&t, 8, 1, stdin) != 1 || fread(&n, 4, 1, stdin) != 1) {
				break;
			}
			if (n > sizeof(buf) || fread(buf, 1, n, stdin) != n) {
				return 2;
			}
			vm_feed_bytes(&f, buf, n, t);
		}
		printf("S frames %u\nS bad_crc %u\nS unknown %u\nS junk %u\nS events %u\nS other %u\n", f.p.frames,
		       f.p.bad_crc, f.p.unknown, f.p.junk_bytes, f.events, f.other);
		for (int s = 0; s < VM_HEALTH; s++) {
			printf("S %s %u %u %u\n", vm_stream_name[s], f.kept[s], f.gated[s], f.nonfinite[s]);
		}
		return 0;
	}
	if (argc >= 2 && !strcmp(argv[1], "round")) {
		char line[128];

		while (fgets(line, sizeof(line), stdin)) {
			double x = strtod(line, NULL);
			char *sp = strchr(line, ' ');
			int nd = sp ? atoi(sp + 1) : 0;

			printf("%a\n", vm_pyround(x, nd));
		}
		return 0;
	}
	if (argc == 9 && !strcmp(argv[1], "interval")) {
		uint8_t out[64];
		size_t n = vm_interval_frame(out, (uint32_t)atoi(argv[2]), strtof(argv[3], NULL), (uint8_t)atoi(argv[4]),
					     (uint8_t)atoi(argv[5]), (uint8_t)atoi(argv[6]), (uint8_t)atoi(argv[7]),
					     (uint8_t)atoi(argv[8]));
		for (size_t i = 0; i < n; i++) {
			printf("%02x", out[i]);
		}
		printf("\n");
		return 0;
	}
	if (argc >= 2 && !strcmp(argv[1], "health")) {
		char line[256];

		while (fgets(line, sizeof(line), stdin)) {
			struct vm_health h = {0};
			int a, b, c;
			unsigned long thr;
			uint8_t out[16];

			if (sscanf(line, "%d %lf %d %lf %d %lf %lu", &a, &h.temp_c, &b, &h.cpu_pct, &c, &h.ext5v_v, &thr) != 7) {
				return 2;
			}
			h.has_temp = a;
			h.has_cpu = b;
			h.has_ext5v = c;
			h.throttled = (uint32_t)thr;
			int n = vm_health_row(out, &h);

			if (n < 0) {
				printf("ERR\n");
				continue;
			}
			for (int i = 0; i < n; i++) {
				printf("%02x", out[i]);
			}
			printf("\n");
		}
		return 0;
	}
	fprintf(stderr, "usage: test feed|round|interval|health ...\n");
	return 2;
}
