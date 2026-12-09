/*
 * cs_store.h — the collector's store gate in C: which records reach the session file.
 *
 * A port of aeronode @450cc88 (read-only) src/aeronode/collector.py Collector._should_store, _content and
 * _DEDUP_IGNORE, line for line, in the same order of tests and with the same Python behaviour (including
 * `int(severity or 7)`, which turns severity 0 into 7). `now` is the box's monotonic clock in seconds, where the
 * Python reads time.monotonic(). Checked against the Python itself by tests/run.sh. Pure C.
 *
 * Not here: the aux-FC prefix of _base_stream (the box has no flight controllers, so base == stream), and the tally
 * (stream_stats), which the caller keeps from the returned outcome.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef CS_STORE_H_
#define CS_STORE_H_

#include <stdbool.h>
#include <stdint.h>

#include "cs_rec.h"

#define CS_STORE_MAX_STREAMS 24      /* ~630 B each; the box makes 6, the parity test 15 */
#define CS_STORE_MAX_TEXTS   513     /* the Python clears its statustext table when it holds more than 512 */

enum cs_outcome { CS_STORED, CS_DROPPED_LIST, CS_DROPPED_DUP, CS_DROPPED_CAP };

struct cs_rate {
	const char *stream;
	double hz;                      /* decimate_rates[stream]; 0 = no cap */
};

struct cs_store_cfg {
	double heartbeat_s;             /* store_heartbeat_s, 10 */
	double st_dedupe_s;             /* statustext_dedupe_s, 5 */
	int st_keep_sev;                /* statustext_keep_severity, 3 */
	const char *const *drop;        /* drop_streams, NULL-terminated */
	const char *const *exempt;      /* dedupe_exempt_streams, NULL-terminated */
	const struct cs_rate *rates;    /* decimate_rates, ends with a NULL stream */
};

struct cs_store_stream {
	char name[32];
	bool have_last;
	bool last_none;                 /* _last_data[stream] is None */
	double last_t;                  /* _last_stored[stream] */
	struct cs_rec last;             /* _last_data[stream], a copy (its strings must outlive it: see cs_store_on) */
};

/* the Python keys its table by (stream, text); here by a 64-bit FNV-1a hash of stream \x1f text (8 KB, not the
 * texts): two different texts colliding is the one way this can differ from the Python, at ~1e-17 per pair */
struct cs_store_text {
	uint64_t key;
	double t;
};

struct cs_store {
	const struct cs_store_cfg *cfg;
	unsigned n_streams, n_texts;
	struct cs_store_stream s[CS_STORE_MAX_STREAMS];
	struct cs_store_text txt[CS_STORE_MAX_TEXTS];
};

/* a new session: the Python resets _last_stored and _last_data at begin_recording (its statustext table is not reset) */
void cs_store_init(struct cs_store *st, const struct cs_store_cfg *cfg);
void cs_store_new_session(struct cs_store *st);

/* _should_store(stream, data) at time now. data == NULL is the Python's data=None. The record is copied as the last
 * stored one when stored: its string values must stay valid until the next record of that stream is stored (the
 * box's streams use string literals or buffers that live as long as the stream). */
enum cs_outcome cs_store_on(struct cs_store *st, const char *stream, const struct cs_rec *data, double now);

#endif
