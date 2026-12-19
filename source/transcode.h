/* transcode.h - plays DTS CD rips (44.1 kHz) on the GameCube, whose output
 * only runs at 48 kHz: each DTS frame is decoded (dcadec), the six
 * channels resampled to 48 kHz, and encoded to DTS again (dcaenc, the live
 * encoder's fast build), as it plays. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "wavinfo.h"

/* Whether a file needs (and can have) this: a 44.1 kHz DTS stream in a .wav. */
bool transcode_wanted(const WavInfo *in);

/* Starts on an open file (the transcoder keeps it and closes it). */
bool transcode_open(FILE *f, const WavInfo *in, bool loop);
void transcode_close(void);
void transcode_set_loop(bool loop);

/* The next frames of 48 kHz DTS, as .wav-style little-endian stereo samples
 * (a whole number of 512-frame blocks). Returns how many were written; fewer
 * at the end of the file. */
uint32_t transcode_read(uint8_t *dst, uint32_t frames);

/* Position in the source, in seconds. */
double transcode_seconds(void);

/* Decoding + resampling + encoding time per 10.7 ms of output: average and
 * worst over the last second, and the average as a share of the CPU. */
typedef struct { float avg_ms, max_ms, cpu; uint32_t errors; } TranscodeStats;
void transcode_stats(TranscodeStats *out);
