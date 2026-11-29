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

