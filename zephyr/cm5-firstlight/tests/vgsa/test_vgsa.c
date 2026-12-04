/*
 * test_vgsa.c — the C side of the VGSA parity test: runs a scenario (ref.py gen) through src/vgsa.c the way
 * ref.py runs it through vgsa_callouts.py + stall_recovery.py, and prints the same trace, byte for byte.
 *
 *   test_vgsa <scenario> <out_trace>
 */
#include "vgsa.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *T;

static void g(char *buf, size_t n, bool set, double x)
{
	if (!set) {
		snprintf(buf, n, "None");
	} else {
		snprintf(buf, n, "%.17g", x);
	}
}

static void on_note(void *ctx, const struct vgsa_note *e)
{
	(void)ctx;
	char t[40];

	g(t, sizeof(t), e->has_t, e->t);
	if (e->why) {
		fprintf(T, "N %s %s \"%s\" %s\n", e->ev, e->key, e->why, t);
	} else {
		fprintf(T, "N %s %s None %s\n", e->ev, e->key, t);
	}
}

/* the stand-in ladder — identical to ref.py's FakeLadder, NOT DELTA's CalloutLadder */
struct fake_ladder {
	int band;
};

static const double RUNGS[4] = {15.0, 10.0, 5.0, 0.0};

static void quiet_str(char *buf, size_t n, unsigned mask)
{
	buf[0] = '\0';
	for (int i = 0; i < 4; i++) {
		if (mask & (1u << i)) {
			if (buf[0]) {
				strncat(buf, ",", n - strlen(buf) - 1);
			}
			strncat(buf, vgsa_dsma_word(VGSA_DSMA_FIRST + i), n - strlen(buf) - 1);
		}
	}
	if (!buf[0]) {
		snprintf(buf, n, "-");
	}
}

static int fake_ladder(void *ctx, bool has_v, double v, bool mute, bool buffet, unsigned quiet, double t, int out[4])
{
	struct fake_ladder *L = ctx;
	char ts[40], vs[40], qs[64];

	g(ts, sizeof(ts), true, t);
	g(vs, sizeof(vs), has_v, v);
	quiet_str(qs, sizeof(qs), quiet);
	fprintf(T, "L t=%s v=%s mute=%d buffet=%d quiet=%s\n", ts, vs, mute, buffet, qs);
	if (!has_v) {
		L->band = 0;
		return 0;
	}
	int level = 0;

	for (int i = 0; i < 4; i++) {
		level += v < RUNGS[i];
	}
	if (mute || level <= L->band) {
		L->band = level;
		return 0;
	}
	int n = 0;

	for (int i = L->band; i < level; i++) {
		if (!(quiet & (1u << i))) {
			out[0] = VGSA_DSMA_FIRST + i;      /* [-1:]: the deepest new rung that is not quiet */
			n = 1;
		}
	}
	L->band = level;
	return n;
}

static struct vgsa_arbiter arb;
static struct vgsa_callouts cal;
static struct stall_recovery rec;

static const char *axis_name(int a)
{
	return a == VGSA_AXIS_ROLL ? "roll" : "pitch";
}

static void state(char *buf, size_t n)
{
	char b[40], h[64], v0[40], v1[40];

	g(b, sizeof(b), true, arb.busy_until);
	if (arb.held) {
		char at[40];

		g(at, sizeof(at), true, arb.held_at);
		snprintf(h, sizeof(h), "%s@%s", vgsa_dsma_word(arb.held_key), at);
	} else {
		snprintf(h, sizeof(h), "-");
	}
	g(v0, sizeof(v0), arb.voice_last_set[0], arb.voice_last[0]);
	g(v1, sizeof(v1), arb.voice_last_set[1], arb.voice_last[1]);
	snprintf(buf, n, "busy=%s held=%s vl=%s,%s rr=%s hard=%d", b, h, v0, v1, axis_name(arb.rr_axis), arb.hard);
}

static void rstate(char *buf, size_t n)
{
	char e[40];

	g(e, sizeof(e), rec.ended_set, rec.ended_at);
	snprintf(buf, n, "rec=%d,%d,%u,%s,%s", stall_recovery_active(&rec), rec.dropped, rec.count, e,
		 rec.ended_why ? rec.ended_why : "None");
}

static bool num(const char *s, double *x)
{
	if (strcmp(s, "N") == 0) {
		return false;
	}
	*x = strtod(s, NULL);
	return true;
}

static int word_key(const char *w)
{
	for (int k = VGSA_DSMA_FIRST; k < VGSA_NKEYS; k++) {
		if (strcmp(vgsa_dsma_word(k), w) == 0) {
			return k;
		}
	}
	fprintf(stderr, "unknown DSMA word %s\n", w);
	exit(2);
}

static int wind(const char *s)
{
	return strcmp(s, "learning") == 0 ? VGSA_WIND_LEARNING : strcmp(s, "other") == 0 ? VGSA_WIND_OTHER : VGSA_WIND_ABSENT;
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: test_vgsa <scenario> <out_trace>\n");
		return 2;
	}
	FILE *S = fopen(argv[1], "r");

	T = fopen(argv[2], "w");
	if (!S || !T) {
		perror("open");
		return 2;
	}
	static char line[512];
	static char body[200000][160];
	int nb = 0;
	double dur[VGSA_NKEYS] = {0};
	bool has[VGSA_NKEYS] = {0};

	while (fgets(line, sizeof(line), S)) {
		char k[32];
		double d;

		if (line[0] == 'D' && sscanf(line, "D %31s %lf", k, &d) == 2) {
			for (int i = 0; i < VGSA_NKEYS; i++) {
				if (strcmp(k, vgsa_key_name(i)) == 0) {
					dur[i] = d;
					has[i] = true;
				}
			}
		} else if (line[0] != '\n' && line[0]) {
			if (nb >= 200000 || strlen(line) >= sizeof(body[0])) {
				fprintf(stderr, "scenario too big\n");
				return 2;
			}
			strcpy(body[nb++], line);
		}
	}
	/* D lines are read with sscanf %lf above, which is strtod: correctly rounded, as Python's float() */
	struct fake_ladder L = {0};
	struct vgsa_dsma_events ev;

	vgsa_arbiter_init(&arb, dur, has, on_note, NULL);
	vgsa_callouts_init(&cal, &arb, VGSA_VOICE_THRESHOLD_DEG);
	stall_recovery_init(&rec);
	vgsa_dsma_events_init(&ev, fake_ladder, &L);
	for (int k = 0; k < VGSA_NKEYS; k++) {
		fprintf(T, "G %s %.17g\n", vgsa_key_name(k), vgsa_clip_gain(k));
	}

	for (int i = 0; i < nb; i++) {
		char *tok[16];
		int nt = 0;

		for (char *p = strtok(body[i], " \n"); p && nt < 16; p = strtok(NULL, " \n")) {
			tok[nt++] = p;
		}
		char st[256], rs[160];
		int started[VGSA_MAX_STARTED];
		char c = tok[0][0];

		if (c == 'W') {
			double r = strtod(tok[1], NULL), pt = strtod(tok[2], NULL), y = strtod(tok[3], NULL), q[4], er, ep;
			struct vgsa_due due[2];
			int nd = vgsa_law(r, pt, VGSA_VOICE_THRESHOLD_DEG, due);
			char ds[256] = "";

			for (int d = 0; d < nd; d++) {
				char one[128];

				snprintf(one, sizeof(one), "%s%s:%s:%.17g:%.17g", d ? "," : "", axis_name(due[d].axis),
					 vgsa_key_name(due[d].phrase), due[d].mag, vgsa_voice_gap_s(due[d].mag));
				strncat(ds, one, sizeof(ds) - strlen(ds) - 1);
			}
			vgsa_euler_deg_to_quat(r, pt, y, q);
			vgsa_quat_to_euler_deg(q, &er, &ep);
			fprintf(T, "W %d due=[%s] q=%.17g,%.17g,%.17g,%.17g e=%.17g,%.17g\n", i, ds, q[0], q[1], q[2], q[3], er, ep);
		} else if (c == 'B') {
			double now = strtod(tok[1], NULL), roll = 0, pitch = 0, agl = 0, yaw = strtod(tok[5], NULL);
			bool hr = num(tok[2], &roll), hp = num(tok[3], &pitch), ha = num(tok[4], &agl);
			bool has_att = hr && hp;

			if (stall_recovery_active(&rec)) {
				stall_recovery_update(&rec, now, hp, pitch);
			}
			bool hold = stall_recovery_active(&rec);
			int ns = vgsa_callouts_update(&cal, has_att, roll, pitch, now, ha, agl, tok[6][0] == '1', yaw, hold,
						      started);
			char r0[40], r1[40], due[256] = "", ss[256] = "", q[200];

			g(r0, sizeof(r0), cal.rp_set, cal.roll);
			g(r1, sizeof(r1), cal.rp_set, cal.pitch);
			for (int d = 0; d < cal.n_due; d++) {
				char m[40], one[96];

				g(m, sizeof(m), true, cal.due[d].mag);
				snprintf(one, sizeof(one), "%s%s:%s:%s", d ? "," : "", axis_name(cal.due[d].axis),
					 vgsa_key_name(cal.due[d].phrase), m);
				strncat(due, one, sizeof(due) - strlen(due) - 1);
			}
			for (int s = 0; s < ns; s++) {
				if (s) {
					strncat(ss, ",", sizeof(ss) - strlen(ss) - 1);
				}
				strncat(ss, vgsa_key_name(started[s]), sizeof(ss) - strlen(ss) - 1);
			}
			if (cal.q_set) {
				snprintf(q, sizeof(q), "%.17g,%.17g,%.17g,%.17g", cal.q[0], cal.q[1], cal.q[2], cal.q[3]);
			} else {
				snprintf(q, sizeof(q), "None");
			}
			state(st, sizeof(st));
			rstate(rs, sizeof(rs));
			fprintf(T, "B %d gate=%s rp=%s,%s due=[%s] started=[%s] %s %s q=%s why=\"%s\"\n", i,
				vgsa_gate_name(cal.gate), r0, r1, due, ss, st, rs, q, cal.why);
		} else if (c == 'S') {
			stall_recovery_stall(&rec, strtod(tok[1], NULL));
			rstate(rs, sizeof(rs));
			fprintf(T, "S %d %s\n", i, rs);
		} else if (c == 'O') {
			bool ok = vgsa_arbiter_offer_dsma(&arb, word_key(tok[2]), strtod(tok[1], NULL));

			state(st, sizeof(st));
			fprintf(T, "O %d ok=%d %s\n", i, ok, st);
		} else if (c == 'C') {
			vgsa_arbiter_cut(&arb, strtod(tok[1], NULL));
			state(st, sizeof(st));
			fprintf(T, "C %d %s\n", i, st);
		} else if (c == 'E') {
			vgsa_arbiter_clip_ended(&arb, strtod(tok[1], NULL));
			state(st, sizeof(st));
			fprintf(T, "E %d %s\n", i, st);
		} else if (c == 'R') {
			vgsa_arbiter_reset_voice_timing(&arb);
			state(st, sizeof(st));
			fprintf(T, "R %d %s\n", i, st);
		} else if (c == 'X') {
			vgsa_dsma_events_reset(&ev);
			L.band = 0;
			fprintf(T, "X %d\n", i);
		} else if (c == 'M') {
			double now = strtod(tok[1], NULL), agl = 0, tick = 0, seq = 0, sp = 0, cue = 0;
			bool ha = num(tok[2], &agl), ht = num(tok[3], &tick);
			int wo = strcmp(tok[4], "N") == 0 ? -1 : wind(tok[4]);
			struct vgsa_dsma_out o = {0};

			o.has_seq = num(tok[7], &seq);
			o.seq = seq;
			o.wind_state = wind(tok[8]);
			o.has_speed = num(tok[9], &sp);
			o.speed = sp;
			o.has_cue = num(tok[10], &cue);
			o.cue = cue;
			if (strcmp(tok[11], "-") != 0) {
				char *save = NULL;

				for (char *w = strtok_r(tok[11], ",", &save); w; w = strtok_r(NULL, ",", &save)) {
					o.quiet_mask |= 1u << (word_key(w) - VGSA_DSMA_FIRST);
				}
			}
			int evs[8];
			int ne = vgsa_dsma_events_update(&ev, &o, now, ha, agl, ht, tick, wo, tok[5][0] == '1',
							 tok[6][0] == '1', evs);
			char es[160] = "";

			for (int e = 0; e < ne; e++) {
				if (e) {
					strncat(es, ",", sizeof(es) - strlen(es) - 1);
				}
				strncat(es, evs[e] == VGSA_EV_BEEP ? "beep" : vgsa_key_name(evs[e]), sizeof(es) - strlen(es) - 1);
			}
			fprintf(T, "M %d ev=[%s] beeps=%u\n", i, es, ev.beeps);
			for (int e = 0; e < ne; e++) {
				if (evs[e] != VGSA_EV_BEEP) {
					bool ok = vgsa_arbiter_offer_dsma(&arb, evs[e], now);

					state(st, sizeof(st));
					fprintf(T, "O %d ok=%d %s\n", i, ok, st);
				}
			}
		}
	}
	fclose(T);
	return arb.started_overflow ? 3 : 0;
}
