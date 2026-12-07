/*
 * gps.c — BB2's own-GPS reader on Zephyr: src/f10.c (the port of aeronode's f10_reader.py) on the RP1 UART that the
 * devicetree names as chosen `aerosense,gps-uart`, at its current-speed (230400 for the DAN-F10N).
 *
 * Zephyr's bcm2712.dtsi routes no RP1 interrupts, so the RP1 UARTs are polled. The PL011 receive FIFO (16 bytes
 * [assumed: RP1's PL011 revision not checked]) fills in ~0.7 ms at 230400 baud, so a poller thread at the highest
 * preemptible priority drains it every ~0.2 ms into a ring; it runs above the console, whose polled output would
 * otherwise hold the CPU for tens of ms per line. The reader thread runs f10_loop_once() on the ring: each read
 * waits 50 ms, as pyserial's timeout does on BB2.
 *
 * What is not here yet, on purpose:
 *   - the warm start (MGA-DBD database): there is no store for it on Zephyr yet (BB2 keeps it in a file), so this runs
 *     as f10_reader.py --db '' does: no restore, no dumps;
 *   - a time source: until the first fix with a fully resolved UTC, wall time is uptime (rows say so with rx_unix
 *     near 0); after it, wall = uptime + (that fix's UTC - its arrival), good to the PVT's output latency (tens of ms)
 *     [assumed: not measured]. BB2 has chrony on the GPS instead.
 *   - rows go to the console (`gps watch`) and to the last-row buffer; nothing consumes them yet (EKF3, AeroVault).
 *
 * Shell: gps start | stop | stat | last | watch on|off (when CONFIG_SHELL is on). gps.h gives gps_start() and the
 * per-fix hook gps_on_fix_hook() to images without the shell (the ArduPlane build feeds each fix to its GPS_INPUT).
 *
 * GPS_SYNTH (a compile definition, QEMU only): no UART; the poller takes its bytes from gps_synth.c, a generated
 * F10 that sends a fixed 3D fix, so the whole chain past the UART runs where there is no F10.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#ifdef CONFIG_SHELL
#include <zephyr/shell/shell.h>
#endif
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/sys/printk.h>
#include <string.h>
#include <stdlib.h>

#include "gps.h"

__weak void gps_on_fix_hook(const struct f10_fix *r)
{
	ARG_UNUSED(r);
}

__weak void gps_print_hook(const char *line)
{
	printk("%s\n", line);
}

#if defined(GPS_SYNTH)
#include "gps_synth.h"
#define GPS_BAUD 230400
#define GPS_NAME "synth"
#elif DT_HAS_CHOSEN(aerosense_gps_uart)
#define GPS_NODE DT_CHOSEN(aerosense_gps_uart)
#define GPS_BAUD DT_PROP(GPS_NODE, current_speed)
#define GPS_NAME (gps_dev->name)

static const struct device *const gps_dev = DEVICE_DT_GET(GPS_NODE);
#endif

#if defined(GPS_SYNTH) || DT_HAS_CHOSEN(aerosense_gps_uart)

RING_BUF_DECLARE(gps_ring, 16384);
static struct k_spinlock ring_lock;

static struct {
	atomic_t run_poll;               /* the poller drains the FIFO */
	atomic_t running;                /* the reader thread is in f10 */
	atomic_t watch;
	uint64_t rx_bytes, ring_drops, overruns, framing;
	uint32_t rows, rf_rows;
	bool wall_set;
	double wall_offset;
	char last_fix[F10_LINE_MAX], last_rf[F10_LINE_MAX];
	int r;                           /* f10_loop_once()'s last answer */
} G;

static struct f10 F10;

/* ---------------------------------------------------------------- the poller */

static void poller(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	uint8_t buf[64];

	for (;;) {
		if (!atomic_get(&G.run_poll)) {
			k_msleep(20);
			continue;
		}
		int n = 0;
#ifdef GPS_SYNTH
		n = (int)gps_synth_bytes(buf, sizeof(buf), k_ticks_to_us_floor64(k_uptime_ticks()));
		if (n) {
			int e = 0;
#else
		unsigned char ch;

		while (n < (int)sizeof(buf) && uart_poll_in(gps_dev, &ch) == 0) {
			buf[n++] = ch;
		}
		if (n) {
			int e = uart_err_check(gps_dev);
#endif

			if (e & UART_ERROR_OVERRUN) {
				G.overruns++;
			}
			if (e & UART_ERROR_FRAMING) {
				G.framing++;
			}
			k_spinlock_key_t key = k_spin_lock(&ring_lock);
			uint32_t put = ring_buf_put(&gps_ring, buf, n);

			k_spin_unlock(&ring_lock, key);
			G.rx_bytes += n;
			G.ring_drops += n - put;
		}
		if (n < (int)sizeof(buf)) {
			k_usleep(150);
		}
	}
}

K_THREAD_DEFINE(gps_poll_tid, 2048, poller, NULL, NULL, NULL, K_PRIO_PREEMPT(0), 0, 0);

/* ---------------------------------------------------------------- the port */

static double now_s(void) { return (double)k_ticks_to_us_floor64(k_uptime_ticks()) / 1e6; }

static size_t ring_take(uint8_t *b, size_t cap)
{
	k_spinlock_key_t key = k_spin_lock(&ring_lock);
	uint32_t n = ring_buf_get(&gps_ring, b, cap);

	k_spin_unlock(&ring_lock, key);
	return n;
}

static int p_read(void *c, uint8_t *b, size_t cap)
{
	ARG_UNUSED(c);
	k_msleep(50);                    /* pyserial: s.read(4096) with timeout=0.05 */
	return (int)ring_take(b, cap);
}

static size_t p_read_now(void *c, uint8_t *b, size_t cap) { ARG_UNUSED(c); return ring_take(b, cap); }

static void p_write(void *c, const uint8_t *b, size_t n)
{
	ARG_UNUSED(c);
#ifdef GPS_SYNTH
	ARG_UNUSED(b); ARG_UNUSED(n);    /* the generated F10 takes no configuration */
#else
	for (size_t i = 0; i < n; i++) {
		uart_poll_out(gps_dev, b[i]);
	}
#endif
}

static double p_mono(void *c) { ARG_UNUSED(c); return now_s(); }
static double p_wall(void *c) { ARG_UNUSED(c); return now_s() + (G.wall_set ? G.wall_offset : 0.0); }
static void p_sleep(void *c, double s) { ARG_UNUSED(c); k_usleep((int32_t)(s * 1e6)); }
static double p_uptime(void *c) { ARG_UNUSED(c); return now_s(); }
static void p_print(void *c, const char *l) { ARG_UNUSED(c); gps_print_hook(l); }

static void p_publish(void *c, const char *l)
{
	ARG_UNUSED(c);
	bool rf = !strncmp(l, "own_gps_rf ", 11);

	strncpy(rf ? G.last_rf : G.last_fix, l, F10_LINE_MAX - 1);
	if (rf) {
		G.rf_rows++;
	} else {
		G.rows++;
	}
	if (atomic_get(&G.watch)) {
		printk("%s\n", l);
	}
}

static int p_time_acc(void *c, double *acc, const char **why)
{
	ARG_UNUSED(c); ARG_UNUSED(acc); ARG_UNUSED(why);
	return 0;                        /* "no time source": never send MGA-INI time */
}

static void p_on_fix(void *c, const struct f10_fix *r)
{
	ARG_UNUSED(c);
	if (!G.wall_set && r->has_utc) {
		G.wall_offset = r->utc - r->mono;
		G.wall_set = true;
	}
	gps_on_fix_hook(r);
}

/* ---------------------------------------------------------------- the reader thread */

static K_SEM_DEFINE(gps_go, 0, 1);

static void reader(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	char name[48];

	snprintk(name, sizeof(name), "%s", GPS_NAME);
	for (;;) {
		k_sem_take(&gps_go, K_FOREVER);
		const struct f10_port port = {
			.read = p_read, .read_now = p_read_now, .write = p_write, .mono = p_mono, .wall = p_wall,
			.sleep = p_sleep, .uptime = p_uptime, .print = p_print, .publish = p_publish,
			.time_acc = p_time_acc, .db_load = NULL, .db_save = NULL, .coarse_save = NULL,
			.on_fix = p_on_fix, .port_name = name, .baud = GPS_BAUD,
		};

		ring_buf_reset(&gps_ring);
		atomic_set(&G.run_poll, 1);
		atomic_set(&G.running, 1);
		f10_start(&F10, &port);
		while ((G.r = f10_loop_once(&F10)) == 0) {
		}
		atomic_set(&G.running, 0);
		atomic_set(&G.run_poll, 0);
	}
}

K_THREAD_DEFINE(gps_read_tid, 8192, reader, NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, 0);

int gps_start(void)
{
#ifndef GPS_SYNTH
	if (!device_is_ready(gps_dev)) {
		return -ENODEV;
	}
#endif
	if (atomic_get(&G.running)) {
		return -EALREADY;
	}
	k_sem_give(&gps_go);
	return 0;
}

/* ---------------------------------------------------------------- shell */
#ifdef CONFIG_SHELL

static int cmd_start(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc); ARG_UNUSED(argv);
	int e = gps_start();

	if (e == -ENODEV) {
		shell_error(sh, "%s not ready", GPS_NAME);
		return e;
	}
	if (e == -EALREADY) {
		shell_print(sh, "already running");
		return 0;
	}
	shell_print(sh, "f10 reader started on %s at %d baud", GPS_NAME, GPS_BAUD);
	return 0;
}

static int cmd_stop(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc); ARG_UNUSED(argv);
	if (!atomic_get(&G.running)) {
		shell_print(sh, "not running");
		return 0;
	}
	f10_request_stop(&F10);          /* the SIGTERM path: it finishes its loop pass and returns */
	return 0;
}

static int cmd_stat(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc); ARG_UNUSED(argv);
	shell_print(sh, "uart     : %s at %d baud, %s", GPS_NAME, GPS_BAUD,
		    atomic_get(&G.running) ? "reader running" : "reader stopped");
	shell_print(sh, "rx bytes : %llu (ring drops %llu, UART overruns %llu, framing errors %llu)",
		    (unsigned long long)G.rx_bytes, (unsigned long long)G.ring_drops,
		    (unsigned long long)G.overruns, (unsigned long long)G.framing);
	shell_print(sh, "frames   : bad %u; rows own_gps %u, own_gps_rf %u", (unsigned)F10.u.bad, G.rows, G.rf_rows);
	shell_print(sh, "wall time: %s", G.wall_set ? "from the first fix with UTC" : "uptime (no UTC fix yet)");
	return 0;
}

static int cmd_last(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc); ARG_UNUSED(argv);
	shell_print(sh, "%s", G.last_fix[0] ? G.last_fix : "(no own_gps row yet)");
	shell_print(sh, "%s", G.last_rf[0] ? G.last_rf : "(no own_gps_rf row yet)");
	return 0;
}

static int cmd_watch(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(sh);
	atomic_set(&G.watch, argc > 1 && !strcmp(argv[1], "on"));
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(gps_cmds,
	SHELL_CMD(start, NULL, "Start the F10 reader (f10_reader.py --db '')", cmd_start),
	SHELL_CMD(stop, NULL, "Stop it, as SIGTERM does", cmd_stop),
	SHELL_CMD(stat, NULL, "UART bytes/errors, bad frames, rows", cmd_stat),
	SHELL_CMD(last, NULL, "The last own_gps and own_gps_rf rows", cmd_last),
	SHELL_CMD_ARG(watch, NULL, "Print every row: watch on|off", cmd_watch, 2, 0),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(gps, &gps_cmds, "DAN-F10N own GPS (f10_reader.py port) on the chosen aerosense,gps-uart", NULL);

#endif /* CONFIG_SHELL */
#endif /* GPS_SYNTH || DT_HAS_CHOSEN(aerosense_gps_uart) */
