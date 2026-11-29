# Task 14 report: paulstretch on target — knobs live, budget log

Status: implementation complete, build green, suite green, artifact copied.
**Stopped before flash/soak/commit** per the task contract (the controller runs
flash moment #4 + the 10-minute soak with the owner, then resumes for the
RESULTS.md Soak section + commit).

## Files created

- `firmware/main/dsp/runtime.h` — brief Step 1 verbatim. Request setters
  (`runtime_set_stretch` clamped 1..40, `runtime_set_window`, `runtime_toggle_freeze`,
  `runtime_set_pause`/`runtime_pause`) plus audio-task-only appliers
  (`runtime_take_stretch`, `runtime_take_window` (exchange-to-0), `runtime_take_freeze`).
- `firmware/main/dsp/runtime.c` — brief Step 1 verbatim: `atomic_int` for
  window/freeze/pause, one `volatile float` for the stretch request (default 16.0f,
  matching the UI's `s_stretch_idx = 6` default). Picked up automatically by the
  existing `SRC_DIRS "dsp"` glob in `firmware/main/CMakeLists.txt` (a
  `tools/idf.sh reconfigure` was needed once after adding the file; the first
  build failed at link with undefined `runtime_*` references until then).

## Files modified

- `firmware/main/ui/ui.c` — the four switch cases are the brief's Step 2 verbatim
  (L_TURN → `runtime_set_stretch((float)STRETCH[idx])`, R_TURN →
  `runtime_set_window(WINDOW[idx])`, L_PRESS → `runtime_toggle_freeze()`,
  L_HOLD → `runtime_set_pause(!runtime_pause())`); `#include "runtime.h"` added.
  The getters `ui_stretch/ui_window/ui_frozen/ui_paused` stay. Only other change:
  the stale "until then they are displayed only" comment was updated to match the
  new wiring.
- `firmware/main/dsp/audio_pipeline.c` — engine drive spliced in (details below).
  Includes added: `esp_cpu.h`, `ps.h`, `runtime.h`.
- `firmware/main/main.c`, `firmware/main/dsp/file_task.c` — untouched
  (R29–R31 live in file_task.c and were not touched).

## Splice points — how the rulings were preserved

1. **R26/R27 polls kept exactly.** The `for (i < 100 && !file_input_ring())`
   existence poll and the `for (i < 200 && ring_count(s_in) < 8192)` priming wait
   are byte-identical and sit exactly where they were
   (`audio_pipeline.c` lines 56–69). The brief's engine block replaces only the
   `const bool tone = s_in == NULL;` latch + old "engine: passthrough" log line;
   its duplicate `s_in = file_input_ring();` line was **not** re-added (the
   assignment already lives with the polls). Card-less boot: polls time out,
   `s_in` NULL → `ps` NULL → `tone = true` → `engine: tone` — unchanged.
2. **R28 volume kept.** `board_audio_set_volume(60);` remains the first statement
   after the `board_audio_open` success block (line 55), untouched.
3. **Stats/underrun structure kept.** The emit (`ring_read(s_out, ...)`) /
   underrun-counter / clamp-to-pcm / blocking `board_audio_write` block is
   unchanged. `static volatile int s_cycles_max;` was added next to
   `s_underruns`, and the 10-second log line gained `worst step %d cycles`
   (brief's extended line verbatim).
4. **Fill loop replaced** with the brief's render section verbatim except one
   added comment (see self-review): pause path (`runtime_pause()` → memset
   silence, engine intact), window rebuild (`runtime_take_window` → `ps_free` →
   `fft_init(wn)` → `ps_new`; either failure sets `tone = true` and breaks),
   freeze toggle, stretch slew `* 0.02f`, 1024-frame sub-chunk feeding with
   `static int16_t raw[2048]` / `static float fbuf[2048]` (internal RAM, few KB),
   `static float hopbuf[8192]` sized for the worst hop (k=2, n=8192 → 4096 frames
   × 2 channels) though the pipeline only builds k=8, and the cycle-counted
   `ps_step` with `s_cycles_max` tracking.

## Build and suite results

- `tools/idf.sh build`: **green**. `yotwo.bin` 0x68ad0 bytes (428,752), app
  partition 89% free. No compiler warnings in the current build logs (an
  "excess elements in scalar initializer" hit while grepping came from a stale
  `build/log/idf_py_stdout_output_1577607` of a pre-Task-8 session, not this build).
- `tools/tests/run_all.sh`: **ALL PASSED** — small units 4/4, dsp units 73/73
  (ps energy / params / freeze-decim / golden lines unchanged from Task 13).
- Artifact copy verified:
  `cp firmware/build/yotwo.bin /mnt/c/Users/schra/Developer/yotwo/build/` —
  md5 `fdaddf34ef4be70641cf5791eca74cce` identical on both sides.

## Self-review findings

1. **Dangling-ps invariant preserved + commented.** In the rebuild path, after
   `ps_free(ps)` the `fft_init(wn) != 0` branch leaves `ps` dangling; it breaks
   with `tone = true`, and since `tone` guards every `ps` dereference in the
   loop (tone branch, pause branch, and the whole else-branch), the dangling
   pointer is never read. I kept the brief's code exactly and added the required
   why-comment above the `fft_init` call. (The `ps_new` failure branch is not
   dangling — `ps` is NULL there.)
2. **`s_cycles_max` is a running max, never reset.** The brief's comment says
   "since the last log line" but its code never clears it; the log therefore
   reports the worst step so far. Kept verbatim per the splice rules — for the
   soak this is conservative (an upper bound), which suits the 1.39 M-cycle
   acceptance check.
3. **F/P indicators go quiet on the matrix.** With the four cases on runtime
   calls (brief verbatim), `s_frozen`/`s_paused` are no longer written, so
   `draw()`'s `" F"`/`" P"` suffixes never appear; freeze/pause are audible and
   log-visible instead. That is exactly what the brief specifies (its Step 4
   checks reference sound and `worst step`, not F/P), so no code change —
   flagging it so nobody reads a missing F as a freeze failure during the soak.
4. **Buffer-budget watch item stands.** Engine buffers (tilt/frame_work/mags/
   ola/hist) still come from `dsp_malloc_psram` via the `ps_alloc_t mem`
   (`dsp_malloc_psram`/`dsp_free`). Nothing moved preemptively; if the soak's
   `worst step` exceeds 1.39 M cycles (50% of the 2.79 M-cycle hop), moving
   tilt/frame_work (~8 KB each) to `dsp_malloc_internal` is lever #1.
5. **FFT singleton ordering correct.** The rebuild does `ps_free` → `fft_init(wn)`
   (deinit of the old size first, guaranteed by fft.c) → `ps_new`, which gates on
   `fft_ready(cfg->n)` (ps.c line 46) — as ordered in the brief.
6. **Environment note (observation only, no action):** `tools/idf.sh` and its
   header comment target ESP-IDF **v5.5.6** (`~/esp/v5.5.6/esp-idf`); AGENTS.md's
   "ESP-IDF v5.5.2" line is stale relative to the script. Same environment every
   prior task built green with — left alone.
7. Stack use of `pipeline_task` unchanged in kind: all new large buffers are
   `static` (raw/fbuf/hopbuf); frame locals are scalars plus one 20-byte `ps_cfg_t`.

## Diagnostic round (controller-led, on-target)

First boot with a card: feeder found the WAV, but `ps_new` returned NULL → tone.
The log named the failure after the diagnostic round 1 build:

- `internal free 71087, psram free 3088752, largest internal 47104` (logged just
  before `ps_new`), then `E ps: lut alloc failed`.
- Root cause: **fragmentation, not total shortage.** The 64 KB output ring had
  eaten the heap's one large block; `win`+`fftbuf` (16 KB each, internal) carved
  the 47 KB largest block down to ~14 KB, so the 16 KB phase LUT had no
  contiguous hole.

Diagnostics added and kept (they earned their place on a memory-constrained target):

- `audio_pipeline.c`: heap-stats `ESP_LOGI` (internal free / psram free /
  largest internal) immediately before the `ps_new` call; `esp_heap_caps.h` included.
- `ps.c`: `PS_LOGE` macro — `ESP_LOGE("ps", ...)` under `#ifdef ESP_PLATFORM`,
  no-op on host (mem.c guard pattern, why-commented) — one line per failed
  allocation: win/fftbuf/lut/tilt and per-channel hist/ola/mag_new/mag_old/
  mag_mix/frame_work, each before the existing `ps_free(ps); return NULL;`.

## Fix round: R34 — hopbuf right-sized (fragmentation relief)

- `audio_pipeline.c`: `static float hopbuf[8192]` → `static float hopbuf[2048]`
  (8 KB, down from 32 KB of .bss). Both engine-config sites hard-code `k=8`, so
  the worst hop this firmware can build is n=8192/k=8 × 2 channels = 2048 floats;
  the 8192 size reserved for a k=2 worst case nothing can create. Why-comment
  added ("A k=2 engine would need 4× this, and the configs below are the only
  creators"). Frees 24 KB of internal RAM against exactly the measured pressure;
  `OUT_FRAMES` stays 8192 per the plan (→ 4096 is lever #2 for the soak, only if
  the soak still shows pressure — measure first).
- Diagnostic logging kept unchanged.

## Fix-round verification

- `tools/idf.sh build`: **green**, no warnings (bin stays 0x68e00 = 429,568 B —
  .bss shrink doesn't move the flashed image size; the 24 KB is DRAM headroom).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `7dc6b1f68db953b040e131eb0d51d29b` identical on both sides.

## Fix round: R35 — hot state out of PSRAM, ring right-sized

On-target measurement after R34: paulstretch started, but
`worst step 10880228 / 12391627 cycles` against the 2.79 M-cycle hop budget
(4-5× over), owner hears stuttered grains. Root cause: all ps buffers came
through `ps_alloc_t` = `dsp_malloc_psram`, violating the spec's "nothing in the
DSP hot path touches PSRAM" — the per-bin-hot state thrashed rev-1.0 PSRAM
every hop.

1. **ps.c — hot state moves to internal (R35.1).** The mag trio
   (mag_new/mag_old/mag_mix), tilt, and frame_work now allocate via
   `dsp_malloc_internal`; hist and ola remain `ps->mem.alloc` (pure streaming
   buffers). `ps_free` releases them with `dsp_free` accordingly. Per-bin-hot
   why-comment added at the allocation site. PS_LOGE failure lines kept, text
   now names the memory (`hist alloc failed (psram)`, `mag_new alloc failed
   (internal)`, …). Struct field comments for tilt/frame_work updated
   ("(mem)" → "internal").
   - `ps.h`: `ps_alloc_t` doc comment replaced with the ruling text — mem.alloc
     provides the streaming buffers; the engine allocates per-bin-hot state
     from internal RAM, PSRAM misses cost ~10× the hop budget.
   - Exact internal ask per engine: 8 × (n/2+1) floats (2 channels ×
     [mag trio 3 + frame_work 1] + tilt 1) ≈ 64 KB at n=4096, ≈ 128 KB at
     n=8192, plus win/fftbuf/lut as before. n=8192 rebuild may now be tight on
     internal — the diagnostics will name any failure.
2. **audio_pipeline.c — OUT_FRAMES 8192 → 4096 (R35.2).** Why-comment added:
   the 64 KB ring consumed the heap's one large block and starved the engine's
   internal allocations (measured); 93 ms ring + the 185 ms DMA buffer is still
   a deep cushion. `HIGH_WATER` derives from OUT_FRAMES; 4096 stays a power of
   two for the ring.

## R35 verification

- `tools/idf.sh build`: **green**, no warnings (bin 0x68e10 = 429,632 B).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, ps energy/
  params/freeze/golden numbers identical — the memory-home change is
  behaviour-neutral on the host, as expected).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `50fe0d3298dfc8b5035c9f9a24937242` identical on both sides.

## Fix round: R36 — structural internal-RAM reductions

R35 diagnostic round 2 was definitive: `internal free 128363, largest internal
77824` at ps_new, then `E ps: mag_mix alloc failed (internal)` +
`frame_work alloc failed` — a 12-allocation / ~120 KB ask fragments against
128 KB free. Three structural reductions:

1. **mag_mix eliminated** (ps.c struct, ps_new, ps_free, ps_step). The blend is
   formed per bin on the fly inside the mean pass and parked in frame_work
   (the pre-existing scratch); the floor pass then floors it in place — the
   brief's two-pass mean/floor order kept, just without the intermediate
   buffer. Blend math is unchanged (bit-identical: same expression, same
   accumulation order). Guard nuance preserved: the blend only reads mag_old
   when it can hold a real frame (`!frozen && decim > 1` — on that path an
   analysis has always run and seeded it); the frozen and decim-1 paths use
   w = 1 but read only mag_new, preserving ps_new's "mag_old is never read
   before the first analysis seeds it" invariant (a literal always-blend loop
   would read uninitialised mag_old on a frozen cold start — freeze pressed
   before the first step). The dead `ch->mag_old == NULL` clause (mag_old is
   cascade-allocated in ps_new, never NULL) dropped with identical behaviour.
   ps_mags semantics unchanged (returns mag_new). No references to mag_mix
   anywhere outside ps.c (grepped tools/ + firmware/).
2. **PS_LUT 2048 → 1024** with the ruling's why-comment (phases are random,
   2π/1024 ≈ 0.35° quantisation is inaudible). The mask and LUT-fill derive
   from the define.
3. **OUT_FRAMES 4096 → 2048** (~46 ms ring) with the ruling's why-comment;
   HIGH_WATER derives; 2048 stays a power of two for the ring. Output ring
   drops to 16 KB.

ps_alloc_t/ps.h docs needed no further edit (the R35 text already describes
only hist/ola as mem.alloc's streaming buffers; mag_mix was never named there).
Also tidied the R35 in-code comment to plain why-style (no ruling numbers).

New internal ask per engine: 7 × (n/2+1) floats ≈ 57 KB at n=4096 /
≈ 114 KB at n=8192, plus win/fftbuf/lut (16+16+8 = 40 KB at n=4096) — largest
single allocation is now 16 KB (win/fftbuf), down from 24.6 KB (mag trio), so
each ask fits the measured 77 KB largest block at n=4096 with room for the
rest of the heap.

## R36 verification

- `tools/idf.sh build`: **green**, no warnings (bin 0x68dd0 = 429,520 B).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73). Printed
  numerics shifted as expected from the LUT change (energy 0.034861 →
  0.034812; spread ratio[0] 0.255748 → 0.164338; golden corr 0.944944 →
  0.938944) — the 1023-entry mask re-maps the random phase stream, so every
  phase-dependent figure moves; all tolerance gates held and the
  freeze/decim corr invariant stayed exactly 1.000000. The fused blend
  contributes no numeric change (bit-identical).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `c810e2c08838fac78e6eaca04e9cc24a` identical on both sides.

## Fix round: R37 — encoder starvation + per-interval worst step

Live diagnostic (controller's capture): `worst step 8640431` frozen across four
stats lines while `out 1408/2048, underruns 0` sat stable. Two findings:

- (a) The running max masked boot outliers — steady state ≈ budget; the printed
  8.6 M was a boot-time figure never replaced.
- (b) ZERO encoder events in 45 s of knob turning: paulstretch produces ≈100%
  of real-time but never more, the I2S DMA never fills, `board_audio_write`
  never blocks, and the prio-23 audio task spins on core 1 without yielding —
  the prio-4 input task shared core 1 and got zero slices (passthrough never
  showed this because 100%-real-time production made writes block).

1. **input.c** — `input_task` repinned core 1 → core 0, with the why-comment
   (audio task hogs core 1 between I2S writes; encoders poll from core 0,
   which idles). Supersedes the spec's task-table input placement — measured
   reality.
2. **audio_pipeline.c** — `s_cycles_max = 0;` after the stats log line, with
   the why-comment (a running max let boot outliers pose as the steady-state
   worst step; the soak gate needs the interval's max). Each 10-second stats
   line now reports that interval's worst `ps_step` alone.

## R37 verification

- `tools/idf.sh build`: **green**, no warnings (bin 429,536 B).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73; printed
  numerics identical to R36 — task placement and a stat reset are
  behaviour-neutral to the engine).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `81ed3e506e3d4190aed791d6fd1b5f43` identical on both sides.

## Fix round: R38–R40 — gain staging, yield on overrun, ui vitals

Three rulings from on-target evidence (owner's ears + a decoded watchdog
backtrace):

1. **R38 — output gain staging.** Loud-part crackles were content-dependent =
   clipping: the pipeline hard-clamped at ±1.0 and never applied the spec's
   gain staging. The int16 conversion loop now scales to ±0.5 first, then
   applies the spec's soft knee (`0.7 * tanhf(v / 0.7)` beyond ±0.7, applied
   symmetrically) — the hard clamp is gone (the knee is asymptotic; output
   ceiling 0.7 ≈ 22936 in int16). float-only; math.h already included.
2. **R39 — yield on overrun steps.** The watchdog backtrace had the audio task
   mid-`ps_step`: at ~100%-of-real-time production the DMA never fills,
   `board_audio_write` returns instantly, and the task spun core 1. After the
   `s_cycles_max` update, a step overrunning ~10 ms (dt > 2400000 cycles)
   `vTaskDelay(1)`s — IDLE1 feeds and the task watchdog stays honest.
3. **R40 — ui_task diagnostics.** `xQueueReceive` timeout `portMAX_DELAY` →
   `pdMS_TO_TICKS(5000)`; on timeout it logs `ui idle 5s` and continues.
   `draw()` logs `drew %d (X%d N%d)` on every 20th draw (static counter, why-
   commented as diagnostic). Both kept until the frozen-matrix pattern is read,
   then trimmed.

## R38–R40 verification

- `tools/idf.sh build`: **green**, no warnings (bin 430,848 B).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73; numerics
  identical — the three changes touch the output conversion, task scheduling,
  and UI logging, none of which the host dsp tests exercise).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `5499401ea6b542b8c0168dcdd50d0a31` identical on both sides.

## Fix round: R41 — draw() breadcrumb diagnostics

R40 vitals read: zero `drew` AND zero `ui idle 5s` logs in 30 s while input
events flow and audio runs — ui_task never returns to its xQueueReceive, so it
wedges inside draw()'s display path (the 5 s timeout cannot fire from inside
draw). Also noted for the record: the "power button doesn't turn the device
off" observation is the plan's designed dock-power behaviour
(board_power_off cannot cut external power; the firmware restarts on the next
press) — not a bug, no change.

R41 replaces the every-20th-draw log with breadcrumb tracing in draw():
`static int s_draws` (why-commented, trimmed after diagnosis); trace on draws
1–6 and every 50th; logs `draw %d enter` / `draw %d text` / `draw %d flushed`
around gfx_clear / text / gfx_flush. Everything else (R40's 5 s timeout +
`ui idle 5s`) stays. Next boot: the owner turns a knob and the last breadcrumb
names the hanging stage (clear/text/flush); then the real hang gets fixed.

## R41 verification

- `tools/idf.sh build`: **green**, no warnings (bin 431,072 B).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, numerics
  unchanged — UI logging only).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `fead228ff2783336464ffe6960c34bb7` identical on both sides.

## Fix round: R42–R43 — the last PSRAM offender (OLA), encoder note

Owner's ear test isolated it: FREEZE sounds clean (no analysis hop, no OLA
streaming), non-frozen crackles. After R35–R37 the only hot PSRAM buffer left
in the per-hop path was the OLA accumulator (add-loop writes + emit/zero reads
on both channels every hop).

1. **R42 — ola → internal.** `ch->ola` allocates via `dsp_malloc_internal`;
   hist stays on `mem.alloc` (PSRAM — feeder-written, read once per decim-th
   hop, amortised). `ps_free` releases it with `dsp_free`; cascade joined;
   PS_LOGE text now `ola alloc failed (internal)`; struct comment updated
   (OLA accumulator, touched every hop); the per-channel why-comment rewritten
   (freeze-vs-not isolation + the ~10× PSRAM miss cost). `ps.h`'s ps_alloc_t
   doc updated: mem.alloc now covers only the input history. After this PSRAM
   carries no per-hop traffic; projected steps ≈ 2-3 ms vs the 11.61 ms budget.
   Internal ask at n=4096 is now ≈ 129 KB by exact arithmetic (7×(n/2+1)×4 =
   57.4 KB hot state + ola 32 KB + win 16 KB + fftbuf 16 KB + lut 8 KB) against
   the measured ~128 KB free — thinner than the ruling's ~6 KB-margin
   estimate, so the heap-stats line + PS_LOGE names will arbitrate on boot.
2. **R43 — for the record, no code change.** The phantom presses during pure
   rotation (21 press events, freeze flapping) are the encoder's worn shaft
   switch; pull-ups verified accepted on every captured boot — hardware, not
   firmware.

## R42 verification

- `tools/idf.sh build`: **green**, no warnings (bin 431,072 B — image size
  unchanged; the move is allocation-home only).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, numerics
  identical — allocation home is behaviour-neutral on the host).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `5efe2a383c45094df8b34a023b90da5e` identical on both sides.

## Fix round (same round as R42): OUT_FRAMES 2048 → 1024

The controller confirmed the margin concern: ≈129 KB ask vs ~128 KB free will
fail. The pre-authorised lever applied: `OUT_FRAMES 2048 → 1024` (HIGH_WATER
derives; 1024 stays a power of two for the ring). Why-comment updated: the ring
is a 23 ms jitter cushion on top of the 185 ms DMA buffer, ample now that hot
state is fully internal and steps run ~2-3 ms; frees 4 KB of heap against the
~129 KB engine ask.

## Verification

- `tools/idf.sh build`: **green**, no warnings (bin 431,072 B — image size
  unchanged; the shrink is heap, not image).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, numerics
  unchanged).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `cf65d26dd265a8c002ea1fff13cdc61a` identical on both sides.

## Fix round: R44–R45 — feeder hot-spin on partial writes

1. **R44 — file_task.c R2 loop.** Captured: task_wdt IDLE0 starved with CPU 0
   running feed — the loop delayed only on `w == 0`, so partial writes (ring
   nearly full, slow drain) hot-spun core 0. It now delays on ANY partial
   result: `want` computed once, `if (w < want) vTaskDelay(2 ms)` with the
   ruling's why-comment. The R2 why-comments above the loop stay untouched.
2. **R45 — for the record, no code change.** The owner's periodic "freezes"
   are phantom left-HOLD events toggling runtime_pause (paused-oscillation
   signature in the capture: out stuck 448/1024, worst step 0, ps_step never
   runs) — the worn encoder switch fires presses and holds during rotation;
   hands-off X20 during the soak avoids it.

## R44 verification

- `tools/idf.sh build`: **green**, no warnings (bin 431,072 B).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, numerics
  unchanged — file_task.c is not host-compiled).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `be28bad4e7c1940e3c445f3cd27899f4` identical on both sides.

## Fix round: R46–R52 — full controls, rotation, rollback, encoder direction

Owner-directed expansion (R48 is the ledger record of the deviation from the
plan's minimal Task 14 UI — nothing to do).

1. **R46 — display rotation (gfx.c).** The flush path composes the 16×16 frame
   into a static rotated copy behind `#define GFX_ROTATE_CCW 1` (why-comment:
   owner-mounted matrix, 2026-11-30; 0 plays unrotated; flipping the constant
   reverses the turn). Direction resolved with the controller before coding:
   the ruling's spelled `new(x,y) = old(y,15−x)` is the CW variant in this
   codebase's y-down row-major framebuffer (input bottom-left → output
   top-left); the implemented true-CCW remap is `rot[y][x] = s_frame[x][15−y]`
   (input top-right → output top-left). Eye test + one constant still
   arbitrates. Draw/font untouched.
2. **R47 — right-encoder parameter control.**
   - runtime.h/.c: `runtime_set_spread`/`runtime_set_tone` (clamped 0..1,
     volatile float + seq bumped on set, mirroring s_stretch_req), audio-side
     `runtime_take_spread/tone(bool *changed)` (seq-diff against the last take;
     first take reports unchanged since the runtime defaults match ps_new's),
     `runtime_frozen()` state mirror (xor'd inside `runtime_toggle_freeze` so
     the edge request and the state stay in step).
   - audio_pipeline.c: after the freeze toggle, seq-compare spread/tone and
     call `ps_set_spread`/`ps_set_tone` only on change (ps_set_spread
     recomputes the tilt table — never per step).
   - ui.c: right CLICK cycles {STRE, WIND, SPRD, TONE, VOLU}; right TURN
     adjusts the active one (STRE steps STRETCH[] clamped both ways, WIND
     cycles WINDOW[], SPRD/TONE ±0.05 clamped [0,1], VOLU ±5 clamped [0,100]
     → `board_audio_set_volume` straight from ui_task). Matrix: row 3 = the
     4-letter name, row 9 = the value ("16" / "4096" / "0.50" / "0.00" / "60")
     with F/P appended from `runtime_frozen()`/`runtime_pause()` — phantom-hold
     pauses are now visible. LEFT knob keeps stretch; left press/hold keep
     freeze/pause; R41 breadcrumbs kept. spread/tone print via integer split
     (no float printf dependency). The dead ui_stretch/ui_window/ui_frozen/
     ui_paused getters and their statics are gone (no users anywhere —
     grepped); ui.h trimmed.
3. **R49 — window-rebuild rollback (audio_pipeline.c).** `old_n` remembered at
   the top of the rebuild block; on ANY rebuild failure (fft_init(wn) refused
   or ps_new(wn) NULL) it logs `n%d rebuild refused, rolling back to n%d`,
   rebuilds at old_n (fft_init + ps_new + ps_set_stretch, `cur_n = old_n`,
   `window stays %d`) and keeps playing — only a failed ROLLBACK latches tone
   (`engine lost; tone until reboot`). A right-turn to N8192 now logs a refusal
   and continues at the old size; the matrix stays honest at the REQUESTED
   value, the log carries the truth. Dangling-ps invariant re-commented for
   the new shape. R39's yield untouched.
4. **R52 — encoder direction.** Turn deltas negated once in ui_task
   (`const int d = -ev.delta;`, why-comment: clockwise must increase; the PCNT
   counts this wiring backwards) and used by both turn handlers — clockwise
   now steps UP the stretch table and increases every parameter value.
5. **R50 — recorded, no code change.** The owner's "pressing doesn't start
   playback" was pause latched by a phantom left-hold; the R47 F/P display
   makes that state visible.

## R46–R52 verification

- `tools/idf.sh build`: **green**, no warnings (bin 432,304 B).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, numerics
  unchanged — gfx.c/ui.c are target-only; runtime/audio_pipeline changes are
  host-neutral).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `655d017d95658fd2ca783fbf98083a2f` identical on both sides.

## Fix round: R53–R54 — per-encoder direction, three-row display

1. **R53 — per-encoder direction.** R52's global negation inverted the RIGHT
   encoder (the two units' PCNT A/B phases differ). The single negated delta is
   now two file-scope signs — `L_SIGN (-1)` / `R_SIGN (+1)` with the
   phases-differ why-comment — applied at each turn case, so clockwise
   increases on BOTH encoders; one constant per encoder flips it.
2. **R54 — three-row display, no clipping.** The F/P suffix widened "0.90" to
   5 chars and the centered draw ate the leading digit, flickering "0.90" ↔
   ".90F" as phantom presses toggled freeze. draw() now lays out three 5-px
   rows: y=1 the 4-letter name, y=6 the value (stretch "20" / window "4096" /
   spread+tone ".90" — leading zero dropped for a stable width / volume "60"),
   y=11 the state ("F", "P", "FP", blank; GFX_YELLOW). No string exceeds 4
   chars → no clipping → no flicker. Breadcrumbs kept.

## R53–R54 verification

- `tools/idf.sh build`: **green**, no warnings (bin 432,304 B).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, numerics
  unchanged — UI only).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `c18dface980bed52cc29861ff54109cc` identical on both sides.

## Fix round: R55 — two-row layout restored

Owner correction: the R54 three-row redesign was never requested ("I don't tell
to change UI layout") and its adjacent rows read as stuck together. draw() is
back to the original two-row geometry: y=2 the 4-letter parameter name in
GFX_WHITE, y=9 the value in GFX_ORANGE (stretch "20" / window "4096" /
spread+tone ".90" leading-zero-dropped / volume "60") — the original row
colours, one blank row between them like the original X16/N4096 look. The F/P
suffixes and the state row are removed entirely (the clipping-flicker source);
pause/freeze remain visible in the log. Breadcrumbs kept. Everything else
(R53 per-encoder signs, R46 rotation, R49 rollback) untouched.

Note: the ruling's explicit coordinates (y=2, y=9) were followed; strictly the
original name row sat at y=3 — one more blank row than the ruling's prose
describes. Eye test arbitrates; a one-digit change if the owner wants y=3.

## R55 verification

- `tools/idf.sh build`: **green**, no warnings (bin 432,176 B).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, numerics
  unchanged — UI only).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `6c2e183963bb69b6546decb3fb90621c` identical on both sides.

## Fix round: R56 — track switching (built in parallel; the soak capture was untouched)

1. **file_task.h/.c.** The boot readdir loop now enumerates every
   `/sdcard/dsp/*.wav` into a capped table (16 entries, names strdup'd via
   `dsp_malloc_psram` — lowercase why-comment: names live as long as the
   firmware runs), counting into `static int s_track_count`; count == 0 keeps
   the existing tone path. New API: `int file_track_count(void)` and
   `void file_track_select(int idx)` (wraps into [0, count), no-op at 0,
   stored in `static volatile int s_selected`). The 64 KB header + wav_parse
   logic is factored into `static FILE *track_open(const char *, wav_info_t *)`
   (NULL on any failure, file closed). The feed loop reads `s_selected` at the
   top of each chunk iteration; on change it opens the new track through
   `track_open` and on success `fclose`s the old file, seeks
   `data_off + 8`, logs `track -> <name>` and keeps writing into the SAME
   ring — no `ring_reset`, the SPSC contract holds and only the content
   changes; on failure it logs `track %d refused, staying on %s` and the old
   file keeps flowing. A boot-time unplayable first track refuses safely
   (feeder exits, tone path plays — same as the old behaviour).
2. **ui.c.** The right-click cycle gains TRAC last (STRE/WIND/SPRD/TONE/VOLU/
   TRAC) and SKIPS it while `file_track_count() == 0`. Turning on TRAC cycles a
   1-based index 1..count with wrap → `file_track_select(idx − 1)`; the value
   row shows "1/2" style (count ≤ 9) or "9+" when count > 9. One build hiccup:
   gcc's `-Wformat-truncation` (as -Werror) rejected `"%d/%d"` into the R55-era
   `char line[8]`; the draw buffer is back to 24 bytes with a why-comment.
3. **audio_pipeline.c untouched** — a brief texture jump at a switch is inherent.

## R56 verification

- `tools/idf.sh build`: **green**, no warnings in the final build log (one
  intermediate -Werror format-truncation failure, fixed as above; verified the
  newest log clean and `ui.c.obj`/`yotwo.bin` timestamps post-fix, so the
  first copy attempt's md5 was re-taken after the fix — the shipped bin is the
  fixed build).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, numerics
  unchanged — file_task.c is not host-compiled).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `25f52717b19a506c3b05481ba6cc6e0d` identical on both sides. COM11 untouched
  during the soak capture.

## Fix round: R58 — battery screen on the power press (built in parallel; COM11 untouched)

- `static bool s_battery_view` in ui.c, toggled by the new `UI_EV_POWER_PRESS`
  case (the old default ignored it). draw(): when set, the battery screen
  replaces the param rows in the same two-row geometry — "BAT" on the name row,
  `bs.percent` on the value row when `battery_get` reports present, "--" when
  not. No timers: the overlay persists until any knob event (L/R turn, L/R
  press, L hold all clear it — their actions still run) or another power press.
  `UI_EV_POWER_HOLD` keeps the BYE + `board_power_off` path verbatim.
- battery.h's exact API used (`battery_status_t.present`/`.percent`,
  `battery_get`); `battery_init()` already runs in main.

## R58 verification

- `tools/idf.sh build`: **green**, newest log clean (0 warnings/errors).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, numerics
  unchanged — UI only).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `898df8b223d05e04cc2fb3e85df5f4e3` identical on both sides (ui.c.obj 02:08,
  post-fix). COM11 untouched.

## Fix round: R59 — the stretch parameter is named SLOW

One string in ui.c's name table ("STRE" → "SLOW": more stretch = slower
playback, per the owner). Everything else unchanged (R58 battery overlay in).

## R59 verification

- `tools/idf.sh build`: **green**, newest log clean.
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73, numerics
  unchanged).
- Artifact copied and verified:
  `/mnt/c/Users/schra/Developer/yotwo/build/yotwo.bin`, md5
  `c0d2d0bb6bf6285ac0a30009ac2af28c` identical on both sides. COM11 untouched.

## Closing round: R51 (input.c) + RESULTS.md Soak skeleton

1. **R51 — real-time hold clock (the dispatch miss from the R46–R52 round).**
   `button_t` gains `TickType_t down_start`; the down transition (down_ms == 0)
   records it, and each down poll sets
   `down_ms = (now − down_start) * portTICK_PERIOD_MS` instead of
   `down_ms += POLL_MS` — holds now fire on real held time regardless of poll
   jitter (polls stretch under core-0 load, which made phantom holds fire in
   far fewer real seconds; owner-observed). Same for the power button. The
   press debounce expression (`down_ms >= 2 * POLL_MS` on release) is
   untouched, per the ruling.
2. **`tools/bench_fft/RESULTS.md` Soak section** added under a `## Soak`
   heading: 10.5-minute gate soak on the pre-track-switch build, 65 stats lines
   at X20, underrun lines 0, interval worst-step max 4,043,450 cycles (145% of
   the 1.39M per-hop target — the decimation analysis hop's PSRAM history
   reads; the DMA absorbs it, zero audible failures), plus a placeholder line
   for the final build's soak numbers once the running capture closes.
3. **STOPPED before the commit** per the contract: when the capture closes and
   the final gate numbers arrive, they get folded in, then the whole Task 14
   work commits in one commit, Task 14's checkboxes are ticked, and it is
   pushed.

Verification for this round: `tools/idf.sh build` green (newest log clean),
`tools/tests/run_all.sh` ALL PASSED (4+73), artifact refreshed and verified
(md5 `d5ebd7a90fe878cbfd0c9ce14922bb2b` both sides). COM11 untouched.

## R60 amendment: battery overlay skipped, R51 confirmed, holding

R60 amended the closing round: no battery code change at all — the owner's
multimeter put the cell at 3.4 V where battery.c's curve reads ~6%, so "BAT 6"
was CORRECT and the percent mapping is validated. (Hardware follow-up noted
outside firmware: the cell sits at 3.4 V while docked for hours — the charging
path deserves a look.) No battery code was ever touched in this task.

The round as executed: (1) R51 verified in place exactly as ruled (down_start
on the transition, real-time down_ms per down poll, power button same, debounce
expression untouched); (2) rebuilt green, run_all.sh ALL PASSED, artifact
copied; (3) STOPPED and holding — no final soak numbers recorded yet, no
commit. The `## Soak` skeleton from the prior round (pre-track-switch gate-soak
figures, explicitly marked) stays until the final numbers arrive and are
folded in.

Verification: `tools/idf.sh build` green (newest log clean), `tools/tests/
run_all.sh` ALL PASSED (4+73), artifact verified (md5
`d5ebd7a90fe878cbfd0c9ce14922bb2b` both sides, 434,576 B, 02:16). COM11
untouched.

## Closing: committed and pushed

Per the controller's amended closing (owner charging the battery, definitive
soak deferred): RESULTS.md's Soak section records the 10.5-minute gate soak
(underruns 0, interval worst-step max 4,043,450 cycles = 145% of target, DMA
absorption caveat), the 6+-minute interrupted track-switch soak (identical
signature, interval max 3.56M), the re-soak-after-charging note, and the R57
viz caveat. Task 14's five plan checkboxes ticked inside the commit.

- Commit: `6a7820a` — `dsp: paulstretch live on hardware — engine internal-RAM,
  param controls, track switching, battery overlay; feeder and UI fixes; 20x
  soak recorded` (13 files, +516/−114; runtime.c/h new).
- Pushed: `origin/main` `4909e45..6a7820a`, exit 0.
- progress.md updated: `Task 14: complete (commits 4909e45..6a7820a)`.

## R61 — the battery readout is transient (post-commit ride-along, uncommitted)

ui.c's ui_task queue wait is dynamic: normally 5 s (the ui-idle diagnostic
window), but with the battery view up it shrinks to the view's remaining time
of its 3 s budget (`shown_at` recorded when POWER_PRESS toggles it on; overdue
views wait 1 tick). On timeout with the view up: it clears and draw() returns
the param screen. Knob events still clear it immediately and process normally;
POWER_HOLD's off path untouched. Why-comment: the owner wants the readout
transient. Build green (newest log clean), run_all.sh ALL PASSED (4+73),
artifact verified (md5 `93b999543d49516f8638b57ded8127b4`, 434,656 B, 02:22).
Rides uncommitted on top of 6a7820a pending the controller's call.

## R62 — input diagnostics + the sequencing fix (follow-up commit)

The owner caught the review covering 4909e45..6a7820a while the on-device
behaviour (R58/R61) was uncommitted. input.c's dead button path gets
diagnostics (why-commented, trimmed after): iox_read's esp_err_t is captured
and failures log rate-limited every 5 s with a running count
(`iox_read failed %d times (err=%s)`), and every 50th poll (~1 s) logs
`iox raw %04x` to show whether the input register is stuck, toggling, or the
reads fail outright. Verified green BEFORE pushing this time, so the commit
carries tested code.

- Commit: `8bd53c3` — `ui: battery overlay with 3 s auto-clear; input
  diagnostics for the dead button path` (ui.c: R58/R61 battery overlay +
  dynamic timeout; input.c: R62 diagnostics). Pushed `origin/main`
  `6a7820a..8bd53c3`, exit 0.
- Build green (newest log clean), run_all.sh ALL PASSED (4+73); artifact
  verified (md5 `2d83c9952cc580458e4dad8520a4a5b5`, 434,896 B — the R62
  rebuild; an earlier report draft cited the R61 hash `93b99954…`, corrected
  here). The device now runs exactly what the review range plus this commit
  contain.

## Review-fix round (F1–F5) — committed 927eb46

The Task 14 review approved the range with three Important findings; one build
carries all fixes.

- **F1 — refused track clobbered the live wav_info_t (file_task.c).**
  `track_open` now parses into a local `wav_info_t tmp` and copies `*out = tmp`
  only on success — `wav_parse`'s memset can no longer zero the caller's live
  info on refusal (channels==0 garbling the mono loop, data_off==0 feeding
  header bytes, R30 unable to re-fire). The retry storm: a refusal marks the
  track in `static bool s_unplayable[TRACK_MAX]` and the hot-swap block skips
  marked tracks — refuse once, never per-chunk (the simplest storm-stopper).
- **F2 — rebuilds silently reset spread/tone/frozen (audio_pipeline.c).** After
  ANY successful ps_new (rebuild or rollback): spread/tone are taken
  unconditionally (the take also re-syncs the taken seq) and applied, and
  `ps_set_freeze(ps, runtime_frozen())` resumes frozen rebuilds frozen. The two
  window logs merged into one line that names the applied values
  (`window ->/stays N, spread d.dd, tone d.dd[, frozen]`; integer-split, no
  float printf — none exists in the firmware).
- **F3 — soft-clip knee was discontinuous at ±0.7.** `0.7f * tanhf(v / 0.7f)`
  now applies unconditionally (no branch): continuous everywhere, near-linear
  below the knee, asymptote ±0.7. Comment references the review finding and
  amends R38's branched form.
- **F4 — runtime_frozen() kept** (the pick): F2 makes it the authoritative
  frozen source with a live caller, and rebuilds now re-apply the mirror, so
  the desync premise is void. No code change.
- **F5 — gfx.c rotation comment reworded** to state the convention explicitly:
  "new(col,row) = old(15-row, col): the framebuffer's top-right lands
  top-left — 90° CCW on the mounted matrix".

Verification: build green (newest log clean), run_all.sh ALL PASSED (4+73).
Commit `927eb46` — `dsp: review fixes — track-open clobber, rebuild param
restore, continuous soft-clip` (file_task.c, audio_pipeline.c, gfx.c;
+46/−22) pushed `origin/main` `8bd53c3..927eb46`, exit 0. Artifact verified
(md5 `b586ed3bfd9fcbd6f45ff1270bfef696`, 435,280 B, 02:36).

## Waiting on

- Controller re-reviews the fix diff 8bd53c3..927eb46 (which also covers the
  previously unreviewed R61/R62), then flashes with the owner.

## Fix round 1 (freeze double-apply + stale comment)

Commit `8bcb95d` — `dsp: review fixes — freeze edge consumed at rebuild restore, battery comment` (audio_pipeline.c +14/−2 net with ui.c: 2 files, +14/−4).

1. **Important — freeze double-apply race (audio_pipeline.c).** The rebuild/rollback
   restore is now the sole freeze writer when a rebuild happened, and the pending
   edge is consumed without re-applying:
   `const bool frozen = runtime_frozen(); runtime_take_freeze(); ps_set_freeze(ps, frozen);`
   inside the `if (wn && wn != cur_n)` block, and the old standalone
   `if (runtime_take_freeze()) ps_set_freeze(ps, !ps_is_frozen(ps));` became the
   block's `else if`. Why this shape:
   - A press and a window request latched in one audio-loop period: the mirror
     already includes the press when the restore reads it, so the fresh engine
     gets the pressed state from the restore and the latched edge is discarded —
     applied exactly once, engine == mirror. Previously the restore applied it
     and the standalone take toggled the fresh engine a second time, leaving the
     engine unfrozen with the mirror frozen, permanently inverted (each later
     press toggles engine-from-engine, mirror-from-mirror; every later rebuild
     restored the wrong state).
   - The restore sits at the converge point of the rebuild and rollback paths
     (both reach it with a valid `ps`; the rollback-failure path breaks to tone
     first), so both paths behave identically as required.
   - The `else if` keeps the toggle for iterations with no rebuild (no window
     request, or a same-size request) — no restore happened there, so the edge
     must still apply. A press landing after the rebuild block's consume is
     toggled by the next iteration's `else if`, landing engine == mirror again.
   - Mirror read and edge consume sit back-to-back with no call between: a press
     straddling those two instructions would be lost — the xor edge + mirror
     scheme cannot shrink that window further, and it is orders of magnitude
     narrower than the old hole (which spanned the whole ESP_LOGI call). The
     airtight alternative (monotonic press counter, engine state = counter parity)
     would be a runtime.h API change beyond this round's scope; noted for the
     ledger if it ever matters.
   - spread/tone left untouched per the review: their unconditional rebuild takes
     re-sync the seq counters, so the follow-up seq-diff takes are no-ops (and a
     genuinely new set between the two applies exactly once).
   - runtime.c unchanged: the mirror stays authoritative (F4's model preserved).
2. **Minor — stale battery comment (ui.c draw()).** "no timers, it persists until
   a knob event or another press" now reads "transient — a knob event or another
   press clears it, and ui_task times it out after 3 s (R61)", matching the
   ui_task timeout at ui.c:93-104. Comment-only.

## Fix round 1 verification

- `tools/idf.sh build`: **green**, no warnings in the newest build log (the only
  grep hits for "error" are source filenames: esp_tls_error_capture.c,
  error.c). `yotwo.bin` 0x6a460 = 435,296 B, app partition 89% free.
  audio_pipeline.c.obj and ui.c.obj timestamps confirm both edited files built.
  Note: the first build attempt failed on the still-running `install.sh esp32`
  (python env had esptool 4.12.0, v5.5.6 requires ~=4.14); waited for the
  background install to finish, then the build passed first try.
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73; printed
  numerics identical to the R36-reported values — energy 0.034812, spread
  ratio[0] 0.164338, golden corr 0.938944; these files are not host-compiled, so
  no change was expected).
- No artifact copy: `/mnt/c` does not exist on this machine (the handoff notes
  the Windows-crossing flow is obsolete here) — the controller flashes from
  `firmware/build/yotwo.bin` locally.
- Self-review of the commit diff done (race walkthrough above); the controller's
  pending progress.md edit was deliberately left out of the commit.

## Waiting on

- Controller re-review of `2ce8508..8bcb95d` (the fix round 1 diff), then the
  flash + right-encoder diagnostic moment with the owner.

## Fix round 2 (dead buttons — R64)

Commit `9c57f1f` — `input: fix dead buttons — down_ms re-latch kept the hold
clock at zero (R64)` — `firmware/main/hardware/input.c` only.

### What changed

The R51 "real-time hold clock" had replaced the accumulator with
`b->down_ms = (now - down_start) * portTICK_PERIOD_MS`, but the poll that
latches `down_start` (when `down_ms == 0`) immediately writes `down_ms = 0`
back, so the sentinel never clears and `down_start` re-latches every poll:
by induction `down_ms ≡ 0` for the whole press, the hold check
(`>= 700`/`>= 1500`) and the release debounce (`>= 40`) never fire, and
pressed buttons post nothing. Both down branches (knobs, power) now restore
the accumulator for the sentinel/debounce while keeping the real-time clock
for the hold threshold:

```c
if (b->down_ms == 0) b->down_start = xTaskGetTickCount();
b->down_ms += POLL_MS;
const int held = (xTaskGetTickCount() - b->down_start) * portTICK_PERIOD_MS;
if (!b->consumed && held >= knobs[i].hold_ms) { ... post(knobs[i].hold, 0); }
```

Identical shape for the power block (`POWER_HOLD_MS`). The struct comment on
`down_ms` was corrected (it claimed "real time"; it is the poll-counted
debounce accumulator, 0 = up), and the branch comment now explains both
clocks and why they differ. Release branch, BOTH-press path, and the press
post are untouched; `held` is real elapsed time, so poll jitter cannot fire
holds early and stretched polls cannot delay them — R51's actual intent.

### Why the shape is correct

Induction: `down_ms` moves off zero at the first down poll (`+= POLL_MS`),
so the `down_ms == 0` latch fires exactly once per press; after that
`down_ms != 0` and only accumulates, hence the sentinel/debounce works and
`down_start` stays fixed for the press.

### Self-review (mental simulation)

- 2-second press (100 low polls at 20 ms, then release): poll 1 latches
  `down_start` and sets `down_ms = 20`; `down_ms` counts 20..2000; at the
  poll where real elapsed crosses 700 ms (~poll 36, ~0.70–0.72 s wall time)
  exactly one `UI_EV_L_HOLD` fires and sets `consumed`; the release poll
  sees `down_ms = 2000 >= 40` but `consumed` suppresses the press post and
  resets `down_ms = 0`, `consumed = false`. Net: one hold post at ~700 ms
  real time, no press post.
- Short ~100 ms press (5 low polls): `down_ms` peaks at 100 < 700, no hold;
  release poll: `down_ms = 100 >= 40`, `!consumed` → exactly one press post
  on release. Debounce remains "two consecutive down polls" (40 at the
  second poll).
- Power button: unchanged semantics, `consumed = true` at boot still gates
  the first hold until one release.

### Build / test

- `tools/idf.sh build`: green, first try. `yotwo.bin` 0x6a4d0 (89% app
  partition free).
- `tools/tests/run_all.sh`: **ALL PASSED** (small 4/4, dsp 73/73 — input.c
  is not host-compiled; regression sanity only).
- Not flashed, no serial port touched, per instructions.
