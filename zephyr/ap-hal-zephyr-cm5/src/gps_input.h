/*
 * gps_input.h — an f10.c fix as a MAVLink 2 GPS_INPUT frame (#232), the message ArduPilot's GPS type 14 (MAV) reads.
 * Pure C, no Zephyr: tests/gps_input checks it against pymavlink.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef GPS_INPUT_H
#define GPS_INPUT_H

#include <stddef.h>
#include <stdint.h>

#include "f10.h"

#define GPS_INPUT_MSGID      232
#define GPS_INPUT_CRC_EXTRA  151   /* pymavlink MAVLink_gps_input_message.crc_extra */
#define GPS_INPUT_LEN        65    /* full payload; MAVLink 2 trims trailing zeros */
#define GPS_INPUT_FRAME_MAX  (10 + GPS_INPUT_LEN + 2)

struct gps_input {                 /* the message's fields, in MAVLink's names and units */
	uint64_t time_usec;
	uint32_t time_week_ms;
	int32_t lat, lon;              /* degE7 */
	float alt, hdop, vdop, vn, ve, vd, speed_accuracy, horiz_accuracy, vert_accuracy;
	uint16_t ignore_flags, time_week;
	uint8_t gps_id, fix_type, satellites_visible;
	uint16_t yaw;
};

/* The fields for one fix. GPS week from the fix's UTC (GPS = UTC + 18 s); 0 when it has none or the
 * week would fall outside 1..65535, which ArduPilot reads as "no GPS time". fix_type in MAVLink's GPS_FIX_TYPE: 1 (no fix) unless gnssFixOK, UBX 2 -> 2D, 3 and 4
 * (GNSS + dead reckoning) -> 3D. HDOP/VDOP from NAV-DOP when the row has it, else PDOP (never smaller). */
void gps_input_fields(struct gps_input *m, const struct f10_fix *r);

/* The MAVLink 2 frame (unsigned) for m; returns its length. */
size_t gps_input_frame(uint8_t *out, const struct gps_input *m, uint8_t seq, uint8_t sysid, uint8_t compid);

/* Any message as an unsigned MAVLink 2 frame: payload trimmed of trailing zeros, X.25 CRC with crc_extra. out needs
 * len + 12 bytes. */
size_t mav2_frame(uint8_t *out, uint32_t msgid, uint8_t crc_extra, const uint8_t *payload, size_t len, uint8_t seq,
		  uint8_t sysid, uint8_t compid);

/* STATUSTEXT (#253): severity (MAV_SEVERITY, 6 = INFO), up to 50 characters of text (not NUL-terminated when it fills
 * them), and the MAVLink 2 extension id/chunk_seq that lets a longer line go as several (id 0: a single message). */
#define STATUSTEXT_MSGID     253
#define STATUSTEXT_CRC_EXTRA 83    /* pymavlink MAVLink_statustext_message.crc_extra */
#define STATUSTEXT_TEXT      50
#define STATUSTEXT_FRAME_MAX (10 + 54 + 2)
size_t statustext_frame(uint8_t *out, uint8_t severity, const char *text, size_t n, uint16_t id, uint8_t chunk_seq,
			uint8_t seq, uint8_t sysid, uint8_t compid);

#endif
