// Phase 0 FFT benchmark: how long does an esp-dsp complex FFT + bit-reverse take
// in internal RAM on this chip, and what does that mean for stereo paulstretch?
// The paulstretch engine uses n-sample real FFTs built on n/2-complex kernels,
// so the sizes benched here are n/2 = 1024 / 2048 / 4096 (n = 2048 / 4096 / 8192).
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "dsps_fft2r.h"

static const char *TAG = "bench";

#define FS 44100.0f
#define RUNS 30

static uint32_t s_rng = 0x12345678;
static float lcg(void) { s_rng = s_rng * 1664525u + 1013904223u; return (int32_t)s_rng / 2147483648.0f; }

// esp-dsp 1.4.0: the kernels are dsps_fft2r_fc32_ae32_ / _ansi_ (data, N, w table);
// the brief's 2-arg names are function-like macros, so time the real 3-arg
// functions with the global twiddle table — identical to the macro expansion.
typedef esp_err_t (*fft_fn)(float *, int, float *);
typedef esp_err_t (*bitrev_fn)(float *, int);

static float time_fn(fft_fn fn, bitrev_fn bitrev, float *data, int nc, int runs) {
    for (int i = 0; i < 3; i++) { fn(data, nc, dsps_fft_w_table_fc32); bitrev(data, nc); }   // warm cache/flash
    uint32_t best = ~0u;
    for (int r = 0; r < runs; r++) {
        uint32_t t0 = esp_cpu_get_cycle_count();
        fn(data, nc, dsps_fft_w_table_fc32);
        bitrev(data, nc);
        const uint32_t t1 = esp_cpu_get_cycle_count();
        if (t1 - t0 < best) best = t1 - t0;   // best-of: interference only ever adds
    }
    return best / 240.0f;  // microseconds at 240 MHz
}

void app_main(void) {
    // esp-dsp needs its twiddle tables before the kernels are used.
    ESP_ERROR_CHECK(dsps_fft2r_init_fc32(NULL, CONFIG_DSP_MAX_FFT_SIZE));
    ESP_LOGI(TAG, "free internal: %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

    for (int n = 2048; n <= 8192; n <<= 1) {   // real-FFT length
        const int nc = n / 2;                  // complex kernel size
        float *data = heap_caps_malloc(nc * 2 * sizeof(float), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        for (int i = 0; i < nc * 2; i++) data[i] = lcg();

        const float ae32_us = time_fn(dsps_fft2r_fc32_ae32_, dsps_bit_rev_fc32_ansi, data, nc, RUNS);
        const float ansi_us = time_fn(dsps_fft2r_fc32_ansi_, dsps_bit_rev_fc32_ansi, data, nc, RUNS);
        // Forward+inverse pair ≈ 2 × forward (same kernel shape).
        // Per output hop the engine does an IFFT every hop and an FFT every D-th hop:
        //   pair_us × (1 + 1/D) per hop, hops/s = fs × K / n, two channels.
        ESP_LOGI(TAG, "n=%d nc=%d ae32 %.0f us, ansi %.0f us", n, nc, ae32_us, ansi_us);
        for (int K = 4; K <= 8; K <<= 1) {
            const float hop_us = 1e6f * K / FS;
            const float hops_s = FS * K / n;
            for (int D = 1; D <= 4; D <<= 1) {
                const float per_hop = ae32_us * (1.0f + 1.0f / D);   // decimated pair
                const float pct = 200.0f * per_hop * hops_s / 1e6f;  // 2 channels, ×100
                ESP_LOGI(TAG, "  K=%d D=%d: hop %6.0f us, stereo est %5.1f%% of one core", K, D, hop_us, pct);
            }
        }
        free(data);
    }
    ESP_LOGI(TAG, "bench done");
}
