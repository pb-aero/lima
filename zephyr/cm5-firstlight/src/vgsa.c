/*
 * vgsa.c — see vgsa.h. Ported from aeronode scripts/cues/vgsa_callouts.py + stall_recovery.py @ 9cb11b7; the comments
 * give the Python's own source references. Arithmetic is written in the Python's order (and built without FP
 * contraction) so the smoothed attitude comes out bit-identical on the same libm.
 */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF      /* GCC ignores this pragma: the build's -ffp-contract=off is what holds there */
#endif

#include "vgsa.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* math.pi, bit for bit (0x400921FB54442D18); M_PI is not in strict C17 (picolibc leaves it out) */
#define PY_PI 3.141592653589793
/* INFINITY is a float; spelled as a double so nothing promotes it implicitly */
#define NEG_INF (-(double)INFINITY)

static const char *const key_names[VGSA_NKEYS] = {
	"roll_left", "roll_right", "pitch_up", "pitch_down",
	"dsma:caution_15", "dsma:caution_10", "dsma:caution_5", "dsma:stall",
};

const char *vgsa_key_name(int key)
{
	return (key >= 0 && key < VGSA_NKEYS) ? key_names[key] : "?";
}

const char *vgsa_dsma_word(int key)
{
	return (key >= VGSA_DSMA_FIRST && key < VGSA_NKEYS) ? key_names[key] + 5 : NULL;
}

static bool is_red(int key)
{
	return key == VGSA_DSMA_STALL;            /* DSMA_RED = {"stall"} (controller.ts:75) */
}

/* Python min(a, b) / max(a, b): the first argument unless the second is strictly smaller / larger */
static double py_min(double a, double b) { return b < a ? b : a; }
static double py_max(double a, double b) { return b > a ? b : a; }

/* ── PART 1: the law ─────────────────────────────────────────────────────────────────────────────────────────── */
int vgsa_law(double roll_deg, double pitch_deg, double threshold_deg, struct vgsa_due due[2])
{
	int n = 0;

	if (roll_deg <= -threshold_deg) {
		due[n++] = (struct vgsa_due){VGSA_AXIS_ROLL, VGSA_ROLL_RIGHT, -90, -roll_deg};
	} else if (roll_deg >= threshold_deg) {
		due[n++] = (struct vgsa_due){VGSA_AXIS_ROLL, VGSA_ROLL_LEFT, 90, roll_deg};
	}
	if (pitch_deg >= threshold_deg) {
		due[n++] = (struct vgsa_due){VGSA_AXIS_PITCH, VGSA_PITCH_DOWN, 0, pitch_deg};
	} else if (pitch_deg <= -threshold_deg) {
		due[n++] = (struct vgsa_due){VGSA_AXIS_PITCH, VGSA_PITCH_UP, 180, -pitch_deg};
	}
	return n;
}

double vgsa_voice_gap_s(double mag_deg)
{
	double k = py_max(0.0, py_min(1.0, mag_deg / VGSA_PULSE_FULL_SCALE_DEG));

	return VGSA_VOICE_REPEAT_MAX_S - (VGSA_VOICE_REPEAT_MAX_S - VGSA_VOICE_REPEAT_MIN_S) * pow(k, VGSA_PULSE_EXP);
}

double vgsa_clip_gain(int key)
{
	if (vgsa_dsma_word(key)) {
		return VGSA_DSMA_PRIORITY * 1.0 / VGSA_VOICE_GAIN * VGSA_VOICE_GAIN;
	}
	return 1.0 * 1.0 * VGSA_VOICE_GAIN;
}

/* _qnorm: sum(c * c for c in q) is ((w*w + x*x) + y*y) + z*z, left to right (CPython < 3.12 sum) */
static void qnorm(const double q[4], double out[4])
{
	double s = q[0] * q[0];

	s = s + q[1] * q[1];
	s = s + q[2] * q[2];
	s = s + q[3] * q[3];
	double n = sqrt(s);

	if (n != 0.0) {
		for (int i = 0; i < 4; i++) {
			out[i] = q[i] / n;
		}
	} else {
		out[0] = 1.0;
		out[1] = out[2] = out[3] = 0.0;
	}
}

void vgsa_euler_deg_to_quat(double roll, double pitch, double yaw, double q[4])
{
	const double d = PY_PI / 180;

	if (yaw == 0.0) {
		yaw = 0.0;               /* `(yaw or 0.0)`: a -0.0 yaw is falsy in Python and becomes +0.0 */
	}
	double r = roll * d / 2, p = pitch * d / 2, y = yaw * d / 2;
	double cr = cos(r), sr = sin(r), cp = cos(p), sp = sin(p), cy = cos(y), sy = sin(y);

	q[0] = cr * cp * cy + sr * sp * sy;
	q[1] = sr * cp * cy - cr * sp * sy;
	q[2] = cr * sp * cy + sr * cp * sy;
	q[3] = cr * cp * sy - sr * sp * cy;
}

/* math.degrees(x) is x * (180.0 / pi) in CPython */
static double py_degrees(double x)
{
	return x * (180.0 / PY_PI);
}

void vgsa_quat_to_euler_deg(const double q[4], double *roll, double *pitch)
{
	double n[4];

	qnorm(q, n);
	double w = n[0], x = n[1], y = n[2], z = n[3];
	double r = atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y));
	double sp = 2 * (w * y - z * x);
	double p = fabs(sp) >= 1 ? copysign(PY_PI / 2, sp) : asin(sp);

	*roll = py_degrees(r);
	*pitch = py_degrees(p);
}

void vgsa_qslerp(const double a[4], const double b[4], double t, double out[4])
{
	double an[4], bn[4];

	qnorm(a, an);
	qnorm(b, bn);
	double dot = an[0] * bn[0];

	dot = dot + an[1] * bn[1];
	dot = dot + an[2] * bn[2];
	dot = dot + an[3] * bn[3];
	if (dot < 0) {
		for (int i = 0; i < 4; i++) {
			bn[i] = -bn[i];
		}
		dot = -dot;
	}
	if (dot > 0.9995) {
		double l[4];

		for (int i = 0; i < 4; i++) {
			l[i] = an[i] + (bn[i] - an[i]) * t;
		}
		qnorm(l, out);
		return;
	}
	double th0 = acos(dot);
	double th = th0 * t, s = sin(th0);
	double s0 = cos(th) - dot * sin(th) / s, s1 = sin(th) / s;

	for (int i = 0; i < 4; i++) {
		out[i] = s0 * an[i] + s1 * bn[i];
	}
}

double vgsa_smooth_alpha(double dt_s)
{
	return 1 - exp(-dt_s / VGSA_TONE_TAU_S);
}

/* ── the voice arbiter ───────────────────────────────────────────────────────────────────────────────────────── */
static void note(struct vgsa_arbiter *a, const char *ev, int key, const char *why, bool has_t, double t)
{
	if (a->note) {
		struct vgsa_note n = {ev, vgsa_dsma_word(key), why, has_t, t};

		a->note(a->note_ctx, &n);
	}
}

void vgsa_arbiter_init(struct vgsa_arbiter *a, const double dur[VGSA_NKEYS], const bool has[VGSA_NKEYS],
		       vgsa_note_fn note_fn, void *note_ctx)
{
	memset(a, 0, sizeof(*a));
	for (int k = 0; k < VGSA_NKEYS; k++) {
		a->has[k] = has[k];
		a->dur[k] = has[k] ? dur[k] : 0.0;
	}
	a->gap_scale = VGSA_CALLOUT_GAP_SCALE;
	a->busy_until = NEG_INF;
	a->rr_axis = VGSA_AXIS_ROLL;
	a->note = note_fn;
	a->note_ctx = note_ctx;
}

static bool start(struct vgsa_arbiter *a, int key, double now)
{
	if (now < a->busy_until || !a->has[key]) {
		return false;
	}
	a->busy_until = now + a->dur[key] + VGSA_CHANNEL_GAP_S;
	if (a->n_started < VGSA_MAX_STARTED) {
		a->started[a->n_started++] = key;
	} else {
		a->started_overflow++;
	}
	return true;
}

void vgsa_arbiter_clip_ended(struct vgsa_arbiter *a, double now)
{
	a->busy_until = now + VGSA_CHANNEL_GAP_S;
}

void vgsa_arbiter_cut(struct vgsa_arbiter *a, double now)
{
	a->busy_until = now;
}

int vgsa_arbiter_take(struct vgsa_arbiter *a, int out[VGSA_MAX_STARTED])
{
	int n = a->n_started;

	memcpy(out, a->started, (size_t)n * sizeof(int));
	a->n_started = 0;
	return n;
}

void vgsa_arbiter_set_hard(struct vgsa_arbiter *a, bool hard, const char *why)
{
	a->hard = hard;
	snprintf(a->hard_why, sizeof(a->hard_why), "%s", why);
	if (hard && a->held) {
		char w[VGSA_WHY_LEN + 20];

		snprintf(w, sizeof(w), "output muted - %s", why);
		note(a, "dropped", a->held_key, w, false, 0);
		a->held = false;
	}
}

bool vgsa_arbiter_offer_dsma(struct vgsa_arbiter *a, int key, double now)
{
	char w[VGSA_WHY_LEN + 20];

	note(a, "offered", key, NULL, true, now);
	if (a->hard) {
		snprintf(w, sizeof(w), "output muted - %s", a->hard_why);
		note(a, "dropped", key, w, true, now);
		return false;
	}
	if (a->held && is_red(a->held_key) && !is_red(key)) {
		snprintf(w, sizeof(w), "red %s is held", vgsa_dsma_word(a->held_key));
		note(a, "dropped", key, w, true, now);
		return false;
	}
	if (a->held) {
		snprintf(w, sizeof(w), "by %s", vgsa_dsma_word(key));
		note(a, "replaced", a->held_key, w, true, now);
	}
	a->held = true;
	a->held_key = key;
	a->held_at = now;
	vgsa_arbiter_pump(a, now, NULL, 0);
	if (a->held && a->held_key == key) {
		note(a, "held", key, "channel busy", true, now);
	}
	return true;
}

void vgsa_arbiter_pump(struct vgsa_arbiter *a, double now, const struct vgsa_due *due, int n_due)
{
	if (now < a->busy_until) {
		return;
	}
	if (a->held && !is_red(a->held_key) && now - a->held_at > VGSA_DSMA_HOLD_S) {
		char w[48];

		snprintf(w, sizeof(w), "channel busy for %.1f s", VGSA_DSMA_HOLD_S);
		note(a, "dropped", a->held_key, w, true, now);
		a->held = false;
	}
	bool spoke = false;
	double last = 0;

	for (int i = 0; i < 2; i++) {
		if (a->voice_last_set[i] && (!spoke || a->voice_last[i] > last)) {
			last = a->voice_last[i];
			spoke = true;
		}
	}
	bool starved = n_due > 0 && spoke && now - last > VGSA_STARVE_S;

	if (a->held && (is_red(a->held_key) || !starved)) {
		int k = a->held_key;

		if (start(a, k, now)) {
			note(a, "played", k, NULL, true, now);
			a->held = false;
		}
		return;
	}
	if (n_due == 0) {
		return;
	}
	const struct vgsa_due *ready[2];
	int n_ready = 0;

	for (int i = 0; i < n_due; i++) {
		const struct vgsa_due *d = &due[i];

		if (a->has[d->phrase] && (!a->voice_last_set[d->axis] ||
			now - a->voice_last[d->axis] >= vgsa_voice_gap_s(d->mag) * a->gap_scale)) {
			ready[n_ready++] = d;
		}
	}
	if (n_ready == 0) {
		return;
	}
	const struct vgsa_due *pick = ready[0];

	for (int i = 0; i < n_ready; i++) {
		if (ready[i]->axis != a->rr_axis) {
			pick = ready[i];
			break;
		}
	}
	if (start(a, pick->phrase, now)) {
		a->rr_axis = pick->axis;
		a->voice_last_set[pick->axis] = true;
		a->voice_last[pick->axis] = now;
	}
}

void vgsa_arbiter_reset_voice_timing(struct vgsa_arbiter *a)
{
	a->voice_last_set[0] = a->voice_last_set[1] = false;
}

/* ── the callouts + gates ────────────────────────────────────────────────────────────────────────────────────── */
static const char *const gate_names[] = {"no_data", "signal_lost", "ground", "ok"};

const char *vgsa_gate_name(int gate)
{
	return (gate >= 0 && gate <= VGSA_GATE_OK) ? gate_names[gate] : "?";
}

void vgsa_callouts_init(struct vgsa_callouts *c, struct vgsa_arbiter *arb, double threshold_deg)
{
	memset(c, 0, sizeof(*c));
	c->arb = arb;
	c->threshold = threshold_deg;
	c->changed_at = NEG_INF;
	c->gate = VGSA_GATE_NO_DATA;
	snprintf(c->why, sizeof(c->why), "no attitude yet");
}

int vgsa_callouts_update(struct vgsa_callouts *c, bool has_att, double roll_deg, double pitch_deg, double now,
			 bool has_agl, double agl_m, bool vgsa_on, double yaw_deg, bool pitch_hold,
			 int out[VGSA_MAX_STARTED])
{
	double dt = c->tick_set ? py_min(0.5, now - c->last_tick) : 0.008;          /* controller.ts:449 */

	c->tick_set = true;
	c->last_tick = now;

	/* key != self.att_key (controller.ts:475-482): tuples compare by float == */
	bool changed;

	if (!has_att) {
		changed = c->key_set;
	} else {
		changed = !c->key_set || c->key[0] != roll_deg || c->key[1] != pitch_deg || c->key[2] != yaw_deg;
	}
	if (changed) {
		bool first = !c->key_set;

		c->key_set = has_att;
		if (has_att) {
			c->key[0] = roll_deg;
			c->key[1] = pitch_deg;
			c->key[2] = yaw_deg;
			c->changed_at = first ? NEG_INF : now;
		}
	}
	double frozen_s = now - c->changed_at;

	if (!has_att) {
		c->gate = VGSA_GATE_NO_DATA;
		snprintf(c->why, sizeof(c->why), "no attitude");
	} else if (frozen_s > VGSA_SIGNAL_LOST_S) {
		c->gate = VGSA_GATE_SIGNAL_LOST;
		if (isfinite(frozen_s)) {
			snprintf(c->why, sizeof(c->why), "attitude unchanged for %.1f s", frozen_s);
		} else {
			snprintf(c->why, sizeof(c->why), "waiting for the attitude to change");
		}
	} else if (has_agl && agl_m <= VGSA_GROUND_AGL_M) {
		c->gate = VGSA_GATE_GROUND;
		snprintf(c->why, sizeof(c->why), "on the ground (%.0f m <= %.0f m)", py_max(0.0, agl_m), VGSA_GROUND_AGL_M);
	} else {
		c->gate = VGSA_GATE_OK;
		c->why[0] = '\0';
	}

	struct vgsa_due due[2];
	int n_due = 0;

	if (has_att) {                                                               /* controller.ts:514-519 */
		double tgt[4];

		vgsa_euler_deg_to_quat(roll_deg, pitch_deg, yaw_deg, tgt);
		if (!c->q_set) {
			memcpy(c->q, tgt, sizeof(tgt));
			c->q_set = true;
		} else {
			double nq[4];

			vgsa_qslerp(c->q, tgt, vgsa_smooth_alpha(dt), nq);
			memcpy(c->q, nq, sizeof(nq));
		}
		vgsa_quat_to_euler_deg(c->q, &c->roll, &c->pitch);
		c->rp_set = true;
		n_due = vgsa_law(c->roll, c->pitch, c->threshold, due);
	} else {
		c->rp_set = false;
	}
	/* HARD_GATES = {no_data, paused, signal_lost, crashed}; this box only ever raises the first two */
	bool hard = c->gate == VGSA_GATE_NO_DATA || c->gate == VGSA_GATE_SIGNAL_LOST;

	vgsa_arbiter_set_hard(c->arb, hard, c->why);
	c->n_due = 0;
	if (c->gate == VGSA_GATE_OK && vgsa_on) {                                    /* controller.ts:554 */
		for (int i = 0; i < n_due; i++) {
			/* pitch_hold (ALFA 4 Dec 2026): during a stall recovery no pitch word is offered */
			if (pitch_hold && due[i].axis == VGSA_AXIS_PITCH) {
				continue;
			}
			c->due[c->n_due++] = due[i];
		}
	}
	if (!hard) {
		vgsa_arbiter_pump(c->arb, now, c->due, c->n_due);
	}
	return vgsa_arbiter_take(c->arb, out);
}

/* ── stall recovery ──────────────────────────────────────────────────────────────────────────────────────────── */
void stall_recovery_init(struct stall_recovery *r)
{
	memset(r, 0, sizeof(*r));
	r->min_s = SR_MIN_S;
	r->level_deg = SR_LEVEL_DEG;
	r->hold_s = SR_HOLD_S;
	r->no_drop_s = SR_NO_DROP_S;
	r->cap_s = SR_CAP_S;
}

void stall_recovery_stall(struct stall_recovery *r, double now)
{
	if (!r->since_set) {                 /* a second event inside a recovery keeps the first one's start */
		r->since_set = true;
		r->since = now;
		r->level_since_set = false;
		r->ended_set = false;
		r->ended_why = NULL;
		r->dropped = false;
		r->count++;
	}
}

static void sr_end(struct stall_recovery *r, double now, const char *why)
{
	r->since_set = false;
	r->level_since_set = false;
	r->ended_set = true;
	r->ended_at = now;
	r->ended_why = why;
}

/* the three reasons, formatted from the defaults (the Python formats its f-strings from the instance's values) */
static const char WHY_CAP[] = "cap 20 s";
static const char WHY_LEVEL[] = "nose dropped, then at or above -2 deg for 2 s";
static const char WHY_NO_DROP[] = "the nose never dropped below -2 deg in 12 s";

void stall_recovery_update(struct stall_recovery *r, double now, bool has_pitch, double pitch_deg)
{
	if (!r->since_set) {
		return;
	}
	if (has_pitch && pitch_deg < r->level_deg) {
		r->dropped = true;
		r->level_since_set = false;
	} else if (has_pitch && r->dropped && !r->level_since_set) {
		r->level_since_set = true;
		r->level_since = now;
	}
	double age = now - r->since;

	if (age >= r->cap_s) {
		sr_end(r, now, WHY_CAP);
	} else if (age >= r->min_s && r->level_since_set && now - r->level_since >= r->hold_s) {
		sr_end(r, now, WHY_LEVEL);
	} else if (!r->dropped && age >= r->no_drop_s) {
		sr_end(r, now, WHY_NO_DROP);
	}
}

/* ── DSMA voice events ───────────────────────────────────────────────────────────────────────────────────────── */
void vgsa_dsma_events_init(struct vgsa_dsma_events *e, vgsa_ladder_fn ladder, void *ctx)
{
	memset(e, 0, sizeof(*e));
	e->ladder = ladder;
	e->ladder_ctx = ctx;
}

void vgsa_dsma_events_reset(struct vgsa_dsma_events *e)
{
	e->last_tick_set = false;            /* not the beep's sequence (store.ts:268-270) */
}

int vgsa_dsma_events_update(struct vgsa_dsma_events *e, const struct vgsa_dsma_out *o, double now,
			    bool has_agl, double agl_m, bool has_tick, double tick, int wind_override,
			    bool buffet, bool voice_on, int ev_out[8])
{
	bool airborne = has_agl && agl_m > VGSA_GROUND_AGL_M;                       /* cueInputs.ts:39-42 */
	int n = 0;

	if (o->has_seq) {                                                            /* store.ts:189-194 */
		if (!e->last_imm_set || o->seq < e->last_imm) {
			e->last_imm_set = true;                                      /* history / a new gcs */
			e->last_imm = o->seq;
		} else if (o->seq > e->last_imm) {
			e->last_imm = o->seq;
			if (!(o->wind_state == VGSA_WIND_LEARNING || !o->has_speed || !airborne)) {   /* :320-326 */
				e->beeps++;
				if (voice_on) {
					ev_out[n++] = VGSA_EV_BEEP;
				}
			}
		}
	}
	if (has_tick) {                                                              /* store.ts:379-384 */
		if (e->last_tick_set && tick == e->last_tick) {
			return n;
		}
		e->last_tick_set = true;
		e->last_tick = tick;
	}
	double t = has_tick ? tick : now;
	bool has_v = false;
	double v = 0;

	if (airborne) {                                                              /* cueInputs.ts:67-69 (`??`) */
		if (o->has_cue) {
			has_v = true;
			v = o->cue;
		} else if (o->has_speed) {
			has_v = true;
			v = o->speed;
		}
	}
	int ws = wind_override >= 0 ? wind_override : o->wind_state;
	int keys[4];
	int nk = e->ladder ? e->ladder(e->ladder_ctx, has_v, v, ws == VGSA_WIND_LEARNING, airborne && buffet,
				       o->quiet_mask, t, keys) : 0;

	for (int i = 0; i < nk && i < 4; i++) {
		if (voice_on) {                                                      /* store.ts:443 */
			ev_out[n++] = keys[i];
		}
	}
	return n;
}
