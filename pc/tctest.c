/* tctest.c - runs a DTS CD rip through the transcoder on a PC and writes
 * what the GameCube would send (a 48 kHz DTS .wav), with timing. */
#include "transcode.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
float g_time, g_dt;
static void hdr(FILE *f, uint32_t bytes) {
    uint32_t v[] = { 0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16, 0x00020001, 48000, 192000, 0x00100004, 0x61746164, bytes };
    fwrite(v, 4, 11, f);
}
int main(int argc, char **argv) {
    FILE *f = fopen(argv[1], "rb");
    WavInfo in;
    wavinfo_read(f, 64 * 1024, &in);
    printf("%s, %u Hz, %s, transcode %s\n", wavinfo_error_text(in.err), (unsigned)in.rate, wavinfo_hidden_name(in.hidden),
           transcode_wanted(&in) ? "yes" : "no");
    if (!transcode_wanted(&in) || !transcode_open(f, &in, false)) return 1;
    FILE *o = fopen(argv[2], "wb");
    hdr(o, 0);
    static uint8_t buf[2048 * 4];
    uint32_t n, total = 0, limit = argc > 3 ? (uint32_t)(48000 * atof(argv[3])) : 0xFFFFFFFF;
    while ((n = transcode_read(buf, 2048)) > 0 && total < limit) { fwrite(buf, 4, n, o); total += n; }
    TranscodeStats st;
    transcode_stats(&st);
    printf("%.1f s out, %.3f ms avg / %.3f ms worst per 10.7 ms (%.1f%% of real time here), %u decode errors\n",
           total / 48000.0, st.avg_ms, st.max_ms, st.cpu * 100, (unsigned)st.errors);
    fseek(o, 0, SEEK_SET);
    hdr(o, total * 4);
    fclose(o);
    transcode_close();
    return 0;
}
