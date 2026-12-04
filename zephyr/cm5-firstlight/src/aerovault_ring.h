/*
 * AeroVault v2 ring: writer, start-up survey + find_head, and record reader.
 * Pure C (no Zephyr headers), so the firmware and the Mac host test
 * (tests/aerovault_ring/) build the same code.
 *
 * A port of ChrisAerosense/aeronode scripts/vault2/vault2.py at 450cc88
 * (unchanged since 614d0a7, 28 Nov 2026: what F06 flew), page_mode only:
 *   Writer.add / _program / _program_held / flush / open_age  -> av_writer_*
 *   vault2_service.survey + vault2.find_head                  -> av_survey_head
 *   vault2.read_ring's per-sector record walk                 -> av_reader_*
 * page_mode is the only mode the boxes run (Linux's SPI-NAND driver programs
 * whole pages) and the only one Zephyr's jedec,spi-nand driver can do.
 *
 * Time is int64 microseconds on the box's monotonic clock. Where vault2.py
 * does arithmetic on float seconds (dt, the sector base, the age rule) this
 * code does the same double arithmetic, so it writes the same bytes: an
 * integer half-to-even dt disagrees with vault2.py on half of all exact
 * 50 us half ticks [measured, tests/aerovault_ring ref.py dt]. Needs an FPU
 * (CONFIG_FPU=y; already on for rpi_5).
 *
 * Distilled format: docs/aerovault-v2-format.md.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef AEROVAULT_RING_H_
#define AEROVAULT_RING_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aerovault_fmt.h"

#define AV_SECTORS_PER_BLOCK (AV_SECTORS_PER_PAGE * AV_PAGES_PER_BLOCK) /* 256 */
#define AV_MAX_BLOCKS        2048 /* W25N02KV; the W25N01GV has 1024 */
#define AV_RHDR              5    /* record header: type u8, length u16, dt i16 */
#define AV_DT_UNIT_US        100

/* The chip, as the ring sees it. Every call returns 0 or a negative errno. */
struct av_nand {
	void *ctx;
	int (*erase)(void *ctx, uint32_t block);
	int (*program_page)(void *ctx, uint32_t page, const uint8_t *data); /* AV_PAGE bytes */
	int (*read_page)(void *ctx, uint32_t page, uint8_t *data);          /* AV_PAGE bytes */
	av_crc32_fn crc;
};

/*
 * vault2_nand.MtdNand's two refusals, for any back-end: no program into a
 * block this process did not erase, and no page programmed twice per erase.
 */
struct av_guard {
	uint32_t erased[AV_MAX_BLOCKS / 32];
	uint64_t written[AV_MAX_BLOCKS]; /* one bit per page */
};

void av_guard_reset(struct av_guard *g);
void av_guard_erased(struct av_guard *g, uint32_t block);
int av_guard_check_program(struct av_guard *g, uint32_t page); /* -EPERM / -EEXIST */

struct av_writer_stats {
	uint32_t records, sectors, pages, erases, flushes, wraps;
	uint64_t bytes_in, pad_bytes;
};

struct av_writer {
	const struct av_nand *n;
	const uint16_t *good; /* the region's good blocks, ascending */
	uint32_t n_good;
	uint32_t seq;
	uint64_t head; /* logical sector index into the ring; wraps by modulo */
	/* the open sector */
	uint8_t open[AV_BODY];
	uint16_t open_len;
	bool has_base;
	int64_t open_base;
	uint16_t open_first;
	/* page_mode: closed sectors held until their page is complete or flushed */
	uint8_t page[AV_PAGE];
	uint8_t held;
	uint32_t held_page;
	int64_t held_base;
	uint8_t sec[AV_SECTOR];
	uint32_t erased[AV_MAX_BLOCKS / 32]; /* good indices erased ahead, not yet entered */
	struct av_writer_stats st;
	int err; /* sticky: a failed chip operation ends the writer, as in vault2_service */
};

/* start_k / start_seq: (0, 0) on an empty region, else av_survey_head's resume. */
int av_writer_init(struct av_writer *w, const struct av_nand *n, const uint16_t *good,
		   uint32_t n_good, uint64_t start_k, uint32_t start_seq);
/* Writer.add: a record captured at t_us, handed over at arrival_us. */
int av_writer_add(struct av_writer *w, uint8_t type, int64_t t_us, const void *payload,
		  size_t len, int64_t arrival_us);
/* Writer.flush: pad and program the open sector and the part-built page. */
int av_writer_flush(struct av_writer *w, int64_t t_us);
/* Writer.open_age: how old the oldest record not yet on the chip is (0: none). */
int64_t av_writer_open_age(const struct av_writer *w, int64_t now_us);
/* The service's age rule, compared exactly as vault2_service does (float seconds). */
bool av_writer_age_reached(const struct av_writer *w, int64_t now_us, int64_t age_us);

/* vault2_service.survey + vault2.find_head over the region's good blocks. */
struct av_survey {
	uint32_t blocks[3]; /* indexed by enum av_block_kind */
	uint32_t first_other;    /* block number of the first "other" block, or UINT32_MAX */
	uint32_t valid, bad_crc; /* first-page sectors */
	uint32_t read_errors;
	bool found;
	uint32_t best_gi, best_block, best_seq;
	int64_t best_base;
	uint32_t top_seq;
	uint64_t resume_k; /* where a writer resumes: (0, 0) when nothing was found */
	uint32_t resume_seq;
};

int av_survey_head(const struct av_nand *n, const uint16_t *good, uint32_t n_good,
		   uint8_t *page_buf, struct av_survey *s);

/* vault2.read_ring's record walk, fed one valid sector at a time in seq order. */
typedef void (*av_record_fn)(void *ctx, uint8_t type, int64_t t_us, const uint8_t *payload,
			     uint16_t len);

struct av_reader {
	av_record_fn on_record;
	void *ctx;
	uint8_t *cbuf; /* carry buffer for records spanning sectors */
	size_t cbuf_size;
	bool have_prev;
	uint32_t prev;
	bool carrying;
	uint8_t ctype;
	int64_t ct;
	uint16_t clen, chave;
	uint32_t records, dropped_partial, too_big, sectors, holes, backwards;
};

void av_reader_init(struct av_reader *r, uint8_t *cbuf, size_t cbuf_size, av_record_fn fn,
		    void *ctx);
void av_reader_sector(struct av_reader *r, const struct av_hdr *h, const uint8_t *body);

/*
 * The whole ring in seq order without sorting: from the block after the newest
 * (the erased-ahead block, or after a wrap the oldest data) round to the
 * newest, each block up to its first erased page. Feeds every valid sector to
 * the reader; counts CRC failures.
 */
struct av_walk_stats {
	uint32_t pages, valid, bad_crc, read_errors;
};

int av_ring_walk(const struct av_nand *n, const uint16_t *good, uint32_t n_good,
		 const struct av_survey *s, uint8_t *page_buf, struct av_reader *r,
		 struct av_walk_stats *ws);

#endif /* AEROVAULT_RING_H_ */
