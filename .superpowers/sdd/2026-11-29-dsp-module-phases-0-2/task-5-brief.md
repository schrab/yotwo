### Task 5: WAV parser (`dsp/wav`) + host tests

**Files:**
- Create: `firmware/main/dsp/wav.h`, `firmware/main/dsp/wav.c`
- Modify: `tools/tests/dsp_test_main.c` (add test_wav + call), `tools/tests/dsp_units.sh` (add wav.c)

**Interfaces:**
- Produces: `int wav_parse(const uint8_t *buf, size_t len, wav_info_t *out)` returning 0 or a `WAV_ERR_*` code; `struct wav_info_t { int rate, channels, bits; long data_off, data_len; }`. The file task (Task 8) parses its first 64 KB through this.

- [ ] **Step 1: Write the failing tests** (append to `dsp_test_main.c`; add `test_wav();` to `main()`; add `firmware/main/dsp/wav.c` to dsp_units.sh's compile line):

```c
#include "wav.h"

static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void put16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

// Builds a minimal RIFF/WAVE: fmt (16 bytes) then data, with `list_len` bytes of a LIST
// chunk between them when list_len > 0. Returns the total length written.
static int build_wav(uint8_t *p, int rate, int channels, int bits, int data_len, int list_len)
{
    const int fmt_sz = 16;
    const int riff = 4 + (8 + fmt_sz) + (list_len ? 8 + list_len + (list_len & 1) : 0) + (8 + data_len);
    memcpy(p, "RIFF", 4); put32(p + 4, riff); memcpy(p + 8, "WAVE", 4);
    int p0 = 12;
    memcpy(p + p0, "fmt ", 4); put32(p + p0 + 4, fmt_sz);
    put16(p + p0 + 8, 1); put16(p + p0 + 10, channels);
    put32(p + p0 + 12, rate); put32(p + p0 + 16, rate * channels * bits / 8);
    put16(p + p0 + 20, channels * bits / 8); put16(p + p0 + 22, bits);
    p0 += 8 + fmt_sz;
    if (list_len) {
        memcpy(p + p0, "LIST", 4); put32(p + p0 + 4, list_len);
        memset(p + p0 + 8, 0x41, list_len);
        p0 += 8 + list_len + (list_len & 1);
    }
    memcpy(p + p0, "data", 4); put32(p + p0 + 4, data_len);
    return p0 + 8 + data_len;
}

static void test_wav(void)
{
    uint8_t buf[4096];
    wav_info_t wi;
    const int n = build_wav(buf, 44100, 2, 16, 4096 - 45, 0);
    CHECK("plain stereo wav parses", wav_parse(buf, n, &wi) == 0);
    CHECK("its fields", wi.rate == 44100 && wi.channels == 2 && wi.bits == 16 &&
                           wi.data_off == 36 && wi.data_len == 4096 - 45);

    const int n2 = build_wav(buf, 48000, 1, 16, 1000, 13);
    CHECK("wav with a LIST chunk parses", wav_parse(buf, n2, &wi) == 0);
    // 36 (through fmt) + 8 + 13 + 1 (odd chunks are word-padded) = 58.
    CHECK("data offset skips the LIST", wi.data_off == 58 && wi.rate == 48000);

    build_wav(buf, 44100, 2, 16, 100, 0); buf[20] = 3;  // fmt tag: IEEE float
    CHECK("float wavs are refused", wav_parse(buf, n, &wi) == WAV_ERR_FORMAT);
    build_wav(buf, 44100, 2, 24, 100, 0); buf[20] = 1;
    CHECK("24-bit wavs are refused", wav_parse(buf, n, &wi) == WAV_ERR_FORMAT);
    build_wav(buf, 44100, 2, 16, 100, 0); put16(buf + 22, 3);  // channels live at fmt+10
    CHECK(">2 channels refused", wav_parse(buf, n, &wi) == WAV_ERR_FORMAT);
    build_wav(buf, 44100, 2, 16, 100, 0); put32(buf + 24, 192000);  // rate at fmt+12
    CHECK("rate out of range refused", wav_parse(buf, n, &wi) == WAV_ERR_FORMAT);
    CHECK("not a wav", wav_parse((const uint8_t *)"OggS........", 12, &wi) == WAV_ERR_NOT_WAV);
    build_wav(buf, 44100, 2, 16, 100, 0);
    CHECK("truncated header", wav_parse(buf, 20, &wi) == WAV_ERR_TRUNCATED);
}
```

- [ ] **Step 2: Run to verify failure** — `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh` → compile error, `wav.h: No such file`.

- [ ] **Step 3: Write `firmware/main/dsp/wav.h` and `wav.c`**

`wav.h`:

```c
#pragma once
// WAV (RIFF/WAVE) header parser for the file feeder. Accepts what the engine can eat:
// 16-bit PCM, mono or stereo, 8-96 kHz. Everything else is refused with a reason, so
// the log can say why a file is silent.
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int rate, channels, bits;
    long data_off;   // byte offset of the data chunk in the file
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
```

`wav.c`:

```c
#include "wav.h"

#include <string.h>

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }

int wav_parse(const uint8_t *buf, size_t len, wav_info_t *out)
{
    memset(out, 0, sizeof(*out));
    if (len < 12 || memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) return WAV_ERR_NOT_WAV;
    size_t p = 12;
    int have_fmt = 0;
    long data_at = -1, data_sz = 0;
    while (p + 8 <= len) {
        const uint32_t sz = le32(buf + p + 4);
        if (p + 8 + sz > len) return WAV_ERR_TRUNCATED;
        if (memcmp(buf + p, "fmt ", 4) == 0) {
            if (sz < 16) return WAV_ERR_TRUNCATED;
            out->channels = le16(buf + p + 10);
            out->rate = le32(buf + p + 12);
            out->bits = le16(buf + p + 22);
            have_fmt = 1;
        } else if (memcmp(buf + p, "data", 4) == 0) {
            data_at = (long)(p + 8);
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
```

- [ ] **Step 4: Run to green** — `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh` → 0 failed.

- [ ] **Step 5: Commit**

```bash
git add -A
git commit -m "dsp: WAV header parser, desktop-tested (PCM16 mono/stereo only)"
```

---

