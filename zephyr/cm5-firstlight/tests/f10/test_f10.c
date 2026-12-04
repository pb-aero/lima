/*
 * test_f10.c — src/f10.c driven by the fake F10 of tests/f10/ref.py (same rules, written again in C), writing the
 * same trace as ref.py's run of aeronode's own f10_reader.main().   test_f10 <scenario> <trace>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "f10.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define T0 1000.0
#define W0 1795000000.0

struct ev { double t; long seq; uint8_t *b; size_t n, off; };
struct dump { double gap; int nf; uint8_t **f; size_t *n; };
struct blobv { uint8_t *b; size_t n; };

static struct {
	double end, stop, acc;
	bool db, has_acc, stop_fired;
	char why[128];
	struct ev *q;
	size_t nq, cap, h;
	long seq;
	struct blobv sat[512], rf[512];
	int nsat, nrf, ndump, n_sat, n_rf, n_dump, n_mga;
	struct dump dumps[16];
	bool refuse[256];
	bool has_blob, has_meta;
	struct blobv blob;
	struct f10_db_meta meta;
	bool has_coarse;
	char coarse[64];
	double t;
	long k;                                   /* blocking reads so far */
	FILE *tr;
} S;

static struct f10 F;

static uint8_t *unhex(const char *h, size_t *n)
{
	size_t k = strlen(h) / 2;
	uint8_t *b = malloc(k ? k : 1);

	for (size_t i = 0; i < k; i++) {
		unsigned v;

		sscanf(h + 2 * i, "%2x", &v);
		b[i] = (uint8_t)v;
	}
	*n = k;
	return b;
}

static void hexout(const uint8_t *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		fprintf(S.tr, "%02x", b[i]);
	}
}

static int ev_cmp(const struct ev *a, double t, long seq) { return a->t < t || (a->t == t && a->seq < seq) ? -1 : 1; }

static void add(double t, uint8_t *b, size_t n)
{
	if (S.nq == S.cap) {
		S.cap = S.cap ? 2 * S.cap : 1024;
		S.q = realloc(S.q, S.cap * sizeof(*S.q));
	}
	size_t lo = S.h, hi = S.nq;                   /* bisect.insort(..., lo=h) on (time, seq) */

	while (lo < hi) {
		size_t mid = (lo + hi) / 2;

		if (ev_cmp(&S.q[mid], t, S.seq) < 0) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	memmove(&S.q[lo + 1], &S.q[lo], (S.nq - lo) * sizeof(*S.q));
	S.q[lo] = (struct ev){t, S.seq++, b, n, 0};
	S.nq++;
}

static void add_ubx(double t, uint8_t cls, uint8_t id, const uint8_t *p, size_t n)
{
	uint8_t *b = malloc(8 + n);

	add(t, b, f10_ubx(b, cls, id, p, (uint16_t)n));
}

static size_t take(uint8_t *out, size_t cap)
{
	size_t o = 0;

	while (S.h < S.nq && S.q[S.h].t <= S.t && o < cap) {
		struct ev *e = &S.q[S.h];
		size_t k = cap - o < e->n - e->off ? cap - o : e->n - e->off;

		memcpy(out + o, e->b + e->off, k);
		o += k;
		e->off += k;
		if (e->off == e->n) {
			S.h++;
		}
	}
	return o;
}

/* ---- the port ---- */

static int p_read(void *c, uint8_t *b, size_t cap)
{
	(void)c;
	if (S.t >= S.end) {
		return -1;
	}
	S.t += 0.05 + (double)(S.k * 7919 % 1000) * 1e-7;   /* pyserial's 50 ms, plus a little jitter */
	S.k++;
	if (S.stop >= 0 && !S.stop_fired && S.t >= S.stop) {
		S.stop_fired = true;
		f10_request_stop(&F);
	}
	return (int)take(b, cap);
}

static size_t p_read_now(void *c, uint8_t *b, size_t cap) { (void)c; return take(b, cap); }

static void p_write(void *c, const uint8_t *b, size_t n)
{
	(void)c;
	fprintf(S.tr, "W ");
	hexout(b, n);
	fprintf(S.tr, "\n");
	for (size_t i = 0; i + 8 <= n;) {
		size_t ln = b[i + 4] | (b[i + 5] << 8);
		uint8_t cls = b[i + 2], id = b[i + 3];
		const uint8_t *p = b + i + 6;
		size_t have = n - (i + 6) < ln ? n - (i + 6) : ln;   /* p[:4] of what is there */

		if (cls == 0x01 && id == 0x35 && ln == 0) {
			if (S.nsat) {
				add_ubx(S.t + 0.010, 0x01, 0x35, S.sat[S.n_sat % S.nsat].b, S.sat[S.n_sat % S.nsat].n);
			}
			S.n_sat++;
		} else if (cls == 0x0a && id == 0x38 && ln == 0) {
			if (S.nrf) {
				add_ubx(S.t + 0.012, 0x0a, 0x38, S.rf[S.n_rf % S.nrf].b, S.rf[S.n_rf % S.nrf].n);
			}
			S.n_rf++;
		} else if (cls == 0x13 && id == 0x80 && ln == 0) {
			if (S.ndump) {
				struct dump *d = &S.dumps[S.n_dump % S.ndump];

				for (int j = 0; j < d->nf; j++) {
					add_ubx(S.t + 0.05 + j * d->gap, 0x13, 0x80, d->f[j], d->n[j]);
				}
			}
			S.n_dump++;
		} else if (cls == 0x13 && (id == 0x40 || id == 0x80) && ln > 0) {
			bool ok = !(S.n_mga < 256 && S.refuse[S.n_mga]);
			uint8_t a[8] = {ok ? 1 : 0, 0, ok ? 0 : 2, id, 0, 0, 0, 0};

			memcpy(a + 4, p, have < 4 ? have : 4);
			add_ubx(S.t + 0.004, 0x13, 0x60, a, 8);
			S.n_mga++;
		}
		i += 8 + ln;
	}
}

static double p_mono(void *c) { (void)c; return S.t; }
static double p_wall(void *c) { (void)c; return W0 + (S.t - T0); }
static void p_sleep(void *c, double s) { (void)c; S.t += s; }
static double p_uptime(void *c) { (void)c; return (S.t - T0) + 7.25; }
static void p_print(void *c, const char *l) { (void)c; fprintf(S.tr, "P %s\n", l); }
static void p_publish(void *c, const char *l) { (void)c; fprintf(S.tr, "J %s\n", l); }

static int p_time_acc(void *c, double *acc, const char **why)
{
	(void)c;
	*acc = S.acc;
	*why = S.why;
	return S.has_acc;
}

static bool p_db_load(void *c, const uint8_t **b, size_t *n, bool *has_meta, struct f10_db_meta *m)
{
	(void)c;
	*has_meta = S.has_meta;
	*m = S.meta;
	if (!S.has_blob) {
		return false;
	}
	*b = S.blob.b;
	*n = S.blob.n;
	return true;
}

static void p_db_save(void *c, const uint8_t *b, size_t n, const struct f10_db_meta *m)
{
	(void)c;
	fprintf(S.tr, "F db %zu ", n);
	hexout(b, n);
	fprintf(S.tr, "\nM utc=%s entries=%d bytes=%zu pos=", m->utc, m->entries, m->bytes);
	if (m->has_pos) {
		fprintf(S.tr, "f%.17g,f%.17g,f%.17g,f%.17g\n", m->lat, m->lon, m->alt_m, m->hacc_m);
	} else {
		fprintf(S.tr, "null\n");
	}
}

static void p_coarse(void *c, const char *line)
{
	(void)c;
	if (S.has_coarse && !strcmp(S.coarse, line)) {
		return;
	}
	S.has_coarse = true;
	snprintf(S.coarse, sizeof(S.coarse), "%s", line);
	fprintf(S.tr, "C %.*s\n", (int)strlen(line) - 1, line);
}

/* ---- the scenario ---- */

/* Parses (and cuts up) a whole scenario file held in memory. */
static void load(char *text)
{
	char *next;

	for (char *line = text; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next) {
			*next++ = 0;
		}
		size_t len = strlen(line);
		char *v = strchr(line, ' ');

		v = v ? v + 1 : line + len;
		if (!strncmp(line, "HDR ", 4)) {
			char acc[32];
			int db, k = 0;

			sscanf(v, "%lf %lf %d %31s %n", &S.end, &S.stop, &db, acc, &k);
			S.db = db;
			S.has_acc = strcmp(acc, "none") != 0;
			S.acc = S.has_acc ? strtod(acc, NULL) : 0;
			snprintf(S.why, sizeof(S.why), "%s", v + k);
		} else if (!strncmp(line, "E ", 2)) {
			char *sp = strchr(v, ' ');
			size_t n;
			double t = strtod(v, NULL);
			uint8_t *b = unhex(sp + 1, &n);

			add(t, b, n);
		} else if (!strncmp(line, "SAT ", 4)) {
			S.sat[S.nsat].b = unhex(v, &S.sat[S.nsat].n);
			S.nsat++;
		} else if (!strncmp(line, "RF ", 3)) {
			S.rf[S.nrf].b = unhex(v, &S.rf[S.nrf].n);
			S.nrf++;
		} else if (!strncmp(line, "DUMP ", 5)) {
			struct dump *d = &S.dumps[S.ndump++];
			char *save = NULL, *tok = strtok_r(v, " ", &save);

			d->gap = strtod(tok, NULL);
			d->f = calloc(256, sizeof(*d->f));
			d->n = calloc(256, sizeof(*d->n));
			while ((tok = strtok_r(NULL, " ", &save))) {
				d->f[d->nf] = unhex(tok, &d->n[d->nf]);
				d->nf++;
			}
		} else if (!strncmp(line, "REFUSE", 6)) {
			char *save = NULL, *tok = strtok_r(v, " ", &save);

			for (; tok; tok = strtok_r(NULL, " ", &save)) {
				S.refuse[atoi(tok)] = true;
			}
		} else if (!strncmp(line, "DBBLOB ", 7)) {
			S.has_blob = true;
			S.blob.b = unhex(v, &S.blob.n);
		} else if (!strncmp(line, "DBMETA ", 7)) {
			char utc[32];
			int k = sscanf(v, "%31s %lf %lf %lf %lf", utc, &S.meta.lat, &S.meta.lon, &S.meta.alt_m, &S.meta.hacc_m);

			S.has_meta = true;
			snprintf(S.meta.utc, sizeof(S.meta.utc), "%s", utc);
			S.meta.has_pos = k == 5;
		} else if (!strncmp(line, "COARSE ", 7)) {
			S.has_coarse = true;
			snprintf(S.coarse, sizeof(S.coarse), "%s\n", v);
		}
	}
}

static FILE *trace_out;

static void run(char *scenario)
{
	free(S.q);
	memset(&S, 0, sizeof(S));
	S.t = T0;
	S.tr = trace_out;
	load(scenario);
	struct f10_port port = {
		.read = p_read, .read_now = p_read_now, .write = p_write, .mono = p_mono, .wall = p_wall,
		.sleep = p_sleep, .uptime = p_uptime, .print = p_print, .publish = p_publish, .time_acc = p_time_acc,
		.db_load = S.db ? p_db_load : NULL, .db_save = p_db_save, .coarse_save = p_coarse,
		.port_name = "/dev/ttyAMA0", .baud = 230400,
	};
	int r;

	f10_start(&F, &port);
	while ((r = f10_loop_once(&F)) == 0) {
	}
	fprintf(S.tr, r == 1 ? "E stopped\n" : "E end\n");
}

#ifdef __ZEPHYR__
/* tests/f10/qemu: the scenarios are compiled in (scn.inc, from qemu.sh); traces go to the console between markers. */
#include "scn.inc"

int main(void)
{
	for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		size_t n = strlen(scenarios[i].text);
		char *buf = malloc(n + 1);

		memcpy(buf, scenarios[i].text, n + 1);
		printf("=== BEGIN %s\n", scenarios[i].name);
		trace_out = stdout;
		run(buf);
		printf("=== END %s\n", scenarios[i].name);
	}
	printf("=== ALL DONE\n");
	return 0;
}
#else
int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: test_f10 <scenario> <trace>\n");
		return 2;
	}
	FILE *fh = fopen(argv[1], "rb");

	if (!fh) {
		perror(argv[1]);
		return 2;
	}
	fseek(fh, 0, SEEK_END);
	long n = ftell(fh);
	char *buf = malloc((size_t)n + 1);

	fseek(fh, 0, SEEK_SET);
	buf[fread(buf, 1, (size_t)n, fh)] = 0;
	fclose(fh);
	FILE *tr = fopen(argv[2], "w");

	trace_out = tr;
	run(buf);
	fclose(tr);
	return 0;
}
#endif
