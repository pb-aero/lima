/*
 * box_main.c — the ESP32-S3 collector box, phase 1 test image (docs/esp32-collector-port-scope.md).
 *
 * EKF3 runs on a synthetic IMU at 400 Hz (box_ekf.cpp); while recording, the streams the collector stores from a
 * flight controller (attitude, attitude_q, vfr_hud, global_position, ekf_status, wind) are produced at aeronode's
 * requested rates, decoded as the collector decodes them, gated by its store rule and written to the session JSONL
 * on a FAT card (box_session.c). Times are the sensor frames' own: ts_mono = the frame time, ts = a fixed epoch
 * (CONFIG_BOX_EPOCH) + that time, so a run is deterministic; time_source says "uptime" (no GPS or RTC yet).
 *
 * CONFIG_BOX_AUTOSTART_S > 0 records one session of that length as soon as EKF3 runs; CONFIG_BOX_DUMP then prints
 * the file to the console between markers (with its size and CRC-32) for tests/check_file.py; CONFIG_BOX_EXIT
 * ends the run there (QEMU). CONFIG_BOX_REALTIME paces the frames at 400 Hz (hardware); off, they run flat out.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <ff.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/mem_stats.h>
#include <zephyr/sys/printk.h>

#include "box.h"
#include "box_config.h"
#include "box_ekf.h"
#include "box_mavlink.h"
#include "box_session.h"
#include "box_vault.h"
#include "cs_decode.h"
#include "cs_json.h"

#define ROOT "/" CONFIG_BOX_DISK ":"

extern int malloc_runtime_stats_get(struct sys_memory_stats *stats);

static FATFS fat;
static struct fs_mount_t mnt = {.type = FS_FATFS, .fs_data = &fat, .mnt_point = ROOT};

static const struct box_identity who = {
	.aircraft = CONFIG_BOX_AIRCRAFT,
	.device_id = CONFIG_BOX_DEVICE_ID,
	.time_source = "uptime",
};

/* requests from the HTTP thread, taken by the loop */
static atomic_t req;
static char req_label[64];
static K_MUTEX_DEFINE(lock);

int box_request(enum box_req r, const char *label)
{
	k_mutex_lock(&lock, K_FOREVER);
	if (atomic_get(&req) != BOX_REQ_NONE) {
		k_mutex_unlock(&lock);
		return -EBUSY;
	}
	snprintf(req_label, sizeof(req_label), "%s", label ? label : "");
	atomic_set(&req, r);
	k_mutex_unlock(&lock);
	return 0;
}

/* the status snapshot (the loop updates it once a frame batch) */
static struct {
	bool ekf_running, recording;
	char session[20];
	uint32_t rows, write_errors;
	double t;
	float roll, pitch;
	uint16_t ekf_flags;
} st;

int box_status_json(char *buf, size_t cap)
{
	struct cs_rec r = {0}, att = {0};

	k_mutex_lock(&lock, K_FOREVER);
	cs_put_str(&r, "state", st.recording ? "recording" : "idle");
	if (st.recording) {
		cs_put_str(&r, "session", st.session);
	} else {
		cs_put_null(&r, "session");
	}
	cs_put_int(&r, "rows", st.rows);
	cs_put_int(&r, "write_errors", st.write_errors);
	cs_put_bool(&r, "ekf_running", st.ekf_running);
	cs_put_int(&r, "ekf_flags", st.ekf_flags);
	cs_put_float(&att, "roll", cs_pyround(st.roll, 2));
	cs_put_float(&att, "pitch", cs_pyround(st.pitch, 2));
	cs_put_obj(&r, "attitude", &att);
	cs_put_float(&r, "sensor_time_s", cs_pyround(st.t, 3));
	cs_put_str(&r, "src", "box (synthetic IMU)");
	int n = cs_json_dumps(buf, cap, &r);

	k_mutex_unlock(&lock);
	return n;
}

static int dump_file(const char *p)
{
	struct fs_file_t f;
	static char b[1024];
	uint32_t crc = 0, size = 0;
	ssize_t n;

	fs_file_t_init(&f);
	if (fs_open(&f, p, FS_O_READ) != 0) {
		printk("dump: cannot open %s\n", p);
		return -1;
	}
	printk("=== BOX FILE BEGIN %s ===\n", p);
	while ((n = fs_read(&f, b, sizeof(b))) > 0) {
		crc = crc32_ieee_update(crc, (const uint8_t *)b, n);
		size += n;
		for (ssize_t i = 0; i < n; i += 256) {
			printk("%.*s", (int)MIN(256, n - i), b + i);
		}
	}
	fs_close(&f);
	printk("=== BOX FILE END size=%u crc32=%08x ===\n", size, crc);
	return 0;
}

#if defined(CONFIG_BOX_VAULT)
/* the vault's chip file, its programmed pages only (an erased page is all 0xFF and is not printed), in hex, then the
 * whole file's size and CRC-32: tests/check_vault.py rebuilds the file from them and checks that CRC */
static int dump_vault(const char *p)
{
	struct fs_file_t f;
	static uint8_t b[2048];
	static char h[2 * 64 + 2];
	uint32_t crc = 0, size = 0, pages = 0;
	ssize_t n;

	fs_file_t_init(&f);
	if (fs_open(&f, p, FS_O_READ) != 0) {
		printk("dump: cannot open %s\n", p);
		return -1;
	}
	printk("=== BOX VAULT BEGIN %s ===\n", p);
	for (uint32_t pg = 0; (n = fs_read(&f, b, sizeof(b))) > 0; pg++) {
		bool ff = true;

		crc = crc32_ieee_update(crc, b, n);
		size += n;
		for (ssize_t i = 0; i < n && ff; i++) {
			ff = b[i] == 0xFF;
		}
		if (ff) {
			continue;
		}
		pages++;
		printk("P %u\n", pg);
		for (ssize_t i = 0; i < n; i += 64) {
			for (int k = 0; k < 64 && i + k < n; k++) {
				snprintf(&h[2 * k], 3, "%02x", b[i + k]);
			}
			printk("%s\n", h);
		}
	}
	fs_close(&f);
	printk("=== BOX VAULT END size=%u crc32=%08x pages=%u ===\n", size, crc, pages);
	return 0;
}
#endif

/* the frames the box puts on its link, one seq each: the vault reads them (box_vault.c); the session JSONL records
 * the same seq as mav_seq */
static void vault_frames(const struct box_msgs *m, uint32_t i, uint8_t *seq, int64_t t_us)
{
#if defined(CONFIG_BOX_VAULT)
	static uint8_t fr[4 * BOX_MAV_FRAME_MAX];
	size_t n = 0;

	for (unsigned s = 0; s < box_n_streams; s++) {
		const char *nm = box_streams[s].name;

		if (i % (BOX_IMU_HZ / box_streams[s].hz) != 0) {
			continue;
		}
		if (strcmp(nm, "attitude") == 0) {
			n += box_mav_attitude(fr + n, &m->att, seq[s], 1, 1);
		} else if (strcmp(nm, "vfr_hud") == 0) {
			n += box_mav_vfr_hud(fr + n, &m->hud, seq[s], 1, 1);
		} else if (strcmp(nm, "global_position") == 0) {
			n += box_mav_global_position(fr + n, &m->gp, seq[s], 1, 1);
		} else if (strcmp(nm, "ekf_status") == 0 && m->ekf_ok) {
			n += box_mav_ekf_status(fr + n, &m->ekf, seq[s], 1, 1);
		}
	}
	box_vault_mavlink(fr, n, t_us);
#else
	(void)m; (void)i; (void)seq; (void)t_us;
#endif
}

int main(void)
{
	printk("aeronode collector box, phase 1 test image, on %s\n", CONFIG_BOARD_TARGET);
#if defined(CONFIG_BOX_SELFTEST)
	int bad = box_selftest();

	printk("selftest: %s\n", bad ? "FAIL" : "PASS");
#endif
	int rc = fs_mount(&mnt);

	printk("FAT on %s: %s (%d)\n", ROOT, rc == 0 ? "mounted" : "MOUNT FAILED", rc);
#if defined(CONFIG_BOX_HTTP)
	box_http_start();
#endif
	struct sys_memory_stats ms;

	malloc_runtime_stats_get(&ms);
	box_ekf_begin(ms.free_bytes);
#if defined(CONFIG_BOX_VAULT)
	if (rc == 0) {
		box_vault_open(ROOT, 1000000LL);
	}
	uint32_t vault_tail = UINT32_MAX;       /* QEMU: the frame the reopened (appending) vault stops at */
#endif

	const int64_t epoch_ms = (int64_t)CONFIG_BOX_EPOCH * 1000;
	int64_t t_start = k_uptime_ticks();
	bool auto_done = CONFIG_BOX_AUTOSTART_S == 0;
	uint32_t first_run = UINT32_MAX, rec_from = 0;
	uint8_t seq = 0, sseq[BOX_MAX_STREAMS];
	struct box_msgs m;
	struct cs_rec r;

	for (uint32_t i = 0;; i++) {
		if (IS_ENABLED(CONFIG_BOX_REALTIME)) {
			k_sleep(K_TIMEOUT_ABS_TICKS(t_start + k_us_to_ticks_ceil64((uint64_t)i * 1000000 / BOX_IMU_HZ)));
		}
		bool running = box_ekf_step(i);
		/* the frame's time: the DAL's 1 s + i / 400 (ms exact: 2.5 ms a frame) */
		const int64_t t_us = 1000000LL + (int64_t)i * (1000000 / BOX_IMU_HZ);
		const double mono = (double)t_us / 1e6;
		const int64_t wall = epoch_ms + t_us / 1000;

#if defined(CONFIG_BOX_VAULT)
		int16_t imu[6];

		box_ekf_imu(imu);
		box_vault_imu(i, imu, t_us);
		box_vault_tick(t_us);
		if (i == vault_tail) {
			int vc = box_vault_close(t_us);

			printk("vault: closed (%d)\n", vc);
			if (IS_ENABLED(CONFIG_BOX_DUMP)) {
				dump_vault(box_vault_path());
			}
			printk("BOX RUN DONE\n");
			return 0;
		}
#endif
		if (running && first_run == UINT32_MAX) {
			first_run = i;
			printk("EKF3 running at frame %u (t=%.3f s)\n", i, mono);
		}
		/* start / stop: a request, or the autostart session one second after EKF3 starts */
		enum box_req q = (enum box_req)atomic_set(&req, BOX_REQ_NONE);

		if (!auto_done && running && i == first_run + BOX_IMU_HZ) {
			q = BOX_REQ_START;
			snprintf(req_label, sizeof(req_label), "autostart");
		}
		if (!auto_done && box_session_active() && i == rec_from + CONFIG_BOX_AUTOSTART_S * BOX_IMU_HZ) {
			q = BOX_REQ_STOP;
			auto_done = true;
		}
		if (q == BOX_REQ_START && !box_session_active()) {
			rc = box_session_start(ROOT, &who, req_label, wall, mono);
			rec_from = i;
			printk("record start: %s -> %s (%d)\n", rc == 0 ? box_session_id() : "-", box_session_path(), rc);
		} else if (q == BOX_REQ_STOP && box_session_active()) {
			rc = box_session_stop(wall, mono);
			printk("record stop: %s, %u rows, %u write errors (%d)\n", box_session_id(), box_session_rows(),
			       box_session_write_errors(), rc);
			if (IS_ENABLED(CONFIG_BOX_DUMP)) {
				dump_file(box_session_path());
			}
			if (IS_ENABLED(CONFIG_BOX_EXIT) && auto_done) {
#if defined(CONFIG_BOX_VAULT)
				if (box_vault_on()) {
					/* the vault outlives the session; here it is closed and reopened, so the
					 * survey finds this run and the writer appends to it, then 2 s more */
					uint32_t r0, p0, s0;
					int e0;

					box_vault_stats(&r0, &p0, &s0, &e0);
					printk("vault: %u records, %u pages, seq %u, err %d; closing (%d) and reopening\n", r0,
					       p0, s0, e0, box_vault_close(t_us));
					box_vault_open(ROOT, t_us);
					vault_tail = i + 2 * BOX_IMU_HZ;
					continue;
				}
#endif
				printk("BOX RUN DONE\n");
				return 0;
			}
		}

		/* the streams, each at its rate, while recording */
		bool due = false;

		for (unsigned s = 0; s < box_n_streams; s++) {
			due |= i % (BOX_IMU_HZ / box_streams[s].hz) == 0;
		}
		if (!running || !due) {
			continue;
		}
		box_ekf_msgs(&m, (uint32_t)(t_us / 1000));
		/* one seq per message on the link, in stream order */
		for (unsigned s = 0; s < box_n_streams; s++) {
			if (i % (BOX_IMU_HZ / box_streams[s].hz) == 0 &&
			    (strcmp(box_streams[s].name, "ekf_status") != 0 || m.ekf_ok)) {
				sseq[s] = seq++;
			}
		}
		vault_frames(&m, i, sseq, t_us);
		if (box_session_active()) {
			for (unsigned s = 0; s < box_n_streams; s++) {
				const char *n = box_streams[s].name;

				if (i % (BOX_IMU_HZ / box_streams[s].hz) != 0) {
					continue;
				}
				if (strcmp(n, "attitude") == 0) {
					cs_dec_attitude(&r, &m.att, sseq[s]);
				} else if (strcmp(n, "attitude_q") == 0) {
					cs_dec_attitude_q(&r, &m.att_q, sseq[s]);
				} else if (strcmp(n, "vfr_hud") == 0) {
					cs_dec_vfr_hud(&r, &m.hud, sseq[s]);
				} else if (strcmp(n, "global_position") == 0) {
					cs_dec_global_position(&r, &m.gp, sseq[s]);
				} else if (strcmp(n, "ekf_status") == 0) {
					if (!m.ekf_ok) {
						continue;       /* AP_AHRS sends nothing then */
					}
					cs_dec_ekf_status(&r, &m.ekf, sseq[s]);
				} else if (strcmp(n, "wind") == 0) {
					cs_dec_wind(&r, &m.wind, sseq[s]);
				} else {
					continue;
				}
				box_session_put(n, &r, wall, mono);
			}
		}
		if (i % BOX_IMU_HZ == 0) {
			k_mutex_lock(&lock, K_FOREVER);
			st.ekf_running = running;
			st.recording = box_session_active();
			snprintf(st.session, sizeof(st.session), "%s", box_session_id());
			st.rows = box_session_rows();
			st.write_errors = box_session_write_errors();
			st.t = mono;
			st.roll = m.att.roll * 57.29577951308232f;
			st.pitch = m.att.pitch * 57.29577951308232f;
			st.ekf_flags = m.ekf_ok ? m.ekf.flags : 0;
			k_mutex_unlock(&lock);
			if (i % (10 * BOX_IMU_HZ) == 0) {
				float tr, tp;

				box_ekf_truth(i, &tr, &tp);
				printk("t=%.1f s: EKF3 roll %.2f pitch %.2f (fed %.2f %.2f), flags 0x%x, %s %u rows\n", mono,
				       (double)st.roll, (double)st.pitch, (double)tr, (double)tp, st.ekf_flags,
				       st.recording ? "recording" : "idle,", st.rows);
			}
		}
	}
	return 0;
}
