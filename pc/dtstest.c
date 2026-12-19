/* dtstest.c - runs a .dts file through the player's reader on a PC and
 * writes what the GameCube would send (as a .wav's samples), for comparing. */
#include "player.h"
#include "wavinfo.h"
#include <stdio.h>
uint32_t player_debug_read(uint8_t *dst, uint32_t frames);
void player_debug_open(const char *path, const WavInfo *info);
float g_time, g_dt;

int main(int argc, char **argv) {
    if (argc < 3) return 1;
    FILE *f = fopen(argv[1], "rb");
    WavInfo in;
    wavinfo_read_dts(f, &in);
    fclose(f);
    printf("%s, %u Hz, padded %d, little-endian %d, %s, %.1f s\n", wavinfo_error_text(in.err), (unsigned)in.rate,
           in.dts_padded, in.dts_le, wavinfo_hidden_name(in.hidden), in.seconds);
    player_debug_open(argv[1], &in);
    FILE *o = fopen(argv[2], "wb");
    static uint8_t buf[4096 * 4];
    uint32_t n, total = 0;
    while ((n = player_debug_read(buf, 4096)) > 0) { fwrite(buf, 4, n, o); total += n; }
    fclose(o);
    printf("%u frames\n", (unsigned)total);
    return 0;
}
