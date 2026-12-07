/*
 * tests/i2s_rp1/test.c — drivers/i2s_rp1_core.c against a register model of the RP1 audio clocks and the DesignWare
 * I2S receiver, built from our reading of Linux rpi-6.12.y (clk-rp1.c, dwc-i2s.c, dwc-pcm.c). Not RP1 silicon.
 *
 *   ./t <seed> <poll_us> <jitter_us> <seconds>
 *
 * Checks: the bit clock and frame rate the registers give (3.072 MHz, 48 kHz, the PLL at its nearest representable
 * 1536 MHz); the order rules (PLL reprogrammed only while powered down, SEC divider only in reset, clk_i2s source
 * and divider only while stopped, I2S configured only while disabled, nothing started before the PLL locks); every
 * frame received in order, L then R, gaps only where the model's FIFO overflowed, and each overflow counted once.
 */
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i2s_rp1_core.h"

static uint64_t rs;
static uint32_t rnd(void)
{
	rs ^= rs << 13;
	rs ^= rs >> 7;
	rs ^= rs << 17;
	return (uint32_t)(rs >> 11);
}

/* ── the model ─────────────────────────────────────────────────────────────────────────────────────────────────── */
static struct {
	uint64_t t;      /* us */
	unsigned errors;
	char first_err[160];
	/* clocks */
	uint32_t cs, pwr, fbi, fbf, prim, sec, ictrl, idiv;
	uint64_t lock_at; /* 0: not locking */
	/* i2s */
	uint32_t ier, irer, cer, ccr, rer, rcr, rfcr, imr, comp1;
	unsigned depth;
	uint64_t t_run;    /* when it last started producing */
	uint64_t made;     /* frames produced since start */
	uint64_t next_idx; /* index of the next frame produced */
	uint64_t fifo[16];
	unsigned head, level;
	bool rxfo, l_read;
	uint64_t dropped, rxfo_events;
	double fs; /* the frame rate the registers give */
} m;

static void err(const char *s)
{
	if (!m.errors++) {
		snprintf(m.first_err, sizeof(m.first_err), "%s (t %llu us)", s, (unsigned long long)m.t);
	}
}

static int32_t sample_l(uint64_t k)
{
	return (int32_t)((uint32_t)(k * 2654435761u) & 0xFFFFFF00u);
}
static int32_t sample_r(uint64_t k)
{
	return (int32_t)(uint32_t)(k ^ 0x5A5A0000u);
}

static bool pll_locked(void)
{
	return m.lock_at && m.t >= m.lock_at;
}

/* the bit clock the clock registers give right now (0: none) */
static double bclk_now(void)
{
	if (!pll_locked() || (m.pwr & 0x3f) != (m.fbf ? 0u : 4u)) {
		return 0;
	}
	double vco = 50e6 * (m.fbi + m.fbf / 16777216.0);
	unsigned code = (m.sec >> 8) & 0x1f, sdiv = code >= 8 && code <= 18 ? code : 19;
	double src;

	if (!(m.ictrl & RP1C_CLK_CTRL_ENABLE) || (m.sec & RP1C_PLL_SEC_RST)) {
		return 0;
	}
	switch ((m.ictrl & RP1C_CLK_CTRL_AUXSRC_MASK) >> 5) {
	case 0: src = 50e6; break;
	case 1: src = vco / (((m.prim >> 16) & 7) * ((m.prim >> 12) & 7) ?: 1); break;
	case 2: src = vco / sdiv; break;
	default: return 0;
	}
	return src / (m.idiv ? m.idiv : 65536);
}

/* the frame rate: the bit clock over the frame CCR sets */
static double rate_now(void)
{
	unsigned per = m.ccr == 0x00 ? 32 : m.ccr == 0x08 ? 48 : m.ccr == 0x10 ? 64 : 0;

	return per ? bclk_now() / per : 0;
}

static bool running(void)
{
	return (m.ier & 1) && (m.irer & 1) && (m.cer & 1) && (m.rer & 1);
}

/* advance the receiver to now */
static void produce(void)
{
	if (!running()) {
		return;
	}
	uint64_t due = (uint64_t)floor((double)(m.t - m.t_run) * m.fs / 1e6);

	while (m.made < due) {
		m.made++;
		uint64_t k = m.next_idx++;

		if (m.level < m.depth) {
			m.fifo[(m.head + m.level) % 16] = k;
			m.level++;
		} else {
			m.dropped++;
			if (!m.rxfo) {
				m.rxfo_events++;
			}
			m.rxfo = true;
		}
	}
}

static void start_if_running(bool was)
{
	if (!was && running()) {
		if (!pll_locked()) {
			err("I2S started before the PLL locked");
		}
		m.fs = rate_now();
		m.t_run = m.t;
		m.made = 0;
	}
}

static uint32_t rd(void *ctx, int blk, uint32_t off)
{
	(void)ctx;
	m.t += 1; /* a PCIe read */
	produce();
	if (blk == RP1AUD_CLK) {
		switch (off) {
		case RP1C_PLL_AUDIO_CS: return m.cs | (pll_locked() ? RP1C_PLL_CS_LOCK : 0);
		case RP1C_PLL_AUDIO_PWR: return m.pwr;
		case RP1C_PLL_AUDIO_FBDIV_INT: return m.fbi;
		case RP1C_PLL_AUDIO_FBDIV_FRAC: return m.fbf;
		case RP1C_PLL_AUDIO_PRIM: return m.prim;
		case RP1C_PLL_AUDIO_SEC: return m.sec;
		case RP1C_CLK_I2S_CTRL: return m.ictrl;
		case RP1C_CLK_I2S_DIV_INT: return m.idiv;
		case RP1C_CLK_I2S_SEL: return 1;
		}
		err("read of an unknown clocks register");
		return 0;
	}
	switch (off) {
	case DWI2S_COMP_PARAM_1: return m.comp1;
	case DWI2S_ISR(0): return (m.level >= m.rfcr + 1 ? DWI2S_ISR_RXDA : 0) | (m.rxfo ? DWI2S_ISR_RXFO : 0);
	case DWI2S_ROR(0): m.rxfo = false; return 0;
	case DWI2S_LRBR(0):
		if (!m.level) {
			err("LRBR read from an empty FIFO");
			return 0;
		}
		if (m.l_read) {
			err("LRBR read twice without RRBR");
		}
		m.l_read = true;
		return (uint32_t)sample_l(m.fifo[m.head]);
	case DWI2S_RRBR(0): {
		if (!m.l_read) {
			err("RRBR read before LRBR");
			return 0;
		}
		m.l_read = false;
		uint64_t k = m.fifo[m.head];

		m.head = (m.head + 1) % 16;
		m.level--;
		return (uint32_t)sample_r(k);
	}
	}
	err("read of an unexpected I2S register");
	return 0;
}

static void wr(void *ctx, int blk, uint32_t off, uint32_t v)
{
	(void)ctx;
	m.t += 1;
	produce();
	if (blk == RP1AUD_CLK) {
		bool up = (m.pwr & 1u) == 0; /* PD clear */

		switch (off) {
		case RP1C_PLL_AUDIO_CS: m.cs = v & ~RP1C_PLL_CS_LOCK; m.lock_at = 0; break;
		case RP1C_PLL_AUDIO_FBDIV_INT:
			if (up) err("FBDIV_INT changed while the PLL runs");
			m.fbi = v; m.lock_at = 0; break;
		case RP1C_PLL_AUDIO_FBDIV_FRAC:
			if (up) err("FBDIV_FRAC changed while the PLL runs");
			m.fbf = v; m.lock_at = 0; break;
		case RP1C_PLL_AUDIO_PWR:
			m.pwr = v;
			m.lock_at = (!(v & 1u) && !(v & 0x20u) && (m.cs & 0x3f) == 1 && m.fbi >= 16 && m.fbi <= 320)
					    ? m.t + 40 + rnd() % 60 : 0;
			break;
		case RP1C_PLL_AUDIO_SEC:
			if (((v ^ m.sec) & RP1C_PLL_SEC_DIV_MASK) && !(m.sec & RP1C_PLL_SEC_RST)) {
				err("SEC divider changed outside reset");
			}
			m.sec = (v & ~RP1C_PLL_SEC_IMPL) | (m.sec & RP1C_PLL_SEC_IMPL);
			break;
		case RP1C_CLK_I2S_CTRL:
			if ((m.ictrl & RP1C_CLK_CTRL_ENABLE) && (v & RP1C_CLK_CTRL_ENABLE) &&
			    ((v ^ m.ictrl) & RP1C_CLK_CTRL_AUXSRC_MASK)) {
				err("clk_i2s source changed while it runs");
			}
			m.ictrl = v;
			break;
		case RP1C_CLK_I2S_DIV_INT:
			if (m.ictrl & RP1C_CLK_CTRL_ENABLE) err("clk_i2s divider changed while it runs");
			m.idiv = v;
			break;
		default: err("write to an unknown clocks register");
		}
		return;
	}
	bool was = running();

	switch (off) {
	case DWI2S_IER: m.ier = v; break;
	case DWI2S_IRER: m.irer = v; break;
	case DWI2S_CER: m.cer = v; break;
	case DWI2S_CCR: if (m.ier & 1) err("CCR written while enabled"); m.ccr = v; break;
	case DWI2S_RER(0): m.rer = v; break;
	case DWI2S_RCR(0):
		if ((m.ier & 1) || (m.rer & 1)) err("RCR written while enabled");
		if (v != DWI2S_RCR_32BIT) err("RCR: not 32-bit words");
		m.rcr = v;
		break;
	case DWI2S_RFCR(0): if ((m.ier & 1) || (m.rer & 1)) err("RFCR written while enabled"); m.rfcr = v; break;
	case DWI2S_IMR(0): m.imr = v; break;
	case DWI2S_RXFFR: if (v & 1) { m.level = 0; m.l_read = false; } break;
	default: err("write to an unexpected I2S register");
	}
	start_if_running(was);
}

static uint64_t now(void *ctx)
{
	(void)ctx;
	return m.t;
}

/* ── the run ───────────────────────────────────────────────────────────────────────────────────────────────────── */
int main(int argc, char **argv)
{
	if (argc < 5) {
		fprintf(stderr, "usage: t seed poll_us jitter_us seconds\n");
		return 2;
	}
	rs = 0x9E3779B97F4A7C15ull ^ strtoull(argv[1], NULL, 0) * 0x2545F4914F6CDD1Dull;
	unsigned poll = (unsigned)atoi(argv[2]), jit = (unsigned)atoi(argv[3]);
	double secs = atof(argv[4]);
	int fails = 0, classes[3] = {0};

	for (int run = 0; run < 20; run++) {
		memset(&m, 0, sizeof(m));
		m.depth = 1u << (1 + (rnd() & 3));
		m.comp1 = DWI2S_COMP1_RX_ENABLED | ((uint32_t)(__builtin_ctz(m.depth) - 1) << 2) | 0x20 | 3;
		switch (rnd() % 4) { /* where the PLL is when we come to it */
		case 0: m.pwr = 0x3f; m.fbi = 20; break;                         /* off */
		case 1: m.cs = 1; m.fbi = 20; m.fbf = 0; m.pwr = 4; m.lock_at = 1; break; /* running at 1 GHz */
		case 2: /* locked, the fraction right but not the integer part */
			m.cs = 1; rp1aud_pll_divider(50000000, 1536000000, &m.fbi, &m.fbf); m.fbi++; m.lock_at = 1; break;
		default: m.cs = 1; rp1aud_pll_divider(50000000, 1536000000, &m.fbi, &m.fbf); m.lock_at = 1; break; /* right */
		}
		m.prim = (5u << 16) | (5u << 12);
		m.sec = RP1C_PLL_SEC_IMPL | (0x0cu << 8);
		m.ictrl = (rnd() & 1 ? RP1C_CLK_CTRL_ENABLE : 0) | ((rnd() % 9) << 5);
		m.idiv = 1 + rnd() % 255;
		if (rnd() & 1) { /* a warm restart: the receiver left running */
			m.ier = m.irer = m.cer = m.rer = 1;
			m.ccr = 0x10;
			m.rcr = DWI2S_RCR_32BIT;
		}
		m.t = 10;

		struct rp1aud a = {.rd = rd, .wr = wr, .now_us = now};
		int e = rp1aud_clock_setup(&a);

		if (e) {
			printf("run %d: clock setup %d\n", run, e);
			fails++;
			continue;
		}
		double vco = 50e6 * (m.fbi + m.fbf / 16777216.0);
		double bclk = bclk_now();

		e = rp1aud_rx_start(&a);
		if (e) {
			printf("run %d: rx start %d\n", run, e);
			fails++;
			continue;
		}
		/* poll as a thread would: sleep, then read what is ready */
		static int32_t buf[2 * 64 + 2];
		uint64_t next = 0, got = 0, gaps = 0, bad = 0;
		uint64_t t_end = m.t + (uint64_t)(secs * 1e6);
		size_t cap = m.depth + rnd() % 5; /* frames per call: a FIFO-full, sometimes a frame or two over */

		while (m.t < t_end) {
			m.t += poll + (jit ? rnd() % jit : 0);
			buf[2 * cap] = 0x7777;
			size_t n = rp1aud_rx_poll(&a, buf, cap);

			if (buf[2 * cap] != 0x7777 || n > cap) {
				bad++;
			}
			for (size_t i = 0; i < n; i++) {
				int32_t l = buf[2 * i], r = buf[2 * i + 1];
				uint64_t k = (uint64_t)(uint32_t)(r ^ 0x5A5A0000u); /* the low 32 bits of the index */

				if (sample_l(k) != l) {
					bad++;
				}
				if ((uint32_t)k != (uint32_t)next) {
					gaps++;
				}
				next = k + 1;
				got++;
			}
		}
		produce();
		/* frames that can arrive between two polls at worst / at best, against the slack the driver keeps */
		double worst = (poll + (jit ? jit - 1 : 0) + 8) * m.fs / 1e6 + 1, best = poll * m.fs / 1e6;
		/* the design target, not what the driver says: a quarter-depth batch keeps depth-th+1 frames of slack */
		unsigned slack = m.depth - (m.depth >= 4 ? m.depth / 4 : 1) + 1;
		int expect = worst < slack ? 0 : best > m.depth + 1 ? 1 : -1; /* 0 none, 1 some, -1 either */
		bool ok = !m.errors && !bad && fabs(vco - 1536e6) <= 50e6 / 33554432.0 && fabs(bclk - 3072000) < 1 &&
			  fabs(m.fs - 48000) < 0.01 && got + m.dropped + m.level == m.made &&
			  a.overruns == m.rxfo_events && a.frames == got && (expect < 0 || (expect ? m.dropped > 0 : m.dropped == 0)) &&
			  (gaps <= m.rxfo_events);
		if (!ok || run < 2) {
			printf("run %d: %s; depth %u th %u (%s), vco %.3f Hz, bclk %.4f Hz, fs %.4f; %llu frames got, %llu dropped "
			       "(%llu overflows, driver counted %u), %llu gaps, %llu bad%s%s\n",
			       run, ok ? "ok" : "FAIL", m.depth, a.th,
			       expect < 0 ? "either" : expect ? "must overrun" : "must not overrun", vco, bclk, m.fs, (unsigned long long)got,
			       (unsigned long long)m.dropped, (unsigned long long)m.rxfo_events, a.overruns,
			       (unsigned long long)gaps, (unsigned long long)bad, m.errors ? "; model: " : "",
			       m.errors ? m.first_err : "");
		}
		fails += !ok;
		classes[expect + 1]++;
	}
	printf("%s (runs: %d either, %d must not overrun, %d must overrun)\n", fails ? "FAIL" : "PASS", classes[0],
	       classes[1], classes[2]);
	return fails ? 1 : 0;
}
