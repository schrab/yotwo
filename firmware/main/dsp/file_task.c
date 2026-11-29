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
#define RING_FRAMES 262144   // 2^18 stereo int16 frames = 1 MiB of PSRAM, ~5.9 s at 44.1 kHz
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
    if (wi.rate != 44100) ESP_LOGW(TAG, "%d Hz: plays at the wrong speed (output clock is fixed at 44100)", wi.rate);
    // a >2 GB declared data size wraps negative on the 32-bit target
    if (wi.data_len <= 0) {
        ESP_LOGE(TAG, "%s: not playable (data length %ld)", path, wi.data_len);
        fclose(f);
        vTaskDelete(NULL);
        return;
    }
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
        for (;;) {
            // element size 2 for mono so the duplication loop sees each sample once;
            // a 4-byte read would leave half the file's samples unread
            const size_t n = fread(chunk, wi.channels == 1 ? 2 : 4, CHUNK, f);
            if (n == 0) break;
            if (wi.channels == 1) {   // mono file: duplicate into stereo frames in place
                for (int i = (int)n - 1; i >= 0; i--) {
                    chunk[2 * i] = chunk[2 * i + 1] = chunk[i];
                }
            }
            int written = 0;
            while (written < (int)n) {
                const int w = ring_write(s_ring, chunk + written * 2, (int)n - written);
                written += w;
                if (w == 0) vTaskDelay(pdMS_TO_TICKS(2));
            }
        }
        if (ferror(f)) ESP_LOGW(TAG, "read error, looping anyway");
        clearerr(f);
        fseek(f, wi.data_off + 8, SEEK_SET);  // R20
        vTaskDelay(pdMS_TO_TICKS(100));  // a dying card would otherwise spin here and flood the log
    }
}

void file_task_start(void)
{
    // Internal stack (default): the SD driver keeps its command buffer on the caller's
    // stack and must not sit in PSRAM (see storage.h's note).
    xTaskCreatePinnedToCore(feed_loop, "feed", 6144, NULL, 3, NULL, 0);
}
