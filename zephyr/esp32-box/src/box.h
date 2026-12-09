/*
 * box.h — what the app's parts share: start/stop requests (taken by the main loop, which owns the session) and the
 * status snapshot.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef BOX_H_
#define BOX_H_

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum box_req { BOX_REQ_NONE, BOX_REQ_START, BOX_REQ_STOP };

/* ask the main loop to start or stop recording (label may be NULL); returns 0, or -EBUSY while one is pending */
int box_request(enum box_req r, const char *label);
/* the status as JSON (json.dumps form); returns its length or -1 */
int box_status_json(char *buf, size_t cap);

int box_selftest(void);         /* the on-target check of repr() and round(); returns the mismatch count */
int box_http_start(void);       /* Wi-Fi access point + HTTP control (CONFIG_BOX_HTTP) */

#ifdef __cplusplus
}
#endif
#endif
