/* player.h - plays a .wav bit for bit through the GameCube's audio
 * interface (AI) DMA, so a DTS stream hidden in the samples reaches the
 * HDMI adapter untouched.
 *
 * Nothing else makes sound while it runs: the DSP, AESND and the disc's
 * audio streaming are never used, because any mixing, volume or resampling
 * would change the samples and break the DTS stream. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "wavinfo.h"

void player_init(void);
void player_shutdown(void);   /* before starting another program */

/* Starts playing (stops anything playing first). err says why on failure. */
bool player_start(const char *path, const WavInfo *info, bool loop, char *err, int errlen);
void player_stop(void);
void player_tick(void);       /* once a frame: notices the end of the file */

bool     player_active(void);
const char *player_path(void);       /* what's playing, or "" */
double   player_seconds(void);       /* position in the file */
float    player_buffer(void);        /* 0..1: how full the read-ahead buffer is */
uint32_t player_underruns(void);     /* times the SD card fell behind (a gap of silence) */
void     player_set_loop(bool on);

/* Channel order in the AI's sample words. false: the order the GameCube is
 * believed to use (right, then left in memory); true: the other way round.
 * Changes the sound within a fraction of a second. */
void player_set_swap(bool swap);

/* Live audio (a game's mix, encoded as it plays): the player calls fill from
 * its own thread for each block of 512 stereo frames, which fill writes as
 * .wav-style little-endian samples; it returns how many it wrote. Up to
 * ahead_blocks blocks (10.7 ms each) are kept ready: fewer means sound
 * follows the game sooner, more means it survives longer hiccups. */
typedef uint32_t (*PlayerLiveFill)(uint8_t *dst, uint32_t frames);
bool player_start_live(PlayerLiveFill fill, uint32_t ahead_blocks);
/* The same with bigger blocks (a multiple of 512 frames, up to 2048), for
 * streams made as they play from a file, such as DTS CD rips. */
bool player_start_stream(PlayerLiveFill fill, uint32_t block_frames, uint32_t ahead_blocks);
void player_set_path(const char *path);   /* what player_path() reports for such a stream */
void player_set_stop_hook(void (*hook)(void));   /* called once, when that stream stops */
