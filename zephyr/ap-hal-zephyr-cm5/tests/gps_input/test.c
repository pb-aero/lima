/*
 * Host driver for src/gps_input.c (and cm5-firstlight's gps_synth.c + f10.c's NAV-PVT parser).
 *   test fix   : reads fixes from stdin, one per line (see check.py), prints the GPS_INPUT frame of each in hex
 *   test text  : STATUSTEXT frames for "<severity> <id> <chunk_seq> <text>" lines
 *   test synth : the synthetic F10's NAV-PVT at a few moments, through f10_nav_pvt() and the encoder
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "f10.h"
#include "gps_input.h"
#include "gps_synth.h"

static void hex(const uint8_t *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		printf("%02x", b[i]);
	}
	printf("\n");
}

int main(int argc, char **argv)
{
	uint8_t fr[GPS_INPUT_FRAME_MAX];
	struct gps_input m;
	struct f10_fix r;

	if (argc > 1 && !strcmp(argv[1], "synth")) {
		const uint64_t ts[] = {0, 200000, 59800000, 86399800000ULL, 7 * 86400000000ULL + 400000};

		for (size_t i = 0; i < sizeof(ts) / sizeof(ts[0]); i++) {
			uint8_t p[92];

			gps_synth_pvt(p, ts[i]);
			if (!f10_nav_pvt(p, sizeof(p), &r)) {
				return 2;
			}
			r.mono = ts[i] / 1e6;
			gps_input_fields(&m, &r);
			printf("synth %llu ", (unsigned long long)ts[i]);
			hex(fr, gps_input_frame(fr, &m, (uint8_t)i, 1, 220));
		}
		return 0;
	}
	char line[1024];
	unsigned seq = 0;

	if (argc > 1 && !strcmp(argv[1], "text")) {   /* "<severity> <id> <chunk_seq> <text>" per line */
		uint8_t tf[STATUSTEXT_FRAME_MAX];

		while (fgets(line, sizeof(line), stdin)) {
			unsigned sev, id, cs;
			int at = 0;

			line[strcspn(line, "\n")] = 0;
			if (sscanf(line, "%u %u %u %n", &sev, &id, &cs, &at) != 3) {
				return 2;
			}
			hex(tf, statustext_frame(tf, (uint8_t)sev, line + at, strlen(line + at), (uint16_t)id, (uint8_t)cs,
						 (uint8_t)seq++, 1, 220));
		}
		return 0;
	}

	while (fgets(line, sizeof(line), stdin)) {
		int fix_ok, has_utc, has_dop;

		memset(&r, 0, sizeof(r));
		if (sscanf(line, "%u %d %d %d %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %d %lf %d %lf %lf %lf",
			   &r.itow_ms, &r.fix_type, &fix_ok, &r.satellites, &r.lat, &r.lon, &r.alt_msl_m, &r.h_acc_m,
			   &r.v_acc_m, &r.vel_n, &r.vel_e, &r.vel_d, &r.s_acc_ms, &r.pdop, &has_utc, &r.utc, &has_dop,
			   &r.hdop, &r.vdop, &r.mono) != 20) {
			fprintf(stderr, "bad line: %s", line);
			return 2;
		}
		r.fix_ok = fix_ok;
		r.has_utc = has_utc;
		r.has_dop = has_dop;
		gps_input_fields(&m, &r);
		hex(fr, gps_input_frame(fr, &m, (uint8_t)seq++, 1, 220));
	}
	return 0;
}
