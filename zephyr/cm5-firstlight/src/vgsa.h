/*
 * vgsa.h — the cue box's VGSA callouts, voice arbiter, gates, stall-recovery hold and DSMA voice events, in C.
 *
 * A port of aeronode scripts/cues/vgsa_callouts.py + scripts/cues/stall_recovery.py at 9cb11b7 (2026-12-04), which
 * are themselves BRAVO's deck (aerosync ui/src/vgsa/law.ts, controller.ts, engine.ts) with the default Sound
 * settings. Pure C: no Zephyr headers, no clock, no audio; every call takes `now` in seconds. Checked against the
 * Python on the Mac by tests/vgsa/run.sh (same inputs -> same clips, gates, smoothed attitude bits, notes).
 *
 * NOT here: DELTA's CalloutLadder (aerosim bridge/cm5/dsma_cues.py) — it is a callback (vgsa_ladder_fn); the DSMA
 * margin maths; the tone; WAV playback; the beep's samples.
 *
 * Build this file with -ffp-contract=off (CMakeLists.txt and tests/vgsa/run.sh do): the attitude smoother must
 * round like Python, and a fused multiply-add rounds once where Python rounds twice.
 */
#ifndef VGSA_H
#define VGSA_H

#include <stdbool.h>
#include <stddef.h>

/* the constants, each from its source line in vgsa_callouts.py / stall_recovery.py */
#define VGSA_VOICE_THRESHOLD_DEG 5.0
#define VGSA_VOICE_REPEAT_MIN_S 1.0
#define VGSA_VOICE_REPEAT_MAX_S 2.5
#define VGSA_PULSE_FULL_SCALE_DEG 90.0
#define VGSA_PULSE_EXP 3.0
#define VGSA_CALLOUT_GAP_SCALE 1.0
#define VGSA_VOICE_GAIN 1.15
#define VGSA_DSMA_PRIORITY 1.8
#define VGSA_TONE_TAU_S 0.020
#define VGSA_STARVE_S 2.5
#define VGSA_SIGNAL_LOST_S 2.0
#define VGSA_DSMA_HOLD_S 1.5
#define VGSA_GROUND_AGL_M 8.0
#define VGSA_CHANNEL_GAP_S 0.15

#define SR_MIN_S 5.0
#define SR_LEVEL_DEG (-2.0)
#define SR_HOLD_S 2.0
#define SR_NO_DROP_S 12.0
#define SR_CAP_S 20.0

/* clip keys: the four VGSA phrases, then the four DSMA words ("dsma:<key>") */
enum vgsa_key {
	VGSA_ROLL_LEFT, VGSA_ROLL_RIGHT, VGSA_PITCH_UP, VGSA_PITCH_DOWN,
	VGSA_DSMA_CAUTION_15, VGSA_DSMA_CAUTION_10, VGSA_DSMA_CAUTION_5, VGSA_DSMA_STALL,
	VGSA_NKEYS
};
#define VGSA_DSMA_FIRST VGSA_DSMA_CAUTION_15
const char *vgsa_key_name(int key);      /* "roll_left" .. "dsma:stall" */
const char *vgsa_dsma_word(int key);     /* "caution_15" .. "stall" (the word without "dsma:"), NULL for a VGSA phrase */

enum { VGSA_AXIS_ROLL, VGSA_AXIS_PITCH };

struct vgsa_due {
	int axis;
	int phrase;
	int az;
	double mag;
};

/* the law (law.ts:193-200) and the repeat gap (law.ts:202-206) */
int vgsa_law(double roll_deg, double pitch_deg, double threshold_deg, struct vgsa_due due[2]);
double vgsa_voice_gap_s(double mag_deg);
double vgsa_clip_gain(int key);

/* the 20 ms smoother's quaternion maths (law.ts:52-83), aerospace 3-2-1, q = {w, x, y, z} */
void vgsa_euler_deg_to_quat(double roll, double pitch, double yaw, double q[4]);
void vgsa_quat_to_euler_deg(const double q[4], double *roll, double *pitch);
void vgsa_qslerp(const double a[4], const double b[4], double t, double out[4]);
double vgsa_smooth_alpha(double dt_s);

/* the arbiter's notes (offered / held / replaced / dropped / played), as the Python's `note` */
struct vgsa_note {
	const char *ev;
	const char *key;       /* the DSMA word */
	const char *why;       /* NULL = None */
	bool has_t;
	double t;
};
typedef void (*vgsa_note_fn)(void *ctx, const struct vgsa_note *n);

#define VGSA_WHY_LEN 96
#define VGSA_MAX_STARTED 16

/* THE ONE VOICE CHANNEL (controller.ts offerDsma :397-419 + pumpVoice :609-643, engine.ts playClip :341-370) */
struct vgsa_arbiter {
	double dur[VGSA_NKEYS];
	bool has[VGSA_NKEYS];        /* a missing WAV silences that one phrase, never the layer */
	double gap_scale;
	double busy_until;           /* -INFINITY at start */
	bool held;
	int held_key;                /* a DSMA key */
	double held_at;
	bool voice_last_set[2];
	double voice_last[2];
	int rr_axis;
	bool hard;
	char hard_why[VGSA_WHY_LEN];
	int started[VGSA_MAX_STARTED];
	int n_started;
	unsigned started_overflow;   /* starts past VGSA_MAX_STARTED between two takes (the Python list is unbounded) */
	vgsa_note_fn note;
	void *note_ctx;
};

/* dur[k] in seconds for each key whose has[k] is true */
void vgsa_arbiter_init(struct vgsa_arbiter *a, const double dur[VGSA_NKEYS], const bool has[VGSA_NKEYS],
		       vgsa_note_fn note, void *note_ctx);
void vgsa_arbiter_clip_ended(struct vgsa_arbiter *a, double now);
void vgsa_arbiter_cut(struct vgsa_arbiter *a, double now);   /* cue_player's `arbiter.busy_until = now` */
int vgsa_arbiter_take(struct vgsa_arbiter *a, int out[VGSA_MAX_STARTED]);
void vgsa_arbiter_set_hard(struct vgsa_arbiter *a, bool hard, const char *why);
bool vgsa_arbiter_offer_dsma(struct vgsa_arbiter *a, int key, double now);
void vgsa_arbiter_pump(struct vgsa_arbiter *a, double now, const struct vgsa_due *due, int n_due);
void vgsa_arbiter_reset_voice_timing(struct vgsa_arbiter *a);

enum vgsa_gate { VGSA_GATE_NO_DATA, VGSA_GATE_SIGNAL_LOST, VGSA_GATE_GROUND, VGSA_GATE_OK };
const char *vgsa_gate_name(int gate);

/* the deck's VGSA callouts + gates on one tick */
struct vgsa_callouts {
	struct vgsa_arbiter *arb;
	double threshold;
	bool q_set;
	double q[4];
	bool tick_set;
	double last_tick;
	bool key_set;
	double key[3];               /* (roll, pitch, yaw) as received */
	double changed_at;
	int gate;
	char why[VGSA_WHY_LEN];
	bool rp_set;
	double roll, pitch;          /* smoothed */
	struct vgsa_due due[2];
	int n_due;
};

void vgsa_callouts_init(struct vgsa_callouts *c, struct vgsa_arbiter *arb, double threshold_deg);
/* has_att false = no attitude (roll/pitch None). Returns the clips granted the channel since the last take. */
int vgsa_callouts_update(struct vgsa_callouts *c, bool has_att, double roll_deg, double pitch_deg, double now,
			 bool has_agl, double agl_m, bool vgsa_on, double yaw_deg, bool pitch_hold,
			 int out[VGSA_MAX_STARTED]);

/* stall_recovery.py: when a stall recovery is over, for the cues that must keep quiet during it */
struct stall_recovery {
	double min_s, level_deg, hold_s, no_drop_s, cap_s;
	bool dropped;
	bool since_set;
	double since;
	bool level_since_set;
	double level_since;
	bool ended_set;
	double ended_at;
	const char *ended_why;        /* NULL = None; points into a static table */
	unsigned count;
};

void stall_recovery_init(struct stall_recovery *r);
void stall_recovery_stall(struct stall_recovery *r, double now);
void stall_recovery_update(struct stall_recovery *r, double now, bool has_pitch, double pitch_deg);
static inline bool stall_recovery_active(const struct stall_recovery *r) { return r->since_set; }

/* DSMA voice events (DsmaEvents): the ABOUT TO STALL beep and the ladder's words, from one DSMA `out` */
enum { VGSA_WIND_ABSENT, VGSA_WIND_LEARNING, VGSA_WIND_OTHER };

struct vgsa_dsma_out {
	bool has_seq;                 /* out.stall_cue.imminent_seq is a number */
	double seq;
	int wind_state;               /* out.wind_state */
	bool has_speed;               /* out.speed_margin_kt is not None */
	double speed;
	bool has_cue;                 /* out.cue_margin_kt is not None */
	double cue;
	unsigned quiet_mask;          /* out.approach_mode.quiet_rungs, bit (key - VGSA_DSMA_FIRST) */
};

/* DELTA's CalloutLadder.update({"speed": {"v": v}, "mute", "buffet", "quiet_rungs"}, t) -> DSMA keys */
typedef int (*vgsa_ladder_fn)(void *ctx, bool has_v, double v, bool mute, bool buffet, unsigned quiet_mask,
			      double t, int keys_out[4]);

struct vgsa_dsma_events {
	vgsa_ladder_fn ladder;
	void *ladder_ctx;
	bool last_imm_set;
	double last_imm;
	bool last_tick_set;
	double last_tick;
	unsigned beeps;
};

#define VGSA_EV_BEEP (-1)
void vgsa_dsma_events_init(struct vgsa_dsma_events *e, vgsa_ladder_fn ladder, void *ctx);
void vgsa_dsma_events_reset(struct vgsa_dsma_events *e);   /* the caller resets its ladder too */
/* events out: VGSA_EV_BEEP and/or DSMA keys, in order. wind_override < 0 = None. */
int vgsa_dsma_events_update(struct vgsa_dsma_events *e, const struct vgsa_dsma_out *o, double now,
			    bool has_agl, double agl_m, bool has_tick, double tick, int wind_override,
			    bool buffet, bool voice_on, int ev_out[8]);

#endif
