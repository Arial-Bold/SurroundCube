/* app.h - what SurroundCube's two screens share. */
#pragma once
#include <stdbool.h>
#include "wavinfo.h"

#define DC_VERSION "1.0"

typedef enum { SCR_FILES, SCR_SPEAKERS, SCR_LIVE } ScreenId;

extern bool g_swap;       /* channel order (see player_set_swap): always the standard one */
extern bool g_loop;       /* repeat files on the Test Files screen */

void app_go(ScreenId s);
void app_toast(const char *msg);
void app_settings_save(void);
/* Plays a file; shows what went wrong if it can't. */
bool app_play(const char *path, bool loop);
/* START: the first press asks, the second leaves for the launcher. */
void app_exit_press(void);

/* Draws a description bar with up to two lines of text (wrapped at a space). */
void app_desc(float x, float y, float w, float h, const char *text, float alpha);

void app_init(void);
void app_frame(void);

void files_enter(void);
void files_update(void);
void files_draw(void);

/* The room drawn by the Speaker Test and Live screens (see speakers.c). */
typedef struct { float x, y, w, h, seat_x, seat_y; } RoomGeom;
void room_draw(float px, float py, float pw, float ph, const float glow[6], int chosen, RoomGeom *out, float alpha);

void speakers_enter(void);
void speakers_leave(void);
void speakers_update(void);
void speakers_draw(void);

void live_enter(void);
void live_leave(void);
void live_update(void);
void live_draw(void);
