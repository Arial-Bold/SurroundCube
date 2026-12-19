/* livescreen.c - the Live screen: fly a propeller plane around the room
 * with the control stick and fire its guns with R, while the GameCube mixes
 * it into 5.1 and encodes it to DTS as it plays (live.c). The speakers glow as loudly as they play,
 * and the bar at the bottom shows what the encoding costs, measured on the
 * console. Left alone for a few seconds, the plane circles the room. */
#include "app.h"
#include "live.h"
#include "player.h"
#include "gfx.h"
#include "ui.h"
#include "input.h"
#include "m3d.h"
#include <math.h>
#include <stdio.h>

static float t;
static float px_, py_ = -0.6f;          /* the plane, in the room's -1..1 units */
static float vx, vy;
static float heading;                   /* degrees, 0 = towards the TV */
static float idle = 10;                 /* seconds since the stick was last used */
static float orbit;                     /* the autopilot's angle */
static float throttle;
static bool failed;
static float fire_wait;                 /* seconds until the guns can fire again */

/* tracers: short-lived bullets flying from the nose */
#define BULLETS 24
typedef struct { float x, y, vx, vy, life; } Bullet;
static Bullet bullets[BULLETS];

void live_enter(void) {
    t = 0;
    idle = 10;
    failed = !live_start();
    if (failed) app_toast("The live encoder couldn't start.");
}

void live_leave(void) { live_stop(); }

void live_update(void) {
    t += g_dt;
    float sx = input_stick_x(), sy = input_stick_y();
    if (fabsf(sx) > 0.05f || fabsf(sy) > 0.05f) idle = 0;
    else idle += g_dt;

    float tx = px_, ty = py_;
    if (idle < 3) {
        /* the stick flies it: speed up to 1.2 room-widths a second */
        vx += (sx * 1.2f - vx) * clamp01(g_dt * 6);
        vy += (sy * 1.2f - vy) * clamp01(g_dt * 6);
        tx = px_ + vx * g_dt;
        ty = py_ + vy * g_dt;
        orbit = atan2f(tx, -ty);   /* the autopilot picks up from here */
    } else {
        /* autopilot: once round the room every 10 seconds */
        orbit += g_dt * 2 * (float)M_PI / 10;
        float wx = 0.85f * sinf(orbit), wy = -0.85f * cosf(orbit);
        tx = px_ + (wx - px_) * clamp01(g_dt * 2);
        ty = py_ + (wy - py_) * clamp01(g_dt * 2);
        vx = (tx - px_) / (g_dt > 0 ? g_dt : 1);
        vy = (ty - py_) / (g_dt > 0 ? g_dt : 1);
    }
    /* stay inside the room */
    float d = sqrtf(tx * tx + ty * ty);
    if (d > 1) { tx /= d; ty /= d; }
    if (fabsf(tx - px_) + fabsf(ty - py_) > 0.0005f)
        heading = atan2f(tx - px_, -(ty - py_)) * (180 / (float)M_PI);
    px_ = tx;
    py_ = ty;

    /* throttle: A */
    float want = input_held(BTN_A) ? 1 : 0;
    throttle += (want - throttle) * clamp01(g_dt * 3);
    live_set_plane(px_, py_, throttle);

    /* the guns: R, about 12 rounds a second while held */
    fire_wait -= g_dt;
    bool trigger = input_held(BTN_R) || input_trigger_r() > 0.6f;
    if (trigger && fire_wait <= 0 && live_running()) {
        fire_wait = 0.08f;
        live_fire();
        float h = heading * (float)M_PI / 180;
        for (int i = 0; i < BULLETS; i++)
            if (bullets[i].life <= 0) {
                bullets[i] = (Bullet){ px_ + sinf(h) * 0.06f, py_ - cosf(h) * 0.06f, sinf(h) * 2.6f + vx, -cosf(h) * 2.6f + vy, 0.5f };
                break;
            }
    }
    for (int i = 0; i < BULLETS; i++)
        if (bullets[i].life > 0) {
            bullets[i].x += bullets[i].vx * g_dt;
            bullets[i].y += bullets[i].vy * g_dt;
            bullets[i].life -= g_dt;
        }

    if (input_pressed(BTN_B)) {
        if (live_running()) live_stop();
        else failed = !live_start();
    }
    if (input_pressed(BTN_Y)) app_go(SCR_FILES);
    if (input_pressed(BTN_START)) app_exit_press();
}

/* the plane from above, nose along `heading`, its propeller turning */
static void plane(float cx, float cy, float a) {
    float h = heading * (float)M_PI / 180, ch = cosf(h), sh = sinf(h);
    /* points in the plane's own frame (y forward), turned and moved into place */
#define P(px, py) (cx + (px) * ch + (py) * sh), (cy + (px) * sh - (py) * ch)
    Color body = rgba(0xee, 0xf1, 0xf6, (u8)(255 * a)), wing = rgba(0xc9, 0xd2, 0xee, (u8)(255 * a));
    Color gold = rgba(0xff, 0xd8, 0x6a, (u8)(255 * a));
    gfx_shadow(cx - 18, cy - 14, 36, 28, 14, 8, rgba(0, 0, 0, (u8)(90 * a)));
    float wings[8] = { P(-20, 4), P(20, 4), P(20, -3), P(-20, -3) };
    gfx_quad(wings, wing);
    float tail[8] = { P(-8, -13), P(8, -13), P(8, -17), P(-8, -17) };
    gfx_quad(tail, wing);
    float fus[8] = { P(-3.5f, 14), P(3.5f, 14), P(2.5f, -16), P(-2.5f, -16) };
    gfx_quad(fus, body);
    /* the propeller: a spinning blade across the nose */
    float spin = g_time * 40;
    float bx = cosf(spin) * 9, nose_x = cx + 15 * sh, nose_y = cy - 15 * ch;
    gfx_line(nose_x - bx * ch, nose_y - bx * sh, nose_x + bx * ch, nose_y + bx * sh, 2, gold);
    gfx_circle(nose_x, nose_y, 2.5f, gold);
#undef P
}

void live_draw(void) {
    float a = ease_out(clamp01(t / 0.2f));
    float px = UI_X + 20, py = 22, pw = UI_W - 40, ph = 338;
    ui_panel(px, py, pw, ph, a);
    ui_ptitle(px, py, pw, "Live DTS", live_running() ? "Encoding on the GameCube" : "Stopped", a);

    float lv[6];
    live_levels(lv);
    RoomGeom r;
    room_draw(px, py, pw, ph, lv, -1, &r, a);

    /* the room's -1..1 square mapped around your seat */
#define MAPX(u) (r.seat_x + (u) * r.w * 0.40f)
#define MAPY(v_) ((v_) < 0 ? r.seat_y + (v_) * (r.seat_y - r.y - 24) : r.seat_y + (v_) * (r.y + r.h - r.seat_y - 16))
    gfx_set_clip(r.x, r.y, r.w, r.h);
    for (int i = 0; i < BULLETS; i++) {
        const Bullet *b = &bullets[i];
        if (b->life <= 0) continue;
        float sp = sqrtf(b->vx * b->vx + b->vy * b->vy), dx = b->vx / sp, dy = b->vy / sp;
        float x1 = MAPX(b->x), y1 = MAPY(b->y), x0 = MAPX(b->x - dx * 0.07f), y0 = MAPY(b->y - dy * 0.07f);
        gfx_line(x0, y0, x1, y1, 2.5f, rgba(0xff, 0xe8, 0x8a, (u8)(255 * clamp01(b->life * 4) * a)));
    }
    gfx_clear_clip();
    plane(MAPX(px_), MAPY(py_), a);
    if (fire_wait > 0.05f) {   /* a muzzle flash at the nose, just after each shot */
        float h = heading * (float)M_PI / 180;
        gfx_circle(MAPX(px_) + 19 * sinf(h), MAPY(py_) - 19 * cosf(h), 4, rgba(0xff, 0xf0, 0xb0, (u8)(220 * a)));
    }
#undef MAPX
#undef MAPY

    /* the cost, measured on the console */
    char msg[200];
    if (failed) {
        snprintf(msg, sizeof(msg), "The live encoder couldn't start. Press B to try again.");
    } else if (!live_running()) {
        snprintf(msg, sizeof(msg), "Stopped. Press B to start encoding again.");
    } else {
        LiveStats s;
        live_stats(&s);
        if (s.frames < 10)
            snprintf(msg, sizeof(msg), "Starting... Fly the plane with the stick, A for throttle, R to fire.");
        else
            snprintf(msg, sizeof(msg), "Mixing + encoding: %.2f ms per 10.7 ms of sound (%.0f%% of the CPU), worst %.2f ms. "
                     "Gaps: %u. Stick: fly, A: throttle, R: fire.",
                     s.avg_ms, s.cpu * 100, s.max_ms, (unsigned)player_underruns());
    }
    app_desc(UI_X + 20, 370, UI_W - 40, 44, msg, a);

    const char *h[] = { "S:Fly", "A:Throttle", "R:Fire", "B:Stop", "Y:Files", "ST:Exit" };
    ui_hints(h, 6, a, input_stick_dir());
}
