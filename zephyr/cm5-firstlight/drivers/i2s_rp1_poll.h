/*
 * i2s_rp1_poll.h — the polled RP1 I2S receiver's API (drivers/i2s_rp1_poll.c). Not Zephyr's I2S API: that one hands
 * out DMA-sized blocks from an interrupt, and Zephyr routes no RP1 interrupts; this reader is called every ~100 us.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef I2S_RP1_POLL_H_
#define I2S_RP1_POLL_H_

#include <stddef.h>
#include <stdint.h>
#include <zephyr/device.h>

/* audio PLL -> 3.072 MHz bit clock, then the receiver on (48 kHz, 2 x 32-bit slots). 0, or a negative errno:
 * -ENODEV (no receiver / no pll_audio_sec at the mapped address), -ETIMEDOUT (the PLL did not lock in 100 ms). */
int rp1_i2s_rx_start(const struct device *dev);
/* up to max frames (L, R interleaved S32; max at least the FIFO depth); the number read */
size_t rp1_i2s_rx_read(const struct device *dev, int32_t *lr, size_t max);
struct rp1_i2s_rx_info {
	unsigned depth, th;
	uint32_t overruns;
	uint64_t frames;
};
void rp1_i2s_rx_info(const struct device *dev, struct rp1_i2s_rx_info *out);

#endif
