/* live.h - live DTS: a sound is mixed into 5.1 and encoded to DTS as it
 * plays, on the GameCube itself. The demo is a propeller plane you fly
 * around the room; it's built the way a game would use it (see live.c).
 *
 * Call live_start() once; set where the plane is and its throttle any time
 * from the main thread; live_stop() when leaving. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool live_start(void);
void live_stop(void);
bool live_running(void);

/* The plane's place in the room: x -1 (left) .. 1 (right), y -1 (front, by
 * the TV) .. 1 (behind you); you're at 0,0. throttle 0..1. */
void live_set_plane(float x, float y, float throttle);

/* Fires one shot from the plane's guns (heard where the plane is). */
void live_fire(void);

/* Each speaker's level now (0..1), in the order FL C FR SR SL LFE. */
void live_levels(float out[6]);

/* How long mixing and encoding take, per DTS frame (512 samples, 10.7 ms):
 * average and worst over the last second, in milliseconds, and the average
 * as a share of the CPU. */
typedef struct { float avg_ms, max_ms, cpu; uint32_t frames; } LiveStats;
void live_stats(LiveStats *out);
