/*
 * box_mavlink.c — see box_mavlink.h. Field order from common.xml / ardupilotmega.xml (MAVLink 2 wire order: 8-byte,
 * then 4, 2, 1-byte fields, each group in declared order; extension fields after, in declared order).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "box_mavlink.h"

#include <string.h>

#include "vault_mav.h"

#define MSG_ATTITUDE            30
#define MSG_GLOBAL_POSITION_INT 33
#define MSG_VFR_HUD             74
#define MSG_EKF_STATUS_REPORT   193

struct wr {
	uint8_t p[64];
	size_t n;
};

static void w4(struct wr *w, const void *v)
{
	memcpy(w->p + w->n, v, 4);      /* little-endian: both targets (Xtensa LX7 and AArch64 as built) */
	w->n += 4;
}

static void w2(struct wr *w, const void *v)
{
	memcpy(w->p + w->n, v, 2);
	w->n += 2;
}

static size_t frame(uint8_t *out, uint32_t id, const struct wr *w, uint8_t seq, uint8_t sysid, uint8_t compid)
{
	size_t len = w->n;

	while (len > 1 && w->p[len - 1] == 0) {        /* MAVLink 2 trims trailing zero bytes */
		len--;
	}
	out[0] = 0xFD;
	out[1] = (uint8_t)len;
	out[2] = 0;     /* incompat flags */
	out[3] = 0;     /* compat flags */
	out[4] = seq;
	out[5] = sysid;
	out[6] = compid;
	out[7] = (uint8_t)id;
	out[8] = (uint8_t)(id >> 8);
	out[9] = (uint8_t)(id >> 16);
	memcpy(out + 10, w->p, len);
	uint16_t crc = vm_x25(out + 1, 9 + len, 0xFFFF);
	uint8_t ex = (uint8_t)vm_crc_extra(id);

	crc = vm_x25(&ex, 1, crc);
	out[10 + len] = (uint8_t)crc;
	out[11 + len] = (uint8_t)(crc >> 8);
	return 12 + len;
}

size_t box_mav_attitude(uint8_t *out, const struct mv_attitude *m, uint8_t seq, uint8_t sysid, uint8_t compid)
{
	struct wr w = {.n = 0};

	w4(&w, &m->time_boot_ms);
	w4(&w, &m->roll);
	w4(&w, &m->pitch);
	w4(&w, &m->yaw);
	w4(&w, &m->rollspeed);
	w4(&w, &m->pitchspeed);
	w4(&w, &m->yawspeed);
	return frame(out, MSG_ATTITUDE, &w, seq, sysid, compid);
}

size_t box_mav_global_position(uint8_t *out, const struct mv_global_position *m, uint8_t seq, uint8_t sysid,
			       uint8_t compid)
{
	struct wr w = {.n = 0};

	w4(&w, &m->time_boot_ms);
	w4(&w, &m->lat);
	w4(&w, &m->lon);
	w4(&w, &m->alt);
	w4(&w, &m->relative_alt);
	w2(&w, &m->vx);
	w2(&w, &m->vy);
	w2(&w, &m->vz);
	w2(&w, &m->hdg);
	return frame(out, MSG_GLOBAL_POSITION_INT, &w, seq, sysid, compid);
}

size_t box_mav_vfr_hud(uint8_t *out, const struct mv_vfr_hud *m, uint8_t seq, uint8_t sysid, uint8_t compid)
{
	struct wr w = {.n = 0};

	w4(&w, &m->airspeed);
	w4(&w, &m->groundspeed);
	w4(&w, &m->alt);
	w4(&w, &m->climb);
	w2(&w, &m->heading);
	w2(&w, &m->throttle);
	return frame(out, MSG_VFR_HUD, &w, seq, sysid, compid);
}

size_t box_mav_ekf_status(uint8_t *out, const struct mv_ekf_status *m, uint8_t seq, uint8_t sysid, uint8_t compid)
{
	struct wr w = {.n = 0};

	w4(&w, &m->velocity_variance);
	w4(&w, &m->pos_horiz_variance);
	w4(&w, &m->pos_vert_variance);
	w4(&w, &m->compass_variance);
	w4(&w, &m->terrain_alt_variance);
	w2(&w, &m->flags);
	w4(&w, &m->airspeed_variance);  /* extension */
	return frame(out, MSG_EKF_STATUS_REPORT, &w, seq, sysid, compid);
}
