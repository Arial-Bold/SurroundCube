/* dtswav.c - encodes a 44.1 or 48 kHz .wav (stereo or 5.1) into a DTS .wav
 * the way DTS CDs carry it: one continuous DTS stream filling ordinary
 * stereo PCM. Built against the dcaenc library (gitlab.com/patrakov/dcaenc).
 *
 *   dtswav input.wav output.wav [14|16] [bit rate]
 *
 * 14 (the default) packs 14 bits into each 16-bit sample, sign-extended, as
 * on real DTS CDs and LaserDiscs; 16 uses all 16 bits. Either way every DTS
 * frame takes exactly 512 stereo samples. With a bit rate (16-bit only),
 * frames are smaller and each is followed by zeros up to its 2048 bytes, the
 * way DTS's own encoder writes 48 kHz .dts files.
 *
 * Build: gcc -O2 -I<dcaenc> -o dtswav dtswav.c <dcaenc>/wavfile.c
 *        <dcaenc>/dcaenc.c <dcaenc>/math_tables.c -lm */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "dcaenc.h"
#include "wavfile.h"

static void put32(FILE *f, uint32_t v) { fputc(v & 255, f); fputc(v >> 8 & 255, f); fputc(v >> 16 & 255, f); fputc(v >> 24, f); }
static void put16(FILE *f, uint32_t v) { fputc(v & 255, f); fputc(v >> 8 & 255, f); }

static void header(FILE *f, uint32_t rate, uint32_t bytes) {
    fwrite("RIFF", 1, 4, f); put32(f, 36 + bytes); fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16); put16(f, 1); put16(f, 2); put32(f, rate); put32(f, rate * 4); put16(f, 4); put16(f, 16);
    fwrite("data", 1, 4, f); put32(f, bytes);
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: dtswav input.wav output.wav [14|16]\n"); return 1; }
    int bits14 = argc < 4 || atoi(argv[3]) != 16;
    wavfile *in = wavfile_open(argv[1]);
    if (!in) { fprintf(stderr, "can't read %s\n", argv[1]); return 1; }
    if (in->sample_rate != 44100 && in->sample_rate != 48000) { fprintf(stderr, "needs 44.1 or 48 kHz\n"); return 1; }
    int layout;
    if (in->channels == 2) layout = DCAENC_CHANNELS_STEREO;
    else if (in->channels == 6) layout = DCAENC_CHANNELS_3FRONT_2REAR;
    else { fprintf(stderr, "needs 2 or 6 channels\n"); return 1; }
    /* the bit rate of the PCM it travels in: 16-bit stereo at this rate */
    int transport = (int)in->sample_rate * 32;
    int rate = argc > 4 && !bits14 ? atoi(argv[4]) : transport;
    int flags = (in->channels == 6 ? DCAENC_FLAG_LFE : 0) | (bits14 ? DCAENC_FLAG_28BIT : 0);
    dcaenc_context c = dcaenc_create((int)in->sample_rate, layout, rate, flags);
    if (!c) { fprintf(stderr, "dcaenc refused the settings\n"); return 1; }
    if (dcaenc_output_size(c) > 2048) { fprintf(stderr, "frames too big (%d bytes)\n", dcaenc_output_size(c)); return 1; }

    FILE *out = fopen(argv[2], "wb");
    if (!out) { fprintf(stderr, "can't write %s\n", argv[2]); return 1; }
    header(out, in->sample_rate, 0);
    int32_t data[512 * 6];
    uint8_t frame[16384] = { 0 };
    uint32_t total = 0;
    int n;
    while (wavfile_read_s32(in, data)) {
        n = dcaenc_convert_s32(c, data, frame);
        memset(frame + n, 0, (size_t)(2048 - n));   /* pad to the frame's 512 samples */
        fwrite(frame, 1, 2048, out);
        total += 2048;
    }
    n = dcaenc_destroy(c, frame);
    memset(frame + n, 0, (size_t)(2048 - n));
    fwrite(frame, 1, 2048, out);
    total += 2048;
    fseek(out, 0, SEEK_SET);
    header(out, in->sample_rate, total);
    fclose(out);
    wavfile_close(in);
    return 0;
}
