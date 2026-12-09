/*
 * box_config.c — see box_config.h. Values from aeronode @450cc88 config.toml: [collector] store_heartbeat_s,
 * statustext_dedupe_s, statustext_keep_severity, drop_streams, dedupe_exempt_streams, store_rates; [mavlink]
 * stream_rates and rate_hz. decimate_rates is collector.py's {s: store_rates.get(s, request_rates.get(s, rate_hz))}
 * for the streams the box produces (the others never arrive here).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "box_config.h"

#include <stddef.h>

static const char *const drop[] = {"aoa_ssa", NULL};
static const char *const exempt[] = {"attitude", "attitude_q", "imu", "imu2", "imu3", "global_position", "vfr_hud",
				     "vibration", "ahrs2", "ekf_status", "gps_raw", NULL};
static const struct cs_rate rates[] = {
	{"attitude", 100.0}, {"attitude_q", 100.0}, {"vfr_hud", 100.0}, {"global_position", 100.0},
	{"ekf_status", 50.0}, {"wind", 10.0}, {NULL, 0},
};

const struct cs_store_cfg box_store_cfg = {
	.heartbeat_s = 10.0,
	.st_dedupe_s = 5.0,
	.st_keep_sev = 3,
	.drop = drop,
	.exempt = exempt,
	.rates = rates,
};

const struct box_stream box_streams[] = {
	{"attitude", 100}, {"attitude_q", 100}, {"vfr_hud", 100}, {"global_position", 100}, {"ekf_status", 50},
	{"wind", 10},
};
const unsigned box_n_streams = sizeof(box_streams) / sizeof(box_streams[0]);
_Static_assert(sizeof(box_streams) / sizeof(box_streams[0]) <= BOX_MAX_STREAMS, "BOX_MAX_STREAMS");
