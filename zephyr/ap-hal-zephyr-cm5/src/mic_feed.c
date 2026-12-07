/*
 * mic_feed.c — the AeroMic into the AeroVault, in the ArduPlane image: vault2_service.audio_feed's job (Peter
 * 2026-12-07: "FLAC, as BB2"). Two threads:
 *
 *   capture  RP1 I2S0 (cm5-firstlight drivers/i2s_rp1_poll.c, polled: Zephyr routes no RP1 interrupts), every
 *            CAP_POLL_US, at a priority above all of ArduPilot's: the FIFO holds 16 frames at most (333 us at
 *            48 kHz), so this thread must never wait behind them. Keeps the left slot (channel 0, the mic) in a ring
 *            and the audio clock: offset = min(t_read - frames / 48000) over OFFSET_WINDOW_S (vault2_service's
 *            AudioClock; here as a minimum over 1 s buckets, so the window is 10 to 11 s, not exactly 10).
 *   encode   at ArduPilot's background priority: cm5-firstlight src/mic_audio.c (tests/mic: parity with BB2's
 *            Decimator and emit_audio, FLAC decoded by libsndfile) -> one AUDIO record per 1024 samples at 16 kHz,
 *            t = offset + (3 j - 48) / 48000, j = the 16 kHz index since capture began (vault_feed_record).
 *
 * EVENTs: audio_start (source, FIFO depth, threshold), audio_error, and audio_status every 60 s (frames, I2S
 * overruns, frames lost to a full ring, blocks, records the vault queue refused, the clock's offset spread). Lost
 * frames are not padded: like BB2's FIFO path, j then runs behind time until the clock's window forgets the
 * offsets from before the loss.
 *
 * QEMU (MIC_SYNTH): no I2S. The capture thread makes the frames the elapsed time calls for: a 1 kHz tone at -12 dBFS
 * plus noise in the left slot, 24-bit left-justified as the mic's, so qemu/vault_decode.py can check the records.
 *
 * NOT YET RUN ON A CM5: the I2S receiver, the RP1 audio clock, the FIFO depth and the poll's CPU cost are unmeasured.
 * BB2's "one bit late" capture (capture.py --late-bit) is not handled: it needs the mic on a bench.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "aerovault_fmt.h"
#include "mic_audio.h"
#ifndef MIC_SYNTH
#include "i2s_rp1_poll.h"
#endif

bool vault_feed_event(const char *json, size_t len);                              /* vault_feed.c */
bool vault_feed_record(uint8_t type, int64_t t_us, const void *p, size_t len); /* vault_feed.c */

#define MIC_START_S     3
#define CAP_POLL_US     100
#define CAP_MAX         32          /* frames a read: at least the FIFO's depth (16 at most) */
#define RING            32768       /* frames of channel 0: 0.68 s, the encoder's slack */
#define ENC_PERIOD_MS   20
#define OFFSET_WINDOW_S 10          /* vault2_service.OFFSET_WINDOW_S */
#define STATUS_EVERY_S  60
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int32_t ring[RING];
static atomic_t head_lo; /* frames written (mod 2^32, the ring index); the writer: capture */
static atomic_t tail_lo; /* frames taken; the reader: encode */
static uint32_t ring_lost;

/* the audio clock: min(t_read - frames / fs), over 1 s buckets of t_read */
static struct k_spinlock clk_lock;
static double bucket_min[OFFSET_WINDOW_S + 1];
static double bucket_max[OFFSET_WINDOW_S + 1];
static int64_t bucket_s[OFFSET_WINDOW_S + 1];
static bool clock_ok;

static int64_t now_us(void) /* vault_feed.c's clock */
{
	return (int64_t)k_cyc_to_us_floor64(k_cycle_get_64());
}

static void clock_update(int64_t t_read_us, uint64_t frames)
{
	double off = (double)t_read_us - (double)frames * 1e6 / MIC_FS_IN;
	int64_t s = t_read_us / 1000000;
	unsigned b = (unsigned)(s % (OFFSET_WINDOW_S + 1));
	k_spinlock_key_t k = k_spin_lock(&clk_lock);

	if (bucket_s[b] != s || !clock_ok) {
		if (!clock_ok) {
			for (unsigned i = 0; i <= OFFSET_WINDOW_S; i++) {
				bucket_s[i] = -1;
			}
		}
		bucket_s[b] = s;
		bucket_min[b] = bucket_max[b] = off;
	} else {
		bucket_min[b] = fmin(bucket_min[b], off);
		bucket_max[b] = fmax(bucket_max[b], off);
	}
	clock_ok = true;
	k_spin_unlock(&clk_lock, k);
}

/* the offset (us) and the spread of the offsets in the window (ms) */
static bool clock_offset(double *off_us, double *spread_ms)
{
	k_spinlock_key_t k = k_spin_lock(&clk_lock);
	bool ok = clock_ok;
	double lo = INFINITY, hi = -INFINITY;
	int64_t newest = -1;

	for (unsigned i = 0; i <= OFFSET_WINDOW_S; i++) {
		newest = bucket_s[i] > newest ? bucket_s[i] : newest;
	}
	for (unsigned i = 0; ok && i <= OFFSET_WINDOW_S; i++) {
		if (bucket_s[i] >= 0 && bucket_s[i] > newest - (OFFSET_WINDOW_S + 1)) {
			lo = fmin(lo, bucket_min[i]);
			hi = fmax(hi, bucket_max[i]);
		}
	}
	k_spin_unlock(&clk_lock, k);
	*off_us = lo;
	if (spread_ms) {
		*spread_ms = ok ? (hi - lo) / 1e3 : 0;
	}
	return ok;
}

static void ev(const char *fmt, ...)
{
	char js[400];
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(js, sizeof(js), fmt, ap);

	va_end(ap);
	if (n > 0 && (size_t)n < sizeof(js)) {
		vault_feed_event(js, (size_t)n);
	}
}

/* ── capture ───────────────────────────────────────────────────────────────────────────────────────────────── */
static uint64_t cap_frames;
static uint32_t cap_overruns;
static volatile bool cap_up;

static void ring_put(const int32_t *lr, size_t n)
{
	uint32_t h = (uint32_t)atomic_get(&head_lo), t = (uint32_t)atomic_get(&tail_lo);

	for (size_t i = 0; i < n; i++) {
		if (h - t >= RING) {
			ring_lost += (uint32_t)(n - i); /* the encoder fell behind: these frames are lost */
			break;
		}
		ring[h % RING] = lr[2 * i];
		h++;
	}
	atomic_set(&head_lo, (atomic_val_t)h);
}

#ifdef MIC_SYNTH
static uint32_t lcg = 12345u;

static size_t synth_read(int32_t *lr, size_t max, int64_t t0_us, uint64_t made)
{
	uint64_t due = (uint64_t)(now_us() - t0_us) * MIC_FS_IN / 1000000u;
	size_t n = 0;

	while (made + n < due && n < max) {
		uint64_t k = made + n;
		double x = 0.25 * sin(2.0 * M_PI * 1000.0 * (double)(k % 48000u) / MIC_FS_IN);

		lcg = lcg * 1664525u + 1013904223u;
		x += ((double)(lcg >> 8) / 16777216.0 - 0.5) * 0.002; /* noise at about -60 dBFS */
		lr[2 * n] = (int32_t)lrint(x * 8388607.0) * 256;      /* 24 bits, left-justified */
		lr[2 * n + 1] = 0;
		n++;
	}
	return n;
}
#endif

static void capture_thread(void *p1, void *p2, void *p3)
{
	(void)p1, (void)p2, (void)p3;
	static int32_t lr[2 * CAP_MAX];

	k_sleep(K_SECONDS(MIC_START_S));
#ifdef MIC_SYNTH
	int64_t t0 = now_us();

	ev("{\"kind\":\"audio_start\",\"source\":\"synthetic: 1 kHz tone at -12 dBFS + noise (QEMU, mic_feed.c "
	   "MIC_SYNTH)\",\"capture_channels\":2,\"keep\":[0],\"codec\":\"flac\",\"block\":%u,\"rate\":%u}",
	   MIC_BLOCK, MIC_FS);
	cap_up = true;
	for (;;) {
		k_msleep(1); /* QEMU: no FIFO to keep up with */
		size_t n;

		while ((n = synth_read(lr, CAP_MAX, t0, cap_frames)) > 0) {
			cap_frames += n;
			ring_put(lr, n);
			clock_update(now_us(), cap_frames);
		}
	}
#else
	const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(rp1_i2s0));
	struct rp1_i2s_rx_info info;
	int err = device_is_ready(dev) ? rp1_i2s_rx_start(dev) : -ENODEV;

	if (err) {
		ev("{\"kind\":\"audio_error\",\"source\":\"RP1 I2S0\",\"err\":%d}", err);
		return;
	}
	rp1_i2s_rx_info(dev, &info);
	ev("{\"kind\":\"audio_start\",\"source\":\"AeroMic DMM-4026 on RP1 I2S0 (polled every %u us)\","
	   "\"capture_channels\":2,\"keep\":[0],\"codec\":\"flac\",\"block\":%u,\"rate\":%u,\"fifo_depth\":%u,"
	   "\"fifo_th\":%u}",
	   CAP_POLL_US, MIC_BLOCK, MIC_FS, info.depth, info.th);
	cap_up = true;
	for (;;) {
		k_usleep(CAP_POLL_US);
		size_t n;

		while ((n = rp1_i2s_rx_read(dev, lr, CAP_MAX)) > 0) {
			int64_t t = now_us();

			cap_frames += n;
			ring_put(lr, n);
			clock_update(t, cap_frames);
			if (n < CAP_MAX) {
				break;
			}
		}
		rp1_i2s_rx_info(dev, &info);
		cap_overruns = info.overruns;
	}
#endif
}

/* above every ArduPilot thread (AP_HAL_Zephyr Scheduler: PRIORITY_BOOST is 1); its work is a few us a poll */
K_THREAD_DEFINE(mic_cap_tid, 4096, capture_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(0), 0, 0);

/* ── encode ────────────────────────────────────────────────────────────────────────────────────────────────── */
static struct mic_chan chan;
static uint64_t blocks;
static uint32_t refused;

static void on_block(void *ctx, uint8_t ch, uint32_t first, const uint8_t *payload, size_t len)
{
	(void)ctx, (void)ch, (void)first;
	double off;
	uint64_t j = blocks * MIC_BLOCK; /* the 16 kHz index, 64-bit (the AHDR keeps its low 32 bits) */

	clock_offset(&off, NULL);
	int64_t t = llround(off + ((double)(3 * j) - MIC_DECIM_DELAY) * 1e6 / MIC_FS_IN);

	if (!vault_feed_record(AV_T_AUDIO, t, payload, len)) {
		refused++;
	}
	blocks++;
}

static void encode_thread(void *p1, void *p2, void *p3)
{
	(void)p1, (void)p2, (void)p3;
	int64_t next_status = 0;

	mic_chan_init(&chan, 0);
	while (!cap_up) {
		k_msleep(100);
	}
	next_status = k_uptime_get() + STATUS_EVERY_S * 1000;
	for (;;) {
		k_msleep(ENC_PERIOD_MS);
		uint32_t h = (uint32_t)atomic_get(&head_lo), t = (uint32_t)atomic_get(&tail_lo);

		while (h != t) {
			uint32_t at = t % RING, n = h - t;

			n = n < RING - at ? n : RING - at; /* to the ring's end, then from its start */
			mic_chan_feed(&chan, &ring[at], n, 1, on_block, NULL);
			t += n;
			atomic_set(&tail_lo, (atomic_val_t)t);
		}
		if (k_uptime_get() >= next_status) {
			double off, spread;

			next_status += STATUS_EVERY_S * 1000;
			clock_offset(&off, &spread);
			ev("{\"kind\":\"audio_status\",\"frames\":%llu,\"overruns\":%u,\"ring_lost\":%u,\"blocks\":%llu,"
			   "\"refused\":%u,\"offset_spread_ms\":%.2f}",
			   (unsigned long long)cap_frames, cap_overruns, ring_lost, (unsigned long long)blocks, refused,
			   spread);
		}
	}
}

/* ArduPilot's background level (vault_feed is 10, env_feed 11): 15.6 blocks a second, the ring absorbs a stall */
K_THREAD_DEFINE(mic_enc_tid, 8192, encode_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(11), 0, 0);
