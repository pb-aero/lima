/*
 * f10.h — BB2's own-GPS reader (u-blox DAN-F10N, UBX at 230400 baud) in pure C.
 *
 * A port of aeronode scripts/sensors/f10_reader.py @450cc88: the UBX framer, NAV-PVT + NAV-DOP joined into one
 * own_gps row, the MON-RF + NAV-SAT poll every 2 s (own_gps_rf), the stuck-receiver cold restart, and the warm
 * start (MGA-INI time and position, then the saved MGA-DBD database, re-dumped 5 min after the first fix, every
 * 15 min, and at stop). main()'s loop is f10_loop_once(): one call per serial read, in the same order as the Python.
 *
 * No Zephyr here: everything outside the algorithm (serial, clocks, the database store, where rows go) is behind
 * struct f10_port, so tests/f10 runs this file on the host against the Python, trace for trace.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef F10_H
#define F10_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define F10_READ_MAX     4096                  /* main(): s.read(4096) */
#define F10_FRAME_MAX    (8 + 1024)            /* UbxStream: a length above 1024 is a bad frame */
#define F10_DUMP_CAP     (48 * 1024)           /* one MGA-DBD dump (the Python keeps any size; see f10.c) */
#define F10_LINE_MAX     1024

/* constants as in f10_reader.py */
#define F10_FIRST_DUMP_S 300.0
#define F10_DUMP_EVERY_S 900.0
#define F10_DUMP_QUIET_S 2.0
#define F10_DUMP_MAX_S   30.0
#define F10_MIN_ENTRIES  20
#define F10_USABLE_HACC_M 10.0
#define F10_RF_EVERY_S   2.0
#define F10_STUCK_S      180.0
#define F10_STUCK_RETRY_S 600.0
#define F10_DOP_HOLD_S   0.15
#define F10_ACKAIDING    0x10110025u

/* ---- the framer ---- */
typedef void (*f10_frame_cb)(void *ctx, uint8_t cls, uint8_t id, const uint8_t *p, uint16_t n, double mono);

struct f10_stream {
	uint8_t buf[F10_FRAME_MAX + F10_READ_MAX];
	size_t len;
	uint32_t bad;
};

void f10_stream_init(struct f10_stream *u);
/* n <= F10_READ_MAX. Calls cb once per good frame, in stream order. */
void f10_stream_feed(struct f10_stream *u, const uint8_t *d, size_t n, double mono, f10_frame_cb cb, void *ctx);

/* ---- frame builders (return the frame length; out must hold 8 + payload) ---- */
void f10_checksum(const uint8_t *b, size_t n, uint8_t *a, uint8_t *c);
size_t f10_ubx(uint8_t *out, uint8_t cls, uint8_t id, const uint8_t *p, uint16_t n);
size_t f10_mga_time_utc(uint8_t *out, double t, double acc_s, int leap);
size_t f10_mga_pos_llh(uint8_t *out, double lat, double lon, double alt_m, double acc_m);
size_t f10_valset_ram(uint8_t *out, uint32_t key, uint8_t value);
size_t f10_cold_restart(uint8_t *out);

/* ---- decoded messages ---- */
struct f10_fix {                     /* one own_gps row */
	uint32_t itow_ms;
	int fix_type;                    /* 0 unless gnssFixOK */
	bool fix_ok;
	int satellites;
	double lat, lon, alt_msl_m, alt_ellipsoid_m, h_acc_m, v_acc_m;
	double vel_n, vel_e, vel_d, gps_groundspeed_kt, cog_deg, s_acc_ms, pdop;
	bool has_utc;                    /* validDate + validTime + fullyResolved */
	double utc;
	uint32_t t_acc_ns;
	bool has_dop;
	double hdop, vdop;
	double mono, rx_unix;            /* set by the loop (round(.., 6)) */
};

bool f10_nav_pvt(const uint8_t *p, uint16_t n, struct f10_fix *r);   /* n >= 92 */

struct f10_rf_band {
	uint8_t id, flags, ant_status, ant_power, jam_ind;
	uint16_t noise, agc;
};

struct f10_sat {
	int sats_tracked, sats_used, cno_max, sats_cno_ge30;
	double cno_top4_mean, cno_used_mean;
};

struct f10_rf {                      /* one own_gps_rf row */
	int nband;
	struct f10_rf_band band[48];     /* Python dict semantics: a repeated blockId overwrites in place */
	bool has_sat;
	struct f10_sat sat;
	double mono;
};

void f10_mon_rf(const uint8_t *p, uint16_t n, struct f10_rf *rf);   /* n >= 4 */
void f10_nav_sat(const uint8_t *p, uint16_t n, struct f10_sat *s);  /* n >= 8 */

/* ---- formatting shared by the tests and the board (Python's round(), iso(), canonical row lines) ---- */
double f10_py_round(double x, int ndigits);
void f10_iso(char *out, size_t cap, double t);       /* iso(): ...T..:..:..mmm+00:00 */
/* "own_gps <ts> key=value ..." with keys sorted, ints bare, floats f%.17g, strings quoted, null/true/false */
void f10_fmt_fix(char *out, size_t cap, const char *ts, const struct f10_fix *r);
void f10_fmt_rf(char *out, size_t cap, const char *ts, const struct f10_rf *rf);

/* ---- the reader ---- */
struct f10_db_meta {                 /* save_db()'s .json */
	char utc[24];
	int entries;
	size_t bytes;
	bool has_pos;
	double lat, lon, alt_m, hacc_m;
};

struct f10_port {
	void *ctx;
	/* main loop read: what arrives within the port's timeout (50 ms), <= cap; -1 = the port is gone (ends the loop) */
	int (*read)(void *ctx, uint8_t *buf, size_t cap);
	/* read_now(): what has already arrived, no waiting */
	size_t (*read_now)(void *ctx, uint8_t *buf, size_t cap);
	void (*write)(void *ctx, const uint8_t *b, size_t n);
	double (*mono)(void *ctx);
	double (*wall)(void *ctx);
	void (*sleep)(void *ctx, double s);
	double (*uptime)(void *ctx);                       /* boot_uptime() */
	void (*print)(void *ctx, const char *line);        /* the reader's "[f10] ..." lines */
	void (*publish)(void *ctx, const char *line);      /* an own_gps / own_gps_rf row (f10_fmt_*) */
	/* time_accuracy_s(): 0 = no time source, else 1 with *acc_s and *why */
	int (*time_acc)(void *ctx, double *acc_s, const char **why);
	/* the saved database; db_load = NULL means no warm start and no dumps (--db '') */
	bool (*db_load)(void *ctx, const uint8_t **blob, size_t *n, bool *has_meta, struct f10_db_meta *meta);
	void (*db_save)(void *ctx, const uint8_t *blob, size_t n, const struct f10_db_meta *meta);
	/* save_coarse_pos(): write line unless the store already holds exactly it; NULL = not kept */
	void (*coarse_save)(void *ctx, const char *line);
	/* every own_gps row, just before it is published (not in the Python; NULL in the tests) */
	void (*on_fix)(void *ctx, const struct f10_fix *r);
	const char *port_name;
	int baud;
};

enum f10_ack { F10_ACK_NONE, F10_ACK_SENT, F10_ACK_ACCEPTED, F10_ACK_REFUSED };

struct f10_restore_st {
	enum f10_ack time, pos;
	int time_code, pos_code;
	int sent, accepted, refused;
	bool has_time_source;
	char time_source[96];
	bool has_db_utc;
	char db_utc[24];
};

struct f10 {
	struct f10_port port;
	struct f10_stream u;
	/* DopJoin + the last DOP seen */
	bool held, dop_seen;
	struct f10_fix held_row;
	double held_mono;
	uint32_t dop_itow;
	double dop_h, dop_v;
	/* counters, clocks */
	int n;
	double t_stat, t_start, t_rf, t_pos;
	bool has_t_pos, usable_said, stop;
	/* Keeper */
	bool has_first_ok, has_last_dump, has_last_ok;
	double first_ok, last_dump;
	struct f10_fix last_ok;
	/* DbdDump */
	bool dumping, dump_overflow;
	double dump_t0, dump_last;
	int dump_entries;
	size_t dump_len;
	uint8_t dump[F10_DUMP_CAP];
	/* NAV-SAT kept for the next MON-RF */
	bool has_sat;
	struct f10_sat sat;
	double sat_mono;
	bool has_rf_last;
	struct f10_rf rf_last;
	/* StuckWatch */
	bool stuck_has_since, stuck_has_last;
	double stuck_since, stuck_last;
	/* restore() */
	struct f10_restore_st rst;
	char line[F10_LINE_MAX * 2];
	uint8_t rbuf[F10_READ_MAX];
};

/* main() up to the loop: the banner, then restore() when there is a database. */
void f10_start(struct f10 *f, const struct f10_port *port);
/* One pass of main()'s loop. Returns 0 to go on, 1 = stopped (returned), -1 = the port read failed. */
int f10_loop_once(struct f10 *f);
/* The SIGTERM handler: stop.append(...) */
void f10_request_stop(struct f10 *f);

#endif
