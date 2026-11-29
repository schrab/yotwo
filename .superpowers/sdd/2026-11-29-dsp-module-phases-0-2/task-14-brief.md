### Task 14: Paulstretch on target — knobs live, 20× soak acceptance

**Files:**
- Create: `firmware/main/dsp/runtime.h`, `firmware/main/dsp/runtime.c` (request layer between the UI task and the audio task)
- Modify: `firmware/main/dsp/audio_pipeline.c` (drive the paulstretch engine; slew; budget log)
- Modify: `firmware/main/ui/ui.c` (knobs drive runtime)

**Interfaces:**
- Produces: `void runtime_set_stretch(float s)` (clamped 1..40), `void runtime_set_window(int n)` (posts a rebuild request), `void runtime_toggle_freeze(void)`, `void runtime_set_pause(bool)`, `bool runtime_pause(void)`; audio-task-only appliers `float runtime_take_stretch(void)`, `int runtime_take_window(void)`, `bool runtime_take_freeze(void)`. The audio task is the single applier — lock-free, as in ctag-tbd.

- [ ] **Step 1: Write `runtime.h` / `runtime.c`**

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

- [ ] **Step 2: Wire the knobs in `ui.c`** — the switch body's four cases become runtime calls (the getters stay for the status draw):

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

- [ ] **Step 3: Drive the engine in `audio_pipeline.c`.** First add next to `s_underruns`:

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

- [ ] **Step 4: Build, flash, verify by ear and by log**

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

- [ ] **Step 5: Commit**

```bash
git add -A
git commit -m "dsp: paulstretch live on hardware — knobs, freeze, slew, budget log; 20x soak recorded"
```

---

