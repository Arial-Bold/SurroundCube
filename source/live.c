/* live.c - live DTS: mix a sound into 5.1 and encode it to DTS as it plays.
 *
 * This is the part a game (Propeller Arena) would use, kept lean:
 *  - the player's thread asks for one DTS frame (512 samples, 10.7 ms) at a
 *    time and keeps only a few ready, so what you hear follows the game
 *    within about 50 ms;
 *  - the mix is plain float maths, a few dozen operations per sample;
 *  - the encoder is dcaenc built with DCAENC_FAST (a light masking model,
 *    one-instruction multiplies, no 230 KB of psychoacoustic tables),
 *    DCAENC_FLOAT_QMF (the filter banks in paired singles) and
 *    DCAENC_MAX_ABITS 14 (the step size receivers decode cleanly);
 *  - every frame is timed, so the cost is shown on screen, measured on the
 *    console itself.
 *
 * The sound: a propeller plane. The engine is a buzzing sawtooth at 75 to
 * 120 Hz, the propeller a chopped noise at the blade rate, and the
 * subwoofer gets the engine's low end. Each shot from its guns is a crack
 * of filtered noise with a low thump (also in the subwoofer), decaying in
 * about 50 ms. Its place in the room sets how loud
 * it is in each of the five speakers (pairwise constant-power panning, as
 * games do) and how near it sounds. */
#include "live.h"
#include "player.h"
#include "dcaenc/dcaenc.h"
#include <math.h>
#include <string.h>
#ifdef GEKKO
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#else
#include <time.h>
#endif

#define RATE 48000.0f
#define FRAME 512
#define AHEAD 4            /* DTS frames kept ready: about 43 ms */
#define BITRATE 1509750    /* the full DTS rate; frames are padded to 2048 bytes */

enum { S_FL, S_C, S_FR, S_SR, S_SL, S_LFE, S_N };   /* the order the screen uses */

static dcaenc_context enc;
static volatile bool on;

/* set by the main thread, read by the player's thread */
static volatile float want_x, want_y = -0.6f, want_throttle;
static volatile uint32_t shots_wanted;
static uint32_t shots_done;
static float shot_env, thump_env, thump_phase, shot_lp, shot_hp;   /* the gun's voice */

/* the mix's own state (player's thread only) */
static float cur_gain[S_N];
static float cur_freq = 75.0f, cur_amp;
static float saw_phase, saw_lp, blade_phase, noise_lp, lfe_lp;
static uint32_t noise_seed = 1;
static float level_out[S_N];   /* for the screen */

/* timing */
#define STAT_N 94   /* one second of frames */
static float frame_ms[STAT_N];
static uint32_t frame_count;

static double now_ms(void) {
#ifdef GEKKO
    return ticks_to_microsecs(gettime()) / 1000.0;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
#endif
}

/* Speaker gains for a point in the room. The five main speakers sit on a
 * circle at these angles (0 = straight ahead, positive = to the right); the
 * sound pans between the two either side of it. Close to you it spreads
 * over all five; further away it gets quieter. */
static void pan(float x, float y, float g[S_N]) {
    static const float angle[5] = { -30, 0, 30, 110, 250 };   /* FL C FR SR SL, in ring order */
    static const int spk[5] = { S_FL, S_C, S_FR, S_SR, S_SL };
    float d = sqrtf(x * x + y * y);
    float a = atan2f(x, -y) * (180.0f / (float)M_PI);   /* -180..180 */
    if (a < -30) a += 360;                                /* -30..330, so SL (250) follows SR */
    for (int i = 0; i < S_N; i++) g[i] = 0;
    int i0 = 4, i1 = 0;   /* default: between SL (250) and FL (330, i.e. -30) */
    float t = (a - 250) / 80;
    for (int i = 0; i < 4; i++)
        if (a >= angle[i] && a < angle[i + 1]) {
            i0 = i;
            i1 = i + 1;
            t = (a - angle[i]) / (angle[i + 1] - angle[i]);
            break;
        }
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    g[spk[i0]] = cosf(t * (float)M_PI / 2);
    g[spk[i1]] = sinf(t * (float)M_PI / 2);
    /* near the middle: blend towards all five equally */
    float spread = d < 0.3f ? 1 - d / 0.3f : 0;
    for (int i = 0; i < 5; i++) g[spk[i]] = g[spk[i]] * (1 - spread) + 0.447f * spread;
    /* distance: full level within 0.4, then quieter */
    float near = d < 0.4f ? 1 : 0.4f / d;
    for (int i = 0; i < 5; i++) g[spk[i]] *= 0.35f + 0.65f * near;
    g[S_LFE] = 1;   /* the subwoofer isn't placed */
}

static inline float limit(float v) {
    return v > 0.98f ? 0.98f : v < -0.98f ? -0.98f : v;
}

/* One DTS frame: mix 512 samples of 5.1 and encode them. dst gets 512
 * stereo frames of .wav-style samples (the DTS frame, then zeros). */
static void make_frame(uint8_t *dst) {
    /* mixed straight into the encoder's input, one plane per channel: C, L, R, SL, SR, LFE */
    float *pc = dcaenc_input_f32(enc, 0), *pl = dcaenc_input_f32(enc, 1), *pr = dcaenc_input_f32(enc, 2);
    float *psl = dcaenc_input_f32(enc, 3), *psr = dcaenc_input_f32(enc, 4), *plfe = dcaenc_input_f32(enc, 5);
    float tgt[S_N];
    float x = want_x, y = want_y, th = want_throttle;
    pan(x, y, tgt);
    float tgt_freq = 75.0f + 45.0f * th;
    float tgt_amp = 0.22f + 0.28f * th;

    /* parameters glide across the frame, so nothing clicks */
    float g[S_N], dg[S_N];
    for (int i = 0; i < S_N; i++) { g[i] = cur_gain[i]; dg[i] = (tgt[i] - g[i]) / FRAME; }
    float amp = cur_amp, damp = (tgt_amp - amp) / FRAME;
    float freq = cur_freq, dfreq = (tgt_freq - freq) / FRAME;
    const float saw_k = 1 - expf(-2 * (float)M_PI * 1400 / RATE);
    const float noise_k = 1 - expf(-2 * (float)M_PI * 900 / RATE);
    const float lfe_k = 1 - expf(-2 * (float)M_PI * 90 / RATE);
    float lfe_level = 0.5f + 0.5f * th;
    /* a shot fired since the last frame starts at this frame's start */
    if (shots_done != shots_wanted) {
        shots_done = shots_wanted;
        shot_env = 1;
        thump_env = 1;
        thump_phase = 0;
    }
    const float shot_decay = expf(-1 / (0.018f * RATE)), thump_decay = expf(-1 / (0.045f * RATE));
    const float crack_k = 1 - expf(-2 * (float)M_PI * 3500 / RATE), crack_hp_k = 1 - expf(-2 * (float)M_PI * 400 / RATE);

    for (int n = 0; n < FRAME; n++) {
        /* engine: a sawtooth, softened */
        saw_phase += freq / RATE;
        if (saw_phase >= 1) saw_phase -= 1;
        saw_lp += saw_k * ((2 * saw_phase - 1) - saw_lp);
        /* propeller: noise chopped at the blade rate (two blades, half engine speed each) */
        blade_phase += freq * 0.5f / RATE;
        if (blade_phase >= 1) blade_phase -= 1;
        noise_seed = noise_seed * 1664525u + 1013904223u;
        float noise = (int32_t)noise_seed * (1.0f / 2147483648.0f);
        noise_lp += noise_k * (noise - noise_lp);
        float chop = 0.5f + 0.5f * sinf(2 * (float)M_PI * blade_phase);
        float s = 0.6f * saw_lp + 1.6f * noise_lp * chop * chop;
        lfe_lp += lfe_k * (saw_lp - lfe_lp);

        /* the gun: band-limited noise crack plus a falling low thump */
        float gun = 0, thump = 0;
        if (shot_env > 0.0005f || thump_env > 0.0005f) {
            shot_lp += crack_k * (noise - shot_lp);
            shot_hp += crack_hp_k * (shot_lp - shot_hp);
            gun = (shot_lp - shot_hp) * 2.6f * shot_env;
            thump_phase += (70.0f + 90.0f * thump_env) / RATE;
            if (thump_phase >= 1) thump_phase -= 1;
            thump = sinf(2 * (float)M_PI * thump_phase) * thump_env * 0.55f;
            gun += thump;
            shot_env *= shot_decay;
            thump_env *= thump_decay;
        }

        float v = s * amp + gun * (0.55f + 0.45f * amp / 0.5f);
        pc[n] = limit(v * g[S_C]);
        pl[n] = limit(v * g[S_FL]);
        pr[n] = limit(v * g[S_FR]);
        psl[n] = limit(v * g[S_SL]);
        psr[n] = limit(v * g[S_SR]);
        plfe[n] = limit(lfe_lp * amp * lfe_level * 1.5f + thump * 0.8f);

        for (int i = 0; i < S_N; i++) g[i] += dg[i];
        amp += damp;
        freq += dfreq;
    }
    for (int i = 0; i < S_N; i++) cur_gain[i] = tgt[i];
    cur_amp = tgt_amp;
    cur_freq = tgt_freq;
    /* for the screen: how much of the plane each speaker carries, brighter with throttle */
    for (int i = 0; i < S_N; i++) level_out[i] = (i == S_LFE ? lfe_level * 0.8f : tgt[i]) * (0.75f + 0.25f * th);

    int n = dcaenc_convert_f32(enc, dst);
    if (n < 2048) memset(dst + n, 0, (size_t)(2048 - n));
}

static uint32_t fill(uint8_t *dst, uint32_t frames) {
    uint32_t done = 0;
    while (done + FRAME <= frames) {
        double t0 = now_ms();
        make_frame(dst + done * 4);
        frame_ms[frame_count % STAT_N] = (float)(now_ms() - t0);
        frame_count++;
        done += FRAME;
    }
    return done;
}

bool live_start(void) {
    live_stop();
    enc = dcaenc_create(48000, DCAENC_CHANNELS_3FRONT_2REAR, BITRATE, DCAENC_FLAG_LFE);
    if (!enc || dcaenc_output_size(enc) > 2048) return false;
    memset(cur_gain, 0, sizeof(cur_gain));
    cur_amp = 0;
    frame_count = 0;
    memset(frame_ms, 0, sizeof(frame_ms));
    on = player_start_live(fill, AHEAD);
    return on;
}

void live_stop(void) {
    if (on) { player_stop(); on = false; }
    if (enc) { dcaenc_destroy(enc, NULL); enc = NULL; }
}

bool live_running(void) { return on && player_active(); }

void live_fire(void) { shots_wanted = shots_wanted + 1; }

void live_set_plane(float x, float y, float throttle) {
    want_x = x;
    want_y = y;
    want_throttle = throttle < 0 ? 0 : throttle > 1 ? 1 : throttle;
}

void live_levels(float out[6]) {
    for (int i = 0; i < S_N; i++) out[i] = on ? level_out[i] : 0;
}

void live_stats(LiveStats *s) {
    uint32_t n = frame_count < STAT_N ? frame_count : STAT_N;
    float sum = 0, mx = 0;
    for (uint32_t i = 0; i < n; i++) { sum += frame_ms[i]; if (frame_ms[i] > mx) mx = frame_ms[i]; }
    s->frames = frame_count;
    s->avg_ms = n ? sum / n : 0;
    s->max_ms = mx;
    s->cpu = s->avg_ms / (FRAME / RATE * 1000);
}
