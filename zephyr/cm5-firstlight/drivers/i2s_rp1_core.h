/*
 * i2s_rp1_core.h — RP1 I2S0 receive, polled, and the RP1 audio clock it needs: the protocol, as plain C over register
 * callbacks (host-tested against a register model in tests/i2s_rp1; i2s_rp1_poll.c is the Zephyr glue).
 *
 * Source of every register fact: Raspberry Pi Linux rpi-6.12.y (fetched 2026-12-07): drivers/clk/clk-rp1.c,
 * sound/soc/dwc/{dwc-i2s.c,local.h,dwc-pcm.c}, arch/arm64/boot/dts/broadcom/rp1.dtsi.
 *
 *   clock  PLL_AUDIO_CORE 1536 MHz (rp1.dtsi's assigned rate: xosc 50 MHz x 30.72, Linux's get_pll_core_divider
 *          rounding) -> pll_audio_sec / 10 = 153.6 MHz (rp1.dtsi's rate) -> clk_i2s (aux parent 2) / 50 = 3.072 MHz,
 *          the bit clock dw_i2s_hw_params asks for at 48 kHz, 2 x 32-bit slots (48000 x 64).
 *   I2S    DesignWare I2S, clock producer: CCR 0x10 (64 bit clocks a frame), RCR 0x05 (32-bit words), RFCR th - 1,
 *          channel 0 RX on; then IER, IRER, CER — dw_i2s_config / i2s_start's order. Read: ISR(0).RXDA -> th
 *          frames, each LRBR(0) then RRBR(0) (dwc-pcm.c dw_pcm_rx_fn). th is a quarter of the FIFO, not Linux's half
 *          (the polled reader's slack: see rp1aud_rx_start). ISR(0).RXFO: an overrun, cleared by reading ROR(0).
 *
 * NOT YET RUN ON A CM5. The model is our reading of that code, not RP1 silicon.
 */
#ifndef I2S_RP1_CORE_H_
#define I2S_RP1_CORE_H_

#include <stddef.h>
#include <stdint.h>

/* the clocks block (rp1_clocks) */
#define RP1C_PLL_AUDIO_CS         0x0c000
#define RP1C_PLL_AUDIO_PWR        0x0c004
#define RP1C_PLL_AUDIO_FBDIV_INT  0x0c008
#define RP1C_PLL_AUDIO_FBDIV_FRAC 0x0c00c
#define RP1C_PLL_AUDIO_PRIM       0x0c010
#define RP1C_PLL_AUDIO_SEC        0x0c014
#define RP1C_CLK_I2S_CTRL         0x000b4
#define RP1C_CLK_I2S_DIV_INT      0x000b8
#define RP1C_CLK_I2S_SEL          0x000c0
#define RP1C_PLL_CS_LOCK          (1u << 31)
#define RP1C_PLL_PWR_MASK         0x3fu
#define RP1C_PLL_PWR_DSMPD        (1u << 2)
#define RP1C_PLL_SEC_DIV_SHIFT    8
#define RP1C_PLL_SEC_DIV_MASK     0x00001f00u
#define RP1C_PLL_SEC_RST          (1u << 16)
#define RP1C_PLL_SEC_IMPL         (1u << 31)
#define RP1C_CLK_CTRL_ENABLE      (1u << 11)
#define RP1C_CLK_CTRL_AUXSRC_MASK 0x000003e0u
#define RP1C_CLK_CTRL_AUXSRC_SHIFT 5

#define RP1_XOSC_HZ        50000000u
#define RP1_AUDIO_CORE_HZ  1536000000u
#define RP1_AUDIO_SEC_DIV  10u /* 153.6 MHz */
#define RP1_I2S_AUX_SEC    2u  /* clk_i2s parents: xosc, pll_audio, pll_audio_sec, clksrc_gp0..5 */
#define RP1_I2S_DIV        50u /* 3.072 MHz */
#define RP1_PLL_LOCK_US    100000u /* LOCK_TIMEOUT_NS */

/* the I2S block (rp1_i2s0) */
#define DWI2S_IER        0x000
#define DWI2S_IRER       0x004
#define DWI2S_CER        0x00c
#define DWI2S_CCR        0x010
#define DWI2S_RXFFR      0x014
#define DWI2S_LRBR(x)    (0x40 * (x) + 0x020)
#define DWI2S_RRBR(x)    (0x40 * (x) + 0x024)
#define DWI2S_RER(x)     (0x40 * (x) + 0x028)
#define DWI2S_RCR(x)     (0x40 * (x) + 0x030)
#define DWI2S_ISR(x)     (0x40 * (x) + 0x038)
#define DWI2S_IMR(x)     (0x40 * (x) + 0x03c)
#define DWI2S_ROR(x)     (0x40 * (x) + 0x040)
#define DWI2S_RFCR(x)    (0x40 * (x) + 0x048)
#define DWI2S_COMP_PARAM_1 0x1f4
#define DWI2S_ISR_RXDA   (1u << 0)
#define DWI2S_ISR_RXFO   (1u << 1)
#define DWI2S_CCR_64     0x10u
#define DWI2S_RCR_32BIT  0x05u
#define DWI2S_COMP1_RX_ENABLED (1u << 6)

enum { RP1AUD_I2S = 0, RP1AUD_CLK = 1 };

struct rp1aud {
	void *ctx;
	uint32_t (*rd)(void *ctx, int blk, uint32_t off);
	void (*wr)(void *ctx, int blk, uint32_t off, uint32_t v);
	uint64_t (*now_us)(void *ctx);
	/* learnt at start */
	uint32_t comp1;
	unsigned depth, th; /* FIFO depth (frames) and the RXDA threshold read in one go */
	uint32_t fbdiv_int, fbdiv_frac;
	/* counters */
	uint32_t overruns;
	uint64_t frames;
};

/* Linux get_pll_core_divider: rate / parent in 32.32, rounded to 24 fraction bits */
void rp1aud_pll_divider(uint32_t parent, uint32_t rate, uint32_t *fb_int, uint32_t *fb_frac);
/* the audio PLL, its secondary divider and clk_i2s; -ETIMEDOUT if the PLL does not lock, -ENODEV if no SEC divider */
int rp1aud_clock_setup(struct rp1aud *a);
/* the controller as a 48 kHz, 2 x 32-bit receiver; -ENODEV if COMP_PARAM_1 shows no receiver */
int rp1aud_rx_start(struct rp1aud *a);
/* up to max frames (L, R interleaved S32) that are ready; overruns are counted */
size_t rp1aud_rx_poll(struct rp1aud *a, int32_t *lr, size_t max);
void rp1aud_rx_stop(struct rp1aud *a);

#endif /* I2S_RP1_CORE_H_ */
