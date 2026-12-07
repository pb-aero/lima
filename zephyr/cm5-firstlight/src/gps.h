/*
 * gps.h — the own-GPS reader (src/gps.c) as other code sees it.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef GPS_H
#define GPS_H

#include "f10.h"

/* Start the F10 reader thread (f10_reader.py --db ''). 0 = started, -EALREADY = running, -ENODEV = no UART. */
int gps_start(void);

/* Called on the reader thread for every NAV-PVT it turns into an own_gps row. The default does nothing; an image
 * that wants the fixes (ArduPlane's GPS_INPUT feed) defines its own. */
void gps_on_fix_hook(const struct f10_fix *r);

/* f10.c's own messages ("[f10] ..."), one line each, on the reader thread. The default prints them on the console; an
 * image whose console carries MAVLink (ArduPlane) sends them as STATUSTEXT instead. */
void gps_print_hook(const char *line);

#endif
