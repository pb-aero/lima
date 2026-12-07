/*
 * mic_audio.h — the AeroMic (DMM-4026, I2S, 24-bit left-justified in a 32-bit slot, 48 kHz) into AeroVault v2
 * AUDIO records, as vault2_service.audio_feed made them on BB2 (Peter 2026-12-07: "FLAC, as BB2"):
 *
 *   each kept channel: S32 sample >> 16 -> aerovault_service.Decimator (firwin(97, 7000 Hz) at 48 kHz, every 3rd
 *   output: 16 kHz) -> np.round (half to even), clip to int16 -> blocks of 1024 (64 ms) -> one FLAC stream per block
 *   -> payload AHDR "<BBHIH" (channel, codec 3 = flac, 1600 = 16000 / 10, first 16 kHz index u32, n) + FLAC,
 *   at t = offset + (3 j - 48) / 48000 s (the filter's delay: 48 input frames).
 *
 * The FLAC encoder is ours, not libsndfile's: its bytes differ, its samples do not (lossless; tests/mic decodes
 * every block with vault2.decode_audio, i.e. libsndfile). Plain C: tests/mic runs it on the host.
 */
#ifndef MIC_AUDIO_H_
#define MIC_AUDIO_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MIC_FS_IN       48000
#define MIC_FS          16000
#define MIC_BLOCK       1024 /* vault2_service --block */
#define MIC_DECIM_DELAY 48   /* vault2_service.DECIM_DELAY */
#define MIC_CODEC_FLAC  3    /* vault2.CODECS["flac"] */
#define MIC_AHDR        10   /* struct "<BBHIH" */
/* a FLAC stream of one block, at worst (VERBATIM): 4 + 4 + 34 + 16 (frame header) + 1 + 2 * n + 2 */
#define MIC_FLAC_MAX(n) (61u + 2u * (n))
#define MIC_PAYLOAD_MAX (MIC_AHDR + MIC_FLAC_MAX(MIC_BLOCK))

/* ── 48 -> 16 kHz, one channel ─────────────────────────────────────────────────────────────────────────────── */
struct mic_decim {
	double hist[128]; /* the last 97 inputs, a ring */
	uint32_t pos;     /* where the next input goes */
	uint64_t n;       /* inputs so far */
};

void mic_decim_init(struct mic_decim *d);
/* One 48 kHz input (the S32 sample >> 16). Every 3rd input (index 0, 3, 6, ...) gives an output: *y, true. */
bool mic_decim_push(struct mic_decim *d, int32_t s32, int16_t *y, double *y_raw);

/* ── FLAC: one mono 16-bit block as a whole stream ─────────────────────────────────────────────────────────── */
/* Returns the stream's length, or 0 if cap is short or n is 0 / over 4096 (the encoder's static work arrays). */
size_t mic_flac_block(const int16_t *x, unsigned n, uint32_t fs, uint8_t *out, size_t cap);

/* ── blocks ────────────────────────────────────────────────────────────────────────────────────────────────── */
typedef void (*mic_block_fn)(void *ctx, uint8_t ch, uint32_t first, const uint8_t *payload, size_t len);

struct mic_chan {
	struct mic_decim d;
	int16_t buf[MIC_BLOCK];
	unsigned have;
	uint32_t first; /* 16 kHz index of buf[0] */
	uint8_t ch;
	uint8_t pay[MIC_PAYLOAD_MAX];
};

void mic_chan_init(struct mic_chan *c, uint8_t ch);
/* n S32 samples of this channel, in order; fn gets every full block's AUDIO payload */
void mic_chan_feed(struct mic_chan *c, const int32_t *s32, size_t n, size_t stride, mic_block_fn fn, void *ctx);
/* the partial block, at the end of a recording (audio_feed's last emit_audio) */
void mic_chan_flush(struct mic_chan *c, mic_block_fn fn, void *ctx);

#endif /* MIC_AUDIO_H_ */
