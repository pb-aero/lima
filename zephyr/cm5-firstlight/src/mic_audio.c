/*
 * mic_audio.c — see mic_audio.h. Plain C (no Zephyr).
 * FLAC: the format of RFC 9639 (fLaC, STREAMINFO, one frame; CONSTANT / FIXED order 0-4 with partitioned Rice /
 * VERBATIM subframes, whichever is smallest). STREAMINFO's MD5 is left all zero ("not computed", which the RFC allows).
 */
#include "mic_audio.h"

#include <math.h>
#include <string.h>

#include "mic_fir.h"

/* ── the decimator ────────────────────────────────────────────────────────────────────────────────────────────── */
void mic_decim_init(struct mic_decim *d)
{
	memset(d, 0, sizeof(*d));
}

bool mic_decim_push(struct mic_decim *d, int32_t s32, int16_t *y, double *y_raw)
{
	d->hist[d->pos & 127u] = (double)(s32 >> 16); /* x[:, c] >> 16, as float64 */
	bool out = d->n % 3u == 0;

	if (out) {
		double acc = 0.0; /* y[n] = sum b[k] x[n-k]: lfilter with zi = 0 at the start, state carried */

		for (unsigned k = 0; k < MIC_TAPS; k++) {
			acc += mic_fir[k] * d->hist[(d->pos - k) & 127u];
		}
		double r = rint(acc); /* np.round: half to even (the default rounding mode) */

		r = r < -32768.0 ? -32768.0 : r > 32767.0 ? 32767.0 : r;
		*y = (int16_t)r;
		if (y_raw) {
			*y_raw = acc;
		}
	}
	d->pos++;
	d->n++;
	return out;
}

/* ── bits ─────────────────────────────────────────────────────────────────────────────────────────────────────── */
struct bw {
	uint8_t *p;
	size_t cap, byte;
	unsigned bit; /* bits used in p[byte] */
	bool over;
};

static void put(struct bw *w, uint32_t v, unsigned nbits)
{
	while (nbits) {
		if (w->byte >= w->cap) {
			w->over = true;
			return;
		}
		if (w->bit == 0) {
			w->p[w->byte] = 0;
		}
		unsigned room = 8 - w->bit;
		unsigned take = nbits < room ? nbits : room;
		uint32_t chunk = (v >> (nbits - take)) & ((1u << take) - 1u);

		w->p[w->byte] |= (uint8_t)(chunk << (room - take));
		w->bit += take;
		nbits -= take;
		if (w->bit == 8) {
			w->bit = 0;
			w->byte++;
		}
	}
}

static void put_zeros(struct bw *w, uint32_t n)
{
	while (n >= 24) {
		put(w, 0, 24);
		n -= 24;
	}
	put(w, 0, n);
}

static void align(struct bw *w)
{
	if (w->bit) {
		put(w, 0, 8 - w->bit);
	}
}

static uint8_t crc8(const uint8_t *p, size_t n)
{
	uint8_t c = 0;

	while (n--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++) {
			c = (uint8_t)((c & 0x80) ? (c << 1) ^ 0x07 : c << 1);
		}
	}
	return c;
}

static uint16_t crc16(const uint8_t *p, size_t n)
{
	uint16_t c = 0;

	while (n--) {
		c ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++) {
			c = (uint16_t)((c & 0x8000) ? (c << 1) ^ 0x8005 : c << 1);
		}
	}
	return c;
}

/* ── Rice ─────────────────────────────────────────────────────────────────────────────────────────────────────── */
#define MAX_PORDER 6
#define MAX_K      30 /* RICE2: 5-bit parameters; 31 is the escape */

static inline uint32_t zz(int32_t e)
{
	return ((uint32_t)e << 1) ^ (uint32_t)(e >> 31);
}

/* the cheapest k for a partition (bits, and k), u = zigzagged residuals */
static uint64_t part_cost(const uint32_t *u, unsigned n, unsigned *k_out)
{
	uint64_t sum = 0;

	for (unsigned i = 0; i < n; i++) {
		sum += u[i];
	}
	unsigned k0 = 0;

	while (k0 < MAX_K && ((uint64_t)n << (k0 + 1)) < sum) {
		k0++;
	}
	uint64_t best = UINT64_MAX;
	unsigned bk = 0;

	for (unsigned k = k0 > 0 ? k0 - 1 : 0; k <= k0 + 1 && k <= MAX_K; k++) {
		uint64_t bits = (uint64_t)n * (k + 1);

		for (unsigned i = 0; i < n; i++) {
			bits += u[i] >> k;
		}
		if (bits < best) {
			best = bits;
			bk = k;
		}
	}
	*k_out = bk;
	return best;
}

/* the residual's best partition order; *bits: the residual section's size, including its 2 + 4 bit header */
static unsigned best_porder(const uint32_t *u, unsigned n, unsigned order, unsigned *ks, uint64_t *bits, bool *rice2)
{
	uint64_t best = UINT64_MAX;
	unsigned bp = 0, kt[1 << MAX_PORDER];

	for (unsigned p = 0; p <= MAX_PORDER; p++) {
		unsigned parts = 1u << p;

		if (n % parts || (n >> p) <= order) {
			break;
		}
		uint64_t tot = 2 + 4;
		unsigned kmax = 0;

		for (unsigned i = 0; i < parts; i++) {
			unsigned lo = i == 0 ? order : i * (n >> p), hi = (i + 1) * (n >> p);

			tot += part_cost(u + lo - order, hi - lo, &kt[i]);
			kmax = kt[i] > kmax ? kt[i] : kmax;
		}
		tot += (uint64_t)parts * (kmax > 14 ? 5 : 4);
		if (tot < best) {
			best = tot;
			bp = p;
			memcpy(ks, kt, parts * sizeof(kt[0]));
			*rice2 = kmax > 14;
		}
	}
	*bits = best;
	return bp;
}

static void residual(int32_t *e, const int16_t *x, unsigned n, unsigned order)
{
	for (unsigned i = order; i < n; i++) {
		int32_t v;

		switch (order) {
		case 0: v = x[i]; break;
		case 1: v = x[i] - x[i - 1]; break;
		case 2: v = x[i] - 2 * x[i - 1] + x[i - 2]; break;
		case 3: v = x[i] - 3 * x[i - 1] + 3 * x[i - 2] - x[i - 3]; break;
		default: v = x[i] - 4 * x[i - 1] + 6 * x[i - 2] - 4 * x[i - 3] + x[i - 4]; break;
		}
		e[i - order] = v;
	}
}

/* ── one block ────────────────────────────────────────────────────────────────────────────────────────────────── */
static unsigned sr_code(uint32_t fs)
{
	switch (fs) {
	case 8000: return 4;
	case 16000: return 5;
	case 22050: return 6;
	case 24000: return 7;
	case 32000: return 8;
	case 44100: return 9;
	case 48000: return 10;
	case 96000: return 11;
	default: return 0; /* from STREAMINFO */
	}
}

size_t mic_flac_block(const int16_t *x, unsigned n, uint32_t fs, uint8_t *out, size_t cap)
{
	static int32_t e[MIC_BLOCK > 4096 ? MIC_BLOCK : 4096];
	static uint32_t u[sizeof(e) / sizeof(e[0])];
	unsigned ks[1 << MAX_PORDER];

	if (n == 0 || n > sizeof(e) / sizeof(e[0]) || cap < MIC_FLAC_MAX(n)) {
		return 0;
	}
	struct bw w = {.p = out, .cap = cap};

	/* "fLaC", STREAMINFO (last metadata block) */
	put(&w, 0x664C6143u, 32);
	put(&w, 0x80, 8); /* last, type 0 */
	put(&w, 34, 24);
	put(&w, n < 16 ? 16 : n, 16); /* min block size (under 16 is invalid; the last block may be shorter) */
	put(&w, n < 16 ? 16 : n, 16); /* max block size */
	put(&w, 0, 24);   /* min frame size: unknown */
	put(&w, 0, 24);   /* max frame size: unknown */
	put(&w, fs, 20);
	put(&w, 0, 3);    /* channels - 1 */
	put(&w, 15, 5);   /* bits per sample - 1 */
	put(&w, 0, 4);    /* total samples, 36 bits */
	put(&w, n, 32);
	for (int i = 0; i < 4; i++) {
		put(&w, 0, 32); /* MD5: not computed */
	}
	/* the frame header */
	size_t f0 = w.byte;
	unsigned bs_code = n == 1024 ? 10 : n == 4096 ? 12 : n <= 256 ? 6 : 7;

	put(&w, 0x3FFE, 14); /* sync */
	put(&w, 0, 1);       /* reserved */
	put(&w, 0, 1);       /* fixed block size */
	put(&w, bs_code, 4);
	put(&w, sr_code(fs), 4);
	put(&w, 0, 4); /* mono */
	put(&w, 4, 3); /* 16 bits per sample */
	put(&w, 0, 1);
	put(&w, 0, 8); /* frame number 0, UTF-8 coded */
	if (bs_code == 6) {
		put(&w, n - 1, 8);
	} else if (bs_code == 7) {
		put(&w, n - 1, 16);
	}
	put(&w, crc8(out + f0, w.byte - f0), 8);

	/* the subframe: the smallest of CONSTANT, FIXED 0..4, VERBATIM */
	bool constant = true;

	for (unsigned i = 1; i < n && constant; i++) {
		constant = x[i] == x[0];
	}
	if (constant) {
		put(&w, 0x00, 8); /* 0 000000 0 */
		put(&w, (uint16_t)x[0], 16);
	} else {
		uint64_t best = (uint64_t)n * 16; /* VERBATIM */
		int b_order = -1;
		unsigned b_p = 0;
		bool b_r2 = false;
		unsigned b_ks[1 << MAX_PORDER];

		for (unsigned order = 0; order <= 4 && order < n; order++) {
			residual(e, x, n, order);
			for (unsigned i = 0; i < n - order; i++) {
				u[i] = zz(e[i]);
			}
			uint64_t bits;
			bool r2 = false;
			unsigned p = best_porder(u, n, order, ks, &bits, &r2);

			bits += 16u * order;
			if (bits < best) {
				best = bits;
				b_order = (int)order;
				b_p = p;
				b_r2 = r2;
				memcpy(b_ks, ks, (1u << p) * sizeof(ks[0]));
			}
		}
		if (b_order < 0) {
			put(&w, 0x02, 8); /* 0 000001 0: VERBATIM */
			for (unsigned i = 0; i < n; i++) {
				put(&w, (uint16_t)x[i], 16);
			}
		} else {
			unsigned order = (unsigned)b_order;

			put(&w, 0x10 | (order << 1), 8); /* 0 001xxx 0: FIXED */
			for (unsigned i = 0; i < order; i++) {
				put(&w, (uint16_t)x[i], 16);
			}
			residual(e, x, n, order);
			put(&w, b_r2 ? 1 : 0, 2);
			put(&w, b_p, 4);
			unsigned pk = b_r2 ? 5 : 4;

			for (unsigned i = 0, at = 0; i < (1u << b_p); i++) {
				unsigned cnt = (n >> b_p) - (i == 0 ? order : 0), k = b_ks[i];

				put(&w, k, pk);
				for (unsigned j = 0; j < cnt; j++, at++) {
					uint32_t v = zz(e[at]);

					put_zeros(&w, v >> k);
					put(&w, 1, 1);
					if (k) {
						put(&w, v & ((1u << k) - 1u), k);
					}
				}
			}
		}
	}
	align(&w);
	uint16_t c = crc16(out + f0, w.byte - f0);

	put(&w, c, 16);
	return w.over ? 0 : w.byte;
}

/* ── blocks ───────────────────────────────────────────────────────────────────────────────────────────────────── */
void mic_chan_init(struct mic_chan *c, uint8_t ch)
{
	mic_decim_init(&c->d);
	c->have = 0;
	c->first = 0;
	c->ch = ch;
}

static void emit(struct mic_chan *c, mic_block_fn fn, void *ctx)
{
	uint8_t *p = c->pay;
	size_t m = mic_flac_block(c->buf, c->have, MIC_FS, p + MIC_AHDR, sizeof(c->pay) - MIC_AHDR);

	if (m) {
		uint16_t sr = MIC_FS / 10, n = (uint16_t)c->have;

		p[0] = c->ch;
		p[1] = MIC_CODEC_FLAC;
		memcpy(p + 2, &sr, 2); /* little-endian on every target here */
		memcpy(p + 4, &c->first, 4);
		memcpy(p + 8, &n, 2);
		fn(ctx, c->ch, c->first, p, MIC_AHDR + m);
	}
	c->first += c->have;
	c->have = 0;
}

void mic_chan_feed(struct mic_chan *c, const int32_t *s32, size_t n, size_t stride, mic_block_fn fn, void *ctx)
{
	for (size_t i = 0; i < n; i++) {
		int16_t y;

		if (mic_decim_push(&c->d, s32[i * stride], &y, NULL)) {
			c->buf[c->have++] = y;
			if (c->have == MIC_BLOCK) {
				emit(c, fn, ctx);
			}
		}
	}
}

void mic_chan_flush(struct mic_chan *c, mic_block_fn fn, void *ctx)
{
	if (c->have) {
		emit(c, fn, ctx);
	}
}
