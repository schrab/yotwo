### Task 1: Phase 0 — on-target FFT benchmark (`tools/bench_fft/`)

**Files:**
- Create: `tools/bench_fft/CMakeLists.txt`
- Create: `tools/bench_fft/sdkconfig.defaults`
- Create: `tools/bench_fft/main/CMakeLists.txt`
- Create: `tools/bench_fft/main/idf_component.yml`
- Create: `tools/bench_fft/main/main.c`
- Create: `tools/bench_fft/RESULTS.md`

**Interfaces:**
- Produces: measured cycle counts for `dsps_fft2r_fc32_ae32` / `_ansi` at N/2 = 1024/2048/4096 complex points, plus a derived stereo CPU% table — the gate for Task 2.

- [ ] **Step 1: Write the project files**

`tools/bench_fft/CMakeLists.txt`:

```cmake
# Standalone FFT benchmark (design Phase 0). Built with:
#   tools/idf.sh -C ../tools/bench_fft build
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(bench_fft)
```

`tools/bench_fft/sdkconfig.defaults`:

```text
CONFIG_IDF_TARGET="esp32"
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y
CONFIG_COMPILER_OPTIMIZATION_PERF=y
CONFIG_DSP_MAX_FFT_SIZE=8192
```

`tools/bench_fft/main/CMakeLists.txt`:

```cmake
idf_component_register(SRCS "main.c" INCLUDE_DIRS ".")
```

`tools/bench_fft/main/idf_component.yml`:

```yaml
dependencies:
  idf: ">=5.3"
  espressif/esp-dsp: "==1.4.0"
```

- [ ] **Step 2: Write `tools/bench_fft/main/main.c`**

```c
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

typedef esp_err_t (*fft_fn)(float *, int);

static float time_fn(fft_fn fn, fft_fn bitrev, float *data, int nc, int runs) {
    for (int i = 0; i < 3; i++) { fn(data, nc); bitrev(data, nc); }   // warm cache/flash
    uint32_t best = ~0u;
    for (int r = 0; r < runs; r++) {
        uint32_t t0 = esp_cpu_get_cycle_count();
        fn(data, nc);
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

        const float ae32_us = time_fn(dsps_fft2r_fc32_ae32, dsps_bit_rev_fc32_ansi, data, nc, RUNS);
        const float ansi_us = time_fn(dsps_fft2r_fc32_ansi, dsps_bit_rev_fc32_ansi, data, nc, RUNS);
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
```

**Note for the implementer:** after the first build, check the installed esp-dsp's actual signatures and adapt `main.c` if they differ (the timings are what matter, not these exact calls):

```bash
grep -rn "dsps_fft2r_init_fc32\|dsps_fft2r_fc32_ae32\|dsps_bit_rev_fc32" \
  tools/bench_fft/managed_components/espressif__esp-dsp/include/ | head
```

- [ ] **Step 3: Build (in WSL)**

```bash
cd ~/yotwo
tools/idf.sh -C ../tools/bench_fft build 2>&1 | tail -3
```

Expected: `Project build complete.` (first run fetches esp-dsp via the component manager).

- [ ] **Step 4: Flash and capture results**

Copy the artifact to the Windows checkout, then put the player in bootloader mode (hold EN to GND, tap RST, release RST, release EN) and flash from **Git Bash on Windows**:

```bash
# in WSL:
mkdir -p /mnt/c/Users/schra/Developer/yotwo/tools/bench_fft/build
cp tools/bench_fft/build/bench_fft.bin /mnt/c/Users/schra/Developer/yotwo/tools/bench_fft/build/
# in Git Bash:
esptool --chip esp32 --port COM11 --baud 115200 --before no-reset --after no-reset \
    write-flash 0x10000 C:\\Users\\schra\\Developer\\yotwo\\tools\\bench_fft\\build\\bench_fft.bin
```

Tap RST to run, then capture ~15 s of log (Git Bash):

```bash
python -m serial.tools.miniterm COM11 115200 | tee /tmp/bench.log   # Ctrl-] to exit
```

Expected: one `n=... ae32 ... us, ansi ... us` line and four `K=... D=...` lines per size, then `bench done`.

- [ ] **Step 5: Transcribe results and commit**

Copy the log lines into `tools/bench_fft/RESULTS.md` with a one-line header (chip revision from the boot log — this board is rev v1.0, the slow case). Commit:

```bash
git add tools/bench_fft
git commit -m "Phase 0: on-target FFT benchmark (esp-dsp ae32 vs ansi, stereo CPU estimates)"
```

---

