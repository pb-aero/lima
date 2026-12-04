/*
 * AeroVault v2 ring — see aerovault_ring.h. Line-for-line port of vault2.py's
 * page_mode writer; comments name the Python each piece mirrors.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <math.h>
#include <string.h>

#include "aerovault_ring.h"

static void put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
	put_le16(p, (uint16_t)v);
	put_le16(p + 2, (uint16_t)(v >> 16));
}

static void put_le64(uint8_t *p, uint64_t v)
{
	put_le32(p, (uint32_t)v);
	put_le32(p + 4, (uint32_t)(v >> 32));
}

static bool bit_get(const uint32_t *bm, uint32_t i)
{
	return (bm[i / 32] >> (i % 32)) & 1u;
}

static void bit_set(uint32_t *bm, uint32_t i)
{
	bm[i / 32] |= 1u << (i % 32);
}

static void bit_clr(uint32_t *bm, uint32_t i)
{
	bm[i / 32] &= ~(1u << (i % 32));
}

/*
 * vault2.py keeps time as float seconds and rounds with round() (ties to even).
 * On an exact 50 us half tick the float quotient lands either side of .5 at
 * random (measured: half of all half ticks), so an integer rule would write a
 * different dt byte from the boxes. These copy the Python arithmetic exactly:
 * same IEEE doubles, same operation order, rint() = round-half-even.
 */
#define PY_S(us) ((double)(us) / 1e6) /* the seconds float vault2.py would hold */

/* int(round((t_capture - open_base) / DT_UNIT)); |dt| > 2^31 is "out of range" anyway */
static int64_t py_dt(int64_t t, int64_t base)
{
	double d = (PY_S(t) - PY_S(base)) / 100e-6;

	return (d > 2147483647.0 || d < -2147483648.0) ? INT32_MAX : (int64_t)rint(d);
}

/* int(round(open_base * 1e6)) */
static int64_t py_base(int64_t base)
{
	return (int64_t)rint(PY_S(base) * 1e6);
}

/* ---- guard (vault2_nand.MtdNand's refusals) ---- */

void av_guard_reset(struct av_guard *g)
{
	memset(g, 0, sizeof(*g));
}

void av_guard_erased(struct av_guard *g, uint32_t block)
{
	if (block < AV_MAX_BLOCKS) {
		bit_set(g->erased, block);
		g->written[block] = 0;
	}
}

int av_guard_check_program(struct av_guard *g, uint32_t page)
{
	uint32_t block = page / AV_PAGES_PER_BLOCK, p = page % AV_PAGES_PER_BLOCK;

	if (block >= AV_MAX_BLOCKS || !bit_get(g->erased, block)) {
		return -EPERM; /* "was not erased by this process (refusing a blind program)" */
	}
	if (g->written[block] & (1ull << p)) {
		return -EEXIST; /* "programmed twice without an erase" */
	}
	g->written[block] |= 1ull << p;
	return 0;
}

/* ---- writer ---- */

int av_writer_init(struct av_writer *w, const struct av_nand *n, const uint16_t *good,
		   uint32_t n_good, uint64_t start_k, uint32_t start_seq)
{
	if (n_good < 2 || n_good > AV_MAX_BLOCKS || start_k % AV_SECTORS_PER_PAGE) {
		return -EINVAL;
	}
	memset(w, 0, sizeof(*w));
	w->n = n;
	w->good = good;
	w->n_good = n_good;
	w->seq = start_seq;
	w->head = start_k;
	w->open_first = AV_NO_FIRST;
	memset(w->page, 0xFF, sizeof(w->page));
	return 0;
}

/* Writer._erase */
static int erase_g(struct av_writer *w, uint32_t g)
{
	int err;

	g %= w->n_good;
	if (bit_get(w->erased, g)) {
		return 0;
	}
	err = w->n->erase(w->n->ctx, w->good[g]);
	if (err) {
		return err;
	}
	w->st.erases++;
	bit_set(w->erased, g);
	return 0;
}

/* Writer._program_held: the held sectors of one page, one page program. */
static int program_held(struct av_writer *w)
{
	int err;

	if (!w->held) {
		return 0;
	}
	err = w->n->program_page(w->n->ctx, w->held_page, w->page);
	if (err) {
		return err;
	}
	w->st.pages++;
	memset(w->page, 0xFF, sizeof(w->page));
	w->held = 0;
	return 0;
}

/* Writer._program (page_mode branch) */
static int program_open(struct av_writer *w, int64_t t)
{
	uint8_t *s = w->sec;
	uint64_t k = w->head;
	uint32_t g = (uint32_t)((k / AV_SECTORS_PER_BLOCK) % w->n_good);
	/* vault2.py: (self.open_base or t), so a base of exactly 0.0 also falls back to t */
	int64_t base = (w->has_base && w->open_base != 0) ? w->open_base : t;
	int err;

	s[0] = AV_SYNC0;
	s[1] = AV_SYNC1;
	put_le32(&s[2], w->seq);
	put_le64(&s[6], (uint64_t)py_base(base));
	put_le16(&s[14], w->open_first);
	memcpy(&s[AV_HDR], w->open, w->open_len);
	memset(&s[AV_HDR + w->open_len], 0xFF, AV_BODY - w->open_len);
	put_le32(&s[AV_CRC_OFF], w->n->crc(s, AV_CRC_OFF));

	if (k % AV_SECTORS_PER_BLOCK == 0) {
		/* entering a block: it must be erased, and the one after it too
		 * (after a wrap the block ahead holds the oldest data) */
		if (k && g == 0) {
			w->st.wraps++;
		}
		err = erase_g(w, g);
		err = err ? err : erase_g(w, g + 1);
		if (err) {
			return err;
		}
	}
	bit_clr(w->erased, g);

	uint32_t kk = (uint32_t)(k % ((uint64_t)w->n_good * AV_SECTORS_PER_BLOCK));
	uint32_t within = kk % AV_SECTORS_PER_BLOCK;
	uint32_t page = (uint32_t)w->good[kk / AV_SECTORS_PER_BLOCK] * AV_PAGES_PER_BLOCK +
			within / AV_SECTORS_PER_PAGE;

	if (!w->held) {
		w->held_base = w->has_base ? w->open_base : t;
		w->held_page = page;
	} else if (page != w->held_page) {
		return -EFAULT; /* held sectors always share a page; anything else is a writer bug */
	}
	memcpy(&w->page[(within % AV_SECTORS_PER_PAGE) * AV_SECTOR], s, AV_SECTOR);
	w->held++;
	w->st.sectors++;
	if ((k + 1) % AV_SECTORS_PER_PAGE == 0) {
		err = program_held(w);
		if (err) {
			return err;
		}
	}
	w->seq++;
	w->head++;
	w->open_len = 0;
	w->has_base = false;
	w->open_first = AV_NO_FIRST;
	return 0;
}

static int sticky(struct av_writer *w, int err)
{
	if (err && !w->err) {
		w->err = err;
	}
	return err;
}

static int flush_inner(struct av_writer *w, int64_t t)
{
	int err;

	if (w->open_len) {
		w->st.pad_bytes += AV_BODY - w->open_len;
		err = program_open(w, t);
		if (err) {
			return err;
		}
	}
	if (w->held) {
		/* the part-filled page goes out as it is and the head moves to the next
		 * page: a page is never programmed twice */
		err = program_held(w);
		if (err) {
			return err;
		}
		if (w->head % AV_SECTORS_PER_PAGE) {
			w->head += AV_SECTORS_PER_PAGE - w->head % AV_SECTORS_PER_PAGE;
		}
	}
	w->st.flushes++;
	return 0;
}

int av_writer_flush(struct av_writer *w, int64_t t_us)
{
	if (w->err) {
		return w->err;
	}
	return sticky(w, flush_inner(w, t_us));
}

static int add_inner(struct av_writer *w, uint8_t type, int64_t t, const uint8_t *payload,
		     size_t len, int64_t arrival)
{
	int err;

	w->st.records++;
	if (!w->has_base) {
		w->open_base = t;
		w->has_base = true;
	}
	int64_t dt = py_dt(t, w->open_base);

	if (dt < -32768 || dt > 32767) { /* out of the sector's time range: close it first */
		err = flush_inner(w, arrival);
		if (err) {
			return err;
		}
		w->open_base = t;
		w->has_base = true;
		dt = 0;
	}
	if (w->open_len && AV_BODY - w->open_len < AV_RHDR) {
		/* a record header never straddles two sectors: pad and move on */
		err = program_open(w, arrival);
		if (err) {
			return err;
		}
		w->open_base = t;
		w->has_base = true;
		dt = 0;
	}

	const uint8_t rh[AV_RHDR] = {type, (uint8_t)len, (uint8_t)(len >> 8), (uint8_t)dt,
				     (uint8_t)((uint16_t)dt >> 8)};
	size_t total = AV_RHDR + len, pos = 0;

	w->st.bytes_in += total;
	if (w->open_first == AV_NO_FIRST) {
		w->open_first = w->open_len;
	}
	while (pos < total) {
		size_t take = AV_BODY - w->open_len;

		if (take > total - pos) {
			take = total - pos;
		}
		for (size_t i = 0; i < take; i++) {
			size_t j = pos + i;

			w->open[w->open_len + i] = j < AV_RHDR ? rh[j] : payload[j - AV_RHDR];
		}
		w->open_len += (uint16_t)take;
		pos += take;
		if (w->open_len == AV_BODY) {
			err = program_open(w, arrival);
			if (err) {
				return err;
			}
			if (pos < total) { /* continues: the next sector starts with this record's tail */
				w->open_base = t;
				w->has_base = true;
			}
		}
	}
	return 0;
}

int av_writer_add(struct av_writer *w, uint8_t type, int64_t t_us, const void *payload,
		  size_t len, int64_t arrival_us)
{
	if (w->err) {
		return w->err;
	}
	if (len > 0xFFFF || (len && !payload)) {
		return -EINVAL;
	}
	return sticky(w, add_inner(w, type, t_us, payload, len, arrival_us));
}

static bool oldest_unwritten(const struct av_writer *w, int64_t *oldest)
{
	bool any = false;

	if (w->held) {
		*oldest = w->held_base;
		any = true;
	}
	if (w->open_len && w->has_base && (!any || w->open_base < *oldest)) {
		*oldest = w->open_base;
		any = true;
	}
	return any;
}

int64_t av_writer_open_age(const struct av_writer *w, int64_t now_us)
{
	int64_t oldest;

	return oldest_unwritten(w, &oldest) ? now_us - oldest : 0;
}

bool av_writer_age_reached(const struct av_writer *w, int64_t now_us, int64_t age_us)
{
	int64_t oldest;

	/* vault2_service: w.open_age(now) >= flush_age, in float seconds; 0.0 when nothing waits */
	double age = oldest_unwritten(w, &oldest) ? PY_S(now_us) - PY_S(oldest) : 0.0;

	return age >= PY_S(age_us);
}

/* ---- survey + find_head ---- */

int av_survey_head(const struct av_nand *n, const uint16_t *good, uint32_t n_good,
		   uint8_t *page, struct av_survey *s)
{
	memset(s, 0, sizeof(*s));
	s->first_other = UINT32_MAX;

	/* survey(), and find_head() stage 1 on the same first pages (the 28 Nov change) */
	for (uint32_t gi = 0; gi < n_good; gi++) {
		uint32_t b = good[gi];

		if (n->read_page(n->ctx, b * AV_PAGES_PER_BLOCK, page) != 0) {
			s->read_errors++;
			continue;
		}
		enum av_block_kind kind = av_survey_page(page);

		s->blocks[kind]++;
		if (kind == AV_BLK_OTHER && s->first_other == UINT32_MAX) {
			s->first_other = b;
		}
		for (int i = 0; i < AV_SECTORS_PER_PAGE; i++) {
			struct av_hdr h;
			enum av_kind k = av_parse(&page[i * AV_SECTOR], &h, n->crc);

			if (k == AV_BAD_CRC) {
				s->bad_crc++;
			} else if (k == AV_VALID) {
				s->valid++;
				if (!s->found || h.seq > s->best_seq) {
					s->found = true;
					s->best_seq = h.seq;
					s->best_gi = gi;
					s->best_block = b;
					s->best_base = h.base_us;
				}
			}
		}
	}
	if (!s->found) {
		return s->read_errors ? -EIO : 0;
	}
	/* stage 2: every page of the newest block, until the first erased page */
	s->top_seq = s->best_seq;
	for (uint32_t p = 1; p < AV_PAGES_PER_BLOCK; p++) {
		if (n->read_page(n->ctx, s->best_block * AV_PAGES_PER_BLOCK + p, page) != 0) {
			s->read_errors++;
			continue;
		}
		if (av_all_ff(page, AV_PAGE)) {
			break;
		}
		for (int i = 0; i < AV_SECTORS_PER_PAGE; i++) {
			struct av_hdr h;

			if (av_parse(&page[i * AV_SECTOR], &h, n->crc) == AV_VALID &&
			    h.seq > s->top_seq) {
				s->top_seq = h.seq;
			}
		}
	}
	s->resume_k = (uint64_t)(s->best_gi + 1) * AV_SECTORS_PER_BLOCK;
	s->resume_seq = s->top_seq + 2; /* skip one: the reader sees a hole at the restart */
	return s->read_errors ? -EIO : 0;
}

/* ---- reader (vault2.read_ring, per sector) ---- */

void av_reader_init(struct av_reader *r, uint8_t *cbuf, size_t cbuf_size, av_record_fn fn,
		    void *ctx)
{
	memset(r, 0, sizeof(*r));
	r->cbuf = cbuf;
	r->cbuf_size = cbuf_size;
	r->on_record = fn;
	r->ctx = ctx;
}

static void emit(struct av_reader *r, uint8_t type, int64_t t, const uint8_t *p, uint16_t len)
{
	r->records++;
	if (r->on_record) {
		r->on_record(r->ctx, type, t, p, len);
	}
}

static void carry_take(struct av_reader *r, const uint8_t *src, size_t n)
{
	for (size_t i = 0; i < n; i++, r->chave++) {
		if (r->chave < r->cbuf_size) {
			r->cbuf[r->chave] = src[i];
		}
	}
}

static void carry_done(struct av_reader *r)
{
	bool fits = r->clen <= r->cbuf_size;

	if (!fits) {
		r->too_big++;
	}
	emit(r, r->ctype, r->ct, fits ? r->cbuf : NULL, r->clen);
	r->carrying = false;
}

void av_reader_sector(struct av_reader *r, const struct av_hdr *h, const uint8_t *body)
{
	size_t pos = 0;

	r->sectors++;
	if (!r->have_prev || h->seq != r->prev + 1) {
		if (r->have_prev) {
			r->holes++;
			if (h->seq <= r->prev) {
				r->backwards++;
			}
		}
		if (r->carrying) {
			r->dropped_partial++; /* the record spanning the gap is lost */
		}
		r->carrying = false;
		r->have_prev = true;
		r->prev = h->seq;
		if (h->first == AV_NO_FIRST) {
			return;
		}
		pos = h->first;
	} else if (r->carrying) {
		size_t need = r->clen - r->chave;
		size_t take = need < AV_BODY ? need : AV_BODY;

		carry_take(r, body, take);
		pos = take;
		if (r->chave == r->clen) {
			carry_done(r);
		} else {
			r->prev = h->seq;
			return;
		}
	}
	r->prev = h->seq;
	while (pos + AV_RHDR <= AV_BODY) {
		uint8_t type = body[pos];

		if (type == AV_T_PAD) { /* padding: the rest of this sector is empty */
			break;
		}
		uint16_t len = av_le16(&body[pos + 1]);
		int16_t dt = (int16_t)av_le16(&body[pos + 3]);
		int64_t t = h->base_us + (int64_t)dt * AV_DT_UNIT_US;
		size_t start = pos + AV_RHDR;

		if (start + len <= AV_BODY) {
			emit(r, type, t, &body[start], len);
			pos = start + len;
		} else {
			r->carrying = true;
			r->ctype = type;
			r->ct = t;
			r->clen = len;
			r->chave = 0;
			carry_take(r, &body[start], AV_BODY - start);
			break;
		}
	}
}

/* ---- the whole ring, in order ---- */

int av_ring_walk(const struct av_nand *n, const uint16_t *good, uint32_t n_good,
		 const struct av_survey *s, uint8_t *page, struct av_reader *r,
		 struct av_walk_stats *ws)
{
	memset(ws, 0, sizeof(*ws));
	if (!s->found) {
		return 0;
	}
	for (uint32_t i = 1; i <= n_good; i++) {
		uint32_t b = good[(s->best_gi + i) % n_good];

		for (uint32_t p = 0; p < AV_PAGES_PER_BLOCK; p++) {
			if (n->read_page(n->ctx, b * AV_PAGES_PER_BLOCK + p, page) != 0) {
				ws->read_errors++;
				continue;
			}
			ws->pages++;
			if (av_all_ff(page, AV_PAGE)) {
				break;
			}
			for (int j = 0; j < AV_SECTORS_PER_PAGE; j++) {
				struct av_hdr h;
				const uint8_t *sec = &page[j * AV_SECTOR];
				enum av_kind k = av_parse(sec, &h, n->crc);

				if (k == AV_VALID) {
					ws->valid++;
					av_reader_sector(r, &h, sec + AV_HDR);
				} else if (k == AV_BAD_CRC) {
					ws->bad_crc++;
				}
			}
		}
	}
	return ws->read_errors ? -EIO : 0;
}
