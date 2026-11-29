#include "wav.h"

#include <string.h>

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }

int wav_parse(const uint8_t *buf, size_t len, wav_info_t *out)
{
    memset(out, 0, sizeof(*out));
    if (len < 12 || memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) return WAV_ERR_NOT_WAV;
    // chunks after the declared riff size are not this file's: bound the walk so
    // trailing junk in a longer buffer never decides the verdict
    size_t end = len;
    const uint64_t riff_end = 8ull + le32(buf + 4);
    if (riff_end < end) end = (size_t)riff_end;
    size_t p = 12;
    int have_fmt = 0;
    long data_at = -1, data_sz = 0;
    while (p + 8 <= end) {
        const uint32_t sz = le32(buf + p + 4);
        if (sz > end - p - 8) {
            // the data chunk may run past the buffered prefix (the feeder parses
            // only the first 64 KB of a file); any other cut chunk is an
            // incomplete header
            if (memcmp(buf + p, "data", 4) != 0) return WAV_ERR_TRUNCATED;
            data_at = (long)p;   // the chunk's own offset; its payload sits 8 bytes in
            data_sz = (long)sz;
            break;
        }
        if (memcmp(buf + p, "fmt ", 4) == 0) {
            if (sz < 16) return WAV_ERR_TRUNCATED;
            if (le16(buf + p + 8) != 1) return WAV_ERR_FORMAT;  // pcm tag only: float/extensible refused
            out->channels = le16(buf + p + 10);
            out->rate = le32(buf + p + 12);
            out->bits = le16(buf + p + 22);
            have_fmt = 1;
        } else if (memcmp(buf + p, "data", 4) == 0) {
            data_at = (long)p;   // the chunk's own offset; its payload sits 8 bytes in
            data_sz = (long)sz;
        }
        p += 8 + sz + (sz & 1);  // chunks are word-aligned
    }
    if (!have_fmt) return WAV_ERR_NOT_WAV;
    if (data_at < 0) return WAV_ERR_NO_DATA;
    if (out->bits != 16 || out->channels < 1 || out->channels > 2) return WAV_ERR_FORMAT;
    if (out->rate < 8000 || out->rate > 96000) return WAV_ERR_RATE;
    out->data_off = data_at;
    out->data_len = data_sz;
    return WAV_OK;
}
