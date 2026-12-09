/*
 * The C half of tests/parity.py: reads cases.txt, runs src/cs_store.c and src/cs_json.c on it, prints one line per
 * record (outcome + the session line json.dumps would write) and one per REPR. Host build: tests/run.sh.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "box_mavlink.h"
#include "cs_decode.h"
#include "cs_json.h"
#include "cs_store.h"

#define EPOCH_MS 1765238400000LL

static char *unhex(const char *h)
{
	if (strcmp(h, "-") == 0) {
		return strdup("");
	}
	size_t n = strlen(h) / 2;
	char *s = malloc(n + 1);

	for (size_t i = 0; i < n; i++) {
		unsigned v;

		sscanf(h + 2 * i, "%2x", &v);
		s[i] = (char)v;
	}
	s[n] = '\0';
	return s;
}

static char line[1 << 16];

static int next_line(FILE *f)
{
	if (!fgets(line, sizeof(line), f)) {
		return 0;
	}
	line[strcspn(line, "\n")] = '\0';
	return 1;
}

static struct cs_rec *read_fields(FILE *f, unsigned n)
{
	struct cs_rec *r = calloc(1, sizeof(*r));   /* kept for the run: the gate holds pointers into it */

	for (unsigned i = 0; i < n; i++) {
		char k[4096], t[4], v[60000];

		next_line(f);
		v[0] = '\0';
		if (sscanf(line, "F %4095s %3s %59999s", k, t, v) < 2) {
			fprintf(stderr, "bad F line: %s\n", line);
			exit(2);
		}
		char *key = unhex(k);

		switch (t[0]) {
		case 'n': cs_put_null(r, key); break;
		case 'b': cs_put_bool(r, key, atoi(v) != 0); break;
		case 'i': cs_put_int(r, key, strtoll(v, NULL, 10)); break;
		case 'f': cs_put_float(r, key, strtod(v, NULL)); break;
		case 's': cs_put_str(r, key, unhex(v)); break;
		case 'o': cs_put_obj(r, key, read_fields(f, (unsigned)atoi(v))); break;
		default: fprintf(stderr, "bad type %s\n", t); exit(2);
		}
	}
	return r;
}

/* DEC <stream> <seq> <v>...: the fields in tests/parity.py DEC_FIELDS order */
static void hex(char *out, size_t cap, const uint8_t *b, size_t n)
{
	for (size_t i = 0; i < n && 2 * i + 2 < cap; i++) {
		snprintf(out + 2 * i, 3, "%02x", b[i]);
	}
}

/* enc: print the MAVLink 2 frame (box_mavlink.c) instead of the decoded record */
static void decode_line(char *rest, char *out, size_t cap, bool enc)
{
	uint8_t fr[BOX_MAV_FRAME_MAX];
	char *tok[16];
	int n = 0;

	for (char *t = strtok(rest, " "); t && n < 16; t = strtok(NULL, " ")) {
		tok[n++] = t;
	}
	const char *stream = tok[0];
	int sq = atoi(tok[1]);
	char **v = tok + 2;
	struct cs_rec r = {0};

#define I(k) strtoll(v[k], NULL, 10)
#define D(k) ((float)strtod(v[k], NULL))
	if (strcmp(stream, "attitude") == 0) {
		struct mv_attitude m = {(uint32_t)I(0), D(1), D(2), D(3), D(4), D(5), D(6)};

		if (enc) {
			hex(out, cap, fr, box_mav_attitude(fr, &m, (uint8_t)sq, 1, 1));
			return;
		}
		cs_dec_attitude(&r, &m, sq);
	} else if (strcmp(stream, "attitude_q") == 0) {
		struct mv_attitude_q m = {(uint32_t)I(0), D(1), D(2), D(3), D(4), D(5), D(6), D(7)};

		cs_dec_attitude_q(&r, &m, sq);
	} else if (strcmp(stream, "ekf_status") == 0) {
		struct mv_ekf_status m = {(uint16_t)I(0), D(1), D(2), D(3), D(4), D(5), D(6)};

		if (enc) {
			hex(out, cap, fr, box_mav_ekf_status(fr, &m, (uint8_t)sq, 1, 1));
			return;
		}
		cs_dec_ekf_status(&r, &m, sq);
	} else if (strcmp(stream, "wind") == 0) {
		struct mv_wind m = {D(0), D(1), D(2)};

		cs_dec_wind(&r, &m, sq);
	} else if (strcmp(stream, "vfr_hud") == 0) {
		struct mv_vfr_hud m = {D(0), D(1), (int16_t)I(2), (uint16_t)I(3), D(4), D(5)};

		if (enc) {
			hex(out, cap, fr, box_mav_vfr_hud(fr, &m, (uint8_t)sq, 1, 1));
			return;
		}
		cs_dec_vfr_hud(&r, &m, sq);
	} else if (strcmp(stream, "global_position") == 0) {
		struct mv_global_position m = {(uint32_t)I(0), (int32_t)I(1), (int32_t)I(2), (int32_t)I(3), (int32_t)I(4),
					       (int16_t)I(5), (int16_t)I(6), (int16_t)I(7), (uint16_t)I(8)};

		if (enc) {
			hex(out, cap, fr, box_mav_global_position(fr, &m, (uint8_t)sq, 1, 1));
			return;
		}
		cs_dec_global_position(&r, &m, sq);
	} else {
		snprintf(out, cap, "UNKNOWN STREAM %s", stream);
		return;
	}
#undef I
#undef D
	if (cs_json_dumps(out, cap, &r) < 0) {
		snprintf(out, cap, "OVERFLOW");
	}
}

static const char *outcome_name(enum cs_outcome o)
{
	switch (o) {
	case CS_STORED: return "stored";
	case CS_DROPPED_LIST: return "dropped_list";
	case CS_DROPPED_DUP: return "dropped_dup";
	default: return "dropped_cap";
	}
}

int main(int argc, char **argv)
{
	FILE *f = argc > 1 ? fopen(argv[1], "r") : NULL;
	static const char *drop[64], *exempt[64];
	static struct cs_rate rates[64];
	unsigned nd = 0, ne = 0, nr = 0;
	static struct cs_store_cfg cfg;
	static struct cs_store st;
	static char out[1 << 17];
	char a[256], b[256], c[64];

	if (!f) {
		return 2;
	}
	while (next_line(f)) {
		if (sscanf(line, "CFG %255s %255s %63s", a, b, c) == 3) {
			cfg.heartbeat_s = strtod(a, NULL);
			cfg.st_dedupe_s = strtod(b, NULL);
			cfg.st_keep_sev = atoi(c);
		} else if (sscanf(line, "DROP %255s", a) == 1) {
			drop[nd++] = unhex(a);
		} else if (sscanf(line, "EXEMPT %255s", a) == 1) {
			exempt[ne++] = unhex(a);
		} else if (sscanf(line, "RATE %255s %255s", a, b) == 2) {
			rates[nr].stream = unhex(a);
			rates[nr++].hz = strtod(b, NULL);
		} else if (strcmp(line, "END") == 0) {
			cfg.drop = drop;
			cfg.exempt = exempt;
			cfg.rates = rates;
			cs_store_init(&st, &cfg);
		} else if (strcmp(line, "NEW") == 0) {
			cs_store_new_session(&st);
		} else if (strncmp(line, "DEC ", 4) == 0) {
			decode_line(line + 4, out, sizeof(out), false);
			puts(out);
		} else if (strncmp(line, "ENC ", 4) == 0) {
			decode_line(line + 4, out, sizeof(out), true);
			puts(out);
		} else if (strncmp(line, "REPR ", 5) == 0) {
			cs_float_repr(out, sizeof(out), strtod(line + 5, NULL));
			puts(out);
		} else {
			unsigned n = 0;
			bool none = strncmp(line, "NONE ", 5) == 0;

			if (none ? sscanf(line, "NONE %255s %255s", a, b) != 2
				 : sscanf(line, "REC %255s %255s %u", a, b, &n) != 3) {
				fprintf(stderr, "bad line: %s\n", line);
				return 2;
			}
			double now = strtod(a, NULL);
			const char *stream = unhex(b);
			struct cs_rec *data = none ? NULL : read_fields(f, n);

			puts(outcome_name(cs_store_on(&st, stream, data, now)));

			char ts[40];
			struct cs_rec top = {0};

			cs_iso_utc_ms(ts, sizeof(ts), EPOCH_MS + (long long)floor(now * 1000.0));
			cs_put_str(&top, "ts", ts);
			cs_put_str(&top, "stream", stream);
			if (none) {
				cs_put_null(&top, "data");
			} else {
				cs_put_obj(&top, "data", data);
			}
			cs_put_float(&top, "ts_mono", now);
			cs_put_null(&top, "boot_id");
			if (cs_json_dumps(out, sizeof(out), &top) < 0) {
				puts("OVERFLOW");
			} else {
				puts(out);
			}
		}
	}
	return 0;
}
