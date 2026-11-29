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
    board_audio_set_volume(60);   // owner-tuned level until a volume UI exists
    // The feeder runs at prio 3 and needs a beat to find and parse the card's wav
    // (measured ~200-300 ms); wait for it before choosing the engine. A card with
    // no wav leaves the ring NULL forever, so this settles at the full timeout.
    for (int i = 0; i < 100 && !file_input_ring(); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_in = file_input_ring();
    if (s_in) {
        // the feeder needs a beat to fill its ring; wait for enough to prefill the
        // output ring so the underrun counter measures steady-state health only
        for (int i = 0; i < 200 && ring_count(s_in) < 8192; i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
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
