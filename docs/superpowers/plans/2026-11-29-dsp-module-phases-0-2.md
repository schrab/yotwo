# DSP Module Phases 0–2 Implementation Plan (FFT benchmark → stripped skeleton → paulstretch stereo)

> **Status (2026-11-30):** all 16 tasks shipped at `35125db`; the dated steps and checkboxes below are history, not a to-do list — the binding record of deviations is the SDD ledger's Rulings (R1-R68).

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the yotwo audiobook firmware with the DSP-module skeleton and prove paulstretch: 20× stereo time-stretch of a WAV from the SD card, glitch-free, with knob control — the spec's Phase 0/1/2 acceptance.

**Architecture:** Own paulstretch engine on esp-dsp's `dsps_fft2r_fc32_ae32` (spec Approach 1), DSP core in plain C11 under `firmware/main/dsp/` (host-testable, no ESP-IDF headers, like `ui_core.c` before it). FFT scratch/twiddles/window in internal RAM, file buffering in PSRAM, audio task never blocks except on the I2S write.

**Tech Stack:** ESP-IDF (v5.4.2 installed on this machine — see Global Constraints), esp-dsp v1.4.0 (pinned, same as ctag-tbd), C11 + FreeRTOS, numpy (desktop reference generator), self-contained shell-script host tests (repo's existing pattern).

**Spec:** `docs/superpowers/specs/2026-11-29-dsp-module-design.md`. Phases 3–4 (viz, sensors, UI overlays, RF sniffer) are a **separate later plan**; the generic engine-registry/param-table framework described in the spec is deferred to that plan — this plan wires parameters through a minimal `runtime` layer instead (documented deviation, nothing to build UI against yet).

## Global Constraints

- Repo is GPL-3.0; comment style matches existing code (lowercase, explanatory, explains *why*).
- **Environment split (two clones of this repo):** all builds, host tests, `python3` and the simulator run in the **WSL Ubuntu clone at `~/yotwo`** (Task 0 installs ESP-IDF v5.5.2 there, per `docs/building.md`). The **Windows checkout** `C:\Users\schra\Developer\yotwo` (this session) is for git and the hardware side: flashing and serial capture on **COM11**. Build artifacts cross over with a copy (e.g. `cp build/yotwo.bin /mnt/c/Users/schra/Developer/yotwo/build/`) before each esptool call. From Git Bash, WSL commands run as `wsl -e bash -lc '...'`.
- Serial capture is `python -m serial.tools.miniterm COM11 115200` from Git Bash (pyserial ships with esptool; exit with Ctrl-]) — the Windows ESP-IDF is not used. Crash backtraces decode in WSL with its xtensa `addr2line` on the ELF copied over the same way.
- ESP-IDF version is **v5.5.2** (as AGENTS.md and `docs/building.md` say), installed inside WSL by Task 0. If v5.5.2 misbehaves on this project, fall back to a v5.4.2 WSL install and record it.
- **FFT lifetime is a global singleton**: one `fft_init(n)` size live at a time. The audio pipeline owns it (`fft_init` at boot / on window rebuild); engines only *check* it with `fft_ready(n)` and refuse to start otherwise. Host tests call `fft_init` themselves.
- `tools/idf.sh` refuses `flash`/`erase*`. Flashing goes through esptool with the player in manual bootloader mode: hold EN to GND, tap RST to GND, release RST, release EN; then `esptool --chip esp32 --port COM11 --baud 115200 --before no-reset --after no-reset write-flash ...`. **COM11 only** (COM6 corrupts sync). Never connect the adapter's 3.3/5 V; keep the player on charge while flashing.
- After `--after no-reset` writes, tap RST once to run the app. Capture logs with `python -m serial.tools.miniterm COM11 115200` from Git Bash (Ctrl-] exits).
- `python3` is native in WSL; numpy comes from `python3-numpy` (Task 0). The Windows-side `python` (3.13, numpy 2.1.3) exists for ad-hoc use only.
- Host-compiled DSP files (`dsp/ring.c`, `dsp/wav.c`, `dsp/fft.c`, `dsp/fft_host.c`, `dsp/features.c`, `dsp/ps.c`, `dsp/decor.c`) must not include any ESP-IDF header; they compile on the desktop with plain `cc`.
- DSP maths is float-only: every literal gets an `f` suffix; no `double` promotion in hot paths.
- Nothing in the FFT hot path touches PSRAM. Audio task takes no locks. Bootloader, partition table, and the backup/restore flow are never changed.
- `firmware/main/abspresso/` is deleted by Task 3 — the `tools/sync_abspresso.sh` invariant dies with it; do not attempt to keep it.
- The local modification to `tools/backup.sh` is user work: do not revert or edit it.

---

### Task 0: Workstation bring-up + baseline build (WSL)

**Files:** none created in-repo (environment only). The repo is cloned to `~/yotwo` inside WSL.

**Interfaces:**
- Produces: a WSL environment that builds the firmware (`tools/idf.sh build`), compiles and runs the host tests (`gcc`, `python3`, numpy), and copies build artifacts to the Windows checkout for flashing. Everything downstream depends on this.

- [x] **Step 1: Clone the repo in WSL and install the native packages**

The user clones the repo into WSL (`git clone https://github.com/schrab/yotwo ~/yotwo`), then:

```bash
sudo apt update && sudo apt install -y build-essential python3-numpy git
gcc --version | head -1      # expect Ubuntu's gcc
python3 -c "import numpy; print(numpy.__version__)"
```

- [x] **Step 2: Install ESP-IDF v5.5.2 inside WSL**

(Executed with **v5.5.6**, the latest v5.5 patch, per the owner's call while
watching download sizes: v5.5.6's xtensa toolchain was already in
`~/.espressif`, v5.5.2's was not. `tools/idf.sh`, `docs/building.md` and
`AGENTS.md` were updated to match. The v5.5.6 GCC revision also started
erroring on the old UI's deliberate `strncpy` truncations — fixed with an
explicit `memcpy`, the toolchain checkout lives at `~/esp/v5.5.6/esp-idf`.)

```bash
git clone -b v5.5.2 --recursive https://github.com/espressif/esp-idf.git ~/esp/v5.5.2/esp-idf
~/esp/v5.5.2/esp-idf/install.sh esp32
```

(`tools/idf.sh` looks for `$IDF_PATH`, else `~/esp/v5.5.2/esp-idf` — no env vars needed. First run takes a while and downloads the xtensa toolchain.)

- [x] **Step 3: Baseline build of the untouched firmware**

```bash
cd ~/yotwo
tools/idf.sh build 2>&1 | tail -5
```

Expected: `Project build complete.` (first run sets up IDF's python environment; 10–20 minutes). If it fails for a reason that is clearly the firmware not the toolchain, record the exact error and report BLOCKED — do not try to fix the firmware here.

- [x] **Step 4: Baseline host tests pass on the untouched repo**

```bash
cd ~/yotwo && tools/tests/run_all.sh
```

Expected: `ALL PASSED` (ui, small units, favourites scan, setup page, web — all pre-strip tests).

- [x] **Step 5: Prove the artifact path to the Windows flasher**

```bash
mkdir -p /mnt/c/Users/schra/Developer/yotwo/build
cp build/yotwo.bin /mnt/c/Users/schra/Developer/yotwo/build/
ls -la /mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin
```

(The Windows checkout's `build/` is the staging point every flashing task copies to. It is gitignored — nothing to commit.)

---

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

### Task 2: Phase 0 gate — pick N/K/D, record in the spec

**Files:**
- Modify: `docs/superpowers/specs/2026-11-29-dsp-module-design.md` (the "Stereo budget" bullet)

**Interfaces:**
- Produces: the chosen default `n`, `k`, `decim` that Tasks 9–14 build against; the measured numbers cited in the spec.

- [x] **Step 1: Read the benchmark table from `tools/bench_fft/RESULTS.md`**

Decision rule (from the spec): stereo must fit in **< 50%** of one core at N=4096/K=8/D=4; fallbacks N=4096/K=4/D=4, then mono (Task 15). Record the chosen triple as **n = ..., k = ..., decim = ...** in the spec bullet, together with the measured ae32 microseconds at that size (replace the Qwen estimates in that paragraph — keep the reasoning sentence).

- [x] **Step 2: Sanity-check the choice against the hop budget**

At n=4096, K=8: hop = 512 samples = 11.61 ms = 2.79 M cycles at 240 MHz. The measured per-hop cost (IFFT every hop + FFT every 4th) must be ≤ 1.39 M cycles (50%). If it is not, drop to K=4 (hop 23.2 ms) and re-check; if neither fits, stop and report — the spec's fallback ladder is mono (Task 15), never PSRAM-resident FFT.

- [x] **Step 3: Commit**

```bash
git add docs/superpowers/specs/2026-11-29-dsp-module-design.md
git commit -m "Phase 0 gate: measured FFT budget, chose n/k/decim defaults"
```

---

### Task 3: Strip the firmware to the DSP skeleton

**Files:**
- Delete: `firmware/main/abspresso/` (whole tree), `firmware/main/setup/`, `firmware/main/web/`, `firmware/main/compat/`, `firmware/main/cards.*`, `firmware/main/favourites.*`, `firmware/main/offline.*`, `firmware/main/cover16.*`, `firmware/main/names.*`, `firmware/main/hardware/nfc.*`, `firmware/main/ui/ui_core.c`, `firmware/main/ui/ui_core.h`, `firmware/main/ui/ui.c`, `firmware/main/ui/ui_host.h`
- Delete: `tools/tests/ui_scenarios.sh`, `tools/tests/favourites_scan.sh`, `tools/tests/setup_page.sh`, `tools/tests/web_units.sh`
- Modify: `tools/tests/run_all.sh`, `tools/tests/small_units.sh`
- Modify: `firmware/main/main.c` (rewrite), `firmware/main/ui/ui.c` (rewrite), `firmware/main/ui/ui.h` (rewrite), `firmware/main/hardware/input.h` (absorb `ui_event_t`), `firmware/main/CMakeLists.txt` (rewrite), `firmware/main/idf_component.yml` (rewrite), `firmware/sdkconfig.defaults` (edit)

**Interfaces:**
- Consumes: `board_*`, `display_*`, `gfx_*`, `input_init`, `accel_init`, `battery_*`, `power_*`, `storage_*`, `ring_init` — all existing.
- Produces: a firmware that boots to a status screen on the matrix, logs knob events, and a test suite that still passes. Tasks 4+ add `dsp/` into this skeleton. The UI keeps four getters other tasks call: `int ui_stretch(void)`, `int ui_window(void)`, `bool ui_frozen(void)`, `bool ui_paused(void)`.

- [ ] **Step 1: Delete the dropped code**

```bash
cd /c/Users/schra/Developer/yotwo
git rm -r firmware/main/abspresso firmware/main/setup firmware/main/web firmware/main/compat
git rm firmware/main/cards.c firmware/main/cards.h firmware/main/favourites.c firmware/main/favourites.h
git rm firmware/main/offline.c firmware/main/offline.h firmware/main/cover16.c firmware/main/cover16.h
git rm firmware/main/names.c firmware/main/names.h firmware/main/hardware/nfc.c firmware/main/hardware/nfc.h
git rm firmware/main/ui/ui_core.c firmware/main/ui/ui_core.h firmware/main/ui/ui_host.h firmware/main/ui/ui.c
git rm tools/tests/ui_scenarios.sh tools/tests/favourites_scan.sh tools/tests/setup_page.sh tools/tests/web_units.sh
```

`ui.c` is deleted here and recreated below (simpler than editing a 900-line file down).

- [ ] **Step 2: Rewrite `firmware/main/CMakeLists.txt`**

```cmake
# The DSP module: board layer, the two-knob status UI, and dsp/ (added by Task 4).
# abspresso/ and its network stack are gone; the device is a generative-audio module.
idf_component_register(SRC_DIRS "hardware" "ui"
                       INCLUDE_DIRS "." "hardware" "ui")
```

- [ ] **Step 3: Rewrite `firmware/main/idf_component.yml`**

```yaml
dependencies:
  idf: ">=5.3"
  espressif/esp-dsp: "==1.4.0"
```

(esp-dsp is fetched now even though nothing uses it until Task 6 — one manifest edit instead of two.)

- [ ] **Step 4: Edit `firmware/sdkconfig.defaults`**

Remove these lines (OTA rollback is meaningless with a single cable-flashed app; the JPEG ROM option belonged to the cover-art decoder):

```text
# Over-the-air updates: a new image is on trial at its first start, and the bootloader goes
# back to the previous one unless the app says it is good (see web/ota.c).
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
```

```text
# Use esp_jpeg's own TJpgDec rather than the older copy in the ESP32's ROM, which rejected
# about a third of one library's covers as an unsupported JPEG variant (error 8).
CONFIG_JD_USE_ROM=n
```

Add (esp-dsp's twiddle-table ceiling; 8192 is the largest real-FFT length the engine may use):

```text
# esp-dsp: largest FFT the paulstretch engine builds tables for (n/2 = 4096 complex).
CONFIG_DSP_MAX_FFT_SIZE=8192
```

- [ ] **Step 5: Move `ui_event_t` into `firmware/main/hardware/input.h`**

`input.h` currently declares only `input_init` / `input_knobs_held` and takes the event types from `ui_host.h` (deleted). Add to `input.h`:

```c
#include <stdbool.h>
#include "freertos/queue.h"

typedef enum {
    UI_EV_L_TURN,      // left knob, delta = detents (+ clockwise)
    UI_EV_L_PRESS,
    UI_EV_L_HOLD,
    UI_EV_R_TURN,      // right knob
    UI_EV_R_PRESS,
    UI_EV_R_HOLD,
    UI_EV_BOTH,        // both knobs pressed together
    UI_EV_POWER_HOLD,
    UI_EV_CARD_IN,     // a card was put in the slot
    UI_EV_CARD_OUT,    // ...and taken out
    UI_EV_POWER_PRESS, // the power button pressed briefly
    UI_EV_PLUGGED,     // external power connected
    UI_EV_UNPLUGGED,   // ...and disconnected
} ui_event_type_t;

typedef struct {
    ui_event_type_t type;
    int delta;
} ui_event_t;
```

(Keep the existing `input_init` / `input_knobs_held` declarations. `input.c` needs no change — it already posts `ui_event_t`.)

- [ ] **Step 6: Rewrite `firmware/main/ui/ui.h` and `firmware/main/ui/ui.c`**

`ui.h`:

```c
#pragma once
// The DSP module's minimal UI: a status line on the matrix, knobs adjusting the engine,
// the power button switching off. The purpose-built overlay UI arrives with the viz plan.
#include <stdbool.h>
#include "freertos/queue.h"

void ui_init(QueueHandle_t events);
// What the knobs currently say (for runtime.h to push into the engine, Task 14).
int ui_stretch(void);
int ui_window(void);
bool ui_frozen(void);
bool ui_paused(void);
```

`ui.c`:

```c
#include "ui.h"

#include <stdio.h>
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "board.h"
#include "display.h"
#include "gfx.h"
#include "input.h"

static const char *TAG = "ui";

// What the knobs currently say. The engine (Task 14) reads these through runtime.h;
// until then they are displayed only, so the controls can be proven on hardware.
static int s_stretch_idx = 6;  // index into the stretch table
static int s_window_idx = 1;   // index into the window table
static bool s_frozen, s_paused;

static const int STRETCH[] = { 1, 2, 3, 5, 8, 12, 16, 20, 26, 32, 40 };
#define STRETCH_N (sizeof(STRETCH) / sizeof(STRETCH[0]))
static const int WINDOW[] = { 2048, 4096, 8192 };
#define WINDOW_N (sizeof(WINDOW) / sizeof(WINDOW[0]))

int ui_stretch(void) { return STRETCH[s_stretch_idx]; }
int ui_window(void) { return WINDOW[s_window_idx]; }
bool ui_frozen(void) { return s_frozen; }
bool ui_paused(void) { return s_paused; }

static void draw(void)
{
    gfx_clear();
    char line[24];
    snprintf(line, sizeof(line), "X%d", STRETCH[s_stretch_idx]);
    gfx_text_centered(line, 3, GFX_WHITE);
    snprintf(line, sizeof(line), "N%d%s%s", WINDOW[s_window_idx],
             s_frozen ? " F" : "", s_paused ? " P" : "");
    gfx_text_centered(line, 9, GFX_ORANGE);
    gfx_flush();
}

static void ui_task(void *arg)
{
    for (;;) {
        ui_event_t ev;
        if (xQueueReceive((QueueHandle_t)arg, &ev, portMAX_DELAY) != pdTRUE) continue;
        switch (ev.type) {
        case UI_EV_L_TURN: {
            int i = s_stretch_idx + ev.delta;
            if (i < 0) i = 0;
            if (i >= (int)STRETCH_N) i = STRETCH_N - 1;
            s_stretch_idx = i;
            break;
        }
        case UI_EV_R_TURN: {
            int i = (s_window_idx + ev.delta) % (int)WINDOW_N;
            if (i < 0) i += WINDOW_N;
            s_window_idx = i;
            break;
        }
        case UI_EV_L_PRESS: s_frozen = !s_frozen; break;
        case UI_EV_L_HOLD:  s_paused = !s_paused; break;
        case UI_EV_POWER_HOLD:
            ESP_LOGI(TAG, "power off");
            gfx_clear();
            gfx_text_centered("BYE", 5, GFX_WHITE);
            gfx_flush();
            vTaskDelay(pdMS_TO_TICKS(1000));
            gfx_clear();
            gfx_flush();
            board_power_off();
            // On USB power the board stays up: wait for the button, then start afresh.
            vTaskDelay(pdMS_TO_TICKS(500));
            while (board_power_button_pressed()) vTaskDelay(pdMS_TO_TICKS(50));
            while (!board_power_button_pressed()) vTaskDelay(pdMS_TO_TICKS(50));
            esp_restart();
            break;
        default: break;  // card in/out, plug events: nothing to do in this UI yet
        }
        draw();
    }
}

void ui_init(QueueHandle_t events)
{
    draw();
    if (events) {
        xTaskCreatePinnedToCore(ui_task, "ui", 4096, events, 3, NULL, 1);
    } else {
        ESP_LOGW(TAG, "no controls: the UI will not respond");
    }
    ESP_LOGI(TAG, "ui up");
}
```

- [ ] **Step 7: Rewrite `firmware/main/main.c`**

```c
// yotwo DSP module: a generative-audio engine on the Yoto Player Gen 2 hardware.
// This main only brings the board up and starts the tasks; the audio pipeline lives
// in dsp/ (Task 8 onwards), the UI in ui/.
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "accel.h"
#include "board.h"
#include "battery.h"
#include "input.h"
#include "power.h"
#include "storage.h"
#include "ui.h"

static const char *TAG = "main";

// On the original ESP32 a 20 KB corner of instruction RAM is offered as heap. It only
// supports aligned 32-bit access, yet it is the first place heap_caps_malloc() looks for
// a plain MALLOC_CAP_INTERNAL request; copying bytes into such a block raises
// LoadStoreError. Uses the region up at start-up so nothing else can fall into it.
static void reserve_iram_heap(void)
{
    size_t taken = 0;
    for (size_t size = 16384; size >= 16; size /= 2) {
        for (;;) {
            void *p = heap_caps_malloc(size, MALLOC_CAP_EXEC | MALLOC_CAP_32BIT);
            if (!p) break;
            if ((uintptr_t)p >= 0x400A0000) {
                heap_caps_free(p);
                break;
            }
            taken += size;
        }
    }
    ESP_LOGI(TAG, "reserved %u bytes of IRAM heap", (unsigned)taken);
}

void app_main(void)
{
    reserve_iram_heap();
    // The power latch first: on battery, releasing the button before this runs switches off.
    const esp_err_t board_err = board_init();
    ESP_ERROR_CHECK(board_err);

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    ESP_LOGI(TAG, "PSRAM %u KB, internal free %u",
             (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    ESP_ERROR_CHECK(display_init());
    ring_init();
    accel_init(board_i2c_bus());  // carries on without the face-down nightlight if missing
    QueueHandle_t events = NULL;
    if (input_init(&events) != ESP_OK) {
        ESP_LOGE(TAG, "no controls");
        events = NULL;
    }
    ui_init(events);
    ESP_ERROR_CHECK(board_audio_init());
    storage_init();
    battery_init();
    power_init();

    // The audio pipeline (dsp/) starts here from Task 8 on. Until then the player
    // boots to the status screen and the knobs are proven by the log.
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}
```

- [ ] **Step 8: Rewrite `tools/tests/run_all.sh` and `tools/tests/small_units.sh`**

`run_all.sh`:

```sh
#!/bin/sh
# Every desktop test. None needs the player or the ESP-IDF toolchain; a C compiler and
# python3 are enough.
cd "$(dirname "$0")/../.."
status=0
cc -std=c11 -w -O1 -Itools/ui_sim -Ifirmware/main/ui -o "${TMPDIR:-/tmp}/yotwo_ui_units" \
   tools/tests/ui_units.c firmware/main/ui/gfx.c -lm \
  && "${TMPDIR:-/tmp}/yotwo_ui_units" || status=1
tools/tests/small_units.sh || status=1
# dsp/ tests are added by Task 4 onwards as dsp_units.sh.
[ $status = 0 ] && echo "ALL PASSED" || echo "SOME FAILED"
exit $status
```

`small_units.sh` keeps only the battery-curve section (the token scanner came from `abs_api.c` and `output_for` from the old `ui.c`, both gone):

```sh
#!/bin/sh
# Desktop test of small self-contained firmware functions: the battery curve.
set -e
cd "$(dirname "$0")/../.."
OUT="${TMPDIR:-/tmp}/yotwo_small_units"
{
  printf '%s\n' '#include <stdio.h>' '#include <stdbool.h>'
  sed -n '/^static int percent_from/,/^}/p' firmware/main/hardware/battery.c
  cat <<'C'
static int pass, fail;
#define CHECK(what, cond) do { if (cond) pass++; else { fail++; printf("FAIL: %s\n", what); } } while (0)
int main(void)
{
    CHECK("empty at 3.30 V and below", percent_from(3300) == 0 && percent_from(2900) == 0);
    CHECK("full at 4.10 V and above", percent_from(4100) == 100 && percent_from(4250) == 100);
    CHECK("3.70 V is 38 %", percent_from(3700) == 38);
    int last = 0, ok = 1;
    for (int mv = 3000; mv <= 4300; mv++) { const int p = percent_from(mv); if (p < last || p < 0 || p > 100) ok = 0; last = p; }
    CHECK("never falls as the voltage rises, and stays within 0..100", ok);
    printf("small units: %d passed, %d failed\n", pass, fail);
    return fail != 0;
}
C
} > "$OUT.c"
cc -w -o "$OUT" "$OUT.c"
"$OUT"
```

- [ ] **Step 9: Build, test, flash, verify**

```bash
# in WSL:
tools/idf.sh build 2>&1 | tail -3        # expect Project build complete.
tools/tests/run_all.sh                   # expect ALL PASSED
cp build/yotwo.bin /mnt/c/Users/schra/Developer/yotwo/build/
# in Git Bash on Windows, player in bootloader mode first:
esptool --chip esp32 --port COM11 --baud 115200 --before no-reset --after no-reset \
    write-flash 0x10000 C:\\Users\\schra\\Developer\\yotwo\\build\\yotwo.bin
```

Tap RST, then capture (Git Bash): `python -m serial.tools.miniterm COM11 115200`. Expected: `main: PSRAM ...`, `ui: ui up`; the matrix shows `X16 / N4096`; turning/pressing the knobs logs `left turn +1` etc. from `input.c` (its ESP_LOGI of every event stays: the controls are still being proven).

- [ ] **Step 10: Commit**

```bash
git add -A
git commit -m "Strip to the DSP module skeleton: board + input + minimal status UI; abspresso/web/OTA/cards gone"
```

---

### Task 4: SPSC frame ring (`dsp/ring`) + host tests

**Files:**
- Create: `firmware/main/dsp/mem.h`, `firmware/main/dsp/mem.c`, `firmware/main/dsp/ring.h`, `firmware/main/dsp/ring.c`
- Create: `tools/tests/dsp_units.sh`, `tools/tests/dsp_test_main.c`
- Modify: `firmware/main/CMakeLists.txt` (add `dsp` to SRC_DIRS/INCLUDE_DIRS), `tools/tests/run_all.sh` (add dsp_units.sh)

**Interfaces:**
- Produces: `void *dsp_malloc_internal(size_t)`, `void *dsp_malloc_psram(size_t)`, `void dsp_free(void *)`; `ring_t *ring_new(int frames, int frame_bytes, void *(*alloc)(size_t))`, `void ring_free(ring_t *)`, `int ring_write(ring_t *, const void *, int frames)` (returns frames written, ≤ requested), `int ring_read(ring_t *, void *, int frames)` (returns frames read), `int ring_count(const ring_t *)`, `int ring_space(const ring_t *)`, `void ring_reset(ring_t *)`. Tasks 8 and 14 rely on these exact names.

- [x] **Step 1: Write the failing tests** — create `tools/tests/dsp_test_main.c`:

```c
// Desktop tests for firmware/main/dsp: pure C, no ESP-IDF. Run by tools/tests/dsp_units.sh.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int pass, fail;
#define CHECK(what, cond) do { if (cond) pass++; else { fail++; printf("FAIL: %s\n", what); } } while (0)

#include "ring.h"

static void test_ring(void)
{
    ring_t *r = ring_new(8, 4, malloc);   // 8 frames of 4 bytes
    CHECK("ring allocs", r != NULL);
    CHECK("new ring is empty", ring_count(r) == 0 && ring_space(r) == 8);

    const uint8_t in[6 * 4] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24 };
    CHECK("write more than space is clipped to space", ring_write(r, in, 6) == 6);
    CHECK("count reflects the clip", ring_count(r) == 6);
    uint8_t out[6 * 4];
    CHECK("read what was written", ring_read(r, out, 6) == 6);
    CHECK("first bytes survive", memcmp(out, in, 6 * 4) == 0);

    // Wraparound integrity: push a known LCG stream through far past the capacity.
    ring_reset(r);
    uint32_t s = 1, bad = 0;
    long total = 0;
    for (int i = 0; i < 100000; i++) {
        uint8_t w[4] = { s >> 24, s >> 16, s >> 8, s };
        const int n = 1 + (s % 5);
        const int wrote = ring_write(r, w, n > 3 ? 3 : n);
        if (wrote) {
            uint8_t rb[4];
            if (ring_read(r, rb, wrote) == wrote && memcmp(rb, w, wrote) != 0) bad++;
            total += wrote;
        }
        s = s * 1664525u + 1013904223u;
    }
    CHECK("100k frames survive wraparound", bad == 0 && total > 50000);
    CHECK("count never exceeded capacity", ring_count(r) <= 8);

    ring_free(r);
}

int main(void)
{
    test_ring();
    printf("dsp units: %d passed, %d failed\n", pass, fail);
    return fail != 0;
}
```

Create `tools/tests/dsp_units.sh`:

```sh
#!/bin/sh
# Desktop tests of the dsp/ core (ring, wav, fft, features, ps): plain C11, no ESP-IDF.
set -e
cd "$(dirname "$0")/../.."
OUT="${TMPDIR:-/tmp}/yotwo_dsp_units"
cc -std=c11 -w -O1 -Ifirmware/main/dsp -o "$OUT" \
   tools/tests/dsp_test_main.c \
   firmware/main/dsp/mem.c firmware/main/dsp/ring.c -lm
"$OUT"
```

- [x] **Step 2: Run to verify the tests fail**

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
```

Expected: compile error, `ring.h: No such file`.

- [x] **Step 3: Write `firmware/main/dsp/mem.h` and `mem.c`**

`mem.h`:

```c
#pragma once
// Memory with a stated home. The FFT hot path must stay in internal RAM (PSRAM is
// cache-mapped SPI and misses deadlines); file buffers belong in PSRAM. On the desktop
// both are plain malloc, so the dsp core is host-testable.
#include <stddef.h>

void *dsp_malloc_internal(size_t bytes);
void *dsp_malloc_psram(size_t bytes);
void dsp_free(void *p);
```

`mem.c`:

```c
#include "mem.h"
#include <stdlib.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"

void *dsp_malloc_internal(size_t bytes)
{
    // MALLOC_CAP_8BIT keeps the rev-1.0 aligned-access IRAM corner out of play.
    return heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void *dsp_malloc_psram(size_t bytes)
{
    return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void dsp_free(void *p) { free(p); }  // heap_caps memory is freed by free()

#else

void *dsp_malloc_internal(size_t bytes) { return malloc(bytes); }
void *dsp_malloc_psram(size_t bytes) { return malloc(bytes); }
void dsp_free(void *p) { free(p); }

#endif
```

- [x] **Step 4: Write `firmware/main/dsp/ring.h` and `ring.c`**

`ring.h`:

```c
#pragma once
// Single-producer / single-consumer frame ring, lock-free on one writer + one reader
// (the file task writes, the audio task reads). Free-running indices with
// acquire/release, as proven in ctag-tbd's SDAudio. Capacity must be a power of two.
#include <stddef.h>

typedef struct ring ring_t;

ring_t *ring_new(int frames, int frame_bytes, void *(*alloc)(size_t bytes));
void ring_free(ring_t *r);
// Writes at most `frames`; returns how many were written (0 if full).
int ring_write(ring_t *r, const void *data, int frames);
// Reads at most `frames`; returns how many were read (0 if empty).
int ring_read(ring_t *r, void *out, int frames);
int ring_count(const ring_t *r);
int ring_space(const ring_t *r);
void ring_reset(ring_t *r);
```

`ring.c`:

```c
#include "ring.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct ring {
    uint8_t *buf;
    int cap, frame_bytes, mask;
    atomic_int w, r;  // free-running frame indices
};

ring_t *ring_new(int frames, int frame_bytes, void *(*alloc)(size_t bytes))
{
    if (frames < 2 || (frames & (frames - 1)) || frame_bytes < 1 || !alloc) return NULL;
    ring_t *r = alloc(sizeof(ring_t));
    if (!r) return NULL;
    r->buf = alloc((size_t)frames * frame_bytes);
    if (!r->buf) {
        free(r);
        return NULL;
    }
    r->cap = frames;
    r->frame_bytes = frame_bytes;
    r->mask = frames - 1;
    atomic_init(&r->w, 0);
    atomic_init(&r->r, 0);
    return r;
}

void ring_free(ring_t *r)
{
    if (!r) return;
    free(r->buf);
    free(r);
}

int ring_write(ring_t *r, const void *data, int frames)
{
    const int space = ring_space(r);
    if (frames > space) frames = space;
    if (frames <= 0) return 0;
    const int w = atomic_load_explicit(&r->w, memory_order_relaxed);
    const uint8_t *src = data;
    const int tail = r->cap - (w & r->mask);
    const int first = frames < tail ? frames : tail;
    memcpy(r->buf + (size_t)(w & r->mask) * r->frame_bytes, src, (size_t)first * r->frame_bytes);
    memcpy(r->buf, src + (size_t)first * r->frame_bytes, (size_t)(frames - first) * r->frame_bytes);
    atomic_store_explicit(&r->w, w + frames, memory_order_release);
    return frames;
}

int ring_read(ring_t *r, void *out, int frames)
{
    const int count = ring_count(r);
    if (frames > count) frames = count;
    if (frames <= 0) return 0;
    const int rd = atomic_load_explicit(&r->r, memory_order_relaxed);
    uint8_t *dst = out;
    const int tail = r->cap - (rd & r->mask);
    const int first = frames < tail ? frames : tail;
    memcpy(dst, r->buf + (size_t)(rd & r->mask) * r->frame_bytes, (size_t)first * r->frame_bytes);
    memcpy(dst + (size_t)first * r->frame_bytes, r->buf, (size_t)(frames - first) * r->frame_bytes);
    atomic_store_explicit(&r->r, rd + frames, memory_order_release);
    return frames;
}

int ring_count(const ring_t *r)
{
    // Each side reads its own index relaxed and the other's possibly stale: the diff
    // only ever understates, which is safe for both.
    return atomic_load_explicit(&r->w, memory_order_relaxed) -
           atomic_load_explicit(&r->r, memory_order_relaxed);
}

int ring_space(const ring_t *r) { return r->cap - ring_count(r); }

void ring_reset(ring_t *r)
{
    atomic_store_explicit(&r->w, atomic_load_explicit(&r->r, memory_order_relaxed), memory_order_release);
}
```

- [x] **Step 5: Run the tests until green**

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
```

Expected: `dsp units: ... passed, 0 failed`.

- [x] **Step 6: Wire into the build and the suite**

`firmware/main/CMakeLists.txt` becomes:

```cmake
idf_component_register(SRC_DIRS "dsp" "hardware" "ui"
                       INCLUDE_DIRS "." "dsp" "hardware" "ui")
```

(The `dsp` directory exists from here on; later tasks only add files.)

`tools/tests/run_all.sh` gains one line before the status check:

```sh
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh || status=1
```

- [x] **Step 7: Target build + full suite + commit**

```bash
tools/idf.sh build 2>&1 | tail -3                 # expect Project build complete.
PATH="$HOME/bin:$PATH" tools/tests/run_all.sh     # expect ALL PASSED
git add -A
git commit -m "dsp: SPSC frame ring + internal/PSRAM allocator, desktop-tested"
```

---

### Task 5: WAV parser (`dsp/wav`) + host tests

**Files:**
- Create: `firmware/main/dsp/wav.h`, `firmware/main/dsp/wav.c`
- Modify: `tools/tests/dsp_test_main.c` (add test_wav + call), `tools/tests/dsp_units.sh` (add wav.c)

**Interfaces:**
- Produces: `int wav_parse(const uint8_t *buf, size_t len, wav_info_t *out)` returning 0 or a `WAV_ERR_*` code; `struct wav_info_t { int rate, channels, bits; long data_off, data_len; }`. The file task (Task 8) parses its first 64 KB through this.

- [x] **Step 1: Write the failing tests** (append to `dsp_test_main.c`; add `test_wav();` to `main()`; add `firmware/main/dsp/wav.c` to dsp_units.sh's compile line):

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

- [x] **Step 2: Run to verify failure** — `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh` → compile error, `wav.h: No such file`.

- [x] **Step 3: Write `firmware/main/dsp/wav.h` and `wav.c`**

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

- [x] **Step 4: Run to green** — `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh` → 0 failed.

- [x] **Step 5: Commit**

```bash
git add -A
git commit -m "dsp: WAV header parser, desktop-tested (PCM16 mono/stereo only)"
```

---

### Task 6: FFT layer (`dsp/fft`) + host tests

**Files:**
- Create: `firmware/main/dsp/fft.h`, `firmware/main/dsp/fft_priv.h`, `firmware/main/dsp/fft.c`, `firmware/main/dsp/fft_host.c`, `firmware/main/dsp/fft_esp.c`
- Modify: `tools/tests/dsp_test_main.c`, `tools/tests/dsp_units.sh` (add fft.c fft_host.c; **not** fft_esp.c)
- Modify: `firmware/main/CMakeLists.txt` (exclude fft_host.c on target)

**Interfaces:**
- Produces: `int fft_init(int n)` (0 ok; builds tables; global singleton — one size live at a time), `int fft_ready(int n)` (non-zero if the live size is n), `void fft_deinit(void)`, `void fft_forward(float *buf, int n)`, `void fft_inverse(float *buf, int n)` (roundtrip ≈ identity), `const char *fft_backend(void)`.
- **Spectrum layout** (everything downstream depends on it): `buf` holds `n` floats in place. Slot 0 = DC (real), slot 1 = Nyquist (real). Bin k (1 ≤ k ≤ n/2−1) lives at slots 2k (re) and 2k+1 (im). Magnitude helpers index accordingly (`ps.c` Task 10, `features.c` Task 7).
- `fft_priv.h`: `void fft_cforward(float *data, int nc)` — unnormalised complex FFT, interleaved re/im, implemented by `fft_host.c` (desktop) and `fft_esp.c` (target); `fft_cinverse` is derived from it once, in `fft.c`; the table hooks `fft_backend_init_tables/deinit_tables` are implemented by `fft_esp.c` only and called by `fft.c` under `ESP_PLATFORM`.

- [x] **Step 1: Write the failing tests** (append; add `firmware/main/dsp/fft.c firmware/main/dsp/fft_host.c` to dsp_units.sh):

```c
#include "fft.h"
#include <math.h>

static void test_fft(void)
{
    CHECK("fft refuses non-power-of-two", fft_init(4000) != 0);
    CHECK("fft takes 4096", fft_init(4096) == 0);
    CHECK("fft_ready agrees", fft_ready(4096) != 0 && fft_ready(8192) == 0);
    CHECK("backend is named", fft_backend() != NULL && fft_backend()[0] != 0);

    // A sine at bin 64 must appear at 64 and at its mirror n/2-64.
    const int n = 4096;
    float buf[4096];
    for (int i = 0; i < n; i++) buf[i] = 0.5f * sinf(2.0f * 3.14159265f * 64.0f * i / n);
    fft_forward(buf, n);
    const float mag64 = sqrtf(buf[2 * 64] * buf[2 * 64] + buf[2 * 64 + 1] * buf[2 * 64 + 1]);
    const float magmir = sqrtf(buf[2 * (n / 2 - 64)] * buf[2 * (n / 2 - 64)] + buf[2 * (n / 2 - 64) + 1] * buf[2 * (n / 2 - 64) + 1]);
    CHECK("sine peaks at its bin", fabsf(mag64 - 0.5f * n / 2) < 0.01f * n);
    CHECK("and at its mirror", fabsf(magmir - 0.5f * n / 2) < 0.01f * n);
    CHECK("DC slot holds DC (near zero here)", fabsf(buf[0]) < 0.01f * n);
    CHECK("Nyquist slot holds Nyquist (near zero here)", fabsf(buf[1]) < 0.01f * n);

    // Roundtrip identity on a random signal. This test is the definition of correct
    // for the composite: if it fails, fix the algebra, never the tolerance.
    uint32_t s = 7;
    float ref[4096];
    for (int i = 0; i < n; i++) {
        s = s * 1664525u + 1013904223u;
        ref[i] = buf[i] = (int32_t)s / 2147483648.0f;
    }
    fft_forward(buf, n);
    fft_inverse(buf, n);
    float err = 0;
    for (int i = 0; i < n; i++) if (fabsf(buf[i] - ref[i]) > err) err = fabsf(buf[i] - ref[i]);
    CHECK("roundtrip identity", err < 1e-3f);

    // Impulse: flat magnitude across bins (even and odd positions both).
    for (int pos = 0; pos < 2; pos++) {
        for (int i = 0; i < n; i++) buf[i] = 0;
        buf[pos] = 1;
        fft_forward(buf, n);
        int flat = 1;
        for (int k = 1; k < n / 2 && flat; k++) {
            const float m = sqrtf(buf[2 * k] * buf[2 * k] + buf[2 * k + 1] * buf[2 * k + 1]);
            if (fabsf(m - 1) > 0.02f) flat = 0;
        }
        CHECK(pos == 0 ? "even impulse is flat" : "odd impulse is flat", flat);
    }

    // Same at 8192: the tables rebuild for the largest size only when asked.
    CHECK("re-init at 8192", fft_init(8192) == 0);
    CHECK("ready moved to 8192", fft_ready(4096) == 0 && fft_ready(8192) != 0);
    fft_deinit();
}
```

- [x] **Step 2: Run to verify failure** (`fft.h: No such file`).

- [x] **Step 3: Write the headers**

`fft.h`:

```c
#pragma once
// Real FFT of n samples (n a power of two, 2048..8192), in place, with the Nyquist bin
// packed into slot 1 — the kissfft layout:
//   slot 0        DC (real)
//   slot 1        Nyquist (real)
//   slots 2k,2k+1 bin k for 1 <= k <= n/2-1 (re, im)
// fft_forward leaves the unnormalised spectrum; fft_inverse scales by 1/n, so
// inverse(forward(x)) is x again. Backends: esp-dsp ae32 on target, portable C on the
// desktop. Lifetime is a global singleton — one size live at a time; the audio pipeline
// owns it, engines only ask fft_ready().
int fft_init(int n);
int fft_ready(int n);
void fft_deinit(void);
void fft_forward(float *buf, int n);
void fft_inverse(float *buf, int n);
const char *fft_backend(void);
```

`fft_priv.h`:

```c
#pragma once
// Backend primitives. fft.c builds the real FFT on top of fft_cforward; fft_host.c and
// fft_esp.c provide that one function (and, on target, the table hooks).
void fft_cforward(float *data, int nc);          // unnormalised, interleaved re/im, in place
void fft_cinverse(float *data, int nc);          // ditto, defined once in fft.c via conjugation
#ifdef ESP_PLATFORM
int fft_backend_init_tables(int max_nc);         // esp-dsp's global twiddle tables
void fft_backend_deinit_tables(void);
#endif
```

- [x] **Step 4: Write `dsp/fft.c`** (the shared real-FFT composite; the maths is the standard even/odd split, verified against kissfft's `kiss_fftr.c` formulation and by the roundtrip and flatness tests below — including at the DC/Nyquist packing, which halved values are tested by the odd-impulse flatness test)

```c
#include "fft.h"
#include "fft_priv.h"

#include <math.h>
#include <stdlib.h>
#include "mem.h"

static int s_n;
static float *s_tw;   // n/2-1 pairs (cos, sin) of e^{-2 pi i k / n}, k = 1..n/2-1 (index k-1)

int fft_init(int n)
{
    if (n < 2048 || n > 8192 || (n & (n - 1)) != 0) return -1;
    fft_deinit();
#ifdef ESP_PLATFORM
    if (fft_backend_init_tables(n / 2) != 0) return -1;
#endif
    s_n = n;
    s_tw = dsp_malloc_internal((size_t)(n / 2 - 1) * 2 * sizeof(float));
    if (!s_tw) { s_n = 0; return -1; }
    for (int k = 1; k < n / 2; k++) {
        const double a = -2.0 * 3.14159265358979323846 * k / n;
        s_tw[2 * (k - 1)] = (float)cos(a);
        s_tw[2 * (k - 1) + 1] = (float)sin(a);
    }
    return 0;
}

int fft_ready(int n) { return s_n == n; }

void fft_deinit(void)
{
#ifdef ESP_PLATFORM
    fft_backend_deinit_tables();
#endif
    dsp_free(s_tw);
    s_tw = NULL;
    s_n = 0;
}

#ifndef ESP_PLATFORM
const char *fft_backend(void) { return "ansi"; }   // fft_esp.c overrides on target
#endif

void fft_cinverse(float *data, int nc)
{
    // Unnormalised inverse = conj ∘ forward ∘ conj.
    for (int k = 0; k < nc; k++) data[2 * k + 1] = -data[2 * k + 1];
    fft_cforward(data, nc);
    for (int k = 0; k < nc; k++) data[2 * k + 1] = -data[2 * k + 1];
}

void fft_forward(float *buf, int n)
{
    if (n != s_n) return;
    const int nc = n / 2;
    // The caller hands us n floats already packed: even samples in the re slots, odd
    // samples in the im slots (ps.c fills it that way). X = E + W·O with E/O the spectra
    // of the even/odd sequences, W[k] = e^{-2 pi i k / n}; E and O are read off the
    // n/2-complex transform Z as half-sum / half-difference with conj(Z[nc-k]).
    fft_cforward(buf, nc);
    const float dc = buf[0] + buf[1], nyq = buf[0] - buf[1];   // X[0], X[nc]
    // k and k2 = nc-k share their two slots: transform each pair once, lowest first.
    for (int k = 1; k <= nc / 2; k++) {
        const int k2 = nc - k;
        const float ar = buf[2 * k], ai = buf[2 * k + 1];
        const float br = buf[2 * k2], bi = buf[2 * k2 + 1];  // k2 == k reads Z[k] itself
        const float wr = s_tw[2 * (k - 1)], wi = s_tw[2 * (k - 1) + 1];  // W[k] = (wr, -wi)
        const float x0r = 0.5f * (ar + br), x0i = 0.5f * (ai - bi);      // E[k]
        const float dr = 0.5f * (ar - br), di = 0.5f * (ai + bi);        // Z[k]-conj(Z[k2]) = 2(dr + i·di)
        // O[k] = W[k]^{-1} · (dr + i·di) ·? no: O[k] = -i(dr + i·di) = (di, -dr);
        // X[k] = E[k] + W[k]·O[k] = E[k] + (wr, -wi)·(di, -dr).
        buf[2 * k] = x0r + wr * di - wi * dr;
        buf[2 * k + 1] = x0i - wr * dr - wi * di;
        if (k2 != k) {
            // X[k2] = conj(X[n-k2]): E[k2] = conj(E[k]), O[k2] = conj(O[k]),
            // W[k2] = -conj(W[k]); equivalently the formulas below.
            buf[2 * k2] = x0r - wr * di + wi * dr;
            buf[2 * k2 + 1] = -x0i - wr * dr - wi * di;
        }
    }
    buf[0] = dc;
    buf[1] = nyq;
}

void fft_inverse(float *buf, int n)
{
    if (n != s_n) return;
    const int nc = n / 2;
    const float dc = buf[0], nyq = buf[1];
    // Z[k] = E[k] + i·O[k] with E[k] = (X[k] + conj(X[k2]))/2 and
    // O[k] = W[k]^{-1}·(X[k] - conj(X[k2]))/2 = e^{+i a k}(dr + i·di).
    for (int k = 1; k <= nc / 2; k++) {
        const int k2 = nc - k;
        const float ar = buf[2 * k], ai = buf[2 * k + 1];
        const float br = buf[2 * k2], bi = buf[2 * k2 + 1];  // k2 == k reads X[k] itself
        const float wr = s_tw[2 * (k - 1)], wi = s_tw[2 * (k - 1) + 1];
        const float x0r = 0.5f * (ar + br), x0i = 0.5f * (ai - bi);      // E[k]
        const float dr = 0.5f * (ar - br), di = 0.5f * (ai + bi);        // X[k]-conj(X[k2]) = 2(dr + i·di)
        const float o1r = wr * dr - wi * di, o1i = wr * di + wi * dr;    // O[k] = (wr, wi)·(dr, di)
        buf[2 * k] = x0r - o1i;      // Z[k] = E[k] + i·O[k]
        buf[2 * k + 1] = x0i + o1r;
        if (k2 != k) {
            // Z[k2] = conj(E[k]) + i·conj(O[k]) (E and O are spectra of real sequences).
            buf[2 * k2] = x0r + o1i;
            buf[2 * k2 + 1] = o1r - x0i;
        }
    }
    // Z[0] = E[0] + i·O[0] with E[0] = (dc + nyq)/2, O[0] = (dc - nyq)/2.
    buf[0] = 0.5f * (dc + nyq);
    buf[1] = 0.5f * (dc - nyq);
    fft_cinverse(buf, nc);       // unnormalised: even samples land in re, odd in im
    const float s = 1.0f / nc;   // the split's factor 2, divided by n for identity: 2/n = 1/nc
    for (int k = 0; k < nc; k++) {
        buf[2 * k] *= s;
        buf[2 * k + 1] *= s;
    }
}
```

**Implementer's duty:** the roundtrip and flatness tests are the definition of correct. The algebra above was verified at n=4 and n=8 against hand-computed even/odd impulse transforms; if a test still fails, re-derive against kissfft's `kiss_fftr.c` (same split) — never loosen a tolerance.

- [x] **Step 5: Write `dsp/fft_host.c`** (portable backend; excluded from the target build)

```c
// Portable radix-2 complex FFT for the desktop tests. On target, fft_esp.c (esp-dsp
// ae32) provides fft_cforward instead and this file is not compiled.
#include "fft_priv.h"

#include <math.h>

void fft_cforward(float *data, int nc)
{
    // Bit-reverse permutation.
    for (unsigned i = 1, j = 0; i < (unsigned)nc; i++) {
        unsigned bit = nc >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            const float tr = data[2 * i], ti = data[2 * i + 1];
            data[2 * i] = data[2 * j]; data[2 * i + 1] = data[2 * j + 1];
            data[2 * j] = tr; data[2 * j + 1] = ti;
        }
    }
    for (int len = 2; len <= nc; len <<= 1) {
        const double ang = -2.0 * 3.14159265358979323846 / len;
        for (int i = 0; i < nc; i += len) {
            for (int j = 0; j < len / 2; j++) {
                const float wr = (float)cos(ang * j), wi = (float)sin(ang * j);
                const int a = 2 * (i + j), b = 2 * (i + j + len / 2);
                const float vr = data[b] * wr - data[b + 1] * wi;
                const float vi = data[b] * wi + data[b + 1] * wr;
                const float ur = data[a], ui = data[a + 1];
                data[a] = ur + vr; data[a + 1] = ui + vi;
                data[b] = ur - vr; data[b + 1] = ui - vi;
            }
        }
    }
}
```

- [x] **Step 6: Write `dsp/fft_esp.c`** (target backend)

```c
// esp-dsp ae32 backend. The composite in fft.c (packing, twiddles, split) is shared;
// only the complex kernel and the table lifetime differ.
#include "fft_priv.h"
#include "fft.h"

#include "esp_err.h"
#include "esp_log.h"
#include "dsps_fft2r.h"

static const char *TAG = "fft";

static int s_max_nc;

int fft_backend_init_tables(int max_nc)
{
    const esp_err_t e = dsps_fft2r_init_fc32(NULL, max_nc);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp-dsp init failed: %s", esp_err_to_name(e));
        return -1;
    }
    s_max_nc = max_nc;
    return 0;
}

void fft_backend_deinit_tables(void)
{
    if (s_max_nc) dsps_fft2r_deinit_fc32();
    s_max_nc = 0;
}

const char *fft_backend(void) { return "esp-dsp"; }

void fft_cforward(float *data, int nc)
{
    dsps_fft2r_fc32_ae32(data, nc);
    dsps_bit_rev_fc32_ansi(data, nc);
}
```

**Verification duty:** before building, check the installed esp-dsp's actual signatures and adapt `fft_esp.c` if they differ (the engine contract is `fft.h`, not these internals):

```bash
grep -rn "dsps_fft2r_init_fc32\|dsps_fft2r_fc32_ae32\|dsps_bit_rev_fc32" \
  firmware/managed_components/espressif__esp-dsp/include/ | head
```

The on-target correctness check for this backend is the boot self-test in Task 8 (sine peak-bin).

- [x] **Step 7: CMake excludes the host backend on target** — `firmware/main/CMakeLists.txt`:

```cmake
idf_component_register(SRC_DIRS "dsp" "hardware" "ui"
                       EXCLUDE_SRCS "dsp/fft_host.c"
                       INCLUDE_DIRS "." "dsp" "hardware" "ui")
```

- [x] **Step 8: Run tests to green** — `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh` → 0 failed. If the roundtrip identity test fails, fix the algebra (see the duty note); never widen the tolerance.

- [x] **Step 9: Build for target and commit**

```bash
tools/idf.sh build 2>&1 | tail -3
git add -A
git commit -m "dsp: real-FFT layer (kissfft layout) over esp-dsp ae32 / portable backends, desktop-tested"
```

**Task 6 execution notes — two deviations, both forced by the algebra duty (recorded by the implementer):**

1. `fft_init` builds `s_tw` from `a = 2.0·π·k/n` (the brief wrote `-2.0`). The brief's own butterfly comments — `W[k] = (wr, -wi)` in forward, `O[k] = (wr, wi)·(dr, di)` in inverse — are coherent only with a `e^{+2πik/n}` table; with the brief's `e^{-2πik/n}` table, forward applied the *conjugated* twiddle and the spectrum was not the true DFT (bin k got `E[k] + conj(W[k])·O[k]`). The bug is invisible to roundtrip (the pair is self-consistent) and to impulse flatness (magnitude-only); numpy confirmed it (bin n/2−64 of a bin-64 sine read ≈ n/40, 2.5× the 0.01·n threshold, instead of ≈ 0) and confirmed the fix (forward now equals the true packed DFT to float precision at n = 2048/4096/8192). Butterfly lines verbatim.
2. The Step 1 sine test's `and at its mirror` check expected n/4 at bin n/2−64 — mathematically unsatisfiable: a real bin-64 sine's conjugate twin sits at bin n−64, outside the packed range, so the true DFT holds ~0 there (numpy: 1e-13). Amended to `and leaves its half-spectrum mirror empty` (`magmir < 0.01f·n`), which pins the true layout and doubles as a regression against the conjugated-twiddle bug (its ≈ n/5 fails the check). No tolerance was touched; every other check is verbatim. Task 7/9/10 see the true half-spectrum layout of `fft.h` either way — nothing downstream consumes a "mirror".

---

### Task 7: Audio features (`dsp/features`) + host tests

**Files:**
- Create: `firmware/main/dsp/features.h`, `firmware/main/dsp/features.c`
- Modify: `tools/tests/dsp_test_main.c`, `tools/tests/dsp_units.sh` (add features.c)

**Interfaces:**
- Produces: `#define FEAT_BANDS 16`; `typedef struct { float rms, peak, bands[FEAT_BANDS], centroid; } feat_t;`; `void feat_extract(const float *mags, int nbins, float bin_hz, feat_t *out)` (mags in the `fft.h` packed layout: slot 0 DC, slot 1 Nyquist, 2k/2k+1 = bin k; `nbins` = n/2; bands are **unnormalised mean power** per log-spaced band 30 Hz–14 kHz); `float feat_rms(const float *s, int n)`, `float feat_peak(const float *s, int n)`. Task 8's pipeline fills `feat_t` from engine magnitudes + output samples.

- [x] **Step 1: Write the failing tests** (append; add features.c to dsp_units.sh):

```c
#include "features.h"

static void test_features(void)
{
    // Sine at bin 150-ish (bin_hz = 44100/4096 ≈ 10.766): 1615 Hz.
    const int n = 4096, nbins = n / 2;
    static float mags[4096];  // packed layout buffer, n floats
    memset(mags, 0, sizeof(mags));
    const float bin_hz = 44100.0f / n;
    const int k0 = (int)(1615.0f / bin_hz);
    mags[2 * k0] = 100; mags[2 * k0 + 1] = 0;
    mags[2 * (nbins - k0)] = 100;  // mirror
    feat_t f;
    feat_extract(mags, nbins, bin_hz, &f);
    int best = 0;
    for (int b = 1; b < FEAT_BANDS; b++) if (f.bands[b] > f.bands[best]) best = b;
    // Band edges are 30·(14000/30)^(b/16): 1615 Hz sits in band 9 or 10.
    CHECK("sine lands in band 9 or 10", best == 9 || best == 10);
    CHECK("other bands are near zero", f.bands[(best + 4) % FEAT_BANDS] < 1e-3f);
    CHECK("centroid sits mid-band-range", f.centroid > 0.5f && f.centroid < 0.72f);

    // DC and Nyquist slots must not leak into the bands.
    mags[0] = 5000; mags[1] = 5000;
    feat_extract(mags, nbins, bin_hz, &f);
    int best2 = 0;
    for (int b = 1; b < FEAT_BANDS; b++) if (f.bands[b] > f.bands[best2]) best2 = b;
    CHECK("DC/Nyquist ignored", best2 == 9 || best2 == 10);

    const float sig[8] = { 1, 1, 1, 1, -1, -1, -1, -1 };
    CHECK("rms of square", fabsf(feat_rms(sig, 8) - 1) < 1e-6f);
    CHECK("peak of square", feat_peak(sig, 8) == 1);
    const float zeros[8] = { 0 };
    CHECK("rms of silence", feat_rms(zeros, 8) == 0);
}
```

- [x] **Step 2: Run to verify failure.**

- [x] **Step 3: Write `features.h` / `features.c`**

`features.h`:

```c
#pragma once
// Audio features for the visualiser: loudness, a 16-band log spectrum and a spectral
// centroid, extracted from the paulstretch engine's analysis magnitudes (which are
// already computed — no extra FFT anywhere). Unnormalised: the viz plan decides scaling.
#define FEAT_BANDS 16

typedef struct {
    float rms, peak;
    float bands[FEAT_BANDS];  // mean power per band, 30 Hz .. 14 kHz, log spaced
    float centroid;           // 0..1 across the band range
} feat_t;

void feat_extract(const float *mags, int nbins, float bin_hz, feat_t *out);
float feat_rms(const float *s, int n);
float feat_peak(const float *s, int n);
```

`features.c`:

```c
#include "features.h"

#include <math.h>

#define F_LO 30.0f
#define F_HI 14000.0f

void feat_extract(const float *mags, int nbins, float bin_hz, feat_t *out)
{
    for (int b = 0; b < FEAT_BANDS; b++) out->bands[b] = 0;
    out->centroid = 0;
    if (bin_hz <= 0 || nbins < 2) return;
    float power[FEAT_BANDS] = { 0 };
    float centre_sum = 0, centre_w = 0;
    for (int k = 1; k < nbins - 1; k++) {   // DC (slot 0) and Nyquist (slot 1) stay out
        const float re = mags[2 * k], im = mags[2 * k + 1];
        const float p = re * re + im * im;
        const float f = k * bin_hz;
        if (f < F_LO || f >= F_HI) continue;
        int b = (int)(FEAT_BANDS * logf(f / F_LO) / logf(F_HI / F_LO));
        if (b < 0) b = 0;
        if (b >= FEAT_BANDS) b = FEAT_BANDS - 1;
        power[b] += p;
        centre_sum += (float)k * p;
        centre_w += p;
    }
    for (int b = 0; b < FEAT_BANDS; b++) {
        const float lo = F_LO * powf(F_HI / F_LO, (float)b / FEAT_BANDS);
        const float hi = F_LO * powf(F_HI / F_LO, (float)(b + 1) / FEAT_BANDS);
        const int bins = (int)((hi - lo) / bin_hz) + 1;
        out->bands[b] = power[b] / (bins > 0 ? bins : 1);
    }
    if (centre_w > 0) {
        const float f_c = (centre_sum / centre_w) * bin_hz;
        out->centroid = logf(f_c / F_LO) / logf(F_HI / F_LO);
    }
}

float feat_rms(const float *s, int n)
{
    if (n <= 0) return 0;
    float sum = 0;
    for (int i = 0; i < n; i++) sum += s[i] * s[i];
    return sqrtf(sum / n);
}

float feat_peak(const float *s, int n)
{
    float peak = 0;
    for (int i = 0; i < n; i++) if (fabsf(s[i]) > peak) peak = fabsf(s[i]);
    return peak;
}
```

- [x] **Step 4: Run to green**, build for target, commit:

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
tools/idf.sh build 2>&1 | tail -3
git add -A
git commit -m "dsp: audio features (16 log bands + centroid from engine magnitudes), desktop-tested"
```

---

### Task 8: Audio pipeline skeleton + file feeder — sound on the player

**Files:**
- Create: `firmware/main/dsp/audio_pipeline.h`, `firmware/main/dsp/audio_pipeline.c`, `firmware/main/dsp/file_task.h`, `firmware/main/dsp/file_task.c`
- Modify: `firmware/main/main.c` (start the pipeline)

**Interfaces:**
- Consumes: `ring_*`, `wav_parse`, `fft_init/ready/backend`, `board_audio_open/close/write`, `storage_*`, `dsp_malloc_*`.
- Produces: `void audio_pipeline_start(void)` — runs the target FFT self-test (which also leaves the tables live for n=4096, so `ps_new` works later), starts the file feeder and the audio task (core 1, prio 23). Engines for now: a **tone** fallback and a **passthrough** (SD → speakers at 1×) proving the chain. Paulstretch replaces passthrough in Task 14.

- [x] **Step 1: Write `dsp/audio_pipeline.h`**

```c
#pragma once
// The audio task: drives the engine from the input ring into the I2S output ring,
// logs its cycle budget. Engines for now: a tone fallback when no WAV is on the card,
// and passthrough (1× playback) proving the SD → speaker chain.
void audio_pipeline_start(void);
```

- [x] **Step 2: Write `dsp/file_task.h` / `file_task.c`**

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

- [x] **Step 3: Write `dsp/audio_pipeline.c`**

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

- [x] **Step 4: Wire into `main.c`** — add `#include "audio_pipeline.h"` to the includes and `audio_pipeline_start();` right after `power_init();`.

- [x] **Step 5: Build, flash, listen**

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

- [x] **Step 6: Commit**

```bash
git add -A
git commit -m "dsp: audio pipeline skeleton (tone/passthrough engines, file feeder, FFT selftest) — sound on hardware"
```

---

### Task 9: Paulstretch core a — structure, input accounting, rate test

**Files:**
- Create: `firmware/main/dsp/ps.h`, `firmware/main/dsp/ps.c` (structure + accounting; the DSP block is a zero-fill stub replaced in Task 10)
- Modify: `tools/tests/dsp_test_main.c`, `tools/tests/dsp_units.sh` (add ps.c)

**Interfaces:**
- Consumes: `fft_init/fft_ready` (Task 6 — the caller owns the FFT lifetime; `ps_new` refuses to start without the right tables), `dsp_malloc_internal` (Task 4).
- Produces (final API; later tasks only grow the internals):

```c
typedef struct {
    int n;            // analysis window (2048..8192, power of two)
    int k;            // overlap: hop = n / k
    int decim;        // analysis FFT recomputed every `decim`-th hop (1 = every hop)
    int channels;     // 1 or 2
    float sample_rate; // only used by ps_bin_hz()
} ps_cfg_t;

typedef struct {
    void *(*alloc)(size_t bytes);      // big buffers (history, OLA, mags): PSRAM on target
    void (*release)(void *p);
} ps_alloc_t;

typedef struct ps_t ps_t;

ps_t *ps_new(const ps_cfg_t *cfg, const ps_alloc_t *mem);   // NULL on bad cfg, no tables, or no memory
void ps_free(ps_t *ps);
int ps_input_needed(const ps_t *ps);    // frames to feed before the next step can run (0 = ready)
void ps_feed(ps_t *ps, const float *in, int frames);        // interleaved, `channels` floats per frame
void ps_set_stretch(ps_t *ps, float s); // >= 1
bool ps_is_frozen(const ps_t *ps);
void ps_set_freeze(ps_t *ps, bool on);
int ps_step(ps_t *ps, float *out);      // writes hop × channels floats; returns hop, or 0 if hungry
int ps_hop(const ps_t *ps);
```

- [x] **Step 1: Write the failing rate test** (append; add `firmware/main/dsp/ps.c` to dsp_units.sh; also add, in `main()`, immediately **after** the `test_fft()` call — test_fft deliberately leaves the tables deinitialised, and the ps suites need them live — the line `if (fft_init(4096) != 0) return 1;`):

```c
#include "ps.h"
#include <math.h>

static void test_ps_rate(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 4, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("ps allocs", ps != NULL);
    CHECK("hop is n/k", ps_hop(ps) == 512);
    CHECK("hungry for a full window at first", ps_input_needed(ps) == 4096);

    static float in[4096 * 2];
    memset(in, 0, sizeof(in));
    long fed = 0, produced = 0;
    static float out[512 * 2];
    // At stretch 1: consumed ≈ produced (plus the initial full window).
    for (int guard = 0; guard < 100000 && produced < 512 * 200; guard++) {
        const int need = ps_input_needed(ps);
        if (need) {
            ps_feed(ps, in, need);
            fed += need;
            continue;
        }
        const int hop = ps_step(ps, out);
        if (hop == 0) break;
        produced += hop;
    }
    CHECK("1x produced", produced == 512 * 200);
    CHECK("1x consumed ~ what it produced (+ first window)",
          labs(fed - (produced + 4096)) <= 8);
    ps_free(ps);

    // At stretch 20: fed ≈ 4096 + produced/160.
    ps_t *ps2 = ps_new(&cfg, &mem);
    CHECK("second engine allocs (fft tables shared)", ps2 != NULL);
    ps_set_stretch(ps2, 20.0f);
    fed = 0; produced = 0;
    for (int guard = 0; guard < 100000 && produced < 512 * 200; guard++) {
        const int need = ps_input_needed(ps2);
        if (need) {
            ps_feed(ps2, in, need);
            fed += need;
            continue;
        }
        const int hop = ps_step(ps2, out);
        if (hop == 0) break;
        produced += hop;
    }
    CHECK("20x produced", produced == 512 * 200);
    CHECK("20x consumed 1/20th", labs(fed - (4096 + produced / 160)) <= 8);
    ps_free(ps2);
}
```

- [x] **Step 2: Run to verify failure** (`ps.h: No such file`).

- [x] **Step 3: Write `ps.h`** exactly as the interface block above (plus `#include <stdbool.h>`, `#include <stddef.h>`; doc comments from the block).

- [x] **Step 4: Write `ps.c`** — structure, history, accounting; the synthesis block is a stub:

```c
#include "ps.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "fft.h"
#include "mem.h"

#define PS_LUT 2048   // phase look-up entries

struct ps_t {
    ps_cfg_t cfg;
    ps_alloc_t mem;
    float *win;        // n floats, internal (multiplied at every analysis and synthesis)
    float *fftbuf;     // n floats, internal, shared by both channels
    float *lut;        // PS_LUT × 2 (cos, sin), internal
    uint32_t rng[2];   // xorshift state per channel
    struct chan {
        float *hist;   // 2n floats ring (mem): holds the overlapping analysis windows
        int hist_w;    // frames currently held (up to 2n)
        int hist_pos;  // write index (frames)
        float *ola;    // n floats ring (mem)
        int ola_head;  // next sample to emit
        float *mag_new, *mag_old, *mag_mix;   // n/2+1 bins each (mem); NULL until analysed
        int d;         // hops left before the next analysis
        float acc;     // input frames owed until the next analysis
    } ch[2];
    int nch;
    float stretch;
    bool frozen;
};

ps_t *ps_new(const ps_cfg_t *cfg, const ps_alloc_t *mem)
{
    if (!mem || !mem->alloc || !mem->release ||
        cfg->n < 2048 || cfg->n > 8192 || (cfg->n & (cfg->n - 1)) ||
        cfg->k < 2 || cfg->k > 16 || cfg->decim < 1 || cfg->decim > 8 ||
        cfg->channels < 1 || cfg->channels > 2) return NULL;
    if (!fft_ready(cfg->n)) return NULL;   // the caller owns the FFT tables
    ps_t *ps = calloc(1, sizeof(*ps));
    if (!ps) return NULL;
    ps->cfg = *cfg;
    ps->mem = *mem;
    ps->nch = cfg->channels;
    ps->stretch = 1;
    ps->win = dsp_malloc_internal((size_t)cfg->n * sizeof(float));
    ps->fftbuf = dsp_malloc_internal((size_t)cfg->n * sizeof(float));
    ps->lut = dsp_malloc_internal((size_t)PS_LUT * 2 * sizeof(float));
    if (!ps->win || !ps->fftbuf || !ps->lut) { ps_free(ps); return NULL; }
    for (int i = 0; i < cfg->n; i++) {
        ps->win[i] = 0.5f - 0.5f * cosf(2.0f * 3.14159265f * i / cfg->n);
    }
    for (int i = 0; i < PS_LUT; i++) {
        const double a = 2.0 * 3.14159265358979323846 * i / PS_LUT;
        ps->lut[2 * i] = (float)cos(a);
        ps->lut[2 * i + 1] = (float)sin(a);
    }
    ps->rng[0] = 0x9e3779b9u;
    ps->rng[1] = 0xdeadbeefu;
    const size_t bins = cfg->n / 2 + 1;
    for (int c = 0; c < ps->nch; c++) {
        struct chan *ch = &ps->ch[c];
        ch->hist = ps->mem.alloc((size_t)cfg->n * 2 * sizeof(float));
        ch->ola = ps->mem.alloc((size_t)cfg->n * sizeof(float));
        ch->mag_new = ps->mem.alloc(bins * sizeof(float));
        ch->mag_old = ps->mem.alloc(bins * sizeof(float));
        ch->mag_mix = ps->mem.alloc(bins * sizeof(float));
        if (!ch->hist || !ch->ola || !ch->mag_new || !ch->mag_old || !ch->mag_mix) {
            ps_free(ps);
            return NULL;
        }
        memset(ch->ola, 0, (size_t)cfg->n * sizeof(float));
        ch->d = 0;
        ch->acc = (float)cfg->n;   // the first analysis needs a full window
    }
    return ps;
}

void ps_free(ps_t *ps)
{
    if (!ps) return;
    for (int c = 0; c < 2; c++) {
        ps->mem.release(ps->ch[c].hist);
        ps->mem.release(ps->ch[c].ola);
        ps->mem.release(ps->ch[c].mag_new);
        ps->mem.release(ps->ch[c].mag_old);
        ps->mem.release(ps->ch[c].mag_mix);
    }
    dsp_free(ps->win);
    dsp_free(ps->fftbuf);
    dsp_free(ps->lut);
    // The FFT tables are the caller's: many engines share one size.
    free(ps);
}

int ps_hop(const ps_t *ps) { return ps->cfg.n / ps->cfg.k; }

void ps_set_stretch(ps_t *ps, float s) { ps->stretch = s < 1.0f ? 1.0f : s; }
bool ps_is_frozen(const ps_t *ps) { return ps->frozen; }
void ps_set_freeze(ps_t *ps, bool on) { ps->frozen = on; }

int ps_input_needed(const ps_t *ps)
{
    if (ps->frozen) return 0;
    float acc = 0;
    for (int c = 0; c < ps->nch; c++) if (ps->ch[c].acc > acc) acc = ps->ch[c].acc;
    const int need = (int)ceilf(acc);
    return need > 0 ? need : 0;
}

void ps_feed(ps_t *ps, const float *in, int frames)
{
    for (int c = 0; c < ps->nch; c++) {
        struct chan *ch = &ps->ch[c];
        for (int i = 0; i < frames; i++) {
            ch->hist[ch->hist_pos] = in[(size_t)i * ps->nch + c];
            if (++ch->hist_pos == ps->cfg.n * 2) ch->hist_pos = 0;
            if (ch->hist_w < ps->cfg.n * 2) ch->hist_w++;
        }
        ch->acc -= frames;
        if (ch->acc < 0) ch->acc = 0;
    }
}

static uint32_t rng_next(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}

int ps_step(ps_t *ps, float *out)
{
    const int n = ps->cfg.n, hop = ps_hop(ps);

    for (int c = 0; c < ps->nch; c++) {
        struct chan *ch = &ps->ch[c];
        if (ch->d == 0 && !ps->frozen) {
            if (ch->hist_w < n) return 0;   // only before the first fill
            // Task 10 replaces this stub with the real analysis (window + FFT + mags).
            ch->d = ps->cfg.decim;
        }
        // Task 10: magnitudes -> phases -> IFFT -> window -> OLA. For now, silence.
        for (int j = 0; j < hop; j++) {
            out[(size_t)j * ps->nch + c] = 0;
        }
        if (!ps->frozen) {
            ch->acc += (float)n / ((float)ps->cfg.k * ps->stretch);
            if (ch->d > 0) ch->d--;
        }
    }
    return hop;
}
```

- [x] **Step 5: Run to green** — `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh` → 0 failed. (If the 1×/20× tolerance trips, the `acc` accounting is wrong — fix the accounting, not the tolerance.)

- [x] **Step 6: Commit**

```bash
git add -A
git commit -m "dsp: paulstretch core structure + input accounting (rate-tested), synthesis stub"
```

---

### Task 10: Paulstretch core b — analysis, synthesis, energy test

**Files:**
- Modify: `firmware/main/dsp/ps.c` (replace the stub with the real DSP), `firmware/main/dsp/ps.h` (add magnitude accessors)
- Modify: `tools/tests/dsp_test_main.c`

**Interfaces:**
- Produces: `int ps_bins(const ps_t *ps)` (n/2+1), `const float *ps_mags(const ps_t *ps)` (channel 0's newest analysis frame, bin 0 = DC, bin n/2 = Nyquist — the layout `feat_extract` consumes; NULL before the first analysis), `float ps_bin_hz(const ps_t *ps)` (uses `ps_cfg_t.sample_rate`).

- [x] **Step 1: Write the failing tests** (append; add `test_ps_energy();` to `main()`):

```c
static void test_ps_energy(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 1, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("ps energy allocs", ps != NULL);
    ps_set_stretch(ps, 4.0f);

    // White-ish noise at RMS 0.2 in; the window²-OLA output keeps that level.
    static float in[4096 * 2], out[512 * 2];
    uint32_t s = 99;
    double p_out = 0;
    long hops_done = 0;
    for (int block = 0; block < 300 && hops_done < 208; block++) {
        for (int i = 0; i < 4096; i++) {
            s = s * 1664525u + 1013904223u;
            const float v = (int32_t)s / 2147483648.0f * 0.2f;
            in[2 * i] = v; in[2 * i + 1] = v;
        }
        ps_feed(ps, in, 4096);
        for (;;) {
            if (ps_input_needed(ps)) break;
            const int hop = ps_step(ps, out);
            if (!hop) break;
            hops_done++;
            if (hops_done > 8) {   // skip the OLA fill-in transient at the head
                for (int j = 0; j < hop * 2; j++) p_out += (double)out[j] * out[j];
            }
        }
    }
    const long measured = hops_done - 8;
    const double rms_out = sqrt(p_out / (measured * 2));
    CHECK("stretched noise keeps its level", rms_out > 0.14 && rms_out < 0.29);

    // A 110 Hz sine stays a 110 Hz-ish drone: the analysis magnitudes must concentrate
    // near bin 10 (110 / (44100/4096) ≈ 10.2).
    for (int i = 0; i < 4096; i++) {
        const float v = 0.4f * sinf(2.0f * 3.14159265f * 110.0f * i / 44100.0f);
        in[2 * i] = v; in[2 * i + 1] = v;
    }
    for (int block = 0; block < 40; block++) {
        ps_feed(ps, in, 4096);
        for (;;) {
            if (ps_input_needed(ps)) break;
            if (!ps_step(ps, out)) break;
        }
    }
    double near = 0, far = 0;
    const int bins = ps_bins(ps);
    for (int k = 1; k < bins; k++) {
        const float m = ps_mags(ps)[k];
        if (k >= 8 && k <= 13) near += m * m; else far += m * m;
    }
    CHECK("the drone's energy concentrates near 110 Hz",
          near > 4.0 * far / (bins - 7));
    ps_free(ps);
}
```

- [x] **Step 2: Run to verify failure** (the stub emits silence; the level test fails).

- [x] **Step 3: Replace the stub in `ps_step` with the real DSP.** The analysis block (inside `if (ch->d == 0 && !ps->frozen)`, replacing the `Task 10 replaces this stub` comment):

```c
            // Analysis: the last n samples, windowed, FFT'd, magnitudes kept.
            const int start = (ch->hist_pos - n + 2 * n) % (2 * n);
            for (int i = 0; i < n; i++) {
                ps->fftbuf[i] = ch->hist[(start + i) % (2 * n)] * ps->win[i];
            }
            fft_forward(ps->fftbuf, n);
            // Rotate the magnitude buffers: the frame being computed takes the oldest
            // buffer; the previous newest stays as the interpolation partner.
            float *dst = ch->mag_old;
            ch->mag_old = ch->mag_new;
            ch->mag_new = dst;
            ch->mag_new[0] = fabsf(ps->fftbuf[0]);       // DC
            ch->mag_new[n / 2] = fabsf(ps->fftbuf[1]);   // Nyquist
            for (int k = 1; k < n / 2; k++) {
                ch->mag_new[k] = sqrtf(ps->fftbuf[2 * k] * ps->fftbuf[2 * k] +
                                       ps->fftbuf[2 * k + 1] * ps->fftbuf[2 * k + 1]);
            }
            ch->d = ps->cfg.decim;
```

- [x] **Step 4: The synthesis block** — replacing the zero-fill stub (the `Task 10: magnitudes -> ...` comment line), after the analysis block:

```c
        // Synthesis: magnitudes (blended when decimating), random phases, IFFT,
        // window again, overlap-add, emit the hop.
        const float *frame;
        if (ch->mag_old == NULL || ps->frozen || ps->cfg.decim == 1) {
            frame = ch->mag_new;
        } else {
            // Blend the two most recent frames as the newer one ages toward the next
            // analysis. Phases are random anyway; nobody can hear the interpolation.
            float w = (float)(ps->cfg.decim - ch->d) / (float)(ps->cfg.decim - 1);
            if (w < 0) w = 0;
            if (w > 1) w = 1;
            for (int k = 0; k <= n / 2; k++) {
                ch->mag_mix[k] = ch->mag_old[k] + (ch->mag_new[k] - ch->mag_old[k]) * w;
            }
            frame = ch->mag_mix;
        }
        for (int k = 0; k <= n / 2; k++) {
            const uint32_t r = rng_next(&ps->rng[c]);
            const float m = frame[k];
            if (k == 0) {
                ps->fftbuf[0] = (r & 1) ? m : -m;          // DC: real, random sign
            } else if (k == n / 2) {
                ps->fftbuf[1] = (r & 1) ? m : -m;          // Nyquist: real, random sign
            } else {
                const int li = (r >> 1) & (PS_LUT - 1);
                ps->fftbuf[2 * k] = m * ps->lut[2 * li];
                ps->fftbuf[2 * k + 1] = m * ps->lut[2 * li + 1];
            }
        }
        fft_inverse(ps->fftbuf, n);
        // Window again, and normalise: Hann² summed over k hops is the constant 3k/8.
        // (fft_inverse already divided by n, so the COLA constant alone gives unity.)
        const float gain = 8.0f / (3.0f * ps->cfg.k);
        for (int i = 0; i < n; i++) {
            ps->fftbuf[i] *= ps->win[i] * ps->win[i] * gain;
        }
        for (int j = 0; j < n; j++) {
            ch->ola[(ch->ola_head + j) % n] += ps->fftbuf[j];
        }
        for (int j = 0; j < hop; j++) {
            const int idx = (ch->ola_head + j) % n;
            out[(size_t)j * ps->nch + c] = ch->ola[idx];
            ch->ola[idx] = 0;
        }
        ch->ola_head = (ch->ola_head + hop) % n;
```

then the existing accounting (`acc +=`, `d--`) stays as-is after the emit. Note the blend uses `ch->d` **before** the decrement, which the code order above already guarantees.

- [x] **Step 5: Add the accessors** to `ps.c` (+ declarations in `ps.h`):

```c
int ps_bins(const ps_t *ps) { return ps->cfg.n / 2 + 1; }
const float *ps_mags(const ps_t *ps) { return ps->ch[0].mag_new; }
float ps_bin_hz(const ps_t *ps) { return ps->cfg.sample_rate / ps->cfg.n; }
```

- [x] **Step 6: Run to green.** The level test's bounds are not loosened; a failure means the OLA constant or the window ordering is wrong — fix that.

- [x] **Step 7: Commit**

```bash
git add -A
git commit -m "dsp: paulstretch analysis/synthesis (window-FFT-mags, phase LUT, IFFT, OLA), energy-tested"
```

---

### Task 11: Paulstretch core c — spread and tone parameters

**Files:**
- Modify: `firmware/main/dsp/ps.c` (`ps_set_spread`, `ps_set_tone` bodies; tilt + floor application in the synthesis path; `tilt` and `frame_work` buffers)

**Interfaces:**
- Produces: working `spread` (0..1, 0.5 neutral; ±18 dB one-pole tilt across the analysis band) and `tone` (0..1; raises the magnitude floor toward `tone × mean(mag)` — the tonal-vs-noise balance). Declarations were already in `ps.h` from Task 9's interface — add them there if not:

```c
void ps_set_spread(ps_t *ps, float v);   // 0..1, 0.5 neutral
void ps_set_tone(ps_t *ps, float v);     // 0..1
```

- [x] **Step 1: Write the failing tests** (append; add calls to `main()`):

```c
static void test_ps_params(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 1, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    static float in[4096 * 2], out[512 * 2];

    // Broadband input; a high spread must tilt energy downward relative to a low one.
    uint32_t s = 5;
    for (int i = 0; i < 4096; i++) {
        s = s * 1664525u + 1013904223u;
        const float v = (int32_t)s / 2147483648.0f * 0.3f;
        in[2 * i] = v; in[2 * i + 1] = v;
    }
    double ratio[2];   // low-band / high-band energy of the emitted audio, per setting
    for (int variant = 0; variant < 2; variant++) {
        ps_t *ps = ps_new(&cfg, &mem);
        ps_set_stretch(ps, 8);
        ps_set_spread(ps, variant == 0 ? 0.9f : 0.1f);
        // Accumulate one window of steady-state output, then FFT it.
        static float acc[4096];
        long filled = 0;
        while (filled < 4096) {
            if (ps_input_needed(ps)) { ps_feed(ps, in, 4096); continue; }
            const int hop = ps_step(ps, out);
            if (!hop) break;
            for (int j = 0; j < hop && filled < 4096; j++) acc[filled++] = out[2 * j];
        }
        fft_forward(acc, 4096);
        double lo = 0, hi = 0;
        for (int k = 2; k < 40; k++) lo += acc[2 * k] * acc[2 * k] + acc[2 * k + 1] * acc[2 * k + 1];
        for (int k = 500; k < 2047; k++) hi += acc[2 * k] * acc[2 * k] + acc[2 * k + 1] * acc[2 * k + 1];
        ratio[variant] = lo / (hi + 1e-30);
        ps_free(ps);
    }
    CHECK("spread 0.9 tilts low harder than 0.1", ratio[0] > 4.0 * ratio[1]);

    // Tone: silent input with tone=0.5 must produce an audible floor; tone=0, silence.
    double with_tone = 0, without = 0;
    static float zeros[4096 * 2];
    memset(zeros, 0, sizeof(zeros));
    for (int variant = 0; variant < 2; variant++) {
        ps_t *ps = ps_new(&cfg, &mem);
        ps_set_stretch(ps, 8);
        ps_set_tone(ps, variant == 0 ? 0.5f : 0.0f);
        long produced = 0;
        double p = 0;
        while (produced < 64 * 512) {
            if (ps_input_needed(ps)) { ps_feed(ps, zeros, 4096); continue; }
            const int hop = ps_step(ps, out);
            if (!hop) break;
            for (int j = 0; j < hop * 2; j++) p += (double)out[j] * out[j];
            produced += hop;
        }
        if (variant == 0) with_tone = p / produced; else without = p / produced;
        ps_free(ps);
    }
    CHECK("tone raises the floor on silence", with_tone > 1e-9 && with_tone > 100 * without);
    CHECK("tone 0 keeps silence silent", without < 1e-12);
}
```

(These tests use the shared `fft_init(4096)` tables already live in `main()`.)

- [x] **Step 2: Implement.** `ps_new` gains one shared `tilt` buffer and, per channel, a `frame_work` bins buffer (replace the per-channel `tilt` mentioned nowhere in Task 9's struct — add `float *tilt;` to `struct ps_t` (shared) and `float *frame_work;` to `struct chan`):

```c
    ps->tilt = ps->mem.alloc((size_t)(cfg->n / 2 + 1) * sizeof(float));
    ...
    for (int i = 0; i <= cfg->n / 2; i++) ps->tilt[i] = 1.0f;   // 0.5 = neutral
    ...
    ch->frame_work = ps->mem.alloc(bins * sizeof(float));
```

`ps_set_spread` / `ps_set_tone`:

```c
void ps_set_spread(ps_t *ps, float v)
{
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    ps->spread = v;
    // One-pole tilt: ±18 dB across the analysis band, 0.5 = flat.
    const float tilt_db = (v - 0.5f) * 36.0f;
    for (int k = 0; k <= ps->cfg.n / 2; k++) {
        ps->tilt[k] = powf(10.0f, tilt_db * (float)k / (ps->cfg.n / 2) / 20.0f);
    }
}

void ps_set_tone(ps_t *ps, float v)
{
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    ps->tone = v;
}
```

(add `float spread, tone;` to `struct ps_t`, initialised to 0.5 and 0 in `ps_new`.)

In the synthesis path, between the frame selection and the phase loop:

```c
        // Spectral tilt and the tone floor, into scratch (frame may be the read-only mix).
        float mean = 0;
        for (int k = 0; k <= n / 2; k++) mean += frame[k] * ps->tilt[k];
        mean /= (float)(n / 2 + 1);
        const float floor_mag = ps->tone * mean;
        for (int k = 0; k <= n / 2; k++) {
            float m = frame[k] * ps->tilt[k];
            if (m < floor_mag) m = floor_mag;
            ch->frame_work[k] = m;
        }
```

and the phase loop reads `ch->frame_work[k]` instead of `frame[k]`.

- [x] **Step 3: Run to green**, commit:

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
git add -A
git commit -m "dsp: paulstretch spread (spectral tilt) and tone (magnitude floor) parameters"
```

---

### Task 12: Paulstretch core d — freeze and analysis decimation, envelope-tested

**Files:**
- Modify: `firmware/main/dsp/ps.c` (freeze behaviour is mostly present from Task 9's accounting; this task verifies `decim > 1` through the real path and fixes what the tests expose)

- [x] **Step 1: Write the failing tests** (append; add `test_ps_freeze_decim();` to `main()`):

```c
static void test_ps_freeze_decim(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 4, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    static float in[4096 * 2], out[512 * 2];
    uint32_t s = 3;
    for (int i = 0; i < 4096; i++) {
        s = s * 1664525u + 1013904223u;
        const float v = (int32_t)s / 2147483648.0f * 0.3f;
        in[2 * i] = v; in[2 * i + 1] = v;
    }
    ps_t *ps = ps_new(&cfg, &mem);
    ps_set_stretch(ps, 20);
    while (ps_input_needed(ps)) ps_feed(ps, in, ps_input_needed(ps));
    for (int i = 0; i < 8 && !ps_input_needed(ps); i++) ps_step(ps, out);   // warm up

    ps_set_freeze(ps, true);
    CHECK("frozen engine is not hungry", ps_input_needed(ps) == 0);
    static float prev[512 * 2];
    memcpy(prev, out, sizeof(prev));
    int changing = 0;
    for (int i = 0; i < 50; i++) {
        if (ps_step(ps, out) != 512) break;
        double diff = 0;
        for (int j = 0; j < 512 * 2; j++) diff += (out[j] - prev[j]) * (out[j] - prev[j]);
        memcpy(prev, out, sizeof(prev));
        if (diff > 1e-10) changing++;
    }
    CHECK("frozen output keeps evolving (phases re-randomise)", changing >= 45);
    CHECK("frozen engine never asks for input", ps_input_needed(ps) == 0);
    ps_set_freeze(ps, false);
    CHECK("unfreezing resumes feeding", ps_input_needed(ps) > 0);
    ps_free(ps);

    // Decimation: D=4 tracks D=1 in output energy envelope.
    ps_cfg_t c1 = cfg; c1.decim = 1;
    ps_t *pa = ps_new(&c1, &mem), *pb = ps_new(&cfg, &mem);
    ps_set_stretch(pa, 20); ps_set_stretch(pb, 20);
    static float oa[512 * 2], ob[512 * 2];
    double ea[256] = { 0 }, eb[256] = { 0 };
    int wi = 0;
    for (int block = 0; block < 400 && wi < 256; block++) {
        ps_feed(pa, in, 4096);
        ps_feed(pb, in, 4096);
        for (;;) {
            const int need_a = ps_input_needed(pa), need_b = ps_input_needed(pb);
            if (need_a || need_b) break;
            const int ha = ps_step(pa, oa), hb = ps_step(pb, ob);
            if (!ha || !hb) break;
            double sa = 0, sb = 0;
            for (int j = 0; j < 512 * 2; j++) { sa += oa[j] * oa[j]; sb += ob[j] * ob[j]; }
            ea[wi] = sa; eb[wi] = sb;
            wi++;
            break;   // one hop per feed-cycle pair keeps both engines in lockstep
        }
    }
    CHECK("both engines produced", wi == 256);
    double ma = 0, mb = 0;
    for (int i = 0; i < wi; i++) { ma += ea[i]; mb += eb[i]; }
    ma /= wi; mb /= wi;
    double num = 0, da = 0, db = 0;
    for (int i = 0; i < wi; i++) {
        num += (ea[i] - ma) * (eb[i] - mb);
        da += (ea[i] - ma) * (ea[i] - ma);
        db += (eb[i] - mb) * (eb[i] - mb);
    }
    const double corr = num / sqrt(da * db);
    CHECK("D=4 tracks D=1 (envelope corr > 0.98)", corr > 0.98);
    ps_free(pa); ps_free(pb);
}
```

- [x] **Step 2: Run to verify failure.** Likely failures: the D=4 blend clamping, or the freeze path leaving `d` at 0. Fix the engine, not the thresholds.

- [x] **Step 3: Run to green**, commit:

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
git add -A
git commit -m "dsp: paulstretch freeze (endless drone) + analysis decimation, envelope-tested"
```

---

### Task 13: Paulstretch core e — golden test against the numpy reference

**Files:**
- Create: `tools/tests/gen_reference.py`
- Create: `tools/tests/testdata/` (`in_stereo.f32`, `ref_out.f32` — generated and **committed**, so the golden test runs without numpy on other machines; ~1.4 MB each)
- Modify: `tools/tests/dsp_test_main.c`, `tools/tests/dsp_units.sh` (pass the testdata dir as argv[1])

**Interfaces:**
- Consumes: the final `ps.c` (D=1 path). Produces: proof the engine matches an independent implementation of the algorithm, per the spec's testing section.

- [x] **Step 1: Write `tools/tests/gen_reference.py`** (numpy implements the same algorithm with its own random phases):

```python
#!/usr/bin/env python3
# Generates the golden reference for the paulstretch engine test: an 8-second stereo
# test signal and the output of a numpy implementation of the same algorithm
# (Hann analysis + synthesis, K-fold overlap-add, random phases, stretch S).
# Writes plain float32 binaries (interleaved stereo): in_stereo.f32, ref_out.f32.
import numpy as np
import os

N, K, S, FS = 4096, 8, 8, 22050
SECONDS = 8
here = os.path.dirname(os.path.abspath(__file__))
rng = np.random.default_rng(1234)

t = np.arange(FS * SECONDS) / FS
# A structured signal: two tones, a slow sweep, and an amplitude envelope.
lfo = 0.5 + 0.5 * np.sin(2 * np.pi * 0.2 * t)
x = (0.3 * np.sin(2 * np.pi * 110 * t) + 0.25 * np.sin(2 * np.pi * 220.5 * t)
     + 0.2 * np.sin(2 * np.pi * (400 + 300 * t / SECONDS) * t) + 0.15 * rng.standard_normal(len(t)))
x *= lfo
stereo = np.stack([x, np.roll(x, 200)], axis=1).astype(np.float32)
stereo.tofile(os.path.join(here, "testdata", "in_stereo.f32"))

w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N)
hop = N // K
ola = np.zeros(N)
out = []
pos = 0.0
total = len(stereo) - N
while pos + N < total:
    frame = stereo[int(pos):int(pos) + N] * w[:, None]
    spec = np.fft.rfft(frame, axis=0)
    mag = np.abs(spec)                                    # (N/2+1, 2)
    phases = np.exp(2j * np.pi * rng.random(mag.shape))
    y = np.fft.irfft(mag * phases, n=N, axis=0) * w[:, None] * (8 / (3 * K))
    ola += y
    out.append(ola[:hop].copy())
    ola = np.concatenate([ola[hop:], np.zeros(hop)])
    pos += N / (K * S)
out = np.concatenate(out).astype(np.float32)
out.tofile(os.path.join(here, "testdata", "ref_out.f32"))
print(f"wrote in_stereo.f32 ({len(stereo)} frames) and ref_out.f32 ({len(out)} frames)")
```

- [x] **Step 2: Generate the testdata**

```bash
mkdir -p tools/tests/testdata
PATH="$HOME/bin:$PATH" python tools/tests/gen_reference.py
```

Expected: `wrote in_stereo.f32 (176400 frames) and ref_out.f32 (...)` in seconds.

- [x] **Step 3: Write the golden test** (append; add `test_ps_golden(argc > 1 ? argv[1] : "tools/tests/testdata");` to `main()` — adjust `main`'s signature to `int main(int argc, char **argv)`; dsp_units.sh's last line becomes `"$OUT" "$(dirname "$0")/testdata"`):

```c
#include <math.h>

static double pearson(const double *a, const double *b, int n)
{
    double ma = 0, mb = 0;
    for (int i = 0; i < n; i++) { ma += a[i]; mb += b[i]; }
    ma /= n; mb /= n;
    double num = 0, da = 0, db = 0;
    for (int i = 0; i < n; i++) {
        num += (a[i] - ma) * (b[i] - mb);
        da += (a[i] - ma) * (a[i] - ma);
        db += (b[i] - mb) * (b[i] - mb);
    }
    return num / sqrt(da * db);
}

static float *read_f32(const char *path, long *n_frames)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long bytes = ftell(f);
    fseek(f, 0, SEEK_SET);
    float *buf = malloc(bytes);
    if (buf && fread(buf, 1, bytes, f) != (size_t)bytes) { free(buf); buf = NULL; }
    fclose(f);
    *n_frames = buf ? bytes / 8 : 0;   // interleaved stereo float32: 8 bytes per frame
    return buf;
}

static void test_ps_golden(const char *dir)
{
    char path[512];
    long in_frames = 0, ref_frames = 0;
    snprintf(path, sizeof(path), "%s/in_stereo.f32", dir);
    float *in = read_f32(path, &in_frames);
    snprintf(path, sizeof(path), "%s/ref_out.f32", dir);
    float *ref = read_f32(path, &ref_frames);
    CHECK("golden testdata present", in && ref && in_frames > 100000 && ref_frames > 10000);
    if (!in || !ref) { free(in); free(ref); return; }

    // The reference was made at FS = 22050, N = 4096, K = 8, S = 8, decim = 1.
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 1, .channels = 2, .sample_rate = 22050 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("golden engine allocs", ps != NULL);
    if (!ps) { free(in); free(ref); return; }
    ps_set_stretch(ps, 8.0f);

    // Run the whole input through, collecting output.
    long cap = 1 << 16, produced = 0;
    float *got = malloc(cap * 2 * sizeof(float));
    long in_pos = 0;
    for (int guard = 0; guard < 1000000; guard++) {
        const int need = ps_input_needed(ps);
        if (need) {
            if (in_pos + need > in_frames) break;   // input exhausted
            ps_feed(ps, in + 2 * in_pos, need);
            in_pos += need;
            continue;
        }
        static float out[512 * 2];
        const int hop = ps_step(ps, out);
        if (!hop) break;
        if (produced + hop > cap) {
            cap *= 2;
            got = realloc(got, cap * 2 * sizeof(float));
        }
        memcpy(got + 2 * produced, out, (size_t)hop * 2 * sizeof(float));
        produced += hop;
    }
    CHECK("golden produced comparable lengths", produced > ref_frames / 3);

    // Band-energy envelopes of both sides (16 bands per 4096-frame window, hop 2048),
    // correlated per band over the shorter of the two. Phase-randomised engines never
    // match in the time domain; band envelopes do.
    const int win = 4096, hop_w = 2048;
    const int wa = (int)(produced / hop_w), wb = (int)(ref_frames / hop_w);
    const int wcount = (wa < wb ? wa : wb) - 1;
    double (*ba)[FEAT_BANDS] = malloc(wcount * sizeof(*ba));
    double (*bb)[FEAT_BANDS] = malloc(wcount * sizeof(*bb));
    float wbuf[4096];
    for (int w = 0; w < wcount; w++) {
        feat_t fa, fb;
        // engine output: average the two channels into one analysis signal
        for (int i = 0; i < win; i++) {
            const long p = 2 * (w * hop_w + i);
            wbuf[i] = 0.5f * (got[p] + got[p + 1]);
        }
        fft_forward(wbuf, win);
        feat_extract(wbuf, win / 2, 22050.0f / win, &fa);
        for (int i = 0; i < FEAT_BANDS; i++) ba[w][i] = fa.bands[i];
        for (int i = 0; i < win; i++) {
            const long p = 2 * (w * hop_w + i);
            wbuf[i] = 0.5f * (ref[p] + ref[p + 1]);
        }
        fft_forward(wbuf, win);
        feat_extract(wbuf, win / 2, 22050.0f / win, &fb);
        for (int i = 0; i < FEAT_BANDS; i++) bb[w][i] = fb.bands[i];
    }
    double sum = 0;
    for (int b = 0; b < FEAT_BANDS; b++) {
        double a[512], c[512];
        for (int w = 0; w < wcount; w++) { a[w] = ba[w][b]; c[w] = bb[w][b]; }
        sum += pearson(a, c, wcount);
    }
    CHECK("golden: mean band correlation > 0.85", sum / FEAT_BANDS > 0.85);
    free(ba); free(bb); free(got); free(in); free(ref);
    ps_free(ps);
}
```

- [x] **Step 4: Run to green**

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
```

Expected: all suites 0 failed. A correlation failure here means the C engine deviates from the algorithm (window, OLA constant, hop accounting) — fix the engine, not the threshold.

- [x] **Step 5: Commit**

```bash
git add tools/tests/gen_reference.py tools/tests/testdata tools/tests/dsp_test_main.c tools/tests/dsp_units.sh
git commit -m "dsp: golden test vs numpy paulstretch reference (band-envelope correlation)"
```

---

### Task 14: Paulstretch on target — knobs live, 20× soak acceptance

**Files:**
- Create: `firmware/main/dsp/runtime.h`, `firmware/main/dsp/runtime.c` (request layer between the UI task and the audio task)
- Modify: `firmware/main/dsp/audio_pipeline.c` (drive the paulstretch engine; slew; budget log)
- Modify: `firmware/main/ui/ui.c` (knobs drive runtime)

**Interfaces:**
- Produces: `void runtime_set_stretch(float s)` (clamped 1..40), `void runtime_set_window(int n)` (posts a rebuild request), `void runtime_toggle_freeze(void)`, `void runtime_set_pause(bool)`, `bool runtime_pause(void)`; audio-task-only appliers `float runtime_take_stretch(void)`, `int runtime_take_window(void)`, `bool runtime_take_freeze(void)`. The audio task is the single applier — lock-free, as in ctag-tbd.

- [x] **Step 1: Write `runtime.h` / `runtime.c`**

`runtime.h`:

```c
#pragma once
// Knob/UI side writes requests here; the audio task applies them between engine steps.
// Plain atomics and one aligned float — no locks on the audio path.
#include <stdbool.h>

void runtime_set_stretch(float s);     // clamped 1..40
void runtime_set_window(int n);        // 2048/4096/8192: rebuild request
void runtime_toggle_freeze(void);
void runtime_set_pause(bool on);
bool runtime_pause(void);

// Audio task only:
float runtime_take_stretch(void);
int runtime_take_window(void);         // returns and clears the request (0 = none)
bool runtime_take_freeze(void);        // returns and clears the request
```

`runtime.c`:

```c
#include "runtime.h"

#include <stdatomic.h>

static atomic_int s_window_req;      // 0 = none, else the n to rebuild with
static atomic_int s_freeze_req;
static atomic_int s_pause;
static volatile float s_stretch_req = 16.0f;

void runtime_set_stretch(float s)
{
    if (s < 1) s = 1;
    if (s > 40) s = 40;
    s_stretch_req = s;
}

void runtime_set_window(int n) { atomic_store(&s_window_req, n); }
void runtime_toggle_freeze(void) { atomic_fetch_xor(&s_freeze_req, 1); }
void runtime_set_pause(bool on) { atomic_store(&s_pause, on ? 1 : 0); }
bool runtime_pause(void) { return atomic_load(&s_pause) != 0; }

float runtime_take_stretch(void) { return s_stretch_req; }
int runtime_take_window(void) { return atomic_exchange(&s_window_req, 0); }
bool runtime_take_freeze(void) { return atomic_exchange(&s_freeze_req, 0) != 0; }
```

- [x] **Step 2: Wire the knobs in `ui.c`** — the switch body's four cases become runtime calls (the getters stay for the status draw):

```c
        case UI_EV_L_TURN: {
            int i = s_stretch_idx + ev.delta;
            if (i < 0) i = 0;
            if (i >= (int)STRETCH_N) i = STRETCH_N - 1;
            s_stretch_idx = i;
            runtime_set_stretch((float)STRETCH[s_stretch_idx]);
            break;
        }
        case UI_EV_R_TURN: {
            int i = (s_window_idx + ev.delta) % (int)WINDOW_N;
            if (i < 0) i += WINDOW_N;
            s_window_idx = i;
            runtime_set_window(WINDOW[s_window_idx]);
            break;
        }
        case UI_EV_L_PRESS: runtime_toggle_freeze(); break;
        case UI_EV_L_HOLD:  runtime_set_pause(!runtime_pause()); break;
```

(add `#include "runtime.h"`.)

- [x] **Step 3: Drive the engine in `audio_pipeline.c`.** First add next to `s_underruns`:

```c
static volatile int s_cycles_max;  // worst ps_step cost since the last log line
```

Then, in `pipeline_task`, after `board_audio_open` succeeds, replace the tone/passthrough selection with:

```c
    s_in = file_input_ring();
    static const ps_alloc_t mem = { .alloc = dsp_malloc_psram, .release = dsp_free };
    int cur_n = 4096;   // the selftest left these tables live
    ps_t *ps = NULL;
    if (s_in) {
        const ps_cfg_t cfg = { .n = cur_n, .k = 8, .decim = 4, .channels = 2, .sample_rate = FS };
        ps = ps_new(&cfg, &mem);
        if (!ps) ESP_LOGE(TAG, "paulstretch did not start (memory?)");
    }
    bool tone = ps == NULL;
    float stretch = runtime_take_stretch();
    ESP_LOGI(TAG, "engine: %s", tone ? "tone" : "paulstretch n4096 k8 d4");
```

and the render section of the loop (replacing the whole fill-loop). Input feeding goes in 1024-frame sub-chunks — several `ps_feed` calls append, and this keeps the conversion buffers at a few KB instead of a full 8192-frame window (96 KB) in internal RAM:

```c
        while (ring_space(s_out) > OUT_FRAMES - HIGH_WATER) {
            if (tone) {
                tone_render(block, BLOCK);
                ring_write(s_out, block, BLOCK);
            } else if (runtime_pause()) {
                memset(block, 0, sizeof(block));   // paused: silence, engine intact
                ring_write(s_out, block, BLOCK);
            } else {
                // Apply pending requests, then slew the stretch toward its target.
                const int wn = runtime_take_window();
                if (wn && wn != cur_n) {
                    ps_free(ps);
                    if (fft_init(wn) != 0) {
                        ESP_LOGE(TAG, "fft tables for %d refused", wn);
                        tone = true;
                        break;
                    }
                    const ps_cfg_t cfg = { .n = wn, .k = 8, .decim = 4, .channels = 2, .sample_rate = FS };
                    cur_n = wn;
                    ps = ps_new(&cfg, &mem);
                    if (!ps) { tone = true; ESP_LOGE(TAG, "rebuild failed"); break; }
                    ps_set_stretch(ps, stretch);
                    ESP_LOGI(TAG, "window -> %d (brief gap while the OLA refills)", wn);
                }
                if (runtime_take_freeze()) ps_set_freeze(ps, !ps_is_frozen(ps));
                const float target = runtime_take_stretch();
                stretch += (target - stretch) * 0.02f;   // ~slew over half a second
                ps_set_stretch(ps, stretch);

                // Feed what the engine asks for, in sub-chunks (ps_feed appends).
                const int need = ps_input_needed(ps);
                int fed = 0;
                while (fed < need) {
                    static int16_t raw[2048];            // 1024 stereo int16 frames
                    static float fbuf[2048];
                    const int want = need - fed < 1024 ? need - fed : 1024;
                    if (ring_count(s_in) < want) break;  // feeder behind: ride the ring
                    ring_read(s_in, raw, want);
                    for (int i = 0; i < want * 2; i++) fbuf[i] = raw[i] / 32768.0f;
                    ps_feed(ps, fbuf, want);
                    fed += want;
                }
                if (fed < need) break;

                static float hopbuf[8192];               // worst hop × 2 channels (k=2, n=8192)
                const uint32_t t0 = esp_cpu_get_cycle_count();
                const int hop = ps_step(ps, hopbuf);
                const uint32_t dt = esp_cpu_get_cycle_count() - t0;
                if ((int)dt > s_cycles_max) s_cycles_max = (int)dt;
                if (hop) ring_write(s_out, hopbuf, hop); else break;
            }
        }
```

and the periodic log line gains the budget figure:

```c
            ESP_LOGI(TAG, "out %d/%d, in %d, underruns %d, worst step %d cycles",
                     ring_count(s_out), OUT_FRAMES, s_in ? ring_count(s_in) : -1,
                     atomic_load(&s_underruns), s_cycles_max);
```

- [x] **Step 4: Build, flash, verify by ear and by log**

```bash
# in WSL:
tools/idf.sh build 2>&1 | tail -3
cp build/yotwo.bin /mnt/c/Users/schra/Developer/yotwo/build/
# in Git Bash on Windows, player in bootloader mode first:
esptool --chip esp32 --port COM11 --baud 115200 --before no-reset --after no-reset \
    write-flash 0x10000 C:\\Users\\schra\\Developer\\yotwo\\build\\yotwo.bin
```

Tap RST, capture with `python -m serial.tools.miniterm COM11 115200`. With a test WAV on the card (`/sdcard/dsp/test.wav`, e.g. 3 minutes of music): the matrix shows `X16 / N4096`; turning the left knob changes `X..` and the stretch audibly; left press freezes into an endless drone; left hold pauses; right knob changes `N....` with a brief gap. Then the soak (Git Bash):

```bash
python -m serial.tools.miniterm COM11 115200 | tee /tmp/soak.log
# leave for 10 minutes at X20 (stretch 20), then Ctrl-]
grep -c "underruns [1-9]" /tmp/soak.log      # expect 0 lines with non-zero counts
grep "worst step" /tmp/soak.log | tail -3
```

**Acceptance (spec Phase 2):** 10 minutes at 20× from SD, zero underrun lines, and `worst step` steadily under 50% of the per-hop budget (hop = 512 samples = 11.61 ms = 2.79 M cycles at 240 MHz; 50% = 1.39 M cycles). Record the observed numbers in `tools/bench_fft/RESULTS.md` under a `Soak` heading.

- [x] **Step 5: Commit**

```bash
git add -A
git commit -m "dsp: paulstretch live on hardware — knobs, freeze, slew, budget log; 20x soak recorded"
```

---

### Task 15: Mono + pseudo-stereo fallback (the spec's last rung)

**Files:**
- Create: `firmware/main/dsp/decor.h`, `firmware/main/dsp/decor.c`
- Modify: `firmware/main/dsp/audio_pipeline.c` (a `PS_MONO` build constant selects `channels = 1` + the decorrelator)
- Modify: `tools/tests/dsp_test_main.c`, `tools/tests/dsp_units.sh` (add decor.c)

**Interfaces:**
- Produces: `decor_t *decor_new(void *(*alloc)(size_t))` / `void decor_free(decor_t *)` / `void decor_process(decor_t *, const float *mono, float *out_l, float *out_r, int frames, float width)` — two Schroeder-style allpass chains (delays 75/128/137 frames and 101/163/190 frames at 44.1 kHz, feedback 0.7) on the same mono input; `width` 0 = L == R == mono, 1 = fully decorrelated.

- [x] **Step 1: Write the failing tests** (append; add `firmware/main/dsp/decor.c` to dsp_units.sh and `test_decor();` to `main()`):

```c
#include "decor.h"

static void test_decor(void)
{
    decor_t *d = decor_new(malloc);
    CHECK("decor allocs", d != NULL);
    static float mono[4096], l[4096], r[4096];
    uint32_t s = 11;
    double pl = 0, pr = 0;
    int differs = 0;
    for (int rep = 0; rep < 25; rep++) {
        for (int i = 0; i < 4096; i++) {
            s = s * 1664525u + 1013904223u;
            mono[i] = (int32_t)s / 2147483648.0f * 0.3f;
        }
        decor_process(d, mono, l, r, 4096, 1.0f);
        for (int i = 0; i < 4096; i++) {
            pl += (double)l[i] * l[i]; pr += (double)r[i] * r[i];
            if (fabsf(l[i] - r[i]) > 1e-4f) differs++;
        }
        for (int i = 0; i < 4096; i++) if (l[i] != l[i] || r[i] != r[i]) { differs = -1000000; }
    }
    CHECK("decorrelated channels differ", differs > 1000);
    CHECK("decorrelation keeps the level (±1 dB)", fabs(10.0 * log10(pl / pr)) < 1.0);
    CHECK("no NaN", differs > -100000);

    // Width 0: identical channels, unity passthrough after the chains' short startup.
    for (int i = 0; i < 4096; i++) mono[i] = 0;
    decor_process(d, mono, l, r, 4096, 0.0f);
    uint32_t s2 = 21;
    int identical = 0;
    for (int i = 0; i < 4096; i++) {
        s2 = s2 * 1664525u + 1013904223u;
        mono[i] = (int32_t)s2 / 2147483648.0f * 0.3f;
    }
    decor_process(d, mono, l, r, 4096, 0.0f);
    for (int i = 0; i < 4096; i++) if (fabsf(l[i] - r[i]) < 1e-6f) identical++;
    CHECK("width 0 is mono", identical == 4096);
    decor_free(d);
}
```

- [x] **Step 2: Implement `decor.h` / `decor.c`**

`decor.h`:

```c
#pragma once
// Pseudo-stereo: feeds one mono signal through two different Schroeder allpass chains,
// so L and R share the spectrum but not the fine structure. The fallback for when the
// chip cannot afford two full paulstretch channels (see the spec's fallback ladder).
#include <stddef.h>

typedef struct decor decor_t;

decor_t *decor_new(void *(*alloc)(size_t bytes));
void decor_free(decor_t *d);
// width 0 = both outputs are the mono signal; 1 = fully decorrelated.
void decor_process(decor_t *d, const float *mono, float *out_l, float *out_r, int frames, float width);
```

`decor.c`:

```c
#include "decor.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define D_L1 75
#define D_L2 128
#define D_L3 137
#define D_R1 101
#define D_R2 163
#define D_R3 190
#define FB 0.7f

struct decor {
    // Two three-stage allpass chains. One delay line per stage, circular.
    float buf[6][192];
    int pos[6];
};

decor_t *decor_new(void *(*alloc)(size_t bytes))
{
    (void)alloc;
    decor_t *d = calloc(1, sizeof(*d));
    return d;
}

void decor_free(decor_t *d) { free(d); }

// One Schroeder allpass stage, in place.
static float allpass(float *buf, int len, int *pos, float in)
{
    const float delayed = buf[*pos];
    buf[*pos] = in + delayed * FB;
    if (++*pos == len) *pos = 0;
    return delayed - in * FB;
}

void decor_process(decor_t *d, const float *mono, float *out_l, float *out_r, int frames, float width)
{
    for (int i = 0; i < frames; i++) {
        const float x = mono[i];
        float l = x, r = x;
        l = allpass(d->buf[0], D_L1, &d->pos[0], l);
        l = allpass(d->buf[1], D_L2, &d->pos[1], l);
        l = allpass(d->buf[2], D_L3, &d->pos[2], l);
        r = allpass(d->buf[3], D_R1, &d->pos[3], r);
        r = allpass(d->buf[4], D_R2, &d->pos[4], r);
        r = allpass(d->buf[5], D_R3, &d->pos[5], r);
        out_l[i] = x + width * (l - x);
        out_r[i] = x + width * (r - x);
    }
}
```

- [x] **Step 3: Target wiring** — in `audio_pipeline.c`:

```c
#define PS_MONO 0   // the spec's fallback rung: flipped to 1 only if the soak says stereo
                    // does not fit (Task 2's gate, or a failed Phase-2 soak)
```

When 1: the engine config uses `.channels = 1`, `ps_step` output is mono frames, and a static `decor_t *s_decor` (created at task start) runs the hop through `decor_process` into the stereo out ring; when 0 the behaviour is exactly Task 14's. `decor_new` is called with `dsp_malloc_internal` (its state is a few hundred bytes of delay line, hot-path adjacent).

- [x] **Step 4: Green + build + commit**

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
tools/idf.sh build 2>&1 | tail -3
git add -A
git commit -m "dsp: mono + pseudo-stereo decorrelator fallback (spec's last rung)"
```

---

## Self-review notes (already applied)

- **Spec coverage:** phases 0/1/2 each map to tasks; the engine *registry* and generic param-table framework are deferred to the phase-3 plan and the deviation is stated in the header; mono fallback (spec ladder rung 3) is Task 15; features/budget/SPSC/task map all land here. The `feat_t` *publish* to a consumer lands with the viz plan (nothing consumes it yet).
- **FFT algebra:** the composite split in Task 6 was verified by hand at n=4 and n=8 (even/odd impulse transforms, DC/Nyquist packing, pair-iteration for in-place safety) and is pinned by roundtrip + flatness tests whose tolerances must never be loosened. The `k2 == k` read in both directions reads the slot *itself* (raw Z[k] / raw X[k]) — the conj happens inside the formulas.
- **FFT lifetime:** global singleton, owned by the pipeline; `ps_new` gates on `fft_ready(n)`; `ps_free` never touches the tables; the window rebuild re-inits.
- **Type consistency:** `ring_new(frames, frame_bytes, alloc)` is used identically in Tasks 8/14; `fft.h`'s packed layout is the single source of truth for `ps.c` and `features.c`; `ps_cfg_t` carries `sample_rate` from Task 9 on and every test constructs it accordingly; `ps_alloc_t` pairs alloc/release and every test passes `{ malloc, free }`.
- **Deliberate no-go:** KissFFT never enters the dependency set (the bench compares against esp-dsp's own ANSI kernels); PSRAM never appears in the FFT path; no lock ever crosses the audio boundary.
