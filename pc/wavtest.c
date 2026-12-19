/* wavtest.c - runs wavinfo on .wav files and prints what it found. */
#include "wavinfo.h"
#include <stdio.h>

int main(int argc, char **argv) {
    int bad = 0;
    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) { printf("%s: can't open\n", argv[i]); bad++; continue; }
        WavInfo in;
        wavinfo_read(f, 64 * 1024, &in);
        fclose(f);
        printf("%s\n  %s, %u Hz, %.1f s, %s%s, iec type %d\n", argv[i], wavinfo_error_text(in.err), in.rate, in.seconds,
               wavinfo_hidden_name(in.hidden), in.swapped ? " (L/R swapped)" : "", in.iec_type);
        if (in.dts_header)
            printf("  DTS %s%s, %u Hz, %u kbps, %d samples/frame\n", in.dts_layout, in.dts_lfe ? " + LFE" : "",
                   in.dts_rate, in.dts_kbps, in.dts_frame_samples);
        printf("  -> %s\n", wavinfo_expect(&in));
    }
    return bad;
}
