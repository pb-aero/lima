/*
 * gps_synth.h — a generated u-blox F10 for QEMU (GPS_SYNTH builds of src/gps.c).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef GPS_SYNTH_H
#define GPS_SYNTH_H

#include <stddef.h>
#include <stdint.h>

/* The UBX bytes the F10 would have sent by now_us (monotonic microseconds), at most cap of them per call; the rest
 * come on the next calls. NAV-PVT at 5 Hz (3D fix, 12 satellites, still, at GPS_SYNTH_LAT/LON/ALT), NAV-SAT at 1 Hz
 * (12 satellites at C/N0 40, all used), UTC from 2026-01-01T00:00:00Z plus now. */
size_t gps_synth_bytes(uint8_t *buf, size_t cap, uint64_t now_us);

/* One UBX frame (B5 62, class, id, length, payload, Fletcher checksum) into out; returns its length (n + 8). */
size_t gps_synth_ubx(uint8_t *out, uint8_t cls, uint8_t id, const uint8_t *payload, uint16_t n);

/* The NAV-PVT and NAV-SAT payloads for a moment t_us after the synthetic UTC origin. */
void gps_synth_pvt(uint8_t p[92], uint64_t t_us);
size_t gps_synth_sat(uint8_t *p, size_t cap, uint64_t t_us);

#define GPS_SYNTH_UTC0  1767225600LL   /* 2026-01-01T00:00:00Z */
#define GPS_SYNTH_LAT_E7  123000000    /* 12.3 N: a placeholder position, nowhere in particular */
#define GPS_SYNTH_LON_E7  456000000    /* 45.6 E */
#define GPS_SYNTH_HMSL_MM 100000       /* 100 m */

#endif
