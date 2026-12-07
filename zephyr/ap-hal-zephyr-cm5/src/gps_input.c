/*
 * gps_input.c — see gps_input.h.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "gps_input.h"

#include <math.h>
#include <string.h>

#define GPS_UNIX_EPOCH 315964800.0     /* 1980-01-06T00:00:00Z */
#define GPS_LEAP_S     18.0            /* GPS - UTC since 2017-01-01. Only needs to be right to within days: the week
                                          is rounded from (GPS time - time of week), see below */

void gps_input_fields(struct gps_input *m, const struct f10_fix *r)
{
	memset(m, 0, sizeof(*m));
	m->time_usec = (uint64_t)llround((r->has_utc ? r->utc : r->mono) * 1e6);
	m->time_week_ms = r->itow_ms;
	if (r->has_utc) {
		/* the week whose start is (GPS seconds - time of week): rounding absorbs the fix's sub-second skew */
		const double gps_s = r->utc - GPS_UNIX_EPOCH + GPS_LEAP_S;
		const long long week = llround((gps_s - r->itow_ms / 1000.0) / 604800.0);

		m->time_week = (week > 0 && week <= 0xffff) ? (uint16_t)week : 0;   /* outside GPS time: none */
	}
	m->lat = (int32_t)llround(r->lat * 1e7);
	m->lon = (int32_t)llround(r->lon * 1e7);
	m->alt = (float)r->alt_msl_m;
	m->hdop = (float)(r->has_dop ? r->hdop : r->pdop);
	m->vdop = (float)(r->has_dop ? r->vdop : r->pdop);
	m->vn = (float)r->vel_n;
	m->ve = (float)r->vel_e;
	m->vd = (float)r->vel_d;
	m->speed_accuracy = (float)r->s_acc_ms;
	m->horiz_accuracy = (float)r->h_acc_m;
	m->vert_accuracy = (float)r->v_acc_m;
	m->gps_id = 0;
	m->fix_type = !r->fix_ok ? 1 : r->fix_type == 2 ? 2 : (r->fix_type == 3 || r->fix_type == 4) ? 3 : 1;
	m->satellites_visible = (uint8_t)r->satellites;
}

static void put16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static void putf(uint8_t *p, float f) { uint32_t v; memcpy(&v, &f, 4); put32(p, v); }

static uint16_t crc_acc(uint16_t crc, uint8_t b)
{
	uint8_t t = b ^ (uint8_t)(crc & 0xff);

	t ^= (uint8_t)(t << 4);
	return (crc >> 8) ^ ((uint16_t)t << 8) ^ ((uint16_t)t << 3) ^ (t >> 4);
}

size_t gps_input_frame(uint8_t *out, const struct gps_input *m, uint8_t seq, uint8_t sysid, uint8_t compid)
{
	uint8_t p[GPS_INPUT_LEN];       /* wire order: by field size, then declaration order */

	put32(p + 0, (uint32_t)m->time_usec);
	put32(p + 4, (uint32_t)(m->time_usec >> 32));
	put32(p + 8, m->time_week_ms);
	put32(p + 12, (uint32_t)m->lat);
	put32(p + 16, (uint32_t)m->lon);
	putf(p + 20, m->alt);
	putf(p + 24, m->hdop);
	putf(p + 28, m->vdop);
	putf(p + 32, m->vn);
	putf(p + 36, m->ve);
	putf(p + 40, m->vd);
	putf(p + 44, m->speed_accuracy);
	putf(p + 48, m->horiz_accuracy);
	putf(p + 52, m->vert_accuracy);
	put16(p + 56, m->ignore_flags);
	put16(p + 58, m->time_week);
	p[60] = m->gps_id;
	p[61] = m->fix_type;
	p[62] = m->satellites_visible;
	put16(p + 63, m->yaw);          /* extension field */
	return mav2_frame(out, GPS_INPUT_MSGID, GPS_INPUT_CRC_EXTRA, p, GPS_INPUT_LEN, seq, sysid, compid);
}

size_t mav2_frame(uint8_t *out, uint32_t msgid, uint8_t crc_extra, const uint8_t *payload, size_t len, uint8_t seq,
		  uint8_t sysid, uint8_t compid)
{
	while (len > 1 && payload[len - 1] == 0) {
		len--;                      /* MAVLink 2 payload truncation */
	}
	out[0] = 0xFD;
	out[1] = (uint8_t)len;
	out[2] = 0;                     /* incompat flags: unsigned */
	out[3] = 0;
	out[4] = seq;
	out[5] = sysid;
	out[6] = compid;
	out[7] = msgid & 0xff;
	out[8] = (msgid >> 8) & 0xff;
	out[9] = (msgid >> 16) & 0xff;
	memcpy(out + 10, payload, len);

	uint16_t crc = 0xffff;

	for (size_t i = 1; i < 10 + len; i++) {
		crc = crc_acc(crc, out[i]);
	}
	crc = crc_acc(crc, crc_extra);
	put16(out + 10 + len, crc);
	return 10 + len + 2;
}

size_t statustext_frame(uint8_t *out, uint8_t severity, const char *text, size_t n, uint16_t id, uint8_t chunk_seq,
			uint8_t seq, uint8_t sysid, uint8_t compid)
{
	uint8_t p[1 + STATUSTEXT_TEXT + 2 + 1];

	memset(p, 0, sizeof(p));
	p[0] = severity;
	memcpy(p + 1, text, n < STATUSTEXT_TEXT ? n : STATUSTEXT_TEXT);
	put16(p + 51, id);
	p[53] = chunk_seq;
	return mav2_frame(out, STATUSTEXT_MSGID, STATUSTEXT_CRC_EXTRA, p, sizeof(p), seq, sysid, compid);
}
