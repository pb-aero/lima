/*
 * Host driver for src/landing.c (graded by ref.py against aeronode's landing.py).
 * stdin, one command per line (doubles as %a hex floats, "-" = None):
 *   C <touchdown_g>                          a new Landing
 *   G <t> <fix> <sats> <alt> <kt> <hacc>     on_gps        -> E <t> <json> / F <t> <json>
 *   I <t> <peak>                             on_impact     -> F <t> <json>
 *   M <first> <fs> <lsb> <n> x y z ...       Mean20.peak   -> P <peak> | P -   (M0 first: a new Mean20)
 *   R <x> <nd>                               ld_fmt_round  -> r <text>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "landing.h"

static double t_now;

static void emit(void *ctx, enum ld_out what, const char *json, size_t len)
{
	(void)ctx;
	printf("%c %a %.*s\n", what == LD_FIRE ? 'F' : 'E', t_now, (int)len, json);
}

static int opt(char **s, double *v)
{
	char *tok = strtok_r(NULL, " \n", s);

	if (!tok || !strcmp(tok, "-")) {
		return 0;
	}
	*v = strtod(tok, NULL);
	return 1;
}

int main(void)
{
	static struct landing l;
	static struct ld_mean20 m;
	static char line[1 << 16];
	static int16_t acc[4096][3];

	ld_init(&l, LD_TOUCH_G);
	ld_mean20_init(&m);
	while (fgets(line, sizeof(line), stdin)) {
		char *s;
		char *c = strtok_r(line, " \n", &s);

		if (!c) {
			continue;
		}
		if (!strcmp(c, "C")) {
			ld_init(&l, strtod(strtok_r(NULL, " \n", &s), NULL));
		} else if (!strcmp(c, "G")) {
			struct vm_gps g = {0};

			t_now = strtod(strtok_r(NULL, " \n", &s), NULL);
			g.fix_type = atoi(strtok_r(NULL, " \n", &s));
			g.satellites = atoi(strtok_r(NULL, " \n", &s));
			g.has_alt = opt(&s, &g.alt_msl_m);
			g.has_kt = opt(&s, &g.gps_groundspeed_kt);
			g.has_hacc = opt(&s, &g.h_acc_m);
			ld_on_gps(&l, &g, t_now, emit, NULL);
		} else if (!strcmp(c, "I")) {
			t_now = strtod(strtok_r(NULL, " \n", &s), NULL);
			ld_on_impact(&l, strtod(strtok_r(NULL, " \n", &s), NULL), t_now, emit, NULL);
		} else if (!strcmp(c, "M0")) {
			ld_mean20_init(&m);
		} else if (!strcmp(c, "M")) {
			uint32_t first = (uint32_t)strtoul(strtok_r(NULL, " \n", &s), NULL, 10);
			double fs = strtod(strtok_r(NULL, " \n", &s), NULL), lsb = strtod(strtok_r(NULL, " \n", &s), NULL);
			uint32_t n = (uint32_t)atoi(strtok_r(NULL, " \n", &s));
			double pk;

			for (uint32_t i = 0; i < n && i < 4096; i++) {
				for (int a = 0; a < 3; a++) {
					acc[i][a] = (int16_t)atoi(strtok_r(NULL, " \n", &s));
				}
			}
			if (ld_mean20_peak(&m, acc, n, lsb, first, fs, &pk)) {
				printf("P %a\n", pk);
			} else {
				printf("P -\n");
			}
		} else if (!strcmp(c, "R")) {
			char out[64];
			double x = strtod(strtok_r(NULL, " \n", &s), NULL);

			ld_fmt_round(out, sizeof(out), x, atoi(strtok_r(NULL, " \n", &s)));
			printf("r %s\n", out);
		}
	}
	printf("S slow_overflow %u\n", l.slow_overflow);
	return 0;
}
