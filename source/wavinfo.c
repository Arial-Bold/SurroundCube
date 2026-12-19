/* wavinfo.c - .wav header and hidden-stream detection (see wavinfo.h). */
#include "wavinfo.h"
#include <stdlib.h>
#include <string.h>

static uint32_t rd32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16le(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32be(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint16_t rd16be(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

/* AIFF's sample rate: an 80-bit extended float */
static uint32_t ext80(const uint8_t *p) {
    int exp = ((p[0] & 0x7F) << 8 | p[1]) - 16383;
    uint64_t mant = 0;
    for (int i = 0; i < 8; i++) mant = mant << 8 | p[2 + i];
    if (exp < 0 || exp > 63) return 0;
    return (uint32_t)(mant >> (63 - exp));
}

/* AIFF and AIFF-C: COMM says the format, SSND holds the samples */
static void read_aiff(FILE *f, bool aifc, WavInfo *in) {
    bool have_comm = false;
    uint32_t pos = 12;
    in->be_samples = true;
    for (int guard = 0; guard < 64; guard++) {
        uint8_t ch[8];
        if (fseek(f, (long)pos, SEEK_SET) != 0 || fread(ch, 1, 8, f) != 8) break;
        uint32_t len = rd32be(ch + 4);
        if (!memcmp(ch, "COMM", 4)) {
            uint8_t c[26] = { 0 };
            size_t got = fread(c, 1, len < sizeof(c) ? len : sizeof(c), f);
            if (got < 18) { in->err = WAV_NOT_WAV; return; }
            if (rd16be(c) != 2 || rd16be(c + 6) != 16) { in->err = WAV_NOT_STEREO16; return; }
            in->rate = ext80(c + 8);
            if (aifc && got >= 22) {
                if (!memcmp(c + 18, "sowt", 4)) in->be_samples = false;
                else if (memcmp(c + 18, "NONE", 4) && memcmp(c + 18, "twos", 4)) { in->err = WAV_NOT_PCM; return; }
            }
            have_comm = true;
        } else if (!memcmp(ch, "SSND", 4)) {
            uint8_t o[8];
            if (!have_comm || fread(o, 1, 8, f) != 8) { in->err = WAV_NOT_WAV; return; }
            in->data_off = pos + 16 + rd32be(o);
            long here = (long)in->data_off;
            fseek(f, 0, SEEK_END);
            long end = ftell(f);
            uint32_t avail = end > here ? (uint32_t)(end - here) : 0;
            uint32_t n = len >= 8 + rd32be(o) ? len - 8 - rd32be(o) : avail;
            if (n > avail) n = avail;
            in->data_len = n & ~3u;
            return;
        }
        pos += 8 + len + (len & 1);
    }
    in->err = have_comm ? WAV_NO_DATA : WAV_NOT_WAV;
}

const char *wavinfo_error_text(WavError e) {
    switch (e) {
    case WAV_OK: return "OK";
    case WAV_NOT_WAV: return "Not a .wav file";
    case WAV_NOT_PCM: return "Not a PCM .wav";
    case WAV_NOT_STEREO16: return "Needs 2 channels, 16-bit";
    case WAV_NO_DATA: return "No sound data in the file";
    case WAV_BAD_DTS: return "Not a 16-bit DTS stream";
    }
    return "?";
}

const char *wavinfo_hidden_name(Hidden h) {
    switch (h) {
    case HID_NONE: return "Plain PCM";
    case HID_IEC_DTS: return "DTS, bursts";
    case HID_IEC_DTSHD: return "DTS-HD, bursts";
    case HID_IEC_AC3: return "Dolby Digital";
    case HID_IEC_EAC3: return "Dolby Digital Plus";
    case HID_IEC_OTHER: return "Other bursts";
    case HID_RAW_DTS16: return "DTS, continuous";
    case HID_RAW_DTS14: return "DTS-CD, 14-bit";
    }
    return "?";
}

const char *wavinfo_expect(const WavInfo *in) {
    if (in->err != WAV_OK) return "This file can't be played.";
    if (in->rate == 44100 && !in->dts_file && !in->swapped && (in->hidden == HID_RAW_DTS14 || in->hidden == HID_RAW_DTS16))
        return "A DTS CD rip: the GameCube converts it to 48 kHz DTS as it plays.";
    if (in->rate != 48000)
        return "Needs 48 kHz: the GameCube's output only runs at 48 kHz.";
    if (in->dts_header && in->dts_rate && in->dts_rate != in->rate)
        return "The DTS stream's rate doesn't match the file's. Receivers won't decode it.";
    switch (in->hidden) {
    case HID_NONE: return "Receiver should show PCM or stereo. Use it to check normal sound.";
    case HID_IEC_DTS: case HID_RAW_DTS16: case HID_RAW_DTS14:
        return "If the chain is bit-perfect, the receiver's DTS light comes on.";
    case HID_IEC_DTSHD: return "DTS-HD needs more bandwidth than stereo PCM. Use a plain DTS file.";
    case HID_IEC_AC3: case HID_IEC_EAC3:
        return "Most receivers ignore Dolby Digital sent as PCM. Expect static.";
    default: return "Unknown burst type. The receiver may not recognise it.";
    }
}

/* ---- DTS frame header ---- */

typedef struct { const uint8_t *p; uint32_t n, pos; } Bits;
static uint32_t bits(Bits *b, int count) {
    uint32_t v = 0;
    for (int i = 0; i < count; i++, b->pos++) {
        uint32_t byte = b->pos >> 3;
        int bit = byte < b->n ? (b->p[byte] >> (7 - (b->pos & 7))) & 1 : 0;
        v = v << 1 | (uint32_t)bit;
    }
    return v;
}

static const char *const amode_name[] = {
    "Mono", "Dual mono", "L R", "L R (sum-diff)", "Lt Rt",
    "L C R", "L R S", "L C R S", "L R SL SR", "L C R SL SR",
};
static const int amode_ch[] = { 1, 2, 2, 2, 2, 3, 3, 4, 4, 5 };
static const uint32_t sfreq_tab[16] = { 0, 8000, 16000, 32000, 0, 0, 11025, 22050, 44100, 0, 0, 12000, 24000, 48000, 0, 0 };
static const uint16_t rate_tab[32] = { 32, 56, 64, 96, 112, 128, 192, 224, 256, 320, 384, 448, 512, 576, 640, 768,
                                       960, 1024, 1152, 1280, 1344, 1408, 1411, 1472, 1536, 0, 0, 0, 0, 0, 0, 0 };

/* hdr: the frame from its sync word, as bytes in normal (big-endian) order */
static void parse_dts(const uint8_t *hdr, uint32_t n, WavInfo *in) {
    Bits b = { hdr, n, 0 };
    if (bits(&b, 32) != 0x7FFE8001u) return;
    bits(&b, 1);                    /* frame type */
    bits(&b, 5);                    /* deficit samples */
    bits(&b, 1);                    /* CRC present */
    int nblks = (int)bits(&b, 7);
    bits(&b, 14);                   /* frame size */
    int amode = (int)bits(&b, 6);
    int sfreq = (int)bits(&b, 4);
    int rate = (int)bits(&b, 5);
    bits(&b, 1); bits(&b, 1); bits(&b, 1); bits(&b, 1); bits(&b, 1);   /* fixed, dynf, timef, auxf, hdcd */
    bits(&b, 3); bits(&b, 1); bits(&b, 1);                              /* ext audio id, ext audio, aspf */
    int lff = (int)bits(&b, 2);
    in->dts_header = true;
    in->dts_frame_samples = (nblks + 1) * 32;
    in->dts_rate = sfreq_tab[sfreq & 15];
    in->dts_kbps = rate_tab[rate & 31];
    if (amode < 10) { in->dts_layout = amode_name[amode]; in->dts_channels = amode_ch[amode]; }
    else { in->dts_layout = "custom"; in->dts_channels = 0; }
    in->dts_lfe = lff == 1 || lff == 2;
}

/* 14-bit words (low 14 bits each) packed into bytes */
static uint32_t pack14(const uint16_t *w, uint32_t nw, uint8_t *out, uint32_t cap) {
    uint32_t acc = 0, n = 0;
    int have = 0;
    for (uint32_t i = 0; i < nw && n < cap; i++) {
        acc = acc << 14 | (w[i] & 0x3FFF);
        have += 14;
        while (have >= 8 && n < cap) { out[n++] = (uint8_t)(acc >> (have - 8)); have -= 8; }
        acc &= (1u << have) - 1;
    }
    return n;
}

static uint16_t bswap16(uint16_t v) { return (uint16_t)(v << 8 | v >> 8); }

/* Searches one word order (w = 16-bit samples, L R L R ...). */
static bool search(const uint16_t *w, uint32_t nw, WavInfo *in) {
    uint8_t hdr[32];
    uint16_t tmp[24];
    for (uint32_t i = 0; i + 20 < nw; i++) {
        /* IEC 61937 preamble: Pa Pb in a left/right pair */
        if ((i & 1) == 0 && w[i] == 0xF872 && w[i + 1] == 0x4E1F) {
            int type = w[i + 2] & 0x1F;
            in->iec_type = type;
            if (type == 11 || type == 12 || type == 13) in->hidden = HID_IEC_DTS;
            else if (type == 17) in->hidden = HID_IEC_DTSHD;
            else if (type == 1) in->hidden = HID_IEC_AC3;
            else if (type == 21) in->hidden = HID_IEC_EAC3;
            else in->hidden = HID_IEC_OTHER;
            if (in->hidden == HID_IEC_DTS || in->hidden == HID_IEC_DTSHD) {
                /* the payload starts after Pd; 16-bit big-endian words */
                for (int k = 0; k < 16; k++) { hdr[2 * k] = (uint8_t)(w[i + 4 + k] >> 8); hdr[2 * k + 1] = (uint8_t)w[i + 4 + k]; }
                parse_dts(hdr, sizeof(hdr), in);
            }
            return true;
        }
        /* raw 16-bit DTS, big- or little-endian */
        if (w[i] == 0x7FFE && w[i + 1] == 0x8001) {
            for (int k = 0; k < 16; k++) { hdr[2 * k] = (uint8_t)(w[i + k] >> 8); hdr[2 * k + 1] = (uint8_t)w[i + k]; }
            in->hidden = HID_RAW_DTS16;
            parse_dts(hdr, sizeof(hdr), in);
            return true;
        }
        if (w[i] == 0xFE7F && w[i + 1] == 0x0180) {
            for (int k = 0; k < 16; k++) { uint16_t v = bswap16(w[i + k]); hdr[2 * k] = (uint8_t)(v >> 8); hdr[2 * k + 1] = (uint8_t)v; }
            in->hidden = HID_RAW_DTS16;
            in->little_endian_payload = true;
            parse_dts(hdr, sizeof(hdr), in);
            return true;
        }
        /* raw 14-bit DTS (DTS CDs): 1FFF E800 07Fx */
        if (w[i] == 0x1FFF && w[i + 1] == 0xE800 && (w[i + 2] & 0xFFF0) == 0x07F0) {
            pack14(&w[i], 20, hdr, sizeof(hdr));
            in->hidden = HID_RAW_DTS14;
            parse_dts(hdr, sizeof(hdr), in);
            return true;
        }
        if (w[i] == 0xFF1F && w[i + 1] == 0x00E8 && (w[i + 2] & 0xF0FF) == 0xF007) {
            for (int k = 0; k < 20; k++) tmp[k] = bswap16(w[i + k]);
            pack14(tmp, 20, hdr, sizeof(hdr));
            in->hidden = HID_RAW_DTS14;
            in->little_endian_payload = true;
            parse_dts(hdr, sizeof(hdr), in);
            return true;
        }
    }
    return false;
}

void wavinfo_scan(const uint8_t *le, uint32_t frames, WavInfo *in) {
    in->hidden = HID_NONE;
    in->swapped = false;
    in->little_endian_payload = false;
    in->iec_type = -1;
    in->dts_header = false;
    in->dts_layout = NULL;
    in->dts_channels = 0;
    in->dts_lfe = false;
    in->dts_rate = in->dts_kbps = 0;
    in->dts_frame_samples = 0;
    uint32_t nw = frames * 2;
    uint16_t *w = calloc(nw + 1, sizeof(uint16_t));
    if (!w) return;
    for (uint32_t i = 0; i < nw; i++) w[i] = rd16le(le + 2 * i);
    if (!search(w, nw, in)) {
        /* left and right the other way round? */
        for (uint32_t i = 0; i + 1 < nw; i += 2) { uint16_t t = w[i]; w[i] = w[i + 1]; w[i + 1] = t; }
        if (search(w, nw, in)) in->swapped = true;
    }
    free(w);
}

bool wavinfo_dts_frame(const uint8_t *h, uint32_t *bytes, uint32_t *samples) {
    if (h[0] != 0x7F || h[1] != 0xFE || h[2] != 0x80 || h[3] != 0x01) return false;
    uint32_t nblks = ((uint32_t)(h[4] & 1) << 6) | (h[5] >> 2);
    uint32_t fsize = ((uint32_t)(h[5] & 3) << 12 | (uint32_t)h[6] << 4 | h[7] >> 4) + 1;
    if (fsize < 96 || nblks < 5) return false;
    *bytes = fsize;
    *samples = (nblks + 1) * 32;
    return true;
}

void wavinfo_read_dts(FILE *f, WavInfo *in) {
    memset(in, 0, sizeof(*in));
    in->iec_type = -1;
    in->dts_file = true;
    uint8_t h[8192];
    fseek(f, 0, SEEK_END);
    long end = ftell(f);
    fseek(f, 0, SEEK_SET);
    size_t n = fread(h, 1, sizeof(h), f);
    if (n < 64) { in->err = WAV_BAD_DTS; return; }
    if (h[0] == 0xFE && h[1] == 0x7F) {   /* little-endian words: swap to read */
        in->dts_le = true;
        for (size_t i = 0; i + 1 < n; i += 2) { uint8_t t = h[i]; h[i] = h[i + 1]; h[i + 1] = t; }
    }
    uint32_t bytes, samples;
    if (!wavinfo_dts_frame(h, &bytes, &samples)) { in->err = WAV_BAD_DTS; return; }
    parse_dts(h, 32, in);
    in->rate = in->dts_rate;
    /* padded: the next frame starts exactly where 16-bit stereo PCM would be after these samples */
    uint32_t period = samples * 4, step = bytes, b2, s2;
    if (period + 8 <= n && wavinfo_dts_frame(h + period, &b2, &s2)) in->dts_padded = true;
    in->data_off = 0;
    in->data_len = (uint32_t)end & ~3u;
    if (in->dts_padded) {
        in->hidden = HID_RAW_DTS16;
        in->seconds = in->rate ? (double)in->data_len / 4 / in->rate : 0;
    } else {
        in->hidden = HID_IEC_DTS;
        in->iec_type = samples == 512 ? 11 : samples == 1024 ? 12 : 13;
        in->seconds = in->rate ? (double)end / step * samples / in->rate : 0;
    }
}

void wavinfo_read(FILE *f, uint32_t scan_bytes, WavInfo *in) {
    memset(in, 0, sizeof(*in));
    in->iec_type = -1;
    uint8_t h[12];
    if (fseek(f, 0, SEEK_SET) != 0 || fread(h, 1, 12, f) != 12) { in->err = WAV_NOT_WAV; return; }
    if (!memcmp(h, "FORM", 4) && (!memcmp(h + 8, "AIFF", 4) || !memcmp(h + 8, "AIFC", 4))) {
        read_aiff(f, !memcmp(h + 8, "AIFC", 4), in);
        if (in->err == WAV_OK && !in->data_len) in->err = WAV_NO_DATA;
        if (in->err != WAV_OK) return;
        goto scan;
    }
    if (memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        in->err = WAV_NOT_WAV;
        return;
    }
    bool have_fmt = false;
    uint32_t pos = 12;
    for (int guard = 0; guard < 64; guard++) {
        uint8_t ch[8];
        if (fseek(f, (long)pos, SEEK_SET) != 0 || fread(ch, 1, 8, f) != 8) break;
        uint32_t len = rd32le(ch + 4);
        if (!memcmp(ch, "fmt ", 4)) {
            uint8_t fm[40] = { 0 };
            size_t got = fread(fm, 1, len < sizeof(fm) ? len : sizeof(fm), f);
            if (got < 16) { in->err = WAV_NOT_WAV; return; }
            uint16_t tag = rd16le(fm), chans = rd16le(fm + 2), bps = rd16le(fm + 14);
            in->rate = rd32le(fm + 4);
            /* WAVE_FORMAT_EXTENSIBLE: the real format is the sub-format's first two bytes */
            if (tag == 0xFFFE && got >= 26) tag = rd16le(fm + 24);
            /* 1 = PCM; 0x2001 = some tools' tag for DTS-in-PCM (the data is still PCM-shaped) */
            if (tag != 1 && tag != 0x2001) { in->err = WAV_NOT_PCM; return; }
            if (chans != 2 || bps != 16) { in->err = WAV_NOT_STEREO16; return; }
            have_fmt = true;
        } else if (!memcmp(ch, "data", 4)) {
            if (!have_fmt) { in->err = WAV_NOT_WAV; return; }
            in->data_off = pos + 8;
            /* a length of 0 or past the end (files still being written) means "to the end" */
            long here = (long)in->data_off;
            fseek(f, 0, SEEK_END);
            long end = ftell(f);
            uint32_t avail = end > here ? (uint32_t)(end - here) : 0;
            if (len == 0 || len > avail) len = avail;
            in->data_len = len & ~3u;
            break;
        }
        pos += 8 + len + (len & 1);
    }
    if (!have_fmt) { in->err = WAV_NOT_WAV; return; }
    if (!in->data_len) { in->err = WAV_NO_DATA; return; }
scan:
    in->seconds = in->rate ? (double)in->data_len / 4 / in->rate : 0;

    uint32_t n = scan_bytes < in->data_len ? scan_bytes & ~3u : in->data_len;
    uint8_t *buf = malloc(n);
    if (!buf) return;
    fseek(f, (long)in->data_off, SEEK_SET);
    size_t got = fread(buf, 1, n, f);
    if (in->be_samples)   /* the scan reads .wav-order (little-endian) samples */
        for (size_t i = 0; i + 1 < got; i += 2) { uint8_t t = buf[i]; buf[i] = buf[i + 1]; buf[i + 1] = t; }
    bool be = in->be_samples;
    wavinfo_scan(buf, (uint32_t)(got / 4), in);
    in->be_samples = be;
    free(buf);
}
