/* transcode.c - DTS CD rips (44.1 kHz) to 48 kHz DTS as they play.
 *
 *   .wav samples -> DTS bitstream (14- or 16-bit words, unpacked)
 *   -> frames -> dcadec (core only) -> six channels at 44.1 kHz
 *   -> polyphase resampler (x160/147) -> six channels at 48 kHz
 *   -> dcaenc (fast build) -> one DTS frame per 512 samples, padded
 *
 * The resampler is a windowed-sinc filter with 160 phases of 24 taps
 * (cutoff 20 kHz, about 80 dB stop band), 24 multiply-adds per sample. */
#include "transcode.h"
#include "dcadec/dca_context.h"
#include "dcaenc/dcaenc.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef GEKKO
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#else
#include <time.h>
#endif

#define CH 6
#define UP 160
#define DOWN 147
#define TAPS 24
#define OUT_FRAME 512
#define FIFO_LEN 4096               /* 48 kHz samples per channel waiting for the encoder */

static FILE *file;
static WavInfo info;
static bool open_, loop_on, bits14;
static uint32_t words_left;         /* 16-bit words left in this pass through the data */

/* the DTS bitstream as bytes, big-endian */
static uint8_t sbuf[32768];
static uint32_t spos, slen;
static uint32_t acc, nacc;          /* 14-bit unpacking */

static struct dcadec_context *dec;
static dcaenc_context enc;
static uint8_t frame[16384 + 16] __attribute__((aligned(4)));

static float *phase_tab;            /* [UP][TAPS] */
static float hist[CH][TAPS * 2];    /* the last input samples of each channel, twice (no wrapping) */
static uint32_t hpos;               /* where the next input sample goes */
static uint32_t in_count;           /* input samples taken since the start */
/* the next output sample's time in input samples: out_int + out_frac / UP
 * (kept apart: a 64-bit divide is a slow library call on the GameCube) */
static uint32_t out_int, out_frac;
static float fifo[CH][FIFO_LEN];
static uint32_t fifo_n;
static double played;              /* seconds of source decoded */

static uint32_t errors;
#define STAT_N 94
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

bool transcode_wanted(const WavInfo *in) {
    return in->err == WAV_OK && !in->dts_file && in->rate == 44100 &&
           (in->hidden == HID_RAW_DTS14 || in->hidden == HID_RAW_DTS16) && !in->swapped;
}

static void build_filter(void) {
    if (phase_tab) return;
    phase_tab = malloc(sizeof(float) * UP * TAPS);
    /* prototype at UP x 44.1 kHz: cutoff 20 kHz, Kaiser window (beta 8) */
    const int n = UP * TAPS;
    const double fc = 20000.0 / (44100.0 * UP), beta = 8.0;
    double i0b = 0;
    for (int k = 0; k < 30; k++) { double t = pow(beta / 2, k) / tgamma(k + 1); i0b += t * t; }
    for (int i = 0; i < n; i++) {
        double x = i - (n - 1) / 2.0;
        double s = x == 0 ? 2 * fc : sin(2 * M_PI * fc * x) / (M_PI * x);
        double r = 2.0 * i / (n - 1) - 1, a = beta * sqrt(1 - r * r), i0 = 0;
        for (int k = 0; k < 30; k++) { double t = pow(a / 2, k) / tgamma(k + 1); i0 += t * t; }
        double h = s * i0 / i0b * UP;
        /* phase p, tap t: prototype index t * UP + p; tap 0 meets the newest sample */
        int p = i % UP, t = i / UP;
        phase_tab[p * TAPS + (TAPS - 1 - t)] = (float)h;
    }
}

/* --------------------------------------------------------- the bitstream */

static bool refill(uint32_t need) {
    if (slen - spos >= need) return true;
    memmove(sbuf, sbuf + spos, slen - spos);
    slen -= spos;
    spos = 0;
    uint8_t w[4096];
    while (slen + 4 <= sizeof(sbuf) && slen - spos < need + 4096) {
        uint32_t want = 2048;
        if (want > words_left) want = words_left;
        if (!want) break;
        size_t n = fread(w, 2, want, file);
        if (!n) { words_left = 0; break; }
        words_left -= (uint32_t)n;
        for (size_t i = 0; i < n; i++) {
            /* a sample: little-endian in a .wav or AIFF-C "sowt", big-endian in AIFF */
            uint16_t v = info.be_samples ? (uint16_t)(w[2 * i] << 8 | w[2 * i + 1]) : (uint16_t)(w[2 * i + 1] << 8 | w[2 * i]);
            if (info.little_endian_payload) v = (uint16_t)(v << 8 | v >> 8);
            if (bits14) {
                acc = acc << 14 | (v & 0x3FFF);
                nacc += 14;
                while (nacc >= 8) { nacc -= 8; sbuf[slen++] = (uint8_t)(acc >> nacc); }
                acc &= (1u << nacc) - 1;
            } else {
                sbuf[slen++] = (uint8_t)(v >> 8);
                sbuf[slen++] = (uint8_t)v;
            }
        }
    }
    return slen - spos >= need;
}

static void rewind_data(void) {
    fseek(file, (long)info.data_off, SEEK_SET);
    words_left = info.data_len / 2;
    spos = slen = 0;
    acc = nacc = 0;
}

/* The next DTS frame's bytes, or 0 at the end. */
static uint32_t next_frame(void) {
    for (;;) {
        while (refill(12)) {
            const uint8_t *h = sbuf + spos;
            if (h[0] == 0x7F && h[1] == 0xFE && h[2] == 0x80 && h[3] == 0x01) {
                uint32_t size = ((uint32_t)(h[5] & 3) << 12 | (uint32_t)h[6] << 4 | h[7] >> 4) + 1;
                /* Some rips' headers are a byte or two off (3585 for frames 3584
                 * apart): if the next sync word is within a few bytes of where
                 * this frame should end, it ends there. */
                if (size >= 96 && size <= 16384 && refill(size + 8)) {
                    for (uint32_t k = size > 8 ? size - 8 : 0; k <= size + 4 && spos + k + 4 <= slen; k++) {
                        const uint8_t *q = sbuf + spos + k;
                        if (k > 0 && q[0] == 0x7F && q[1] == 0xFE && q[2] == 0x80 && q[3] == 0x01) { size = k; break; }
                    }
                }
                if (size >= 96 && size <= 16384 && refill(size)) {
                    memcpy(frame, sbuf + spos, size);
                    memset(frame + size, 0, 16);
                    spos += size;
                    return size;
                }
            }
            spos++;   /* lost sync: look one byte on */
        }
        if (!loop_on) return 0;
        rewind_data();
        played = 0;
        if (!refill(12)) return 0;
    }
}

/* ---------------------------------------------------------- decode + resample */

/* Decodes one frame into the FIFO at 48 kHz. False at the end. */
static bool decode_more(void) {
    uint32_t size = next_frame();
    if (!size) return false;
    int **planes = NULL, n = 0, mask = 0, rate = 0, bits = 0;
    if (dcadec_context_parse(dec, frame, size) < 0 ||
        dcadec_context_filter(dec, &planes, &n, &mask, &rate, &bits, NULL) < 0 || n <= 0) {
        errors++;
        n = 1024;   /* a frame of silence keeps the timing */
        planes = NULL;
    }
    /* native order is C L R Ls Rs LFE (by mask bit), the encoder's order too */
    const int *src[CH] = { 0 };
    if (planes) {
        int k = 0;
        for (int bit = 0; bit < 32 && k < 16; bit++) {
            if (!(mask & (1 << bit))) continue;
            if (bit < CH) src[bit] = planes[k];
            k++;
        }
    }
    float scale = bits > 0 ? 1.0f / (float)(1 << (bits - 1)) : 0;
    played += (double)n / 44100.0;
    for (int i = 0; i < n; i++) {
        for (int c = 0; c < CH; c++) {
            float v = src[c] ? src[c][i] * scale : 0;
            hist[c][hpos] = v;
            hist[c][hpos + TAPS] = v;
        }
        if (++hpos == TAPS) hpos = 0;
        in_count++;
        /* every output sample whose time has now been reached */
        for (;;) {
            uint32_t need = out_int + 1;   /* input samples it needs */
            if (need > in_count || fifo_n >= FIFO_LEN) break;
            const float *ph = phase_tab + out_frac * TAPS;
            /* the window of TAPS inputs ending at input sample out_int: hist[base..]
             * runs oldest to newest (hpos is the oldest once the newest is in) */
            uint32_t base = hpos + TAPS - (in_count - need);   /* in_count - need is 0 or 1 */
            if (base >= TAPS) base -= TAPS;
            for (int c = 0; c < CH; c++) {
                const float *x = &hist[c][base];
                float acc_ = 0;
                for (int t = 0; t < TAPS; t++) acc_ += ph[t] * x[t];
                fifo[c][fifo_n] = acc_;
            }
            fifo_n++;
            out_frac += DOWN;
            while (out_frac >= UP) { out_frac -= UP; out_int++; }
        }
    }
    return true;
}

static inline float limit(float v) {
    return v > 0.99f ? 0.99f : v < -0.99f ? -0.99f : v;
}

uint32_t transcode_read(uint8_t *dst, uint32_t frames) {
    uint32_t done = 0;
    while (open_ && done + OUT_FRAME <= frames) {
        double t0 = now_ms();
        bool more = true;
        while (fifo_n < OUT_FRAME && (more = decode_more())) {}
        if (fifo_n == 0 && !more) break;
        uint32_t n = fifo_n < OUT_FRAME ? fifo_n : OUT_FRAME;
        for (int c = 0; c < CH; c++) {
            float *in = dcaenc_input_f32(enc, c);   /* the encoder's own input: no copy, no conversion */
            for (uint32_t i = 0; i < n; i++) in[i] = limit(fifo[c][i]);
            for (uint32_t i = n; i < OUT_FRAME; i++) in[i] = 0;
            memmove(fifo[c], fifo[c] + n, (fifo_n - n) * sizeof(float));
        }
        fifo_n -= n;
        int bytes = dcaenc_convert_f32(enc, dst + done * 4);
        if (bytes < 2048) memset(dst + done * 4 + bytes, 0, (size_t)(2048 - bytes));
        done += OUT_FRAME;
        frame_ms[frame_count % STAT_N] = (float)(now_ms() - t0);
        frame_count++;
        if (!more && fifo_n == 0) break;
    }
    return done;
}

bool transcode_open(FILE *f, const WavInfo *in, bool loop) {
    transcode_close();
    build_filter();
    dec = dcadec_context_create(DCADEC_FLAG_CORE_ONLY | DCADEC_FLAG_NATIVE_LAYOUT);
    enc = dcaenc_create(48000, DCAENC_CHANNELS_3FRONT_2REAR, 1509750, DCAENC_FLAG_LFE);
    if (!dec || !enc || !phase_tab) { transcode_close(); return false; }
    file = f;
    info = *in;
    bits14 = in->hidden == HID_RAW_DTS14;
    loop_on = loop;
    memset(hist, 0, sizeof(hist));
    hpos = 0;
    in_count = 0;
    out_int = TAPS / 2;   /* start half a window in: no delay to make up */
    out_frac = 0;
    fifo_n = 0;
    played = 0;
    errors = 0;
    frame_count = 0;
    memset(frame_ms, 0, sizeof(frame_ms));
    rewind_data();
    open_ = true;
    return true;
}

void transcode_close(void) {
    if (dec) { dcadec_context_destroy(dec); dec = NULL; }
    if (enc) { dcaenc_destroy(enc, NULL); enc = NULL; }
    if (file) { fclose(file); file = NULL; }
    open_ = false;
}

void transcode_set_loop(bool loop) { loop_on = loop; }
double transcode_seconds(void) { return played; }

void transcode_stats(TranscodeStats *s) {
    uint32_t n = frame_count < STAT_N ? frame_count : STAT_N;
    float sum = 0, mx = 0;
    for (uint32_t i = 0; i < n; i++) { sum += frame_ms[i]; if (frame_ms[i] > mx) mx = frame_ms[i]; }
    s->avg_ms = n ? sum / n : 0;
    s->max_ms = mx;
    s->cpu = s->avg_ms / (OUT_FRAME / 48000.0f * 1000);
    s->errors = errors;
}
