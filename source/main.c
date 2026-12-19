/* main.c - SurroundCube: plays DTS .wav files bit for bit through the
 * GameCube's digital AV port, to test the chain from the console through an
 * HDMI adapter to a surround receiver.
 *
 * Start-up, the main loop, settings, leaving for the launcher. The look,
 * drawing, controller and SD card code come from Flashcube. */
#include "app.h"
#include "gfx.h"
#include "ui.h"
#include "input.h"
#include "storage.h"
#include "player.h"
#include "dolload.h"
#include "transcode.h"
#include "m3d.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef GEKKO
#include <ogc/lwp_watchdog.h>
#endif

bool g_swap, g_loop = true;
static ScreenId cur = SCR_FILES;
static char toast[200];
static float toast_t = -1;
static float exit_armed = -1;   /* seconds since the first START press */

/* ------------------------------------------------------------- settings */

void app_settings_save(void) {
    if (!storage_ok()) return;
    char path[340], txt[80];
    storage_path(path, sizeof(path), "settings.ini");
    int n = snprintf(txt, sizeof(txt), "files.loop=%d\n", g_loop ? 1 : 0);
    storage_write_atomic(path, txt, (size_t)n);
}

static void settings_load(void) {
    if (!storage_ok()) return;
    char path[340];
    storage_path(path, sizeof(path), "settings.ini");
    size_t len;
    char *s = storage_read(path, &len);
    if (!s) return;
    const char *p;
    if ((p = strstr(s, "files.loop="))) g_loop = atoi(p + 11) != 0;
    free(s);
}

/* --------------------------------------------------------------- shared */

void app_toast(const char *msg) {
    snprintf(toast, sizeof(toast), "%s", msg);
    toast_t = 0;
}

static void draw_toast(void) {
    if (toast_t < 0) return;
    float a = clamp01(toast_t / 0.2f) * clamp01((3.2f - toast_t) / 0.4f);
    if (a <= 0) return;
    float w = gfx_text_width_sp(FONT_MENU, 14, 1.2f, toast, -1) + 40;
    float x = gfx_snap_x(gfx_width() / 2 - w / 2), y = 22;
    ui_desc(x, y, w, 34, a);
    ui_text_center(FONT_MENU, 14, 1.2f, gfx_width() / 2, y, 34, rgba(0xec, 0xeb, 0xff, (u8)(255 * a)), toast);
}

bool app_play(const char *path, bool loop) {
    FILE *f = fopen(path, "rb");
    if (!f) { app_toast("The file couldn't be opened."); return false; }
    WavInfo info;
    const char *dot = strrchr(path, '.');
    if (dot && !strcasecmp(dot, ".dts")) wavinfo_read_dts(f, &info);
    else wavinfo_read(f, 64 * 1024, &info);
    char err[160];
    player_set_swap(g_swap);
    if (transcode_wanted(&info)) {
        /* a DTS CD rip: decoded, resampled to 48 kHz and encoded again as it plays */
        player_stop();
        if (!transcode_open(f, &info, loop)) { fclose(f); app_toast("There isn't enough memory to convert this file."); return false; }
        player_start_stream(transcode_read, 2048, 10);
        player_set_path(path);
        player_set_stop_hook(transcode_close);
        return true;
    }
    fclose(f);
    if (!player_start(path, &info, loop, err, sizeof(err))) { app_toast(err); return false; }
    return true;
}

void app_desc(float x, float y, float w, float h, const char *s, float a) {
    ui_desc(x, y, w, h, a);
    Color dc = rgba(0xec, 0xeb, 0xff, (u8)(255 * a));
    char l1[200], l2[200];
    snprintf(l1, sizeof(l1), "%s", s);
    l2[0] = 0;
    float maxw = w - 44;
    if (gfx_text_width_sp(FONT_MENU, 13, 1.2f, l1, -1) > maxw) {
        int cut = 0;
        for (int k = 0; s[k]; k++)
            if (s[k] == ' ' && gfx_text_width_sp(FONT_MENU, 13, 1.2f, s, k) <= maxw) cut = k;
        if (cut > 0) {
            snprintf(l1, sizeof(l1), "%.*s", cut, s);
            snprintf(l2, sizeof(l2), "%s", s + cut + 1);
        }
    }
    if (l2[0]) {
        ui_text(FONT_MENU, 13, 1.2f, x + 22, y + h / 2 - 19, 18, dc, l1);
        ui_text_fit_scroll(FONT_MENU, 13, 1.2f, x + 22, y + h / 2 + 1, maxw, 18, dc, l2);
    } else {
        ui_text(FONT_MENU, 13, 1.2f, x + 22, y, h, dc, l1);
    }
}

void app_go(ScreenId s) {
    if (s == cur) return;
    if (cur == SCR_SPEAKERS) speakers_leave();
    if (cur == SCR_LIVE) live_leave();
    player_stop();
    cur = s;
    if (cur == SCR_FILES) files_enter();
    else if (cur == SCR_SPEAKERS) speakers_enter();
    else live_enter();
}

/* Starts the launcher: sd:/boot.dol, else a swiss*.dol on the card, else
 * restarts the console (which returns to the launcher it boots into). */
static void app_exit(void) {
    char err[256];
    const char *pick = NULL;
    static char found[48][256];
    if (storage_ok() && dol_check("sd:/boot.dol", err, sizeof(err))) pick = "sd:/boot.dol";
    int n = !pick && storage_ok() ? dol_find("sd:/", found, 48) : 0;
    for (int i = 0; i < n && !pick; i++) {
        const char *name = strrchr(found[i], '/');
        name = name ? name + 1 : found[i];
        if (!strncasecmp(name, "swiss", 5) && dol_check(found[i], err, sizeof(err))) pick = found[i];
    }
    app_settings_save();
    if (pick && dol_launch(pick, err, sizeof(err))) return;
    player_shutdown();
    system_restart();
}

void app_exit_press(void) {
    if (exit_armed >= 0 && exit_armed < 2.5f) { exit_armed = -1; app_exit(); return; }
    exit_armed = 0;
    app_toast("Press START again to exit to the launcher.");
}

/* ------------------------------------------------------------ main loop */

#ifdef GEKKO
static u64 last_tick;
static float frame_seconds(void) {
    u64 now = gettime();
    float dt = last_tick ? ticks_to_microsecs(now - last_tick) / 1e6f : 1 / 60.0f;
    last_tick = now;
    if (dt > 0.1f) dt = 0.1f;
    if (dt < 0.001f) dt = 1 / 60.0f;
    return dt;
}
#else
static float frame_seconds(void) { return 1 / 60.0f; }
#endif

void app_init(void) {
    storage_init();
    settings_load();
    gfx_init(VMODE_AUTO, false, false);
    input_init();
    player_init();
    cur = SCR_FILES;
    files_enter();
}

void app_frame(void) {
    g_dt = frame_seconds();
    g_time += g_dt;
    if (toast_t >= 0) { toast_t += g_dt; if (toast_t > 4) toast_t = -1; }
    if (exit_armed >= 0) { exit_armed += g_dt; if (exit_armed > 2.5f) exit_armed = -1; }
    input_update();
    player_tick();
    if (cur == SCR_FILES) files_update();
    else if (cur == SCR_SPEAKERS) speakers_update();
    else live_update();

    gfx_begin_frame();
    ui_frame_begin();
    ui_text_scroll_tick();
    ui_background_cube();
    if (cur == SCR_FILES) files_draw();
    else if (cur == SCR_SPEAKERS) speakers_draw();
    else live_draw();
    draw_toast();
    gfx_end_frame();
}

ScreenId app_screen(void) { return cur; }

#ifndef PC_TEST
int main(int argc, char **argv) {
    storage_set_program(argc > 0 ? argv[0] : NULL);
    app_init();
    for (;;) app_frame();
    return 0;
}
#endif
