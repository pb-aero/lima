/*
 * i2s_rp1_core.c — see i2s_rp1_core.h. Plain C: tests/i2s_rp1 runs it against a register model.
 */
#include "i2s_rp1_core.h"

#include <errno.h>

#define RD(b, o)    a->rd(a->ctx, (b), (o))
#define WR(b, o, v) a->wr(a->ctx, (b), (o), (v))

void rp1aud_pll_divider(uint32_t parent, uint32_t rate, uint32_t *fb_int, uint32_t *fb_frac)
{
	uint64_t div_fp64 = ((uint64_t)rate << 32) / parent;

	div_fp64 += 1u << (32 - 24 - 1); /* round to the nearest 2^-24 */
	*fb_int = (uint32_t)(div_fp64 >> 32);
	*fb_frac = (uint32_t)(div_fp64 >> (32 - 24)) & 0xffffffu;
}

int rp1aud_clock_setup(struct rp1aud *a)
{
	uint32_t fi, ff;

	rp1aud_pll_divider(RP1_XOSC_HZ, RP1_AUDIO_CORE_HZ, &fi, &ff);
	a->fbdiv_int = fi;
	a->fbdiv_frac = ff;
	/* the core: left alone if it already runs locked at this rate (another user, or a warm restart) */
	if (!((RD(RP1AUD_CLK, RP1C_PLL_AUDIO_CS) & RP1C_PLL_CS_LOCK) &&
	      RD(RP1AUD_CLK, RP1C_PLL_AUDIO_FBDIV_INT) == fi && RD(RP1AUD_CLK, RP1C_PLL_AUDIO_FBDIV_FRAC) == ff &&
	      (RD(RP1AUD_CLK, RP1C_PLL_AUDIO_PWR) & RP1C_PLL_PWR_MASK) == (ff ? 0u : RP1C_PLL_PWR_DSMPD))) {
		WR(RP1AUD_CLK, RP1C_PLL_AUDIO_PWR, RP1C_PLL_PWR_MASK); /* everything down while it is changed */
		WR(RP1AUD_CLK, RP1C_PLL_AUDIO_CS, 1u);                 /* REFDIV 1 */
		WR(RP1AUD_CLK, RP1C_PLL_AUDIO_FBDIV_INT, fi);
		WR(RP1AUD_CLK, RP1C_PLL_AUDIO_FBDIV_FRAC, ff);
		WR(RP1AUD_CLK, RP1C_PLL_AUDIO_PWR, ff ? 0u : RP1C_PLL_PWR_DSMPD);
		uint64_t t0 = a->now_us(a->ctx);

		while (!(RD(RP1AUD_CLK, RP1C_PLL_AUDIO_CS) & RP1C_PLL_CS_LOCK)) {
			if (a->now_us(a->ctx) - t0 > RP1_PLL_LOCK_US) {
				return -ETIMEDOUT;
			}
		}
	}
	/* pll_audio_sec: reset, divider, out of reset (rp1_pll_divider_set_rate / _on) */
	uint32_t sec = RD(RP1AUD_CLK, RP1C_PLL_AUDIO_SEC);

	if (!(sec & RP1C_PLL_SEC_IMPL)) {
		return -ENODEV;
	}
	sec |= RP1C_PLL_SEC_RST;
	WR(RP1AUD_CLK, RP1C_PLL_AUDIO_SEC, sec);
	sec = (sec & ~RP1C_PLL_SEC_DIV_MASK) | (RP1_AUDIO_SEC_DIV << RP1C_PLL_SEC_DIV_SHIFT);
	WR(RP1AUD_CLK, RP1C_PLL_AUDIO_SEC, sec);
	sec &= ~RP1C_PLL_SEC_RST;
	WR(RP1AUD_CLK, RP1C_PLL_AUDIO_SEC, sec);
	/* clk_i2s: stopped while its source and divider change, then on */
	uint32_t ctrl = RD(RP1AUD_CLK, RP1C_CLK_I2S_CTRL) & ~RP1C_CLK_CTRL_ENABLE;

	WR(RP1AUD_CLK, RP1C_CLK_I2S_CTRL, ctrl);
	ctrl = (ctrl & ~RP1C_CLK_CTRL_AUXSRC_MASK) | (RP1_I2S_AUX_SEC << RP1C_CLK_CTRL_AUXSRC_SHIFT);
	WR(RP1AUD_CLK, RP1C_CLK_I2S_CTRL, ctrl);
	WR(RP1AUD_CLK, RP1C_CLK_I2S_DIV_INT, RP1_I2S_DIV);
	WR(RP1AUD_CLK, RP1C_CLK_I2S_CTRL, ctrl | RP1C_CLK_CTRL_ENABLE);
	return 0;
}

int rp1aud_rx_start(struct rp1aud *a)
{
	a->comp1 = RD(RP1AUD_I2S, DWI2S_COMP_PARAM_1);
	if (!(a->comp1 & DWI2S_COMP1_RX_ENABLED)) {
		return -ENODEV; /* no receiver here: a wrong block, or the PCIe window not mapped */
	}
	a->depth = 1u << (1 + ((a->comp1 >> 2) & 3u)); /* dw_i2s_config: COMP1_FIFO_DEPTH_GLOBAL */
	/* Linux takes half the depth (dwc-i2s fifo_th), right for DMA. Polled, a batch of th leaves up to th-1 frames
	 * behind, so the slack before an overrun is depth-th+1 frames; a quarter keeps most of it (13 of 16 frames,
	 * 270 us at 48 kHz) for 2+1/th register reads a frame instead of 3. */
	a->th = a->depth >= 4 ? a->depth / 4 : 1;
	WR(RP1AUD_I2S, DWI2S_CER, 0);
	WR(RP1AUD_I2S, DWI2S_IRER, 0);
	WR(RP1AUD_I2S, DWI2S_IER, 0);
	WR(RP1AUD_I2S, DWI2S_CCR, DWI2S_CCR_64);
	WR(RP1AUD_I2S, DWI2S_RER(0), 0);
	WR(RP1AUD_I2S, DWI2S_RCR(0), DWI2S_RCR_32BIT);
	WR(RP1AUD_I2S, DWI2S_RFCR(0), a->th - 1);
	WR(RP1AUD_I2S, DWI2S_IMR(0), 0x33); /* polled: every interrupt masked */
	WR(RP1AUD_I2S, DWI2S_RER(0), 1);
	WR(RP1AUD_I2S, DWI2S_RXFFR, 1);
	(void)RD(RP1AUD_I2S, DWI2S_ROR(0));
	WR(RP1AUD_I2S, DWI2S_IER, 1);
	WR(RP1AUD_I2S, DWI2S_IRER, 1);
	WR(RP1AUD_I2S, DWI2S_CER, 1);
	a->overruns = 0;
	a->frames = 0;
	return 0;
}

size_t rp1aud_rx_poll(struct rp1aud *a, int32_t *lr, size_t max)
{
	size_t n = 0;

	for (;;) {
		uint32_t isr = RD(RP1AUD_I2S, DWI2S_ISR(0));

		if (isr & DWI2S_ISR_RXFO) {
			a->overruns++;
			(void)RD(RP1AUD_I2S, DWI2S_ROR(0)); /* read to clear */
		}
		if (!(isr & DWI2S_ISR_RXDA) || max - n < a->th) {
			break;
		}
		for (unsigned i = 0; i < a->th; i++, n++) {
			lr[2 * n] = (int32_t)RD(RP1AUD_I2S, DWI2S_LRBR(0));
			lr[2 * n + 1] = (int32_t)RD(RP1AUD_I2S, DWI2S_RRBR(0));
		}
	}
	a->frames += n;
	return n;
}

void rp1aud_rx_stop(struct rp1aud *a)
{
	WR(RP1AUD_I2S, DWI2S_RER(0), 0);
	WR(RP1AUD_I2S, DWI2S_IRER, 0);
	WR(RP1AUD_I2S, DWI2S_CER, 0);
	WR(RP1AUD_I2S, DWI2S_IER, 0);
}
