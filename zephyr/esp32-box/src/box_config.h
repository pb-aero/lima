/*
 * box_config.h — the box's collector settings: aeronode's config.toml defaults (@450cc88) for the store gate, and
 * the MAVLink rates the box's own streams are produced at ([mavlink.stream_rates], which the collector requests
 * from a flight controller). tests/run.sh checks this table against what aeronode's Python computes from config.toml.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef BOX_CONFIG_H_
#define BOX_CONFIG_H_

#include "cs_store.h"

extern const struct cs_store_cfg box_store_cfg;

/* the box's streams and the rate each is produced at (Hz) */
struct box_stream {
	const char *name;
	unsigned hz;
};
#define BOX_MAX_STREAMS 8
extern const struct box_stream box_streams[];
extern const unsigned box_n_streams;

#endif
