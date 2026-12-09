/*
 * box_mavlink.h — the box's messages as MAVLink 2 frames, the bytes ArduPilot would put on a serial port, so the
 * AeroVault's row path (zephyr/cm5-firstlight src/vault_mav.c: parser, V2_RATES gate, vault2.pack_row) runs on them
 * unchanged. Wire order per the MAVLink spec (fields by size, extensions last), trailing zero bytes trimmed, X.25 CRC
 * with each message's CRC_EXTRA. Checked byte for byte against pymavlink's own packing by tests/run.sh. Pure C.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef BOX_MAVLINK_H_
#define BOX_MAVLINK_H_

#include <stddef.h>
#include <stdint.h>

#include "cs_decode.h"

#define BOX_MAV_FRAME_MAX 64

/* each returns the frame's length; seq, sysid and compid as ArduPilot's would be */
size_t box_mav_attitude(uint8_t *out, const struct mv_attitude *m, uint8_t seq, uint8_t sysid, uint8_t compid);
size_t box_mav_global_position(uint8_t *out, const struct mv_global_position *m, uint8_t seq, uint8_t sysid,
			       uint8_t compid);
size_t box_mav_vfr_hud(uint8_t *out, const struct mv_vfr_hud *m, uint8_t seq, uint8_t sysid, uint8_t compid);
size_t box_mav_ekf_status(uint8_t *out, const struct mv_ekf_status *m, uint8_t seq, uint8_t sysid, uint8_t compid);

#endif
