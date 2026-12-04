/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VAULT_RING_H_
#define VAULT_RING_H_

#include <stdint.h>

struct shell;

/* survey + find_head over blocks [lo, hi), printed (read-only). Used by `vault scan` and `ring head`. */
int vault_ring_head(const struct shell *sh, uint32_t lo, uint32_t hi);

#endif
