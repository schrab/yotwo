#pragma once
// WAV (RIFF/WAVE) header parser for the file feeder. Accepts what the engine can eat:
// 16-bit PCM, mono or stereo, 8-96 kHz. Everything else is refused with a reason, so
// the log can say why a file is silent.
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int rate, channels, bits;
    long data_off;   // byte offset of the data chunk's id; the pcm payload starts 8 bytes in
    long data_len;   // its declared length
} wav_info_t;

enum {
    WAV_OK = 0,
    WAV_ERR_NOT_WAV,    // not RIFF/WAVE
    WAV_ERR_TRUNCATED,  // header incomplete in the buffer given
    WAV_ERR_NO_DATA,    // well-formed but no data chunk seen
    WAV_ERR_FORMAT,     // not 16-bit PCM mono/stereo
    WAV_ERR_RATE,       // sample rate outside 8-96 kHz
};

int wav_parse(const uint8_t *buf, size_t len, wav_info_t *out);
