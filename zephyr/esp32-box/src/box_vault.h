/*
 * box_vault.h — the AeroVault on the box: aeronode's vault2_service, as the CM5 image runs it
 * (zephyr/ap-hal-zephyr-cm5 src/vault_feed.c), writing the v2 ring (zephyr/cm5-firstlight src/aerovault_ring.c) into
 * a chip file on the card in vault2_nand.FileNand's format: blocks of 64 pages of 2 KiB, erased = 0xFF, so aeronode's
 * own reader reads the file as it is. Always on, apart from the session files: rows from the box's MAVLink frames
 * through vault_mav.c (V2_RATES gate, vault2.pack_row), the synthetic IMU at 400 Hz, health at 1 Hz, LAYOUT at the
 * start and every 600 s, EVENTs (v2_start, imu_header).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef BOX_VAULT_H_
#define BOX_VAULT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* open (or create) <root>/vault/chip.bin, survey it, start the writer; 0 or a negative errno (the vault is then off) */
int box_vault_open(const char *root, int64_t now_us);
/* the frames the box would send, all captured at now_us */
void box_vault_mavlink(const uint8_t *frames, size_t len, int64_t now_us);
/* one IMU sample (index on the 400 Hz grid) */
void box_vault_imu(uint32_t index, const int16_t v[6], int64_t t_us);
/* once a frame: health each second, LAYOUT every 600 s, the 250 ms flush rule */
void box_vault_tick(int64_t now_us);
/* flush, sync and close the chip file */
int box_vault_close(int64_t now_us);

bool box_vault_on(void);
const char *box_vault_path(void);
uint32_t box_vault_blocks(void);
/* writer stats for the status line */
void box_vault_stats(uint32_t *records, uint32_t *pages, uint32_t *seq, int *err);

#endif
