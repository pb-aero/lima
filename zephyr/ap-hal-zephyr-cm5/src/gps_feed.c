/*
 * gps_feed.c — BB2's own GPS (cm5-firstlight's f10.c + gps.c) as ArduPlane's GPS1.
 *
 * f10.c owns the F10's UART, as f10_reader.py does on BB2. Each fix it makes (gps.c's gps_on_fix_hook) becomes a
 * MAVLink GPS_INPUT frame (gps_input.c) written into the HAL's in-memory serial port (LoopbackUART,
 * SERIAL<HAL_ZEPHYR_LOOPBACK_SERIAL>, MAVLink2). ArduPilot's GCS reads it there on its own thread and hands it to
 * AP_GPS_MAV (GPS1_TYPE 14), the same message and route BB2's aeronode uses towards its flight controller. Nothing
 * on the reader thread touches ArduPilot's state.
 *
 * f10.c's own messages go the same way as STATUSTEXT (gps_print_hook below).
 *
 * The frames come from system 1, component 220 (MAV_COMP_ID_GPS): never the vehicle's own system/component pair,
 * which ArduPilot's router drops as an echo.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/sys/printk.h>
#include <string.h>

#include "gps.h"
#include "gps_input.h"

size_t ap_zephyr_loopback_inject(const uint8_t *buf, size_t len);   /* AP_HAL_Zephyr LoopbackUART.h */
void vault_feed_fix(const struct f10_fix *r);                       /* vault_feed.c: UTC for its CLOCK */

static uint8_t seq;
static uint32_t sent, dropped;

void gps_on_fix_hook(const struct f10_fix *r)
{
	struct gps_input m;
	uint8_t fr[GPS_INPUT_FRAME_MAX];

	vault_feed_fix(r);
	gps_input_fields(&m, r);
	const size_t n = gps_input_frame(fr, &m, seq++, 1, 220);

	if (ap_zephyr_loopback_inject(fr, n) == n) {
		sent++;
	} else {
		dropped++;                   /* ArduPilot has not opened the port yet, or is not reading it */
	}
}

/* f10.c's lines to the GCS as STATUSTEXT (INFO), through the same port: ArduPilot forwards a message from another
 * component to its other links. Over 50 characters a line goes as chunks sharing an id (MAVLink 2 extension), which
 * ground stations join back up. The console is MAVLink here: a printk would land inside its frames. */
void gps_print_hook(const char *line)
{
	static uint16_t id;
	uint8_t fr[STATUSTEXT_FRAME_MAX];
	const size_t len = strlen(line);

	if (len <= STATUSTEXT_TEXT) {
		ap_zephyr_loopback_inject(fr, statustext_frame(fr, 6, line, len, 0, 0, seq++, 1, 220));
		return;
	}
	if (++id == 0) {
		id = 1;
	}
	for (size_t at = 0, k = 0; at < len && k < 256; at += STATUSTEXT_TEXT, k++) {
		const size_t n = len - at < STATUSTEXT_TEXT ? len - at : STATUSTEXT_TEXT;

		ap_zephyr_loopback_inject(fr, statustext_frame(fr, 6, line + at, n, id, (uint8_t)k, seq++, 1, 220));
	}
}

static int gps_feed_init(void)
{
	int e = gps_start();

	printk("gps_feed: f10 reader %s\n", e == 0 ? "started" : e == -ENODEV ? "has no UART" : "not started");
	return 0;
}

SYS_INIT(gps_feed_init, APPLICATION, 99);
