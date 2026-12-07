/*
 * MAVLink -> AeroVault v2 rows, pure C (no Zephyr headers), so the firmware and
 * the Mac host test (tests/vault_mav/) build the same code.
 *
 * What it replaces (ChrisAerosense/aeronode @450cc88, read-only):
 *   src/aeronode/sensors/mavlink_source.py  _decode_* + _sanitize  (the collector's decode)
 *   src/aeronode/sync/protocol.py make_msg + MQTT                   (a JSON round trip: no change to a value)
 *   scripts/aerovault_service.py Router + RateGate(V2_RATES)       (the vault's rate gate)
 *   scripts/vault2/vault2_service.py mqtt_feed                     (row -> pack_row, statustext -> EVENT)
 *   scripts/vault2/vault2.py pack_row                              (None -> 0, yaw % 360, round, clamp)
 * On the CM5 there is no collector and no MQTT: ArduPlane's own MAVLink (the
 * loopback serial port's TX) is parsed here and the same bytes come out.
 *
 * Exactness: every value goes through the same IEEE double operations as the
 * Python (math.degrees = x * (180/pi), x / 100.0 * 1.94384, ...), Python's
 * round(x, n) is reproduced exactly (correctly rounded, half-to-even on the
 * binary value: vm_pyround), and round(y) is rint() (half-to-even). Build with
 * -ffp-contract=off so the compiler does not fuse a multiply-add the Python
 * does in two roundings.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef VAULT_MAV_H_
#define VAULT_MAV_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* vault2.SCHEMAS order; record type = 16 + index. health is the box's own, not MAVLink. */
enum vm_stream {
	VM_ATTITUDE,
	VM_GPS_RAW,
	VM_BARO,
	VM_GLOBAL_POSITION,
	VM_VFR_HUD,
	VM_VIBRATION,
	VM_SYS_STATUS,
	VM_EKF_STATUS,
	VM_HEALTH,
	VM_N_STREAMS,
};

#define VM_T_ROWS0  16
#define VM_T_EVENT  3
#define VM_ROW_MAX  22
#define VM_EVENT_MAX 400 /* a STATUSTEXT event: 50 chars, each at most \uXXXX */

extern const uint8_t vm_row_len[VM_N_STREAMS];
extern const char *const vm_stream_name[VM_N_STREAMS];
/* vault2_service.V2_RATES, Hz (health: its own 1 Hz feed, not gated here) */
extern const double vm_rate_hz[VM_N_STREAMS];

/* MAVLink message ids this file reads */
#define VM_MSG_SYS_STATUS          1
#define VM_MSG_GPS_RAW_INT         24
#define VM_MSG_SCALED_PRESSURE     29
#define VM_MSG_ATTITUDE            30
#define VM_MSG_GLOBAL_POSITION_INT 33
#define VM_MSG_VFR_HUD             74
#define VM_MSG_COMMAND_LONG        76
#define VM_MSG_EKF_STATUS_REPORT   193
#define VM_MSG_VIBRATION           241
#define VM_MSG_STATUSTEXT          253

/* ── frame parser (MAVLink 1 and 2) ─────────────────────────────────────────── */
struct vm_frame {
	uint32_t msgid;
	uint8_t seq, sysid, compid, len; /* len: as sent (MAVLink 2 trims trailing zeros) */
	uint8_t payload[255];            /* zero-extended past len, as pymavlink does */
};

typedef void (*vm_frame_fn)(void *ctx, const struct vm_frame *f);

struct vm_parser {
	uint8_t buf[280];
	uint16_t n;
	uint32_t frames;     /* CRC checked and handed on */
	uint32_t unknown;    /* ids not in the table (vault_mav_crc.h): resynced past, never trusted */
	uint32_t bad_crc;    /* resynced past */
	uint32_t junk_bytes; /* bytes skipped looking for a start byte */
};

void vm_parser_init(struct vm_parser *p);
void vm_parser_feed(struct vm_parser *p, const uint8_t *data, size_t len, vm_frame_fn fn, void *ctx);
/* CRC_EXTRA of any ardupilotmega message (vault_mav_crc.h); -1 if not known. */
int vm_crc_extra(uint32_t msgid);
uint16_t vm_x25(const uint8_t *p, size_t n, uint16_t crc);

/* ── decode ─────────────────────────────────────────────────────────────────── */
/* What the landing lock reads from a gps_raw row (the Python dict's values; has_* false = None). */
struct vm_gps {
	int fix_type, satellites;
	bool has_alt, has_kt, has_hacc;
	double alt_msl_m, gps_groundspeed_kt, h_acc_m;
};

/*
 * A frame -> its stream's row bytes.
 * Returns the row length (> 0); 0 if the message is not a row stream;
 * -1 if the Python would have raised at pack_row (a NaN or infinite value:
 * int(round(nan)) is a ValueError there, so that row is never written).
 * *gps is filled for GPS_RAW_INT when non-NULL.
 */
int vm_row(const struct vm_frame *f, int *stream, uint8_t *out, struct vm_gps *gps);
/* The box's own health row (vault2_service.health_feed: temp_c, cpu_pct, ext5v_v, throttled; absent = None). */
struct vm_health {
	bool has_temp, has_cpu, has_ext5v;
	double temp_c, cpu_pct, ext5v_v;
	uint32_t throttled;
};
int vm_health_row(uint8_t *out, const struct vm_health *h);

/* The stream a message id feeds (-1: none), without decoding it. */
int vm_stream_of(uint32_t msgid);

/*
 * STATUSTEXT -> the EVENT payload vault2_service writes:
 * {"kind":"statustext","severity":S,"text":"...","mav_seq":N}, byte for byte
 * (json.dumps(separators=(",",":")), ensure_ascii). Returns its length.
 */
int vm_statustext_event(const struct vm_frame *f, char *out, size_t cap);

/* ── RateGate (aerovault_service.RateGate, V2_RATES) ────────────────────────── */
struct vm_gate {
	double due[VM_N_STREAMS];
	bool has[VM_N_STREAMS];
};

void vm_gate_init(struct vm_gate *g);
bool vm_gate_keep(struct vm_gate *g, int stream, double now_s);

/* ── the whole path: bytes in, vault records out ───────────────────────────── */
typedef void (*vm_put_fn)(void *ctx, uint8_t rtype, int64_t t_us, const uint8_t *payload, size_t len);
typedef void (*vm_gps_fn)(void *ctx, const struct vm_gps *g, int64_t t_us);

struct vm_feed {
	struct vm_parser p;
	struct vm_gate g;
	vm_put_fn put;
	vm_gps_fn on_gps; /* the landing lock: gps_raw rows the gate kept (may be NULL) */
	void *ctx;
	int64_t now_us;
	uint32_t kept[VM_N_STREAMS], gated[VM_N_STREAMS], nonfinite[VM_N_STREAMS];
	uint32_t events, other;
};

void vm_feed_init(struct vm_feed *f, vm_put_fn put, vm_gps_fn on_gps, void *ctx);
/* Bytes the autopilot sent, all captured at now_us. */
void vm_feed_bytes(struct vm_feed *f, const uint8_t *data, size_t len, int64_t now_us);

/* ── what the vault asks ArduPilot for ─────────────────────────────────────── */
/*
 * COMMAND_LONG MAV_CMD_SET_MESSAGE_INTERVAL (511) for msgid at interval_us, as a
 * MAVLink 2 frame to (target_sys, target_comp). Returns its length (<= 45).
 */
size_t vm_interval_frame(uint8_t *out, uint32_t msgid, float interval_us, uint8_t seq,
			 uint8_t sysid, uint8_t compid, uint8_t target_sys, uint8_t target_comp);

/* Python's round(x, nd) and x % 360.0, exactly. Exposed for the tests. */
double vm_pyround(double x, int nd);
double vm_pymod360(double x);

#endif /* VAULT_MAV_H_ */
