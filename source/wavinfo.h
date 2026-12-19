/* wavinfo.h - reads a .wav file's header and looks inside its samples for a
 * hidden compressed stream: an IEC 61937 burst (the way DTS and Dolby
 * Digital travel over S/PDIF and HDMI) or a raw DTS stream (DTS music CDs).
 * Plain C, no GameCube calls, so the PC test build checks it too. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef enum {
    WAV_OK = 0,
    WAV_NOT_WAV,        /* no RIFF/WAVE header */
    WAV_NOT_PCM,        /* compressed or float */
    WAV_NOT_STEREO16,   /* must be 2 channels, 16 bits */
    WAV_NO_DATA,
    WAV_BAD_DTS,        /* a .dts file that isn't a 16-bit DTS stream */
} WavError;

typedef enum {
    HID_NONE = 0,       /* nothing found: plain PCM (it plays as normal stereo) */
    HID_IEC_DTS,        /* IEC 61937 bursts carrying DTS */
    HID_IEC_DTSHD,      /* IEC 61937 DTS-HD (needs HDMI high bit rate; won't fit here) */
    HID_IEC_AC3,        /* IEC 61937 Dolby Digital */
    HID_IEC_EAC3,
    HID_IEC_OTHER,
    HID_RAW_DTS16,      /* a raw 16-bit DTS stream, as on some DTS CDs */
    HID_RAW_DTS14,      /* a raw 14-bit DTS stream (the usual DTS CD) */
} Hidden;

typedef struct {
    WavError err;
    uint32_t rate;           /* sample rate of the .wav */
    uint32_t data_off;       /* where the samples start in the file */
    uint32_t data_len;       /* bytes of samples (a whole number of frames) */
    /* a raw .dts file (DVD tracks, test clips) instead of a .wav */
    bool     dts_file;
    bool     dts_le;         /* its 16-bit words are little-endian */
    bool     dts_padded;     /* every frame padded to fill its samples exactly: plays as it is;
                                otherwise it's wrapped into S/PDIF bursts as it plays */
    double   seconds;

    Hidden   hidden;
    bool     swapped;        /* found with left and right the other way round */
    bool     little_endian_payload;   /* raw DTS: stored byte-swapped */
    bool     be_samples;     /* the samples are big-endian (AIFF), not little-endian (.wav, AIFF-C "sowt") */
    int      iec_type;       /* IEC 61937 data type (Pc bits 0-4), or -1 */
    /* from the first DTS frame header, when there is one */
    bool     dts_header;
    int      dts_channels;   /* main channels (not counting LFE) */
    bool     dts_lfe;
    const char *dts_layout;  /* "L C R SL SR" ... */
    uint32_t dts_rate;       /* the DTS stream's own sample rate (0 = unknown) */
    uint32_t dts_kbps;       /* nominal bit rate (0 = unknown / open) */
    int      dts_frame_samples;
} WavInfo;

/* Fills info from an open file (the position is left anywhere): a .wav, or an
 * AIFF / AIFF-C file (as Mac CD rippers write). Looks at the first
 * `scan_bytes` of samples for a hidden stream. */
void wavinfo_read(FILE *f, uint32_t scan_bytes, WavInfo *info);
/* The same for a raw .dts file. */
void wavinfo_read_dts(FILE *f, WavInfo *info);
/* The frame starting at hdr (sync word first, big-endian bytes): its size in
 * bytes and samples per channel, or false if it isn't a DTS frame. */
bool wavinfo_dts_frame(const uint8_t *hdr, uint32_t *bytes, uint32_t *samples);

/* The same check on samples already in memory: `frames` stereo frames of
 * 16-bit little-endian samples, as they are in the file. */
void wavinfo_scan(const uint8_t *le_samples, uint32_t frames, WavInfo *info);

const char *wavinfo_error_text(WavError e);
/* "DTS (IEC 61937)", "Plain PCM" ... */
const char *wavinfo_hidden_name(Hidden h);
/* One line about what the receiver should do with it. */
const char *wavinfo_expect(const WavInfo *info);
