/* livetest.c - runs the live mix and encoder on a PC: puts the plane at each
 * speaker in turn, writes what the GameCube would send (a DTS .wav), and
 * prints the encoder's speed. */
#include "live.h"
#include "player.h"
#include <stdio.h>
#include <stdint.h>
float g_time, g_dt;
uint32_t player_debug_live(uint8_t *dst, uint32_t frames);
void wavhdr(FILE *f, uint32_t bytes) {
    uint32_t v[] = { 0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16, 0x00020001, 48000, 192000, 0x00100004, 0x61746164, bytes };
    fwrite(v, 4, 11, f);
}
int main(int argc, char **argv) {
    FILE *o = fopen(argc > 1 ? argv[1] : "live.wav", "wb");
    wavhdr(o, 0);
    if (!live_start()) { printf("live_start failed\n"); return 1; }
    /* FL, C, FR, SR, SL, then near the middle; 2 s each, throttle up on the last */
    float pos[6][3] = { { -0.5f, -0.87f, 0 }, { 0, -1, 0 }, { 0.5f, -0.87f, 0 }, { 0.94f, 0.34f, 0 }, { -0.94f, 0.34f, 0 }, { 0, 0, 1 } };
    static uint8_t buf[512 * 4];
    uint32_t total = 0;
    for (int p = 0; p < 6; p++) {
        live_set_plane(pos[p][0], pos[p][1], pos[p][2]);
        for (int k = 0; k < 188; k++) {   /* about 2 seconds */
            if (p >= 3 && k % 9 == 0) live_fire();   /* bursts of gunfire on the last three */
            uint32_t n = player_debug_live(buf, 512);
            fwrite(buf, 4, n, o);
            total += n * 4;
        }
    }
    LiveStats st;
    live_stats(&st);
    printf("%u frames, encode %.3f ms avg, %.3f ms worst per frame (%.1f%% of real time on this PC)\n",
           (unsigned)st.frames, st.avg_ms, st.max_ms, st.cpu * 100);
    fseek(o, 0, SEEK_SET);
    wavhdr(o, total);
    fclose(o);
    live_stop();
    return 0;
}
