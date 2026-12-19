/* speakers.c - the Speaker Test screen: a room seen from above, with the TV
 * at the top and the six speakers of a 5.1 system around the seat. Each
 * speaker has its own DTS file (a voice saying the speaker's name, in that
 * channel only; a rumble for the subwoofer), so
 * a wrongly wired or misplaced speaker shows up straight away. Auto goes
 * round them in the order receivers' own test tones use. */
#include "app.h"
#include "player.h"
#include "storage.h"
#include "gfx.h"
#include "ui.h"
#include "input.h"
#include "m3d.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *file, *name, *help;
    float x, y;          /* in the room, 0..1 */
    int up, down, left, right;   /* the neighbour each way, or -1 */
} Speaker;

enum { SP_FL, SP_C, SP_FR, SP_SR, SP_SL, SP_LFE, SP_N };
static const Speaker sp[SP_N] = {
    [SP_FL] = { "FL", "Front Left", "Front Left: the voice should come from the front left speaker only.", 0.20f, 0.22f, -1, SP_SL, -1, SP_LFE },
    [SP_C] = { "C", "Center", "Center: the voice should come from the center speaker by the TV.", 0.50f, 0.16f, -1, -1, SP_LFE, SP_FR },
    [SP_FR] = { "FR", "Front Right", "Front Right: the voice should come from the front right speaker only.", 0.80f, 0.22f, -1, SP_SR, SP_C, -1 },
    [SP_SR] = { "SR", "Surround Right", "Surround Right: the voice should come from beside or behind you, right.", 0.88f, 0.78f, SP_FR, -1, SP_SL, -1 },
    [SP_SL] = { "SL", "Surround Left", "Surround Left: the voice should come from beside or behind you, left.", 0.12f, 0.78f, SP_FL, -1, -1, SP_SR },
    [SP_LFE] = { "LFE", "Subwoofer", "Subwoofer: a deep rumble (a subwoofer can't carry a voice).", 0.35f, 0.42f, -1, SP_SL, SP_FL, SP_C },
};
static const int auto_order[SP_N] = { SP_FL, SP_C, SP_FR, SP_SR, SP_SL, SP_LFE };

static int sel, playing = -1;
static bool autoplay;
static int auto_k;
static float auto_t, t;
static char dir[300];
static bool found;

static void find_files(void) {
    char p[340];
    snprintf(dir, sizeof(dir), "%s/" SPEAKER_SUBDIR, storage_dir());
    snprintf(p, sizeof(p), "%s/FL.wav", dir);
    found = storage_ok() && storage_is_file(p);
}

static void play(int i) {
    char p[340];
    snprintf(p, sizeof(p), "%s/%s.wav", dir, sp[i].file);
    if (!storage_is_file(p)) { player_stop(); playing = -1; app_toast("That speaker's file is missing."); return; }
    playing = app_play(p, true) ? i : -1;
}

static void stop(void) { player_stop(); playing = -1; autoplay = false; }

void speakers_enter(void) {
    t = 0;
    playing = -1;
    autoplay = false;
    find_files();
}
void speakers_leave(void) { stop(); }

void speakers_update(void) {
    t += g_dt;
    if (playing >= 0 && !player_active()) playing = -1;
    int d = input_dir(), n = -1;
    if (d == DIR_UP) n = sp[sel].up;
    else if (d == DIR_DOWN) n = sp[sel].down;
    else if (d == DIR_LEFT) n = sp[sel].left;
    else if (d == DIR_RIGHT) n = sp[sel].right;
    if (n >= 0) {
        sel = n;
        if (playing >= 0 && !autoplay) play(sel);   /* keeps playing as you move */
    }
    if (found && input_pressed(BTN_A)) { autoplay = false; play(sel); }
    if (input_pressed(BTN_B)) stop();
    if (found && input_pressed(BTN_X)) {
        autoplay = !autoplay;
        if (autoplay) { auto_k = 0; auto_t = 0; sel = auto_order[0]; play(sel); }
        else stop();
    }
    if (autoplay) {
        auto_t += g_dt;
        if (auto_t >= 4.0f) {   /* four pulses each, like a receiver's test tone */
            auto_t = 0;
            auto_k = (auto_k + 1) % SP_N;
            sel = auto_order[auto_k];
            play(sel);
        }
    }
    if (input_pressed(BTN_Y)) app_go(SCR_LIVE);
    if (input_pressed(BTN_START)) app_exit_press();
}

/* a speaker seen from the front: a rounded cabinet with a cone. glow 0..1:
 * how strongly it's playing (rings spread out from it when it's loud). */
static void cabinet(float cx, float cy, bool sub, float glow, bool chosen, float a) {
    bool on = glow > 0.05f;
    float w = sub ? 58 : 46, h = sub ? 50 : 62;
    float x = gfx_snap_x(cx - w / 2), y = gfx_snap_y(cy - h / 2);
    if (on) {
        /* sound rings spreading out */
        for (int k = 0; k < 3; k++) {
            float ph = fmodf(g_time * 1.1f + k / 3.0f, 1.0f);
            float r = 34 + ph * 46;
            gfx_ring(cx, cy, r, 2, 0, 2 * (float)M_PI, rgba(0xff, 0xd8, 0x6a, (u8)(150 * (1 - ph) * clamp01(glow) * a)));
        }
    }
    gfx_shadow(x, y, w, h, 8, 8, rgba(0, 0, 0, (u8)(120 * a)));
    Color top = on ? rgba(0x4a, 0x56, 0x8a, (u8)(255 * a)) : rgba(0x34, 0x3c, 0x5c, (u8)(255 * a));
    Color bot = on ? rgba(0x22, 0x28, 0x4a, (u8)(255 * a)) : rgba(0x16, 0x1a, 0x2c, (u8)(255 * a));
    gfx_rrect_vgrad(x, y, w, h, 8, top, bot);
    gfx_rrect_outline(x, y, w, h, 8, 1, rgba(0xc9, 0xd2, 0xee, (u8)(90 * a)));
    Color cone = color_lerp(rgba(0x9f, 0xab, 0xd6, (u8)(230 * a)), rgba(0xff, 0xd8, 0x6a, (u8)(255 * a)), clamp01(glow * 1.5f));
    if (sub) {
        gfx_circle(cx, cy, 17, rgba(0x0c, 0x0e, 0x18, (u8)(255 * a)));
        gfx_ring(cx, cy, 17, 2, 0, 2 * (float)M_PI, cone);
        gfx_circle(cx, cy, 6, cone);
    } else {
        gfx_circle(cx, y + 15, 6, rgba(0x0c, 0x0e, 0x18, (u8)(255 * a)));
        gfx_ring(cx, y + 15, 6, 1.5f, 0, 2 * (float)M_PI, cone);
        gfx_circle(cx, y + 40, 13, rgba(0x0c, 0x0e, 0x18, (u8)(255 * a)));
        gfx_ring(cx, y + 40, 13, 2, 0, 2 * (float)M_PI, cone);
        gfx_circle(cx, y + 40, 4, cone);
    }
    if (chosen) {   /* a gold outline on whole pixels, gently pulsing */
        float p = 0.7f + 0.3f * sinf(g_time * 4);
        gfx_rrect_outline(x - 5, y - 5, w + 10, h + 10, 12, 2, rgba(0xff, 0xd8, 0x6a, (u8)(255 * p * a)));
    }
}

/* The room for the Speaker Test and Live screens: the TV at the top, your
 * seat, and the six speakers with their names, each glowing as loudly as
 * it plays (glow 0..1), the chosen one framed in gold (-1 for none). */
void room_draw(float px, float py, float pw, float ph, const float glow[6], int chosen, RoomGeom *out, float a) {
    Color c = rgba(0xee, 0xf1, 0xf6, (u8)(255 * a)), soft = rgba(0xc9, 0xd2, 0xee, (u8)(220 * a));
    Color gold = rgba(0xff, 0xd8, 0x6a, (u8)(255 * a));
    float rx = px + 24, ry = py + 44, rw = pw - 48, rh = ph - 58;
    gfx_rrect(gfx_snap_x(rx), gfx_snap_y(ry), gfx_snap_x(rx + rw) - gfx_snap_x(rx), gfx_snap_y(ry + rh) - gfx_snap_y(ry), 10,
              rgba(0, 0, 0, (u8)(70 * a)));
    /* the TV along the front wall */
    float tvw = 150, tvx = gfx_snap_x(rx + rw / 2 - tvw / 2), tvy = gfx_snap_y(ry + 6);
    gfx_rrect(tvx, tvy, tvw, 6, 3, rgba(0x9f, 0xab, 0xd6, (u8)(200 * a)));
    ui_text_center(FONT_MENU_BOLD, 11, 1.5f, rx + rw / 2, tvy + 8, 16, soft, "TV");
    /* your seat */
    float sx = rx + rw * 0.5f, sy = ry + rh * 0.70f;
    gfx_rrect(gfx_snap_x(sx - 34), gfx_snap_y(sy - 16), 68, 32, 10, rgba(0x2a, 0x6e, 0x8c, (u8)(200 * a)));
    gfx_rrect_outline(gfx_snap_x(sx - 34), gfx_snap_y(sy - 16), 68, 32, 10, 1, rgba(0x9f, 0xe0, 0xff, (u8)(120 * a)));
    ui_text_center(FONT_MENU_BOLD, 12, 1.2f, sx, gfx_snap_y(sy - 16), 32, c, "You");

    for (int i = 0; i < SP_N; i++) {
        float cx = rx + rw * sp[i].x, cy = ry + rh * sp[i].y;
        bool on = glow[i] > 0.5f;
        /* a faint line from a loud speaker to the seat */
        if (on) gfx_line(cx, cy, sx, sy, 2, rgba(0xff, 0xd8, 0x6a, (u8)(70 * clamp01(glow[i]) * a)));
        cabinet(cx, cy, i == SP_LFE, glow[i], i == chosen, a);
        float ly = cy + (i == SP_LFE ? 25 : 31) + 10;
        ui_text_center(FONT_MENU, 13, 1.2f, cx, ly, 20, on ? gold : c, sp[i].name);
    }
    if (out) { out->x = rx; out->y = ry; out->w = rw; out->h = rh; out->seat_x = sx; out->seat_y = sy; }
}

void speakers_draw(void) {
    float a = ease_out(clamp01(t / 0.2f));
    float px = UI_X + 20, py = 22, pw = UI_W - 40, ph = 338;
    ui_panel(px, py, pw, ph, a);
    ui_ptitle(px, py, pw, "Speaker Test", autoplay ? "Auto" : "DTS 5.1", a);

    float glow[SP_N];
    for (int i = 0; i < SP_N; i++) glow[i] = i == playing ? 1.0f : 0.0f;
    room_draw(px, py, pw, ph, glow, sel, NULL, a);

    if (!found) ui_message("Speaker files not found",
                           "Copy the whole surroundcube folder from the release to sd:/apps, "
                           "speakers folder included.", a);

    const char *msg = sp[sel].help;
    char buf[240];
    if (playing == sel) {
        snprintf(buf, sizeof(buf), "%s Wrong spot? Check its wire and the receiver's speaker setup.", sp[sel].help);
        msg = buf;
    } else if (playing < 0) {
        snprintf(buf, sizeof(buf), "%s Press A to play it, or X to go round them all.", sp[sel].help);
        msg = buf;
    }
    app_desc(UI_X + 20, 370, UI_W - 40, 44, msg, a);

    const char *h[] = { "A:Play", "B:Stop", "X:Auto", "Y:Live", "ST:Exit" };
    ui_hints(h, 5, a, input_stick_dir());
}
