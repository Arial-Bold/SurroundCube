/* shots.c - runs SurroundCube on a PC through gxemu and saves screenshots.
 * Run from a folder holding a "sd:" folder that stands in for the card. */
#include "app.h"
#include "gfx.h"
#include "input.h"
#include "player.h"
#include <stdio.h>
#include <stdlib.h>
void gxemu_save(const char *path, int out_w);

static void frames(int n) { for (int i = 0; i < n; i++) app_frame(); }
static void press(unsigned b) { input_inject(b); app_frame(); }
static void shot(const char *name) {
    char p[256];
    snprintf(p, sizeof(p), "out/%s.ppm", name);
    gxemu_save(p, 640);
}

int main(void) {
    system("mkdir -p out");
    app_init();
    frames(20); shot("files_idle");
    press(BTN_DOWN); press(BTN_A); frames(40); shot("files_playing");
    press(BTN_R); frames(20); shot("music_idle");
    press(BTN_A); frames(60); shot("music_playing");
    press(BTN_L); frames(20);
    press(BTN_Y); frames(20); shot("speakers_idle");
    press(BTN_A); frames(30); shot("speakers_playing_fl");
    press(BTN_RIGHT); frames(30); shot("speakers_lfe");
    press(BTN_X); frames(200); shot("speakers_auto");
    press(BTN_Y); frames(60); shot("live_start");
    input_test_state(0, 0.9f, -0.2f, 0, 0); frames(50); shot("live_fly_right");
    input_test_state(BTN_A, -0.6f, 0.8f, 0, 1); frames(70); shot("live_throttle_back_left");
    input_test_state(BTN_A | BTN_R, -0.3f, -0.5f, 0, 1); frames(23); shot("live_fire");
    input_test_state(0, 0, 0, 0, 0); frames(400); shot("live_autopilot");
    return 0;
}
