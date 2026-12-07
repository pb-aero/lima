/*
 * tests/mic/test.c — src/mic_audio.c on the host, for ref.py.
 *
 *   ./t stream <in.s32> <channels> <keep,...> <yraw.f64>   S32 interleaved frames -> one JSON line per AUDIO payload
 *                                                           (channel, first, hex); channel keep[0]'s unrounded 16 kHz
 *                                                           outputs to yraw.f64
 *   ./t flac <in.s16> <lens>                               int16 blocks of the listed lengths -> one hex FLAC stream each
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mic_audio.h"

static void hexline(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		printf("%02x", p[i]);
	}
}

static void on_block(void *ctx, uint8_t ch, uint32_t first, const uint8_t *p, size_t len)
{
	(void)ctx;
	printf("{\"ch\":%u,\"first\":%u,\"payload\":\"", ch, first);
	hexline(p, len);
	printf("\"}\n");
}

static void *slurp(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");

	if (!f) {
		perror(path);
		exit(2);
	}
	fseek(f, 0, SEEK_END);
	long m = ftell(f);

	fseek(f, 0, SEEK_SET);
	void *b = malloc((size_t)m + 1);

	if (!b || fread(b, 1, (size_t)m, f) != (size_t)m) {
		exit(2);
	}
	fclose(f);
	*n = (size_t)m;
	return b;
}

int main(int argc, char **argv)
{
	if (argc >= 6 && !strcmp(argv[1], "stream")) {
		size_t nb;
		int32_t *x = slurp(argv[2], &nb);
		size_t nch = (size_t)atoi(argv[3]);
		size_t frames = nb / 4 / nch;
		static struct mic_chan ch[4];
		unsigned keep[4], nk = 0;

		for (char *s = strtok(argv[4], ","); s && nk < 4; s = strtok(NULL, ",")) {
			keep[nk] = (unsigned)atoi(s);
			mic_chan_init(&ch[nk], (uint8_t)keep[nk]);
			nk++;
		}
		FILE *yr = fopen(argv[5], "wb");
		struct mic_decim d0;

		mic_decim_init(&d0);
		for (size_t i = 0; i < frames; i++) { /* channel keep[0], unrounded */
			int16_t y;
			double r;

			if (mic_decim_push(&d0, x[i * nch + keep[0]], &y, &r)) {
				fwrite(&r, sizeof(r), 1, yr);
			}
		}
		fclose(yr);
		/* the blocks, fed in uneven pieces as reads arrive */
		size_t at = 0;
		unsigned seed = 7;

		while (at < frames) {
			seed = seed * 1103515245u + 12345u;
			size_t m = 1 + (seed >> 8) % 3000;

			m = m > frames - at ? frames - at : m;
			for (unsigned k = 0; k < nk; k++) {
				mic_chan_feed(&ch[k], x + at * nch + keep[k], m, nch, on_block, NULL);
			}
			at += m;
		}
		for (unsigned k = 0; k < nk; k++) {
			mic_chan_flush(&ch[k], on_block, NULL);
		}
		return 0;
	}
	if (argc >= 4 && !strcmp(argv[1], "flac")) {
		size_t nb;
		int16_t *x = slurp(argv[2], &nb);
		static uint8_t out[MIC_FLAC_MAX(65535)];
		size_t at = 0;

		for (char *s = strtok(argv[3], ","); s; s = strtok(NULL, ",")) {
			unsigned n = (unsigned)atoi(s);
			size_t m = mic_flac_block(x + at, n, MIC_FS, out, sizeof(out));

			hexline(out, m);
			printf("\n");
			at += n;
		}
		return 0;
	}
	fprintf(stderr, "usage: see the header\n");
	return 2;
}
