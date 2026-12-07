/*
 * vault_feed.c — the AeroVault in the ArduPlane image: vault2_service's job, for the CM5 that replaces the 6X
 * (Peter, 2026-12-07). What it writes is what vault2_service wrote on the BB boxes, in the same v2 ring format
 * (cm5-firstlight src/aerovault_ring.c, parity-tested against vault2.py):
 *
 *   rows     ArduPlane's own MAVLink, from the loopback serial port's TX (LoopbackUART), through vault_mav.c: the
 *            collector -> MQTT -> Router/RateGate(V2_RATES) -> pack_row path, byte for byte (tests/vault_mav).
 *            The rates are asked of ArduPilot with SET_MESSAGE_INTERVAL on that port, every 30 s.
 *   events   ArduPlane's STATUSTEXT; v2_start; imu_header; the landing lock's events; env_feed.c's 1 Hz CO, charger
 *            and BME690 readings (vault_feed_event: a queue, drained here).
 *   AUDIO    mic_feed.c's blocks (vault_feed_record: a queue of whole records, stamped by mic_feed, drained here):
 *            vault2_service.audio_feed's records, channel 0, FLAC, 1024 samples at 16 kHz.
 *   IMU      ArduPilot's IMU instance 0, every raw sample (ins_tap.c), kept on a grid of `step` (about 400 Hz).
 *   CLOCK    1 Hz: monotonic us + UTC us from the F10's last fix (only once it has one: there is no other wall clock).
 *   health   1 Hz: cpu_pct from Zephyr's runtime stats. temp_c, ext5v_v, throttled: none yet (vcgencmd's sources
 *            are the VideoCore mailbox and the PMIC; Zephyr v4.5 has no driver for either) -> None -> 0, as the
 *            Python writes an absent value.
 *   LAYOUT   at the start and every 600 s.
 *   landing  cm5-firstlight src/landing.c (tests/landing: parity with landing.py): gps_raw rows the gate kept, and
 *            the 20 ms mean |a| of the full-rate IMU. When it fires: SEAL + LOCK, flush, and every later record is
 *            refused, as vault2_service.do_lock.
 *
 * Always on (cyclic, vault2_service --append): a region holding earlier v2 runs is continued; one holding anything
 * else is refused (vault2_service.cmd_run's refusal), and so is a chip whose newest record is a LOCK (the lock file
 * of the Linux service is, here, the chip itself). What the vault does goes to the GCS as STATUSTEXT from
 * component 155 (MAV_COMP_ID_LOG) through the same loopback port: the console here is MAVLink.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "aerovault_ring.h"
#include "aerovault_layout_apz.h"
#include "f10.h"
#include "gps_input.h"
#include "ins_tap.h"
#include "landing.h"
#include "vault_chip.h"
#include "vault_mav.h"

size_t ap_zephyr_loopback_inject(const uint8_t *buf, size_t len);  /* AP_HAL_Zephyr LoopbackUART.h */
size_t ap_zephyr_loopback_drain(uint8_t *buf, size_t len);
uint32_t ap_zephyr_loopback_tx_dropped(void);

#define VF_PERIOD_MS     10
#define FLUSH_AGE_US     250000     /* vault2_service FLUSH_AGE_S */
#define LAYOUT_EVERY_S   600
#define IMU_HZ           400.0      /* vault2_service --imu-hz */
#define IMU_PER_REC      32         /* 392-byte records: under one sector body */
#define RATE_SPAN_US     2000000    /* the IMU's rate: measured over each 2 s of sample time */
#define RATE_STEADY      0.02       /* two windows this close: the rate is steady */
#define RATE_MOVED       0.05       /* a steady rate this far from the one in use: a new imu_header */
#define INTERVAL_EVERY_S 30
#define VAULT_SYSID      1
#define VAULT_COMPID     155        /* MAV_COMP_ID_LOG */
#define AP_SYSID         1
#define AP_COMPID        1
#define MIN_GOOD         4          /* vault2_service.parse_region */
#define VAULT_EXT_EVENT_MAX 480     /* an env_feed event (the charger's is the longest, ~330 bytes) */
#define VAULT_EXT_REC_MAX   2200    /* an AUDIO record: AHDR + one FLAC block of 1024, at worst 2119 bytes */
#define VAULT_EXT_REC_SLOTS 16      /* 1 s of audio blocks (15.6 a second) */

/* ── state (one thread writes all of it, except where noted) ───────────────────────────────────────────────── */
static struct av_writer w;
static const struct av_nand *chip;
static uint16_t good[AV_MAX_BLOCKS];
static uint32_t n_good;
static uint8_t page_buf[AV_PAGE];
static struct vm_feed mav;
static struct landing land;
static struct ld_mean20 m20;
static bool writing, locked, failed_said;
static uint32_t refused, imu_holes;
static char fire_json[LD_JSON_MAX];
static bool lock_req;
static double lock_req_t;
static char run_json[700];
static uint8_t mseq;

/* the F10's last fix, from its reader thread */
static struct k_spinlock fix_lock;
static bool fix_utc_ok;
static double fix_utc;
static int64_t fix_mono_us;

static int64_t now_us(void)
{
	return (int64_t)k_cyc_to_us_floor64(k_cycle_get_64());
}

/* ── to the GCS ─────────────────────────────────────────────────────────────────────────────────────────────── */
static void say(int sev, const char *fmt, ...)
{
	char line[200];
	uint8_t fr[STATUSTEXT_FRAME_MAX];
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof(line), fmt, ap);

	va_end(ap);
	if (n <= 0) {
		return;
	}
	size_t len = (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1;
	static uint16_t id;
	uint16_t my = len > STATUSTEXT_TEXT ? (++id ? id : ++id) : 0;

	for (size_t at = 0, k = 0; at < len && k < 8; at += STATUSTEXT_TEXT, k++) {
		size_t m = len - at < STATUSTEXT_TEXT ? len - at : STATUSTEXT_TEXT;

		ap_zephyr_loopback_inject(fr, statustext_frame(fr, (uint8_t)sev, line + at, m, my, (uint8_t)k, mseq++,
							       VAULT_SYSID, VAULT_COMPID));
	}
}

/* cm5-firstlight vault.c's ladder lines */
void vault_print_hook(const char *line)
{
	say(6, "vault: %s", line);
}

/* ── records ────────────────────────────────────────────────────────────────────────────────────────────────── */
static void put(uint8_t type, int64_t t_us, const void *p, size_t len)
{
	if (!writing) {
		return;
	}
	if (locked) {
		refused++; /* Box.put: refused, not a drop */
		return;
	}
	if (av_writer_add(&w, type, t_us, p, len, now_us()) && !failed_said) {
		failed_said = true;
		say(2, "AeroVault WRITER FAILED (err %d): nothing more is written", w.err);
	}
}

static void event(const char *json)
{
	put(AV_T_EVENT, now_us(), json, strlen(json));
}

/* ── events from other threads (env_feed.c): a queue the vault thread drains, the writer stays single-threaded ── */
struct ext_event {
	int64_t t_us;
	uint16_t len;
	char s[VAULT_EXT_EVENT_MAX];
};
K_MSGQ_DEFINE(ext_q, sizeof(struct ext_event), 8, 8);
static uint32_t ext_dropped;

bool vault_feed_event(const char *json, size_t len)
{
	static struct ext_event e; /* callers: env_feed's one thread */
	static K_MUTEX_DEFINE(ext_m);

	if (len > sizeof(e.s)) {
		ext_dropped++;
		return false;
	}
	k_mutex_lock(&ext_m, K_FOREVER);
	e.t_us = now_us();
	e.len = (uint16_t)len;
	memcpy(e.s, json, len);
	bool ok = k_msgq_put(&ext_q, &e, K_NO_WAIT) == 0;

	k_mutex_unlock(&ext_m);
	if (!ok) {
		ext_dropped++;
	}
	return ok;
}

/* ── whole records from other threads (mic_feed.c's AUDIO): their own queue of large slots, stamped by the caller ── */
struct ext_rec {
	int64_t t_us;
	uint16_t len;
	uint8_t type;
	uint8_t p[VAULT_EXT_REC_MAX];
};
K_MSGQ_DEFINE(rec_q, sizeof(struct ext_rec), VAULT_EXT_REC_SLOTS, 8);
static uint32_t rec_dropped;

bool vault_feed_record(uint8_t type, int64_t t_us, const void *p, size_t len)
{
	static struct ext_rec r; /* callers: mic_feed's one encoder thread */
	static K_MUTEX_DEFINE(rec_m);

	if (len > sizeof(r.p)) {
		rec_dropped++;
		return false;
	}
	k_mutex_lock(&rec_m, K_FOREVER);
	r.t_us = t_us;
	r.len = (uint16_t)len;
	r.type = type;
	memcpy(r.p, p, len);
	bool ok = k_msgq_put(&rec_q, &r, K_NO_WAIT) == 0;

	k_mutex_unlock(&rec_m);
	if (!ok) {
		rec_dropped++;
	}
	return ok;
}

static void ext_drain(void)
{
	static struct ext_event e;
	static struct ext_rec r;

	while (k_msgq_get(&ext_q, &e, K_NO_WAIT) == 0) {
		put(AV_T_EVENT, e.t_us, e.s, e.len);
	}
	while (k_msgq_get(&rec_q, &r, K_NO_WAIT) == 0) {
		put(r.type, r.t_us, r.p, r.len);
	}
}

static void on_row(void *ctx, uint8_t rtype, int64_t t_us, const uint8_t *p, size_t len)
{
	(void)ctx;
	put(rtype, t_us, p, len);
}

static void on_land(void *ctx, enum ld_out what, const char *json, size_t len)
{
	(void)ctx;
	if (what == LD_EVENT) {
		put(AV_T_EVENT, now_us(), json, len);
		say(6, "AeroVault %.*s", (int)len, json);
	} else if (!lock_req && !locked) {
		snprintf(fire_json, sizeof(fire_json), "%.*s", (int)len, json);
		lock_req = true;
		lock_req_t = (double)now_us() / 1e6;
	}
}

static void on_gps(void *ctx, const struct vm_gps *g, int64_t t_us)
{
	(void)ctx;
	if (!locked) {
		ld_on_gps(&land, g, (double)t_us / 1e6, on_land, NULL);
	}
}

/* gps_feed.c calls this for every F10 fix (the reader thread) */
void vault_feed_fix(const struct f10_fix *r)
{
	k_spinlock_key_t k = k_spin_lock(&fix_lock);

	fix_utc_ok = r->has_utc;
	fix_utc = r->utc;
	fix_mono_us = now_us();
	k_spin_unlock(&fix_lock, k);
}

/* vault2_service.do_lock: everything before is already in the writer; SEAL + LOCK with the fire, flush, refuse */
static void do_lock(int64_t now)
{
	static char body[LD_JSON_MAX + 200];
	double t = (double)now / 1e6;
	size_t n = strlen(fire_json);

	/* {**trig, "t_trigger", "lock_id", "utc", "mono"}: the fire's dict re-opened at its closing brace */
	bool utc_ok;
	double utc;
	k_spinlock_key_t k = k_spin_lock(&fix_lock);

	utc_ok = fix_utc_ok;
	utc = fix_utc + (double)(now - fix_mono_us) / 1e6;
	k_spin_unlock(&fix_lock, k);
	char utc_s[32] = "null";

	if (utc_ok) {
		snprintf(utc_s, sizeof(utc_s), "%.6f", utc);
	}
	snprintf(body, sizeof(body), "%.*s, \"t_trigger\": %.6f, \"lock_id\": \"cm5-%08x-%lld\", \"utc\": %s, \"mono\": %.6f}",
		 (int)(n - 1), fire_json, lock_req_t, (unsigned)w.seq, (long long)(now / 1000), utc_s, t);
	put(AV_T_SEAL, now, body, strlen(body));
	put(AV_T_LOCK, now, body, strlen(body));
	av_writer_flush(&w, now);
	locked = true;
	say(2, "AeroVault SEALED + LOCKED %.0f ms after the trigger: %s", (t - lock_req_t) * 1e3, fire_json);
}

/* ── the chip's newest records: is it locked? ───────────────────────────────────────────────────────────────── */
static bool seen_lock;
static uint8_t last_type;
static char lock_reason[120];

static void on_tail_record(void *ctx, uint8_t type, int64_t t, const uint8_t *p, uint16_t len)
{
	(void)ctx;
	(void)t;
	last_type = type;
	if (type == AV_T_LOCK) {
		seen_lock = true;
		const char *r = strstr((const char *)p, "\"reason\": \"");

		snprintf(lock_reason, sizeof(lock_reason), "%.*s", r ? (int)strcspn(r + 11, "\"") : (int)MIN(len, 80),
			 r ? r + 11 : (const char *)p);
	}
}

/* Walks the newest block (and the one before it, for a record that started there) in sequence order. */
static bool chip_locked(const struct av_survey *s)
{
	static uint8_t carry[8192];
	struct av_reader r;

	seen_lock = false;
	last_type = 0;
	av_reader_init(&r, carry, sizeof(carry), on_tail_record, NULL);
	for (int pass = 0; pass < 2; pass++) {
		uint32_t gi = pass == 0 ? (s->best_gi + n_good - 1) % n_good : s->best_gi;

		if (pass == 0 && (gi == s->best_gi || s->best_gi == 0)) {
			continue; /* no block before the newest (or the ring has one block) */
		}
		for (uint32_t pg = 0; pg < AV_PAGES_PER_BLOCK; pg++) {
			if (chip->read_page(chip->ctx, (uint32_t)good[gi] * AV_PAGES_PER_BLOCK + pg, page_buf)) {
				break;
			}
			if (av_all_ff(page_buf, AV_PAGE)) {
				break;
			}
			for (int i = 0; i < AV_SECTORS_PER_PAGE; i++) {
				struct av_hdr h;

				if (av_parse(&page_buf[i * AV_SECTOR], &h, chip->crc) == AV_VALID) {
					av_reader_sector(&r, &h, &page_buf[i * AV_SECTOR + AV_HDR]);
				}
			}
		}
	}
	return seen_lock && last_type == AV_T_LOCK;
}

/* ── IMU ────────────────────────────────────────────────────────────────────────────────────────────────────── */
static struct ins_sample imu_in[512];
static double imu_rate;
static uint32_t imu_step;
static int64_t rate_t0;
static uint32_t rate_i0;
static bool rate_have;
static double rate_prev;
static uint32_t rate_headers;
static uint8_t rec[8 + IMU_PER_REC * 12];
static uint32_t rec_n, rec_first;
static int64_t rec_t;

static void imu_close(void)
{
	if (rec_n) {
		uint16_t step = (uint16_t)imu_step, n = (uint16_t)rec_n;

		memcpy(rec, &rec_first, 4); /* <IHH: little-endian on aarch64 */
		memcpy(rec + 4, &step, 2);
		memcpy(rec + 6, &n, 2);
		put(AV_T_IMU, rec_t, rec, 8 + rec_n * 12);
		rec_n = 0;
	}
}

static void imu_keep(const struct ins_sample *s)
{
	if (rec_n && s->index != rec_first + rec_n * imu_step) {
		imu_close(); /* a hole: a record's samples are contiguous on the grid */
	}
	if (!rec_n) {
		rec_first = s->index;
		rec_t = s->t_us;
	}
	memcpy(&rec[8 + rec_n * 12], s->v, 12);
	if (++rec_n == IMU_PER_REC) {
		imu_close();
	}
}

static void imu_run(const struct ins_sample *s, size_t n)
{
	static int16_t acc[512][3];
	size_t a = 0;

	while (a < n) { /* contiguous runs: Mean20 restarts at a hole, as in land_impact */
		size_t b = a + 1;

		while (b < n && s[b].index == s[b - 1].index + 1) {
			b++;
		}
		if (b < n) {
			imu_holes++;
		}
		for (size_t i = a; i < b; i++) {
			memcpy(acc[i - a], s[i].v, 6);
		}
		double pk;

		if (!locked && ld_mean20_peak(&m20, acc, (uint32_t)(b - a), INS_TAP_ACCEL_LSB_PER_G, s[a].index, imu_rate,
					      &pk)) {
			ld_on_impact(&land, pk, (double)now_us() / 1e6, on_land, NULL);
		}
		for (size_t i = a; i < b; i++) {
			if (s[i].index % imu_step == 0) {
				imu_keep(&s[i]);
			}
		}
		a = b;
	}
}

/* The source's rate, from its own sample times in 2 s windows. The ring's oldest samples at start are from ArduPilot's INS
 * calibration, at another rate (QEMU, 7 Dec 2026: 390/s there, 1012/s after), so a rate is taken only when two windows agree;
 * if a steady rate later moves (a backend restart, SCHED_LOOP_RATE), the step and Mean20's rate follow it and a new
 * imu_header says so. Nothing is kept before the first. */
static void imu_rate_track(const struct ins_sample *f, const struct ins_sample *l)
{
	if (!rate_have) {
		rate_have = true;
		rate_t0 = f->t_us;
		rate_i0 = f->index;
	}
	if (l->t_us - rate_t0 < RATE_SPAN_US) {
		return;
	}
	double r = (double)(l->index - rate_i0) * 1e6 / (double)(l->t_us - rate_t0);
	bool steady = rate_prev > 0 && fabs(r - rate_prev) <= RATE_STEADY * rate_prev;

	rate_t0 = l->t_us;
	rate_i0 = l->index;
	rate_prev = r;
	if (!steady || (imu_step && fabs(r - imu_rate) <= RATE_MOVED * imu_rate)) {
		return;
	}
	char j[240];
	double was = imu_rate;

	imu_close();
	imu_rate = rint(r);
	imu_step = (uint32_t)fmax(1.0, rint(imu_rate / IMU_HZ));
	ld_mean20_init(&m20);
	rate_headers++;
	snprintf(j, sizeof(j),
		 "{\"kind\":\"imu_header\",\"rate_hz\":%.1f,\"step\":%u,\"kept_hz\":%.3f,"
		 "\"accel_lsb_per_g\":2048,\"gyro_lsb_per_dps\":16.4,\"rate_from\":\"sample times, two 2 s windows within 2%%\"%s}",
		 imu_rate, imu_step, imu_rate / imu_step, was > 0 ? ",\"rate_changed\":true" : "");
	event(j);
}

static void imu_poll(void)
{
	size_t n;

	while ((n = ins_tap_take(imu_in, ARRAY_SIZE(imu_in))) > 0) {
		imu_rate_track(&imu_in[0], &imu_in[n - 1]);
		if (imu_step) {
			imu_run(imu_in, n);
		}
	}
}

/* ── health ─────────────────────────────────────────────────────────────────────────────────────────────────── */
static void health(int64_t now)
{
	struct vm_health h = {0};
	uint8_t row[VM_ROW_MAX];

#if defined(CONFIG_SCHED_THREAD_USAGE_ALL)
	static uint64_t pe, pt;
	k_thread_runtime_stats_t st;

	if (k_thread_runtime_stats_all_get(&st) == 0) {
		if (pe && st.execution_cycles > pe) {
			h.has_cpu = true;
			h.cpu_pct = 100.0 * (double)(st.total_cycles - pt) / (double)(st.execution_cycles - pe);
		}
		pe = st.execution_cycles;
		pt = st.total_cycles;
	}
#endif
	int n = vm_health_row(row, &h);

	if (n > 0) {
		put(VM_T_ROWS0 + VM_HEALTH, now, row, (size_t)n);
	}
}

/* ── the thread ─────────────────────────────────────────────────────────────────────────────────────────────── */
static void layout(int64_t now)
{
	static char l[AV_APZ_LAYOUT_HEAD_LEN + sizeof(run_json) + 100];
	int n = snprintf(l, sizeof(l), "%s,\"run\":%s,\"clock\":\"zephyr k_cycle_get_64, microseconds since boot\"}",
			 av_apz_layout_head, run_json);

	put(AV_T_LAYOUT, now, l, (size_t)n);
}

static void ask_rates(void)
{
	static const struct {
		uint32_t id;
		float hz;
	} want[] = {
		/* twice V2_RATES: the gate (a schedule with a quarter-period early allowance) then always has a
		 * message inside each slot, whatever the drain's 10 ms quantum and ArduPilot's loop do to the spacing.
		 * ATTITUDE at 40, not 50: ArduPilot refuses an interval under 1.25 loop periods (cap_message_interval;
		 * Plane's 50 Hz loop: 40 Hz at most, and a refused ask leaves the stream at its old rate) */
		{VM_MSG_ATTITUDE, 40}, {VM_MSG_GPS_RAW_INT, 10}, {VM_MSG_SCALED_PRESSURE, 20},
		{VM_MSG_GLOBAL_POSITION_INT, 10}, {VM_MSG_VFR_HUD, 10}, {VM_MSG_VIBRATION, 4},
		{VM_MSG_SYS_STATUS, 2}, {VM_MSG_EKF_STATUS_REPORT, 2},
	};
	uint8_t fr[64];

	for (size_t i = 0; i < ARRAY_SIZE(want); i++) {
		size_t n = vm_interval_frame(fr, want[i].id, 1e6f / want[i].hz, mseq++, VAULT_SYSID, VAULT_COMPID,
					     AP_SYSID, AP_COMPID);

		ap_zephyr_loopback_inject(fr, n);
	}
}

static void vault_thread(void *a, void *b, void *c)
{
	(void)a;
	(void)b;
	(void)c;
	static struct av_survey sv;
	char desc[80];

	k_sleep(K_SECONDS(3)); /* ArduPilot opens its serial ports first: STATUSTEXT before that is lost */
	int err = vault_chip_open(&chip, good, &n_good, ARRAY_SIZE(good), desc, sizeof(desc));

	if (err || n_good < MIN_GOOD) {
		say(2, "AeroVault OFF: %s (%d, %u good blocks)", desc, err, n_good);
		return;
	}
	err = av_survey_head(chip, good, n_good, page_buf, &sv);
	if (err || sv.read_errors) {
		say(2, "AeroVault OFF: survey of %s failed (%d, %u read errors)", desc, err, sv.read_errors);
		return;
	}
	if (sv.blocks[AV_BLK_OTHER]) {
		say(2, "AeroVault REFUSING: %u blocks hold data that is not v2, first %u. Clear it (APPROVED) first",
		    sv.blocks[AV_BLK_OTHER], sv.first_other);
		return;
	}
	if (sv.found && chip_locked(&sv)) {
		locked = true;
		writing = true;
		say(2, "AeroVault LOCKED (%s): this run writes NOTHING. Pull the flight off the chip first", lock_reason);
	}
	uint64_t k0 = sv.found ? sv.resume_k : 0;
	uint32_t s0 = sv.found ? sv.resume_seq : 0;

	err = av_writer_init(&w, chip, good, n_good, k0, s0);
	if (err) {
		say(2, "AeroVault OFF: writer init %d", err);
		return;
	}
	snprintf(run_json, sizeof(run_json),
		 "{\"id\":\"cm5-%08x\",\"source\":\"ardupilot\",\"region\":[0,%u],\"start_sector\":%llu,\"start_seq\":%u,"
		 "\"append\":%s,\"codec\":\"flac\",\"block\":1024,\"imu_hz\":%.0f,\"flush_age_s\":0.25,\"chip\":\"%s\",\"good_blocks\":%u,"
		 "\"landing_lock\":%.1f,\"writer\":\"ap-hal-zephyr-cm5 vault_feed.c\"}",
		 s0, (unsigned)good[n_good - 1] + 1, (unsigned long long)k0, s0, sv.found ? "true" : "false", IMU_HZ,
		 desc, n_good, LD_TOUCH_G);
	ld_init(&land, LD_TOUCH_G);
	ld_mean20_init(&m20);
	vm_feed_init(&mav, on_row, on_gps, NULL);
	writing = true;
	int64_t t = now_us();

	if (!locked) {
		layout(t);
		char ev[sizeof(run_json) + 32];

		snprintf(ev, sizeof(ev), "{\"kind\":\"v2_start\",%s", run_json + 1);
		event(ev);
		say(6, "AeroVault recording: %s, seq %u, %u good blocks, landing lock %.1f g", desc, s0, n_good, LD_TOUCH_G);
	}
	int64_t next_s = t + 1000000, next_rates = t, t_layout = t;
	static uint8_t buf[4096];

	for (;;) {
		k_msleep(VF_PERIOD_MS);
		int64_t now = now_us();
		size_t n;

		while ((n = ap_zephyr_loopback_drain(buf, sizeof(buf))) > 0) {
			vm_feed_bytes(&mav, buf, n, now);
		}
		imu_poll();
		ext_drain();
		if (now >= next_rates) {
			next_rates = now + INTERVAL_EVERY_S * 1000000LL;
			ask_rates();
		}
		if (now >= next_s) {
			next_s += 1000000;
			if (now - t_layout >= LAYOUT_EVERY_S * 1000000LL) {
				t_layout = now;
				layout(now);
			}
			k_spinlock_key_t k = k_spin_lock(&fix_lock);
			bool ok = fix_utc_ok;
			int64_t utc_us = (int64_t)llround(fix_utc * 1e6) + (now - fix_mono_us);

			k_spin_unlock(&fix_lock, k);
			if (ok) {
				int64_t c[2] = {now, utc_us};

				put(AV_T_CLOCK, now, c, sizeof(c));
			}
			health(now);
		}
		if (lock_req && !locked) {
			imu_close();
			do_lock(now);
		}
		if (!locked && av_writer_age_reached(&w, now, FLUSH_AGE_US)) {
			imu_close();
			if (av_writer_flush(&w, now) && !failed_said) {
				failed_said = true;
				say(2, "AeroVault WRITER FAILED (flush %d)", w.err);
			}
		}
	}
}

K_THREAD_DEFINE(vault_feed_tid, 32768, vault_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(10), 0, 0);

/* for a debugger / the QEMU test: where the run is */
struct vault_feed_stats {
	const struct av_writer_stats *w;
	const struct vm_feed *mav;
	const bool *locked;
	const uint32_t *refused;
	const uint32_t *ext_dropped;
	const uint32_t *rec_dropped;
} vault_feed_stats = {&w.st, &mav, &locked, &refused, &ext_dropped, &rec_dropped};
