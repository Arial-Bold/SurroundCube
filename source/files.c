/* files.c - the file screen, with two tabs (L/R): Test Files (the app's dts
 * folder) and Music (its music folder: DTS CD rips and .dts files). It shows
 * what's inside the chosen file and how its playback is going. DTS CD rips
 * (44.1 kHz) are converted to 48 kHz DTS as they play (transcode.c). */
#include "app.h"
#include "player.h"
#include "storage.h"
#include "gfx.h"
#include "ui.h"
#include "input.h"
#include "m3d.h"
#include "transcode.h"
#include <math.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_FILES 96
typedef struct { char path[400]; char name[120]; WavInfo info; } Entry;
enum { TAB_TESTS, TAB_MUSIC, TABS };
static const char *const tab_name[TABS] = { "Test Files", "Music" };
static const char *const tab_dir[TABS] = { WAV_SUBDIR, MUSIC_SUBDIR };
static Entry *lists[TABS];
static int counts[TABS], sels[TABS], tops[TABS];
static bool scanned[TABS];
static int tab;
static float t;
/* the tab being shown */
#define files lists[tab]
#define nfiles counts[tab]
#define sel sels[tab]
#define top tops[tab]

static bool is_audio_ext(const char *dot) {
    return !strcasecmp(dot, ".wav") || !strcasecmp(dot, ".dts") || !strcasecmp(dot, ".aif") ||
           !strcasecmp(dot, ".aiff") || !strcasecmp(dot, ".aifc");
}

static int cmp_entry(const void *a, const void *b) { return strcasecmp(((const Entry *)a)->name, ((const Entry *)b)->name); }

static void scan_dir(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && nfiles < MAX_FILES) {
        const char *dot = strrchr(e->d_name, '.');
        if (e->d_name[0] == '.' || !dot || !is_audio_ext(dot)) continue;
        Entry *en = &files[nfiles];
        snprintf(en->path, sizeof(en->path), "%s/%s", dir, e->d_name);
        bool dup = false;
        for (int i = 0; i < nfiles; i++) if (!strcasecmp(files[i].path, en->path)) dup = true;
        if (dup) continue;
        snprintf(en->name, sizeof(en->name), "%.*s%s", (int)(dot - e->d_name), e->d_name,
                 strcasecmp(dot, ".dts") ? "" : " (.dts)");
        FILE *f = fopen(en->path, "rb");
        if (!f) continue;
        if (!strcasecmp(dot, ".dts")) wavinfo_read_dts(f, &en->info);
        else wavinfo_read(f, 64 * 1024, &en->info);
        fclose(f);
        nfiles++;
    }
    closedir(d);
}

static void scan(void) {
    if (!files) files = calloc(MAX_FILES, sizeof(Entry));
    nfiles = 0;
    if (files && storage_ok()) {
        char d[320];
        snprintf(d, sizeof(d), "%s/%s", storage_dir(), tab_dir[tab]);
        storage_mkdirs(d);   /* so it's there to put files in */
        scan_dir(d);
        qsort(files, (size_t)nfiles, sizeof(Entry), cmp_entry);
    }
    scanned[tab] = true;
    if (sel >= nfiles) sel = nfiles ? nfiles - 1 : 0;
}

void files_enter(void) {
    t = 0;
    if (!scanned[tab]) scan();
}

#define VISIBLE 9

static bool is_playing(int i) { return player_active() && !strcmp(player_path(), files[i].path); }

void files_update(void) {
    t += g_dt;
    int d = input_dir();
    if (d == DIR_UP && sel > 0) sel--;
    else if (d == DIR_DOWN && sel < nfiles - 1) sel++;
    if (sel < top) top = sel;
    if (sel >= top + VISIBLE) top = sel - VISIBLE + 1;
    if (input_pressed(BTN_A) && nfiles) app_play(files[sel].path, g_loop);
    if (input_pressed(BTN_B)) player_stop();
    if (input_pressed(BTN_X)) {
        g_loop = !g_loop;
        player_set_loop(g_loop);
        transcode_set_loop(g_loop);   /* a DTS CD rip playing now */
        app_toast(g_loop ? "Files repeat." : "Files play once.");
        app_settings_save();
    }
    if (input_pressed(BTN_L) || input_pressed(BTN_R)) {   /* the other tab, looked at afresh */
        tab = (tab + 1) % TABS;
        scan();
    }
    if (input_pressed(BTN_Y)) app_go(SCR_SPEAKERS);
    if (input_pressed(BTN_START)) app_exit_press();
}

/* a small format tag: DTS, PCM, AC-3, ! */
static void tag(float right, float y, float h, const WavInfo *in, float a) {
    const char *s;
    Color bg, fg = rgba(0x10, 0x14, 0x22, (u8)(255 * a));
    switch (in->err != WAV_OK ? -1 : (int)in->hidden) {
    case HID_IEC_DTS: case HID_RAW_DTS16: case HID_RAW_DTS14: s = in->rate == 44100 ? "DTS-CD" : "DTS"; bg = rgba(0xe8, 0xcf, 0x4a, (u8)(255 * a)); break;
    case HID_NONE: s = "PCM"; bg = rgba(0x9f, 0xc3, 0xff, (u8)(255 * a)); break;
    case -1: s = "!"; bg = rgba(0xff, 0x5c, 0x7c, (u8)(255 * a)); break;
    default: s = "OTHER"; bg = rgba(0xc9, 0xc6, 0xff, (u8)(255 * a)); break;
    }
    if (in->err == WAV_OK && in->rate != 48000 && !transcode_wanted(in)) { s = "RATE"; bg = rgba(0xff, 0x5c, 0x7c, (u8)(255 * a)); }
    float tw = gfx_text_width(FONT_MENU_BOLD, 11, s, -1) + 12;
    float x = gfx_snap_x(right - tw), ty = gfx_snap_y(y + h / 2 - 9);
    gfx_rrect(x, ty, tw, 18, 4, bg);
    ui_text_center(FONT_MENU_BOLD, 11, 0, x + tw / 2, ty, 18, fg, s);
}

static void meter(float x, float y, float w, float v, Color c, float a) {
    float x0 = gfx_snap_x(x), x1 = gfx_snap_x(x + w), y0 = gfx_snap_y(y);
    gfx_rrect(x0, y0, x1 - x0, 8, 4, rgba(0, 0, 0, (u8)(110 * a)));
    if (v <= 0) return;
    float fw = gfx_snap_x(x0 + (x1 - x0) * clamp01(v)) - x0;
    gfx_rrect(x0, y0, fw < 8 ? 8 : fw, 8, 4, c);
}

static void info_row(float x, float y, float w, const char *label, const char *value, float a, Color vc) {
    ui_text(FONT_MENU, 13, 1.2f, x, y, 24, rgba(0xc9, 0xd2, 0xee, (u8)(255 * a)), label);
    ui_text_fit_scroll(FONT_MENU, 13, 1.2f, x + 92, y, w - 92, 24, vc, value);
}

static void mmss(char *out, size_t cap, double s) {
    int v = (int)s;
    snprintf(out, cap, "%d:%02d", v / 60, v % 60);
}

void files_draw(void) {
    float a = ease_out(clamp01(t / 0.2f));
    Color c = rgba(0xee, 0xf1, 0xf6, (u8)(255 * a)), soft = rgba(0xc9, 0xd2, 0xee, (u8)(220 * a));
    Color gold = rgba(0xff, 0xd8, 0x6a, (u8)(255 * a));

    /* ---- the list ---- */
    float lx = UI_X + 20, ly = 22, lw = 300, lh = 338;
    ui_panel(lx, ly, lw, lh, a);
    char count[24];
    snprintf(count, sizeof(count), "%d", nfiles);
    ui_ptitle(lx, ly, lw, tab_name[tab], count, a);
    if (!storage_ok()) {
        ui_text_center(FONT_MENU, 14, 1.2f, lx + lw / 2, ly + 140, 24, soft, "No SD card was found.");
    } else if (nfiles == 0) {
        ui_text_center(FONT_MENU, 14, 1.2f, lx + lw / 2, ly + 120, 24, soft, "No files here yet.");
        ui_text_center(FONT_MENU, 13, 1.2f, lx + lw / 2, ly + 146, 24, soft,
                       tab == TAB_MUSIC ? "Put DTS CD rips and .dts files in the music folder" : "Put them in the app's dts folder");
    }
    for (int k = 0; k < VISIBLE && top + k < nfiles; k++) {
        int i = top + k;
        float y = ly + 40 + k * 31;
        ui_row(lx + 8, y, lw - 16, 29, i == sel, a);
        float nx = lx + 20;
        if (is_playing(i)) {
            float p = 0.75f + 0.25f * sinf(g_time * 5);
            float ty = gfx_snap_y(y + 9);
            gfx_tri(nx, ty, nx, ty + 11, nx + 9, ty + 5.5f, color_alpha(gold, p));
            nx += 16;
        }
        float tagw = 64;
        ui_text_fit_scroll(FONT_MENU, 14, 1.2f, nx, y, lx + lw - 20 - tagw - nx, 29, is_playing(i) ? gold : c, files[i].name);
        tag(lx + lw - 18, y, 29, &files[i].info, a);
    }
    float mx = lx + lw / 2;
    if (top > 0) gfx_tri(mx - 6, ly + 38, mx + 6, ly + 38, mx, ly + 33, soft);
    if (top + VISIBLE < nfiles) { float yb = ly + 40 + VISIBLE * 31 + 1; gfx_tri(mx - 6, yb, mx + 6, yb, mx, yb + 5, soft); }

    /* ---- the stream ---- */
    float rx = lx + lw + 10, ry = ly, rw = UI_X + UI_W - 20 - rx, rh = lh;
    ui_panel(rx, ry, rw, rh, a);
    ui_ptitle(rx, ry, rw, "Stream", NULL, a);
    float ix = rx + 18, iw = rw - 36, y = ry + 42;
    const WavInfo *in = nfiles ? &files[sel].info : NULL;
    char v[96];
    if (in && in->err != WAV_OK) {
        info_row(ix, y, iw, "Format", wavinfo_error_text(in->err), a, rgba(0xff, 0x8c, 0xa4, (u8)(255 * a)));
        y += 24;
    } else if (in) {
        info_row(ix, y, iw, "Format", wavinfo_hidden_name(in->hidden), a, in->hidden == HID_NONE ? c : gold); y += 24;
        if (in->dts_header) {
            if (in->dts_channels) snprintf(v, sizeof(v), "%d.%d  %s", in->dts_channels, in->dts_lfe ? 1 : 0, in->dts_layout);
            else snprintf(v, sizeof(v), "%s", in->dts_layout);
            info_row(ix, y, iw, "Channels", v, a, c); y += 24;
            if (in->dts_kbps) snprintf(v, sizeof(v), "%u kbps", (unsigned)in->dts_kbps);
            else snprintf(v, sizeof(v), "Open");
            info_row(ix, y, iw, "Bit rate", v, a, c); y += 24;
        } else {
            info_row(ix, y, iw, "Channels", "2 (stereo)", a, c); y += 24;
        }
        bool tc = transcode_wanted(in);
        snprintf(v, sizeof(v), tc ? "%.1f%s" : "%.1f kHz%s", in->rate / 1000.0, in->rate == 48000 ? "" : tc ? " to 48 kHz" : "  (can't play)");
        info_row(ix, y, iw, "Rate", v, a, in->rate == 48000 ? c : tc ? gold : rgba(0xff, 0x8c, 0xa4, (u8)(255 * a))); y += 24;
        mmss(v, sizeof(v), in->seconds);
        info_row(ix, y, iw, "Length", v, a, c); y += 24;
        if (in->swapped) { info_row(ix, y, iw, "Note", "Left and right are swapped in the file", a, gold); y += 24; }
    }

    /* playback */
    float py = ry + 196;
    { float x0 = gfx_snap_x(rx + 14), x1 = gfx_snap_x(rx + rw - 14);   /* a 1-pixel line, on whole pixels */
      gfx_rect(x0, gfx_snap_y(py), x1 - x0, gfx_pixel_h(), rgba(255, 255, 255, (u8)(40 * a))); }
    py += 10;
    bool on = player_active();
    ui_text(FONT_MENU_BOLD, 14, 1.2f, ix, py, 24, on ? gold : soft, on ? "Playing" : "Stopped");
    if (on) {
        char t1[16], t2[16];
        double len = 0, pos = player_seconds();
        for (int k = 0; k < TABS; k++)   /* it may be playing from the other tab */
            for (int i = 0; i < counts[k]; i++) if (!strcmp(lists[k][i].path, player_path())) len = lists[k][i].info.seconds;
        if (len > 0) pos = fmod(pos, len);   /* round again when repeating */
        mmss(t1, sizeof(t1), pos);
        mmss(t2, sizeof(t2), len);
        if (len > 0) snprintf(v, sizeof(v), "%s / %s", t1, t2);
        else snprintf(v, sizeof(v), "%s", t1);
        ui_text_right(FONT_MENU, 13, 1.2f, ix + iw, py, 24, c, v);
        meter(ix, py + 28, iw, len > 0 ? (float)(pos / len) : 0, gold, a);
    } else {
        meter(ix, py + 28, iw, 0, gold, a);
    }
    py += 48;
    snprintf(v, sizeof(v), "%u", (unsigned)player_underruns());
    info_row(ix, py, iw, "Gaps", v, a, player_underruns() ? rgba(0xff, 0x8c, 0xa4, (u8)(255 * a)) : c); py += 22;
    info_row(ix, py, iw, "Repeat", g_loop ? "On" : "Off", a, c);

    /* ---- what to expect ---- */
    const char *msg;
    char buf[200];
    bool converting = on && in && transcode_wanted(in) && !strcmp(player_path(), files[sel].path);
    if (!in) msg = tab == TAB_MUSIC ? "Put DTS CD rips (.wav or .aiff) and .dts files in sd:/apps/surroundcube/music."
                                    : "No test files yet. Put .wav files in sd:/apps/surroundcube/dts (the release comes with a set).";
    else if (converting) {
        TranscodeStats st;
        transcode_stats(&st);
        snprintf(buf, sizeof(buf), "Converting to 48 kHz DTS as it plays: %.1f ms per 10.7 ms of sound (%.0f%% of the CPU), worst %.1f ms.",
                 st.avg_ms, st.cpu * 100, st.max_ms);
        msg = buf;
    } else if (on && in->hidden != HID_NONE && in->err == WAV_OK)
        msg = "Your receiver should show DTS now. Static or no DTS light? Carby / GCVideo: Sample Rate Hack off, volume 255.";
    else msg = wavinfo_expect(in);
    app_desc(UI_X + 20, 370, UI_W - 40, 44, msg, a);

    const char *h[] = { "A:Play", "B:Stop", "X:Repeat", "LR:Tab", "Y:Speakers", "ST:Exit" };
    ui_hints(h, 6, a, input_stick_dir());
}
