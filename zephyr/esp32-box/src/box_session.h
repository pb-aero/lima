/*
 * box_session.h — the session file: aeronode's record procedure "A" on the box. The JSONL is the record
 * (logs/session_<id>.jsonl, as collector.py writes it): the `_session` header line, one line per stored row, and at
 * stop the `stream_stats` row, each line byte for byte what json.dumps writes. aeronode's scripts/db_import.py
 * imports it unchanged.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef BOX_SESSION_H_
#define BOX_SESSION_H_

#include <stdbool.h>
#include <stdint.h>

#include "cs_rec.h"
#include "cs_store.h"

struct box_identity {
	const char *aircraft;           /* collector config.device_name */
	const char *device_id;
	const char *time_source;        /* the collector's: gps | rtc | pi (untrusted) | replay; the box adds "uptime" */
};

/* open logs/session_<id>.jsonl under root (e.g. "/RAM:") and write its header; times are the box's */
int box_session_start(const char *root, const struct box_identity *who, const char *label, int64_t wall_ms,
		      double mono_s);
/* one arrived record: through the store gate, and to the file if stored; returns the gate's outcome */
enum cs_outcome box_session_put(const char *stream, const struct cs_rec *data, int64_t wall_ms, double mono_s);
/* the stream_stats row, then close; returns 0 when every line reached the card */
int box_session_stop(int64_t wall_ms, double mono_s);

bool box_session_active(void);
const char *box_session_id(void);
const char *box_session_path(void);
uint32_t box_session_rows(void);
uint32_t box_session_write_errors(void);

#endif
