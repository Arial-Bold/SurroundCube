/* player.c - bit-perfect .wav (and .dts) playback through the audio
 * interface DMA.
 *
 * A reader thread fills a ring of blocks from the SD card (converting the
 * .wav's little-endian samples to the AI's big-endian words); the AI's DMA
 * interrupt hands the hardware the next block. The AI plays straight from
 * main memory, with no DSP, mixing or volume in the way.
 *
 * When the interrupt fires, the block programmed last time has just started
 * playing and the one it programs now plays next, so the two newest blocks
 * are in use and the reader keeps clear of them. If the reader falls behind,
 * a block of silence plays instead (counted as an underrun). */
#include "player.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#ifdef GEKKO
#include <gccore.h>
#include <ogc/audio.h>
#include <ogc/lwp.h>
#include <unistd.h>
#endif

#define NB 12            /* blocks in the ring */
#define BLK 8192         /* the largest block: 2048 stereo frames, 42.7 ms at 48 kHz */

/* Files use big blocks and keep most of the ring full (half a second
 * ahead). Live audio uses one DTS frame (512 samples, 10.7 ms) per block and
 * keeps only a few ready, so what's played follows the game quickly. */
static uint32_t blk_frames = BLK / 4, blk_bytes = BLK, max_ahead = NB - 2;
static PlayerLiveFill live_fill;
static void (*stop_hook)(void);   /* run once playback has stopped (the stream's owner tidies up) */

static uint8_t *blk[NB];
static uint32_t blk_pos[NB];     /* where each block starts in the file, in frames */
static uint8_t *silence;
static uint8_t *readbuf;

static volatile uint32_t rd, wr;            /* blocks handed to the AI / filled */
static volatile bool eof, finished, running, quit;
static volatile bool swap_lr, loop_on;
static volatile uint32_t underruns;
static volatile uint32_t playing_pos, last_pos;

static FILE *file;
static WavInfo cur;
static uint32_t file_frames_left;   /* of the current pass through the data */
static uint32_t read_pos;           /* frames, where the next block starts */
static char cur_path[300];
static bool inited;

/* ---------------------------------------------------------------- filling */

/* .wav frame: L lo, L hi, R lo, R hi. The AI's word: two big-endian 16-bit
 * samples; right first in memory unless swapped (the order is selectable
 * because it decides whether an IEC 61937 preamble arrives as Pa Pb). */
static void convert(const uint8_t *in, uint8_t *out, uint32_t frames, bool swap) {
    for (uint32_t i = 0; i < frames; i++, in += 4, out += 4) {
        if (!swap) { out[0] = in[3]; out[1] = in[2]; out[2] = in[1]; out[3] = in[0]; }
        else       { out[0] = in[1]; out[1] = in[0]; out[2] = in[3]; out[3] = in[2]; }
    }
}

static void swap16(uint8_t *p, uint32_t bytes) {
    for (uint32_t i = 0; i + 1 < bytes; i += 2) { uint8_t t = p[i]; p[i] = p[i + 1]; p[i + 1] = t; }
}

/* .wav files, and padded .dts files (their frames already fill the PCM
 * exactly): the data as it is, as .wav-style little-endian samples. */
static uint32_t read_plain(uint8_t *dst, uint32_t frames) {
    uint32_t got = 0;
    while (got < frames) {
        if (file_frames_left == 0) {
            if (!loop_on) break;
            if (fseek(file, (long)cur.data_off, SEEK_SET) != 0) break;
            file_frames_left = cur.data_len / 4;
            read_pos = 0;
        }
        uint32_t want = frames - got;
        if (want > file_frames_left) want = file_frames_left;
        size_t n = fread(dst + got * 4, 4, want, file);
        if (n == 0) { file_frames_left = 0; if (!loop_on) break; continue; }
        if ((cur.dts_file && !cur.dts_le) || cur.be_samples) swap16(dst + got * 4, (uint32_t)n * 4);
        got += (uint32_t)n;
        file_frames_left -= (uint32_t)n;
    }
    return got;
}

/* Unpadded .dts files (DVD tracks): each frame goes out as an IEC 61937
 * burst (Pa Pb Pc Pd, the frame, zeros) lasting as long as its samples. */
static uint8_t burst[2048 * 4];
static uint8_t frame_buf[16384 + 2];
static uint32_t burst_len, burst_at;   /* in stereo frames */

static void put_word(uint8_t *p, uint32_t i, uint16_t w) { p[2 * i] = (uint8_t)w; p[2 * i + 1] = (uint8_t)(w >> 8); }

/* The file as a stream of bytes in normal (big-endian) DTS order. A
 * little-endian file is un-swapped a pair at a time from its start, so
 * frames of odd size come out right. */
static uint8_t ibuf[32768];
static uint32_t ipos, ilen;

static bool refill(uint32_t need) {
    if (ilen - ipos >= need) return true;
    memmove(ibuf, ibuf + ipos, ilen - ipos);
    ilen -= ipos;
    ipos = 0;
    uint32_t want = (uint32_t)(sizeof(ibuf) - ilen) & ~1u;   /* even: keeps the pairs lined up */
    size_t n = fread(ibuf + ilen, 1, want, file);
    if (cur.dts_le) swap16(ibuf + ilen, (uint32_t)n);
    ilen += (uint32_t)n;
    return ilen - ipos >= need;
}

static bool next_burst(void) {
    for (int round = 0; round < 2; round++) {
        uint32_t bytes = 0, samples = 0;
        bool found = false;
        while (refill(8)) {
            if (wavinfo_dts_frame(ibuf + ipos, &bytes, &samples) && bytes <= sizeof(frame_buf) && samples <= 2048) {
                found = true;
                break;
            }
            ipos++;   /* not a frame start: look one byte on */
        }
        if (found && refill(bytes)) {
            memcpy(frame_buf, ibuf + ipos, bytes);
            frame_buf[bytes] = 0;   /* an odd-sized frame ends with half a word */
            ipos += bytes;
            uint32_t words = samples * 2;   /* the burst: one 16-bit word per channel sample */
            memset(burst, 0, words * 2);
            put_word(burst, 0, 0xF872);
            put_word(burst, 1, 0x4E1F);
            put_word(burst, 2, samples == 512 ? 11 : samples == 1024 ? 12 : 13);
            put_word(burst, 3, (uint16_t)(((bytes + 1) & ~1u) * 8));   /* in bits, whole words (as ffmpeg) */
            for (uint32_t k = 0; k < (bytes + 1) / 2 && 4 + k < words; k++)
                put_word(burst, 4 + k, (uint16_t)(frame_buf[2 * k] << 8 | frame_buf[2 * k + 1]));
            burst_len = samples;
            burst_at = 0;
            return true;
        }
        /* end of the file: round again if repeating */
        if (!loop_on || fseek(file, 0, SEEK_SET) != 0) return false;
        ipos = ilen = 0;
        read_pos = 0;
    }
    return false;
}

static uint32_t read_bursts(uint8_t *dst, uint32_t frames) {
    uint32_t got = 0;
    while (got < frames) {
        if (burst_at >= burst_len && !next_burst()) break;
        uint32_t n = burst_len - burst_at;
        if (n > frames - got) n = frames - got;
        memcpy(dst + got * 4, burst + burst_at * 4, n * 4);
        burst_at += n;
        got += n;
    }
    return got;
}

static uint32_t read_frames(uint8_t *dst, uint32_t frames) {
    return cur.dts_file && !cur.dts_padded ? read_bursts(dst, frames) : read_plain(dst, frames);
}

/* Fills one block if there's room. Returns false when there was nothing to do. */
static bool fill_one(void) {
    if (eof || wr - rd >= max_ahead) return false;
    uint32_t i = wr % NB;
    blk_pos[i] = read_pos;
    uint32_t got = live_fill ? live_fill(readbuf, blk_frames) : read_frames(readbuf, blk_frames);
    read_pos += got;
    if (got < blk_frames) {
        memset(readbuf + got * 4, 0, (blk_frames - got) * 4);
        eof = true;
    }
    convert(readbuf, blk[i], blk_frames, swap_lr);
#ifdef GEKKO
    DCFlushRange(blk[i], blk_bytes);
#endif
    __sync_synchronize();
    wr = wr + 1;
    return true;
}

/* -------------------------------------------------------------- the AI side */

#ifdef GEKKO
static void hw_program(const void *p) { AUDIO_InitDMA((u32)p, blk_bytes); }
#else
static void hw_program(const void *p) { (void)p; }
#endif

static void dma_cb(void) {
    playing_pos = last_pos;
    if (wr != rd) {
        uint32_t i = rd % NB;
        hw_program(blk[i]);
        last_pos = blk_pos[i];
        rd = rd + 1;
    } else {
        hw_program(silence);
        if (eof) finished = true;
        else if (running) underruns = underruns + 1;
    }
}

#ifdef GEKKO
static lwp_t reader;
static bool reader_on;
static void *reader_main(void *arg) {
    (void)arg;
    while (!quit) {
        if (!fill_one()) usleep(3000);
    }
    return NULL;
}
#endif

void player_init(void) {
    if (inited) return;
    for (int i = 0; i < NB; i++) blk[i] = memalign(32, BLK);
    silence = memalign(32, BLK);
    readbuf = malloc(BLK);
    memset(silence, 0, BLK);
#ifdef GEKKO
    DCFlushRange(silence, BLK);
    AUDIO_Init(NULL);
    /* the disc's audio streaming is mixed in by the AI: keep it silent and stopped */
    AUDIO_SetStreamPlayState(AI_STREAM_STOP);
    AUDIO_SetStreamVolLeft(0);
    AUDIO_SetStreamVolRight(0);
    AUDIO_SetDSPSampleRate(AI_SAMPLERATE_48KHZ);
    AUDIO_RegisterDMACallback(dma_cb);
#endif
    inited = true;
}

void player_stop(void) {
    if (!running && !file) return;
    running = false;
#ifdef GEKKO
    AUDIO_StopDMA();
    if (reader_on) { quit = true; LWP_JoinThread(reader, NULL); reader_on = false; }
#endif
    if (file) { fclose(file); file = NULL; }
    live_fill = NULL;
    cur_path[0] = 0;
    if (stop_hook) { void (*h)(void) = stop_hook; stop_hook = NULL; h(); }
    rd = wr = 0;
}

void player_shutdown(void) {
    player_stop();
#ifdef GEKKO
    if (inited) AUDIO_RegisterDMACallback(NULL);
#endif
}

static void begin_playback(void);

bool player_start(const char *path, const WavInfo *info, bool loop, char *err, int errlen) {
    player_init();
    player_stop();
    if (info->err != WAV_OK) { snprintf(err, (size_t)errlen, "%s.", wavinfo_error_text(info->err)); return false; }
    /* 48 kHz only: at 32 kHz the AI's sample rate converter sits in the path
     * (AI_DMAFR), so the samples would never come out unchanged */
    if (info->rate != 48000) {
        snprintf(err, (size_t)errlen, "SurroundCube only plays 48 kHz files. This one is %u Hz.", (unsigned)info->rate);
        return false;
    }
    file = fopen(path, "rb");
    if (!file) { snprintf(err, (size_t)errlen, "The file couldn't be opened."); return false; }
    setvbuf(file, NULL, _IOFBF, 32 * 1024);
    if (fseek(file, (long)info->data_off, SEEK_SET) != 0) {
        fclose(file); file = NULL;
        snprintf(err, (size_t)errlen, "The file couldn't be read.");
        return false;
    }
    live_fill = NULL;
    blk_frames = BLK / 4;
    blk_bytes = BLK;
    max_ahead = NB - 2;
    cur = *info;
    snprintf(cur_path, sizeof(cur_path), "%s", path);
    file_frames_left = cur.data_len / 4;
    burst_len = burst_at = 0;
    ipos = ilen = 0;
    read_pos = 0;
    rd = wr = 0;
    eof = finished = false;
    underruns = 0;
    playing_pos = last_pos = 0;
    loop_on = loop;
    begin_playback();
    return true;
}

/* Starts the AI on the filled ring and the thread that keeps it filled. */
static void begin_playback(void) {
    while (fill_one()) {}   /* fill the buffer before starting */
    running = true;
#ifdef GEKKO
    AUDIO_SetDSPSampleRate(AI_SAMPLERATE_48KHZ);   /* no sample rate converter */
    /* the first block by hand; the interrupt at its start programs the next */
    dma_cb();
    AUDIO_StartDMA();
    quit = false;
    reader_on = LWP_CreateThread(&reader, reader_main, NULL, NULL, 64 * 1024, 80) == 0;
#else
    dma_cb();
#endif
}

bool player_start_stream(PlayerLiveFill fill, uint32_t block_frames, uint32_t ahead_blocks) {
    player_init();
    player_stop();
    memset(&cur, 0, sizeof(cur));
    cur.rate = 48000;
    cur_path[0] = 0;
    live_fill = fill;
    if (block_frames < 512) block_frames = 512;
    if (block_frames > BLK / 4) block_frames = BLK / 4;
    blk_frames = block_frames & ~511u;
    blk_bytes = blk_frames * 4;
    max_ahead = ahead_blocks < 2 ? 2 : ahead_blocks > NB - 2 ? NB - 2 : ahead_blocks;
    read_pos = 0;
    rd = wr = 0;
    eof = finished = false;
    underruns = 0;
    playing_pos = last_pos = 0;
    loop_on = false;
    begin_playback();
    return true;
}

bool player_start_live(PlayerLiveFill fill, uint32_t ahead_blocks) {
    return player_start_stream(fill, 512, ahead_blocks);
}

void player_set_stop_hook(void (*hook)(void)) { stop_hook = hook; }

/* The path of what's playing, for a stream started with player_start_stream. */
void player_set_path(const char *path) { snprintf(cur_path, sizeof(cur_path), "%s", path); }

void player_tick(void) {
#ifndef GEKKO
    /* PC test build: one block per call stands in for the hardware */
    if (running) { fill_one(); dma_cb(); }
#endif
    if (running && finished) player_stop();
}

bool player_active(void) { return running; }
const char *player_path(void) { return cur_path; }
double player_seconds(void) { return running && cur.rate ? (double)playing_pos / cur.rate : 0; }
float player_buffer(void) {
    if (!running) return 0;
    uint32_t n = wr - rd;
    return n >= max_ahead ? 1.0f : (float)n / max_ahead;
}
uint32_t player_underruns(void) { return underruns; }
void player_set_loop(bool on) { loop_on = on; }
void player_set_swap(bool s) { swap_lr = s; }

#ifdef PC_TEST
/* the PC tests: the samples the player would send, in .wav byte order */
uint32_t player_debug_read(uint8_t *dst, uint32_t frames) { return read_frames(dst, frames); }
uint32_t player_debug_live(uint8_t *dst, uint32_t frames) { return live_fill ? live_fill(dst, frames) : 0; }
void player_debug_open(const char *path, const WavInfo *info) {
    if (file) fclose(file);
    file = fopen(path, "rb");
    cur = *info;
    fseek(file, (long)cur.data_off, SEEK_SET);
    file_frames_left = cur.data_len / 4;
    burst_len = burst_at = 0;
    ipos = ilen = 0;
    loop_on = false;
}
#endif
