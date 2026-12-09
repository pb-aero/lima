/*
 * box_session.c — see box_session.h. Follows aeronode @450cc88 collector.py: start_recording's header line,
 * on_message's row line ({"ts", "stream", "data", "ts_mono", "boot_id"}), _now_iso's non-decreasing clock, _tally,
 * and stop_recording's stream_stats provenance row.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "box_session.h"

#include <stdio.h>
#include <string.h>

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>

#include "box_config.h"
#include "cs_decode.h"
#include "cs_json.h"

#define WBUF 8192
#define LINE 4096
#define SYNC_EVERY_S 1.0

static struct cs_store gate;
static struct fs_file_t file;
static bool active;
static char sid[20], path[96];
static char wbuf[WBUF];
static size_t wn;
static char line[LINE];
static int64_t last_ms;         /* _last_emitted_ms */
static double start_mono, last_sync;
static uint32_t rows, lines, write_errors, error_lines, syncs, sync_errors;

/* _tally: per stream, in first-arrival order */
#define MAXS 16
static struct {
	char name[32];
	uint32_t n[5];          /* arrived, stored, dropped_cap, dropped_dup, dropped_list */
} tally[MAXS];
static unsigned n_tally;
static const char *const tally_keys[5] = {"arrived", "stored", "dropped_cap", "dropped_dup", "dropped_list"};

static void count(const char *stream, enum cs_outcome o)
{
	unsigned i;

	for (i = 0; i < n_tally && strcmp(tally[i].name, stream) != 0; i++) {
	}
	if (i == n_tally) {
		if (n_tally == MAXS) {
			return;
		}
		snprintf(tally[n_tally++].name, sizeof(tally[0].name), "%s", stream);
	}
	tally[i].n[0]++;
	switch (o) {
	case CS_STORED: tally[i].n[1]++; break;
	case CS_DROPPED_CAP: tally[i].n[2]++; break;
	case CS_DROPPED_DUP: tally[i].n[3]++; break;
	case CS_DROPPED_LIST: tally[i].n[4]++; break;
	}
}

static int flush(void)
{
	if (wn == 0) {
		return 0;
	}
	ssize_t w = fs_write(&file, wbuf, wn);
	int rc = w == (ssize_t)wn ? 0 : -1;

	wn = 0;
	return rc;
}

/* one line into the file (through an 8 KB buffer); a failed write counts its lines as the mirror's write_error_lines */
static void put_line(const char *s, size_t n)
{
	static uint32_t pending;        /* lines in wbuf */

	if (wn + n + 1 > WBUF) {
		if (flush() != 0) {
			write_errors++;
			error_lines += pending;
			lines -= pending;
		}
		pending = 0;
	}
	memcpy(wbuf + wn, s, n);
	wbuf[wn + n] = '\n';
	wn += n + 1;
	pending++;
	lines++;
}

/* _now_iso: the wall clock in whole ms, never earlier than the last one stamped */
static void now_iso(char *buf, size_t cap, int64_t wall_ms)
{
	if (wall_ms < last_ms) {
		wall_ms = last_ms;
	}
	last_ms = wall_ms;
	cs_iso_utc_ms(buf, cap, wall_ms);
}

static bool write_row(const char *stream, const struct cs_rec *data, int64_t wall_ms, double mono_s)
{
	char ts[40];
	struct cs_rec top = {0};

	now_iso(ts, sizeof(ts), wall_ms);
	cs_put_str(&top, "ts", ts);
	cs_put_str(&top, "stream", stream);
	if (data) {
		cs_put_obj(&top, "data", data);
	} else {
		cs_put_null(&top, "data");
	}
	cs_put_float(&top, "ts_mono", mono_s);
	cs_put_null(&top, "boot_id");   /* BOOT_ID: the Linux boot id, None elsewhere */
	int n = cs_json_dumps(line, sizeof(line), &top);

	if (n < 0) {
		write_errors++;
		error_lines++;
		return false;
	}
	put_line(line, (size_t)n);
	return true;
}

int box_session_start(const char *root, const struct box_identity *who, const char *label, int64_t wall_ms,
		      double mono_s)
{
	char ts[40], dir[64];

	if (active) {
		return -EALREADY;
	}
	now_iso(ts, sizeof(ts), wall_ms);
	/* session_id = datetime.now(utc).strftime("%Y%m%dT%H%M%SZ"), from "YYYY-MM-DDTHH:MM:SS..." */
	snprintf(sid, sizeof(sid), "%.4s%.2s%.2sT%.2s%.2s%.2sZ", ts, ts + 5, ts + 8, ts + 11, ts + 14, ts + 17);
	snprintf(dir, sizeof(dir), "%s/logs", root);
	fs_mkdir(dir);  /* -EEXIST after the first */
	snprintf(path, sizeof(path), "%s/session_%s.jsonl", dir, sid);
	fs_file_t_init(&file);
	int rc = fs_open(&file, path, FS_O_CREATE | FS_O_WRITE | FS_O_APPEND);

	if (rc != 0) {
		return rc;
	}
	cs_store_init(&gate, &box_store_cfg);   /* begin_recording: _last_stored / _last_data start empty */
	n_tally = 0;
	rows = lines = write_errors = error_lines = syncs = sync_errors = 0;
	wn = 0;
	start_mono = last_sync = mono_s;
	active = true;

	/* the header line: start_recording's json.dumps({"ts": start_iso, "stream": "_session", "data": {...}}) */
	struct cs_rec d = {0}, top = {0};

	cs_put_str(&d, "id", sid);
	cs_put_str(&d, "start_ts", ts);
	cs_put_str(&d, "aircraft", who->aircraft);
	cs_put_str(&d, "device_id", who->device_id);
	cs_put_str(&d, "time_source", who->time_source);
	if (label && *label) {
		cs_put_str(&d, "label", label);
	} else {
		cs_put_null(&d, "label");
	}
	cs_put_null(&d, "config_id");           /* no airframe profile on the box yet: the collector's None */
	cs_put_null(&d, "airframe_model");
	cs_put_null(&d, "airframe_type");
	cs_put_null(&d, "nominal_rotor_rpm");
	cs_put_null(&d, "blade_count");
	cs_put_null(&d, "mount_location");
	cs_put_null(&d, "mount_pitch_deg");
	cs_put_null(&d, "mount_roll_deg");
	cs_put_null(&d, "mount_yaw_deg");
	cs_put_bool(&d, "resume", false);
	cs_put_str(&top, "ts", ts);
	cs_put_str(&top, "stream", "_session");
	cs_put_obj(&top, "data", &d);
	int n = cs_json_dumps(line, sizeof(line), &top);

	if (n > 0) {
		put_line(line, (size_t)n);
	}
	return 0;
}

enum cs_outcome box_session_put(const char *stream, const struct cs_rec *data, int64_t wall_ms, double mono_s)
{
	if (!active) {
		return CS_DROPPED_LIST;         /* not recording: the collector does not reach _should_store */
	}
	enum cs_outcome o = cs_store_on(&gate, stream, data, mono_s);

	count(stream, o);
	if (o == CS_STORED && write_row(stream, data, wall_ms, mono_s)) {
		rows++;
	}
	if (mono_s - last_sync >= SYNC_EVERY_S) {       /* the mirror's datasync, once a second */
		if (flush() != 0) {
			write_errors++;
		}
		syncs++;
		if (fs_sync(&file) != 0) {
			sync_errors++;
		}
		last_sync = mono_s;
	}
	return o;
}

int box_session_stop(int64_t wall_ms, double mono_s)
{
	if (!active) {
		return -EALREADY;
	}
	/* stop_recording's stream_stats row, through the provenance path (not the gate, not tallied) */
	static struct cs_rec per[MAXS], per_stream, totals, mirror, links, data;
	uint32_t tot[5] = {0};

	per_stream.n = 0;
	for (unsigned i = 0; i < n_tally; i++) {
		per[i].n = 0;
		for (int k = 0; k < 5; k++) {
			cs_put_int(&per[i], tally_keys[k], tally[i].n[k]);
			tot[k] += tally[i].n[k];
		}
		cs_put_obj(&per_stream, tally[i].name, &per[i]);
	}
	totals.n = 0;
	for (int k = 0; k < 5; k++) {
		cs_put_int(&totals, tally_keys[k], tot[k]);
	}
	links.n = 0;
	mirror.n = 0;
	cs_put_int(&mirror, "lines_written", lines);
	cs_put_int(&mirror, "write_errors", write_errors);
	cs_put_int(&mirror, "write_error_lines", error_lines);
	cs_put_int(&mirror, "datasyncs", syncs);
	cs_put_int(&mirror, "datasync_errors", sync_errors);
	data.n = 0;
	cs_put_obj(&data, "per_stream", &per_stream);
	cs_put_obj(&data, "totals", &totals);
	cs_put_null(&data, "link");             /* no flight-controller link on the box */
	cs_put_obj(&data, "links", &links);
	cs_put_obj(&data, "jsonl_mirror", &mirror);
	cs_put_null(&data, "storage");
	cs_put_float(&data, "duration_s", cs_pyround(mono_s - start_mono, 3));
	cs_put_str(&data, "note",
		   "arrived = records the decoder produced; stored = rows persisted; dropped_cap = exceeded the "
		   "per-stream rate ceiling; dropped_dup = byte-identical to the previous stored row within "
		   "store_heartbeat_s; dropped_list = in drop_streams. arrived == stored + the three drops. "
		   "jsonl_mirror: the mirror's own writer (lines it wrote, dropped on a full queue, write errors, "
		   "fdatasyncs), so far at this row.");
	write_row("stream_stats", &data, wall_ms, mono_s);

	int rc = flush();

	if (rc != 0) {
		write_errors++;
	}
	if (fs_sync(&file) != 0) {
		sync_errors++;
		rc = -1;
	}
	if (fs_close(&file) != 0) {
		rc = -1;
	}
	active = false;
	return rc != 0 || write_errors ? -EIO : 0;
}

bool box_session_active(void)
{
	return active;
}
const char *box_session_id(void)
{
	return sid;
}
const char *box_session_path(void)
{
	return path;
}
uint32_t box_session_rows(void)
{
	return rows;
}
uint32_t box_session_write_errors(void)
{
	return write_errors;
}
