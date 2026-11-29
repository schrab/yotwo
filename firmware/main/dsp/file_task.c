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

// The track table (R56): every /sdcard/dsp/*.wav found at boot, capped at 16.
#define TRACK_MAX 16
static char *s_tracks[TRACK_MAX];
static bool s_unplayable[TRACK_MAX];   // tracks whose open refused: never retried
static int s_track_count;
static volatile int s_selected;   // the UI writes it, the feed loop reads it

ring_t *file_input_ring(void) { return s_ring; }

int file_track_count(void) { return s_track_count; }

void file_track_select(int idx)
{
    if (s_track_count == 0) return;
    idx %= s_track_count;               // wrap: the UI cycles
    if (idx < 0) idx += s_track_count;
    s_selected = idx;
}

static char *strdup_psram(const char *s)
{
    // track names live as long as the firmware runs; PSRAM is where that belongs
    const size_t n = strlen(s) + 1;
    char *p = dsp_malloc_psram(n);
    if (p) memcpy(p, s, n);
    return p;
}

// Opens a track and parses its header. NULL on any failure (the file is closed);
// on success the caller seeks to out->data_off + 8.
static FILE *track_open(const char *path, wav_info_t *out)
{
    // parse into a local: wav_parse memsets *out, and a refusal must not
    // clobber the caller's live info (F1) — the zero propagation stops here
    wav_info_t tmp;
    // Header: one 64 KB read covers fmt plus any LIST junk before data in real files.
    uint8_t *hdr = dsp_malloc_psram(65536);
    FILE *f = fopen(path, "rb");
    if (!hdr || !f) {
        ESP_LOGE(TAG, "cannot open %s", path);
        dsp_free(hdr);
        if (f) fclose(f);
        return NULL;
    }
    const size_t got = fread(hdr, 1, 65536, f);
    const int err = wav_parse(hdr, got, &tmp);
    dsp_free(hdr);
    if (err != WAV_OK) {
        ESP_LOGE(TAG, "%s: not playable (%d)", path, err);
        fclose(f);
        return NULL;
    }
    if (tmp.rate != 44100) ESP_LOGW(TAG, "%d Hz: plays at the wrong speed (output clock is fixed at 44100)", tmp.rate);
    // a >2 GB declared data size wraps negative on the 32-bit target
    if (tmp.data_len <= 0) {
        ESP_LOGE(TAG, "%s: not playable (data length %ld)", path, tmp.data_len);
        fclose(f);
        return NULL;
    }
    *out = tmp;
    return f;
}

static void feed_loop(void *arg)
{
    (void)arg;
    DIR *d = opendir(DIR_PATH);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) && s_track_count < TRACK_MAX) {
            char candidate[300];
            if (snprintf(candidate, sizeof(candidate), DIR_PATH "/%s", e->d_name) >= (int)sizeof(candidate)) continue;
            const size_t len = strlen(candidate);
            if (len < 4 || strcasecmp(candidate + len - 4, ".wav") != 0) continue;
            char *name = strdup_psram(candidate);
            if (name) s_tracks[s_track_count++] = name;
        }
        closedir(d);
    }
    if (s_track_count == 0) {
        ESP_LOGI(TAG, "no wav in %s: the tone engine will play", DIR_PATH);
        vTaskDelete(NULL);
        return;
    }
    int cur = s_selected;
    ESP_LOGI(TAG, "feeding %s", s_tracks[cur]);
    wav_info_t wi;
    FILE *f = track_open(s_tracks[cur], &wi);
    if (!f) {
        // the enumeration lists .wav names only, but refuse safely rather than spin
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
            if (s_selected != cur) {   // the UI picked another track (R56): hot-swap
                const int want = s_selected;
                if (!s_unplayable[want]) {   // refuse once: a retry every chunk storms the log and the SD
                    FILE *nf = track_open(s_tracks[want], &wi);
                    if (nf) {
                        fclose(f);
                        f = nf;
                        cur = want;
                        fseek(f, wi.data_off + 8, SEEK_SET);  // R20
                        ESP_LOGI(TAG, "track -> %s", s_tracks[cur]);
                    } else {
                        // refuse-and-stay: the ring and the old file keep flowing
                        s_unplayable[want] = true;
                        ESP_LOGE(TAG, "track %d refused, staying on %s", want, s_tracks[cur]);
                    }
                }
            }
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
                const int want = (int)n - written;
                const int w = ring_write(s_ring, chunk + written * 2, want);
                written += w;
                if (w < want) vTaskDelay(pdMS_TO_TICKS(2));   // partial or zero: a hot retry starves core 0 during slow drains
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
