/*
 * AeroVault v2 on-chip sector format — reader side, pure C (no Zephyr headers),
 * so the same code builds in the firmware and in the Mac host test
 * (tests/aerovault_fmt/).
 *
 * Source of truth: ChrisAerosense/aeronode scripts/vault2/vault2.py (docstring,
 * HDR = struct "<2sIqH", Writer._program, sector_header, find_head) and
 * vault2_service.py survey(); read at 450cc88, unchanged since 614d0a7
 * (28 Nov 2026), so identical to what F06 flew. Distilled in
 * docs/aerovault-v2-format.md.
 *
 *   off size
 *     0   2  sync  EB 90
 *     2   4  seq   u32 LE   global sector sequence (reader orders the ring by it)
 *     6   8  base  i64 LE   microseconds, the box's monotonic clock
 *    14   2  first u16 LE   offset in the body of the first record that STARTS here,
 *                           0xFFFF = none
 *    16 492  body           records: type u8, length u16 LE, dt i16 LE (x100 us), payload;
 *                           type 0xFF = padding, rest of the sector is empty
 *   508   4  crc   u32 LE   zlib.crc32 (IEEE 802.3) of bytes 0..507
 *
 * A sector is valid only if sync AND crc hold (vault2.sector_header). The
 * service's survey calls a block "v2" if any of its first page's four sectors
 * merely STARTS with the sync, "erased" if the whole page is 0xFF, else "other".
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef AEROVAULT_FMT_H_
#define AEROVAULT_FMT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AV_SECTOR           512
#define AV_SECTORS_PER_PAGE 4
#define AV_PAGE             (AV_SECTOR * AV_SECTORS_PER_PAGE)
#define AV_PAGES_PER_BLOCK  64
#define AV_HDR              16
#define AV_BODY             492
#define AV_CRC_OFF          508
#define AV_NO_FIRST         0xFFFFu
#define AV_SYNC0            0xEB
#define AV_SYNC1            0x90

/* Record types (vault2.py) */
#define AV_T_LAYOUT 1
#define AV_T_CLOCK  2
#define AV_T_EVENT  3
#define AV_T_SEAL   4
#define AV_T_LOCK   5
#define AV_T_IMU    6
#define AV_T_AUDIO  7
#define AV_T_ROWS0  16
#define AV_T_PAD    0xFF

struct av_hdr {
	uint32_t seq;
	int64_t base_us;
	uint16_t first;
};

enum av_kind {
	AV_ERASED,  /* all 0xFF */
	AV_VALID,   /* sync + crc hold */
	AV_BAD_CRC, /* sync present, crc fails: torn or damaged */
	AV_OTHER,   /* not erased, no sync */
};

/* zlib-compatible CRC32 (Zephyr: crc32_ieee). */
typedef uint32_t (*av_crc32_fn)(const uint8_t *data, size_t len);

static inline uint32_t av_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static inline uint16_t av_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static inline bool av_has_sync(const uint8_t *s)
{
	return s[0] == AV_SYNC0 && s[1] == AV_SYNC1;
}

static inline bool av_all_ff(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (p[i] != 0xFF) {
			return false;
		}
	}
	return true;
}

/* Classify one 512-byte sector; fills *h when the result is AV_VALID. */
static inline enum av_kind av_parse(const uint8_t *s, struct av_hdr *h, av_crc32_fn crc)
{
	if (!av_has_sync(s)) {
		return av_all_ff(s, AV_SECTOR) ? AV_ERASED : AV_OTHER;
	}
	if (crc(s, AV_CRC_OFF) != av_le32(&s[AV_CRC_OFF])) {
		return AV_BAD_CRC;
	}
	if (h) {
		uint64_t lo = av_le32(&s[6]), hi = av_le32(&s[10]);

		h->seq = av_le32(&s[2]);
		h->base_us = (int64_t)(lo | (hi << 32));
		h->first = av_le16(&s[14]);
	}
	return AV_VALID;
}

enum av_block_kind { AV_BLK_ERASED, AV_BLK_V2, AV_BLK_OTHER };

/* vault2_service.survey(): what a block holds, judged from its first page. */
static inline enum av_block_kind av_survey_page(const uint8_t *page)
{
	if (av_all_ff(page, AV_PAGE)) {
		return AV_BLK_ERASED;
	}
	for (int i = 0; i < AV_SECTORS_PER_PAGE; i++) {
		if (av_has_sync(&page[i * AV_SECTOR])) {
			return AV_BLK_V2;
		}
	}
	return AV_BLK_OTHER;
}

#endif /* AEROVAULT_FMT_H_ */
