/*
 * cs_store.c — see cs_store.h. Each block is the Python block it follows, quoted.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "cs_store.h"

#include <stdio.h>
#include <string.h>

/* _DEDUP_IGNORE: the counter and clocks a MAVLink row carries, left out of the duplicate check */
static const char *const dedup_ignore[] = {"mav_seq", "fc_boot_ms", "fc_usec", "time_boot_ms", "time_usec", NULL};

static uint64_t fnv1a(uint64_t h, const char *s)
{
	for (; *s; s++) {
		h = (h ^ (unsigned char)*s) * 1099511628211ULL;
	}
	return h;
}

static bool in_list(const char *const *l, const char *s)
{
	for (; l && *l; l++) {
		if (strcmp(*l, s) == 0) {
			return true;
		}
	}
	return false;
}

/* `_content(prev) == _content(data)`: same keys (outside the ignore set) and Python-equal values */
static bool content_eq(const struct cs_rec *a, const struct cs_rec *b)
{
	unsigned na = 0, nb = 0;

	for (unsigned i = 0; i < a->n; i++) {
		if (in_list(dedup_ignore, a->f[i].key)) {
			continue;
		}
		na++;
		const struct cs_val *w = cs_get(b, a->f[i].key);

		if (w == NULL || !cs_val_eq(&a->f[i].v, w)) {
			return false;
		}
	}
	for (unsigned i = 0; i < b->n; i++) {
		nb += !in_list(dedup_ignore, b->f[i].key);
	}
	return na == nb;
}

void cs_store_init(struct cs_store *st, const struct cs_store_cfg *cfg)
{
	memset(st, 0, sizeof(*st));
	st->cfg = cfg;
}

void cs_store_new_session(struct cs_store *st)
{
	for (unsigned i = 0; i < st->n_streams; i++) {
		st->s[i].have_last = false;
	}
}

static struct cs_store_stream *stream_of(struct cs_store *st, const char *name)
{
	for (unsigned i = 0; i < st->n_streams; i++) {
		if (strcmp(st->s[i].name, name) == 0) {
			return &st->s[i];
		}
	}
	if (st->n_streams >= CS_STORE_MAX_STREAMS) {
		return NULL;
	}
	struct cs_store_stream *s = &st->s[st->n_streams++];

	snprintf(s->name, sizeof(s->name), "%s", name);
	s->have_last = false;
	return s;
}

static double rate_of(const struct cs_store_cfg *cfg, const char *stream)
{
	for (const struct cs_rate *r = cfg->rates; r && r->stream; r++) {
		if (strcmp(r->stream, stream) == 0) {
			return r->hz;
		}
	}
	return 0.0;
}

/* `int(data.get("severity", 7) or 7)`: a missing, None, 0, 0.0 or False severity is 7 */
static int severity_of(const struct cs_rec *data)
{
	const struct cs_val *v = cs_get(data, "severity");

	if (v == NULL || v->t == CS_NULL) {
		return 7;
	}
	switch (v->t) {
	case CS_BOOL: return v->b ? 1 : 7;
	case CS_INT: return v->i ? (int)v->i : 7;
	case CS_FLOAT: return v->f != 0.0 ? (int)v->f : 7;   /* int() truncates toward zero, as (int) does */
	default: return 7;                                    /* a str would raise in the Python: not produced here */
	}
}

enum cs_outcome cs_store_on(struct cs_store *st, const char *stream, const struct cs_rec *data, double now)
{
	const struct cs_store_cfg *cfg = st->cfg;

	/* if base in self._drop_streams: return False */
	if (in_list(cfg->drop, stream)) {
		return CS_DROPPED_LIST;
	}

	/* statustext: keep every error/warning; dedupe identical low-severity text by time window */
	if (strcmp(stream, "statustext") == 0 && data != NULL && cfg->st_dedupe_s > 0) {
		if (severity_of(data) <= cfg->st_keep_sev) {
			return CS_STORED;
		}
		const struct cs_val *tv = cs_get(data, "text");
		const char *text = tv && tv->t == CS_STR ? tv->s : "";   /* data.get("text", "") */
		uint64_t key = fnv1a(fnv1a(fnv1a(14695981039346656037ULL, stream), "\x1f"), text);
		struct cs_store_text *hit = NULL;

		for (unsigned i = 0; i < st->n_texts; i++) {
			if (st->txt[i].key == key) {
				hit = &st->txt[i];
				break;
			}
		}
		/* if last is not None and now - last < self._st_dedupe_s: return False */
		if (hit != NULL && now - hit->t < cfg->st_dedupe_s) {
			return CS_DROPPED_DUP;
		}
		/* if len(self._statustext_last) > 512: self._statustext_last.clear() */
		if (st->n_texts > CS_STORE_MAX_TEXTS - 1) {
			st->n_texts = 0;
			hit = NULL;
		}
		/* self._statustext_last[key] = now */
		if (hit == NULL) {
			hit = &st->txt[st->n_texts++];
			hit->key = key;
		}
		hit->t = now;
		return CS_STORED;
	}

	struct cs_store_stream *s = stream_of(st, stream);

	if (s == NULL) {
		return CS_STORED;       /* more streams than the table holds: store, never lose a row silently */
	}
	bool exempt = in_list(cfg->exempt, stream);

	/* (3) rate cap: if rate and rate > 0 and last_t is not None and now - last_t < 0.95 / rate */
	if (!exempt) {
		double rate = rate_of(cfg, stream);

		if (rate > 0 && s->have_last && now - s->last_t < 0.95 / rate) {
			return CS_DROPPED_CAP;
		}
	}
	/* (4) on-change: an exact duplicate of the last stored values, inside the heartbeat */
	if (cfg->heartbeat_s > 0 && data != NULL && s->have_last && now - s->last_t < cfg->heartbeat_s) {
		if (!s->last_none && content_eq(&s->last, data)) {   /* prev is not None and _content(prev) == ... */
			return CS_DROPPED_DUP;
		}
	}
	s->last_t = now;
	s->have_last = true;
	s->last_none = data == NULL;
	if (data != NULL) {
		s->last = *data;
	}
	return CS_STORED;
}
