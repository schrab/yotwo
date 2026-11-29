### Task 8: Audio pipeline skeleton + file feeder — sound on the player

**Files:**
- Create: `firmware/main/dsp/audio_pipeline.h`, `firmware/main/dsp/audio_pipeline.c`, `firmware/main/dsp/file_task.h`, `firmware/main/dsp/file_task.c`
- Modify: `firmware/main/main.c` (start the pipeline)

**Interfaces:**
- Consumes: `ring_*`, `wav_parse`, `fft_init/ready/backend`, `board_audio_open/close/write`, `storage_*`, `dsp_malloc_*`.
- Produces: `void audio_pipeline_start(void)` — runs the target FFT self-test (which also leaves the tables live for n=4096, so `ps_new` works later), starts the file feeder and the audio task (core 1, prio 23). Engines for now: a **tone** fallback and a **passthrough** (SD → speakers at 1×) proving the chain. Paulstretch replaces passthrough in Task 14.

- [ ] **Step 1: Write `dsp/audio_pipeline.h`**

```c
#pragma once
// The audio task: drives the engine from the input ring into the I2S output ring,
// logs its cycle budget. Engines for now: a tone fallback when no WAV is on the card,
// and passthrough (1× playback) proving the SD → speaker chain.
void audio_pipeline_start(void);
```

- [ ] **Step 2: Write `dsp/file_task.h` / `file_task.c`**

`file_task.h`:

```c
#pragma once
// Feeder: finds the first WAV in /sdcard/dsp, parses it, and loops its samples into
// the input ring (int16 stereo frames) forever. Exposes the ring the engine reads.
#include "ring.h"

ring_t *file_input_ring(void);   // NULL until a card with a WAV is found
void file_task_start(void);
```

`file_task.c`:

```c
#include "file_task.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "mem.h"
#include "wav.h"

static const char *TAG = "file";

#define DIR_PATH "/sdcard/dsp"
#define RING_FRAMES 262144   // 2^18 stereo int16 frames ≈ 3 s at 44.1 kHz (2 MB of PSRAM)
#define CHUNK 1024           // frames per fread: 4 KB

static ring_t *s_ring;

ring_t *file_input_ring(void) { return s_ring; }

static void feed_loop(void *arg)
{
    (void)arg;
    DIR *d = opendir(DIR_PATH);
    char path[300] = "";
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) && !path[0]) {
            char candidate[300];
            if (snprintf(candidate, sizeof(candidate), DIR_PATH "/%s", e->d_name) >= (int)sizeof(candidate)) continue;
            const size_t len = strlen(candidate);
            if (len < 4 || strcasecmp(candidate + len - 4, ".wav") != 0) continue;
            strcpy(path, candidate);
        }
        closedir(d);
    }
    if (!path[0]) {
        ESP_LOGI(TAG, "no wav in %s: the tone engine will play", DIR_PATH);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "feeding %s", path);

    // Header: one 64 KB read covers fmt plus any LIST junk before data in real files.
    uint8_t *hdr = dsp_malloc_psram(65536);
    FILE *f = fopen(path, "rb");
    if (!hdr || !f) {
        ESP_LOGE(TAG, "cannot open %s", path);
        dsp_free(hdr);
        if (f) fclose(f);
        vTaskDelete(NULL);
        return;
    }
    const size_t got = fread(hdr, 1, 65536, f);
    wav_info_t wi;
    const int err = wav_parse(hdr, got, &wi);
    dsp_free(hdr);
    if (err != WAV_OK) {
        ESP_LOGE(TAG, "%s: not playable (%d)", path, err);
        fclose(f);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "%d Hz x %d ch, %ld bytes of data", wi.rate, wi.channels, wi.data_len);
    fseek(f, wi.data_off + 8, SEEK_SET);  // R20: data_off is the chunk header; +8 lands on pcm

    s_ring = ring_new(RING_FRAMES, 4, dsp_malloc_psram);
    if (!s_ring) {
        ESP_LOGE(TAG, "no ring");
        fclose(f);
        vTaskDelete(NULL);
        return;
    }

    static int16_t chunk[CHUNK * 2];   // stereo int16 frames; file-static, internal
    for (;;) {
        // Loop the file forever: the drone does not end.
        size_t n;
        while ((n = fread(chunk, 4, CHUNK, f)) > 0) {
            if (wi.channels == 1) {   // mono file: duplicate into stereo frames in place
                for (int i = (int)n - 1; i >= 0; i--) {
                    chunk[2 * i] = chunk[2 * i + 1] = chunk[i];
                }
            }
            while (ring_write(s_ring, chunk, (int)n) < (int)n) vTaskDelay(pdMS_TO_TICKS(2));
        }
        if (ferror(f)) ESP_LOGW(TAG, "read error, looping anyway");
        clearerr(f);
        fseek(f, wi.data_off + 8, SEEK_SET);  // R20
    }
}

void file_task_start(void)
{
    // Internal stack (default): the SD driver keeps its command buffer on the caller's
    // stack and must not sit in PSRAM (see storage.h's note).
    xTaskCreatePinnedToCore(feed_loop, "feed", 6144, NULL, 3, NULL, 0);
}
```

- [ ] **Step 3: Write `dsp/audio_pipeline.c`**

```c
#include "audio_pipeline.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_cpu.h"
#include "esp_log.h"
#include "board.h"
#include "fft.h"
#include "file_task.h"
#include "mem.h"
#include "ring.h"

static const char *TAG = "audio";

#define FS 44100
#define OUT_FRAMES 8192            // float stereo; ~186 ms — matches the I2S DMA cushion
#define BLOCK 64                   // frames per i2s_channel_write
#define HIGH_WATER (OUT_FRAMES / 2)

static ring_t *s_out;              // engine → I2S, float stereo, internal RAM
static ring_t *s_in;               // file → engine, int16 stereo, PSRAM
static atomic_int s_underruns;

// Tone fallback: a soft 220 Hz sine pair, slightly detuned, so a card-less player
// still proves the whole output chain by ear.
static float s_phase;
static void tone_render(float *out, int frames)
{
    for (int i = 0; i < frames; i++) {
        s_phase += 2.0f * 3.14159265f * 220.0f / FS;
        if (s_phase > 2.0f * 3.14159265f) s_phase -= 2.0f * 3.14159265f;
        const float a = 0.2f * sinf(s_phase);
        out[2 * i] = a;
        out[2 * i + 1] = 0.2f * sinf(s_phase * 1.003f);
    }
}

static void pipeline_task(void *arg)
{
    (void)arg;
    static float block[BLOCK * 2];          // internal: converted and written every loop
    static int16_t pcm[BLOCK * 2];
    s_out = ring_new(OUT_FRAMES, 8, dsp_malloc_internal);
    if (!s_out || board_audio_open(FS, 2, 16) != ESP_OK) {
        ESP_LOGE(TAG, "output chain dead");
        vTaskDelete(NULL);
        return;
    }
    s_in = file_input_ring();
    const bool tone = s_in == NULL;
    ESP_LOGI(TAG, "engine: %s", tone ? "tone" : "passthrough");

    TickType_t last_log = xTaskGetTickCount();
    for (;;) {
        // Keep the output ring above its watermark, then emit one block to the I2S.
        while (ring_space(s_out) > OUT_FRAMES - HIGH_WATER) {
            if (tone) {
                tone_render(block, BLOCK);
            } else {
                static int16_t raw[BLOCK * 2];   // int16 stereo frames from the feeder
                if (ring_read(s_in, raw, BLOCK) < BLOCK) break;   // feeder behind: ride the ring
                for (int i = 0; i < BLOCK * 2; i++) block[i] = raw[i] / 32768.0f;
            }
            ring_write(s_out, block, BLOCK);
        }
        if (ring_read(s_out, block, BLOCK) < BLOCK) {
            atomic_fetch_add(&s_underruns, 1);
            memset(block, 0, sizeof(block));     // a hole, not a hang
        }
        for (int i = 0; i < BLOCK * 2; i++) {
            float v = block[i];
            v = v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v;
            pcm[i] = (int16_t)(v * 32767.0f);
        }
        board_audio_write(pcm, sizeof(pcm));     // blocking: this is the clock

        if (xTaskGetTickCount() - last_log >= pdMS_TO_TICKS(10000)) {
            last_log = xTaskGetTickCount();
            ESP_LOGI(TAG, "out %d/%d, in %d, underruns %d",
                     ring_count(s_out), OUT_FRAMES, s_in ? ring_count(s_in) : -1,
                     atomic_load(&s_underruns));
        }
    }
}

// Boot self-test of the target FFT backend: a sine at bin 100 must peak at bin 100.
// The tables it builds stay live: the pipeline's engine needs fft_ready(4096).
static void fft_selftest(void)
{
    if (fft_init(4096) != 0) {
        ESP_LOGE(TAG, "fft init failed");
        return;
    }
    static float buf[4096];
    for (int i = 0; i < 4096; i++) buf[i] = sinf(2.0f * 3.14159265f * 100.0f * i / 4096.0f);
    fft_forward(buf, 4096);
    int best = 1;
    for (int k = 2; k < 2048; k++) {
        if (buf[2 * k] * buf[2 * k] + buf[2 * k + 1] * buf[2 * k + 1] >
            buf[2 * best] * buf[2 * best] + buf[2 * best + 1] * buf[2 * best + 1]) best = k;
    }
    ESP_LOGI(TAG, "fft selftest (%s): peak bin %d, want 100: %s", fft_backend(), best,
             best == 100 ? "PASS" : "FAIL");
}

void audio_pipeline_start(void)
{
    fft_selftest();
    file_task_start();
    xTaskCreatePinnedToCore(pipeline_task, "audio", 4096, NULL, 23, NULL, 1);
}
```

- [ ] **Step 4: Wire into `main.c`** — add `#include "audio_pipeline.h"` to the includes and `audio_pipeline_start();` right after `power_init();`.

- [ ] **Step 5: Build, flash, listen**

```bash
# in WSL:
tools/idf.sh build 2>&1 | tail -3
cp build/yotwo.bin /mnt/c/Users/schra/Developer/yotwo/build/
# in Git Bash on Windows, player in bootloader mode first:
esptool --chip esp32 --port COM11 --baud 115200 --before no-reset --after no-reset \
    write-flash 0x10000 C:\\Users\\schra\\Developer\\yotwo\\build\\yotwo.bin
```

Tap RST, capture with `python -m serial.tools.miniterm COM11 115200`. Expected in the log: `fft selftest (esp-dsp): peak bin 100, want 100: PASS`; then either `engine: tone` (no card file) — a quiet 220 Hz tone from the speaker — or `engine: passthrough` with a WAV at `/sdcard/dsp/test.wav` playing at normal speed. The 10-second log line shows `out ~4096/8192`, `underruns 0`.

If the selftest prints FAIL: the esp-dsp kernel call convention differs — check `dsps_fft2r_fc32_ae32`'s expected input/output order in the installed component (Task 6's verification duty) and fix `fft_esp.c`; the desktop suite is unaffected.

- [ ] **Step 6: Commit**

```bash
git add -A
git commit -m "dsp: audio pipeline skeleton (tone/passthrough engines, file feeder, FFT selftest) — sound on hardware"
```

---

