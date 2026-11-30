# Freeze Scrub, Pitch Shift and Reverb Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a frozen-grain playhead scrub, a true frozen pitch shifter with an amount control, and an end-of-chain reverb with an amount control, each landed and tested before the next starts.

**Architecture:** All three are cross-task state changes plus DSP added to the existing paulstretch engine and audio pipeline. The UI writes atomic requests in `runtime.*`; the audio task applies them between steps. Scrub re-analyses an offset window inside the existing PSRAM history ring; pitch remaps the frozen magnitude bins into `fftbuf` as scratch; reverb is a separate host-testable C module processing the float stereo block before gain staging, with its large delay ring in PSRAM and hot state internal. No new large internal buffers, no FFT size change, R68's one-per-second yield stays.

**Tech Stack:** ESP-IDF v5.5.6, esp-dsp 1.4.0 ae32, C11, plain-`cc` host tests (`tools/tests/dsp_units.sh`), 44.1 kHz stereo I2S.

**Spec:** `docs/superpowers/specs/2026-11-30-freeze-scrub-pitch-design.md` (read both; the spec is authority).

## Global Constraints

- Internal RAM is the binding constraint: ~146 KB free after engine, largest block ~78 KB. No new large internal allocation. The reverb's 32 KB packed delay ring goes to `dsp_malloc_psram`; only its small hot struct is internal.
- Nothing in the per-hop engine path touches PSRAM. The history ring and the reverb delay ring are the only streaming PSRAM buffers.
- Host-compiled DSP files (`ps.c`, `mem.c`, the new `reverb.c`, etc.) must not include ESP-IDF headers and must compile with plain `cc`; DSP maths is float-only with `f` suffixes.
- `tools/tests/dsp_units.sh` is the host gate: baseline 78 passed / 0 failed; every task must keep it green and raise the count only with real assertions.
- R68's `if (elapsed >= 1000 ticks) vTaskDelay(1)` in `audio_pipeline.c` is load-bearing for IDLE1's 15 s WDT and the no-crackle verdict. Do not remove, shorten or move it.
- Display is two rows of 4 characters (R54/R55): name y=2, value y=9. New parameter names must be ≤4 chars (`PITC`, `REVB`).
- Bootloader, partition table, backup/restore flow untouched. `tools/backup.sh` is user work: never edit.
- Commits go straight to `main` (owner's explicit choice): no worktree, no amend, no merge.
- The golden test correlation is 0.940134 and must be unchanged when all new amounts are zero.
- Mutable DSP is MIT-licensed; take ideas only, write original C, no verbatim code.

## Review Focus

These are the inputs/conditions the spec implies but that no single happy-path test covers. Each line names the condition and the expected behavior, and the owning task pins it with a test.

1. **Freeze seconds after boot, before `2n` history fills** — scrub must read only written history, never uninitialised PSRAM. Pinned in Task 2 (`hist_w - n` clamp test), with Task 1 zeroing the buffers at creation.
2. **Window rebuild while frozen (including the n8192 fail/rollback)** — new engine starts with pitch=0/scrub=0; no stale offset into a differently sized window. Pinned in Task 3 (rebuild-default test).
3. **Reverb 0 → >0 transition** — no stale ghost tail dumped from the bypassed ring; no NaN/denormal in the decaying tail. Pinned in Task 4 (bypass/clear/decay tests).
4. **Reverb cost against the 11.61 ms hop budget** — ~2.3 ms per 512-frame write must not produce underruns, watchdog or returned crackle. Pinned in Task 4 (on-target soak and stats lines).
5. **Xtensa FCR set without read-modify-write** — clearing unrelated bits could break float behaviour elsewhere. Pinned in Task 1 (on-target boot + unchanged host suite + audio check).

---

### Task 1: Scaffolding, FTZ/DAZ and inert controls

**Files:**
- Modify `firmware/main/dsp/ps.h`, `firmware/main/dsp/ps.c`
- Modify `firmware/main/dsp/runtime.h`, `firmware/main/dsp/runtime.c`
- Modify `firmware/main/dsp/audio_pipeline.c` (FTZ/DAZ at task entry)
- Modify `firmware/main/ui/ui.c` (cycle entries, freeze-side mapping)
- Test `tools/tests/dsp_test_main.c`

**Interfaces:**
- Consumes: existing `ps_t`, `runtime_*`, `ui.c` parameter cycle, `mem.c` allocators.
- Produces (later tasks rely on these exact names):
  - `void ps_set_scrub(ps_t *ps, int frames);` — clamps 0..n, no-op while not frozen until Task 2.
  - `void ps_set_pitch(ps_t *ps, int semitones);` — clamps ±24, no-op until Task 3.
  - `void runtime_set_scrub(int frames); int runtime_take_scrub(bool *changed);`
  - `void runtime_set_pitch(int semi); int runtime_pitch(void);`
  - `void runtime_set_reverb(float v); float runtime_take_reverb(bool *changed);`
  - UI parameter order gains `PITC` and `REVB` after `TRAC`; freeze entry saves active index and selects PITC, exit restores it and sets scrub/pitch to 0 via the runtime setters.

- [ ] **Step 1: Write failing host test `test_new_control_defaults()` in `tools/tests/dsp_test_main.c`**

Assert: a fresh `runtime` reports pitch 0, scrub 0, reverb 0 via the take functions with `*changed == false` on the first take; `ps_set_scrub(ps, -5)` and `ps_set_scrub(ps, n + 1)` clamp to 0 and n; `ps_set_pitch(ps, 50)` and `-50` clamp to ±24. Call it from `main()` after `test_ps_freeze_decim()`. The history-zeroing invariant is pinned by Task 2's early-freeze test, which would hear garbage if it were missed.

- [ ] **Step 2: Run the test and watch it fail**

Run `tools/tests/run_all.sh`; expected compile failure on the new symbols, proving the test is live.

- [ ] **Step 3: Add the inert state and setters**

In `ps.h/.c`: add `int scrub`, `int pitch_semi` and a cached `float pitch_ratio` to `ps_t`; implement the two setters with the clamps above; zero both `hist` allocations in `ps_new` (they are currently uninitialised — Review Focus 1). In `runtime.h/.c`: add the five new functions with the seq-counter pattern for scrub and reverb and a plain atomic int for pitch. In `audio_pipeline.c`, at the top of `pipeline_task`, set FTZ and DAZ in the Xtensa FCR with a read-modify-write (`esp_cpu` or inline `RSR/WSR FCR`), preserving all other bits; add a comment naming why (Review Focus 5). In `ui.c`, add `PITC`/`REVB` to the parameter cycle and the freeze-entry/exit mapping described in Interfaces. No DSP behaviour changes yet.

- [ ] **Step 4: Run the host suite**

Run `tools/tests/run_all.sh`; expected: 78 baseline checks plus the new ones, `ALL PASSED`. Golden line still `dsp units: ...` with corr 0.940134 unchanged.

- [ ] **Step 5: On-target checkpoint**

Build with `tools/idf.sh build`, flash via the controller (app only at 0x10000), capture boot: engine `paulstretch n4096 k8 d4`, internal free ~146 KB, no WDT; press freeze and unfreeze — the matrix shows `PITC` while frozen and the previous parameter after; audio unchanged.

- [ ] **Step 6: Commit**

`git add` the six files and commit `dsp: freeze-control scaffolding, FTZ/DAZ and inert parameter slots`.

---

### Task 2: Scrub the frozen analysis window

**Files:**
- Modify `firmware/main/dsp/ps.c`, `firmware/main/dsp/audio_pipeline.c`, `firmware/main/ui/ui.c`, `tools/tests/dsp_test_main.c`

**Interfaces:**
- Consumes: `ps_set_scrub`, `runtime_set_scrub`/`runtime_take_scrub` from Task 1.
- Produces: `static void analyse(ps_t *ps, struct chan *ch, int offset, float *dst)` inside `ps.c`; scrub applied in the audio task's request block; left-turn routing while frozen.

- [ ] **Step 1: Write failing host test `test_ps_scrub()`**

Setup: `ps_new` at n=4096/k=8/decim=4/stereo with the existing host allocator; `fft_init(4096)`. Feed 2048 frames of a sine at bin 100, then 2048 frames of a sine at bin 300, both interleaved stereo. Freeze with `ps_set_freeze(ps, true)`. Assert: (a) `ps_step` output at scrub 0 has a spectral peak near the bin-300 tone; (b) after `ps_set_scrub(ps, 2048)` the peak moves near bin 100; (c) `ps_set_scrub(ps, 100000)` clamps to n and `ps_set_scrub(ps, -1)` clamps to 0; (d) on a second engine fed only 1024 frames (`hist_w == 1024`), `ps_set_scrub(ps, 4096)` is clamped to `hist_w - n` (0), i.e. the output does not change (Review Focus 1). Measure peaks with `fft_forward` over one emitted hop and compare within ±3 bins.

- [ ] **Step 2: Run it and watch it fail**

Run `tools/tests/run_all.sh`; expected FAIL on the new assertions (scrub currently inert).

- [ ] **Step 3: Implement the scrub**

In `ps.c`, factor the analysis window/Hann/FFT/magnitude body from `ps_step` into `analyse(ps, ch, offset, dst)`; the normal path rotates `mag_old`/`mag_new` then calls `analyse(..., 0, ch->mag_new)` and sets `d = decim`; the frozen path calls `analyse(..., scrub, ch->mag_new)` directly when a new offset landed, with no rotation and no `d` change. Clamp the offset to `max(0, hist_w - n)` inside `ps_set_scrub` as well as in the setter's range check. In `audio_pipeline.c`, take scrub in the existing request block and call `ps_set_scrub` (one FFT only on a detent). In `ui.c`: left turns while frozen go to `runtime_set_pitch(current ± 1)` (inert until Task 3); non-frozen left turns stay stretch; add `SCRB` to the right-press cycle with right turns calling `runtime_set_scrub(current ± 128)`; and ignore `L_PRESS`/`L_HOLD` for 150 ms after any `L_TURN` so the worn switch cannot toggle freeze mid-rotation (owner change 2026-11-30).

- [ ] **Step 4: Run the host suite**

Run `tools/tests/run_all.sh`; expected: all checks pass, including golden corr 0.940134 unchanged.

- [ ] **Step 5: On-target gate**

Build, flash, capture: select `SCRB` with right press, turn the right encoder both directions and listen for continuous movement through the captured phrase with no click or crackle; confirm a frozen left turn no longer toggles freeze/PITC; confirm underruns 0, no WDT, engine still `paulstretch n4096 k8 d4`.

- [ ] **Step 6: Commit**

Commit `dsp: frozen-grain playhead scrub through the history window`.

---

### Task 3: Pitch shift with freeze auto-select and restore

**Files:**
- Modify `firmware/main/dsp/ps.c`, `firmware/main/dsp/audio_pipeline.c`, `firmware/main/ui/ui.c`, `tools/tests/dsp_test_main.c`

**Interfaces:**
- Consumes: `ps_set_pitch`, `runtime_set_pitch`/`runtime_pitch` from Task 1; `analyse()` helper from Task 2.
- Produces: frozen magnitude remap inside `ps_step`; frozen left-turn pitch routing (Task 2 now routes the request); rebuild-default behaviour.

- [ ] **Step 1: Write failing host test `test_ps_pitch_shift()`**

Setup as Task 2, one tone at bin 100 held through the window, frozen. Assert: (a) baseline emitted hop's spectral peak is near bin 100 of the hop FFT; (b) after `ps_set_pitch(ps, 12)` the peak is near twice that bin (±3) while `ps_step` still returns 512 frames — time unchanged; (c) `-12` moves it to about half; (d) `ps_set_pitch(ps, 0)` restores the baseline peak within ±3; (e) with the engine NOT frozen, `ps_set_pitch(ps, 12)` still shifts the emitted peak (owner R5 — live pitch); (f) after a window rebuild (`ps_free` + `ps_new` at n=2048, with `fft_init(2048)`) and re-applying the runtime pitch, the shift persists while scrub resets to 0 (Review Focus 2, R5). Do not assert on `ps_mags` — pitch is applied in synthesis, not analysis.

- [ ] **Step 2: Run it and watch it fail**

Run `tools/tests/run_all.sh`; expected FAIL on (b)/(c).

- [ ] **Step 3: Implement pitch remap**

In `ps.c`, `ps_set_pitch` caches `ratio = powf(2.0f, semi / 12.0f)`. In the **general synthesis path (frozen and non-frozen)**, after tilt+floor has filled `frame_work`, if `ratio != 1.0f` remap bins into `fftbuf` as scratch: for each destination bin `j`, `src = j / ratio`, `i = floorf(src)`, `frac = src - i`, `scratch[j] = frame_work[i] + (frame_work[min(i+1, n/2)] - frame_work[i]) * frac`; copy back before the existing phase-fill loop; ratio 1 skips entirely. In `audio_pipeline.c`, take pitch in the request block and call `ps_set_pitch`, and include pitch in the window-rebuild restore block (alongside spread/tone) so a persistent setting survives a rebuild (R5). The frozen left turn already calls `runtime_set_pitch` (Task 2); freeze entry selects PITC and exit zeroes scrub only — pitch persists.

- [ ] **Step 4: Run the host suite**

Run `tools/tests/run_all.sh`; expected all pass, golden corr unchanged.

- [ ] **Step 5: On-target gate**

Build, flash, capture: freeze, turn the right encoder up and down, listen for true transposition with no speed change; turn WIND while frozen (including an n8192 attempt that rolls back) and confirm pitch/scrub reset to zero; unfreeze and confirm stretch restored; underruns 0, no WDT, no returned crackle.

- [ ] **Step 6: Commit**

Commit `dsp: frozen-grain pitch shift with freeze auto-select and restore`.

---

### Task 4: End-of-chain reverb and Clouds-derived optimisations

**Files:**
- Create `firmware/main/dsp/reverb.h`, `firmware/main/dsp/reverb.c`
- Modify `tools/tests/dsp_units.sh` (compile the new file), `tools/tests/dsp_test_main.c`
- Modify `firmware/main/dsp/audio_pipeline.c`, `firmware/main/ui/ui.c`
- Modify `firmware/main/dsp/CMakeLists.txt` if the component uses an explicit source list (check first; the current build globs `dsp/*.c`)

**Interfaces:**
- Consumes: `runtime_set_reverb`/`runtime_take_reverb` from Task 1; `dsp_malloc_psram`, `dsp_malloc_internal` from `mem.h`.
- Produces:
  - `reverb_t *reverb_new(void);` — allocates the 32 KB packed ring via `dsp_malloc_psram` and the hot struct via `dsp_malloc_internal`; returns NULL on failure.
  - `void reverb_free(reverb_t *rb);`
  - `void reverb_clear(reverb_t *rb);` — zeroes the delay ring and LFO/allpass state.
  - `void reverb_process(reverb_t *rb, float *interleaved, int frames, float amount);` — `interleaved` is a stereo-interleaved `frames * 2` float buffer; processes in 32-sample sub-blocks, LFOs advanced once per sub-block; `amount == 0` is a true bypass with an internal 0→>0 edge that calls `reverb_clear`.

- [ ] **Step 1: Write failing host test `test_reverb()`**

Assert: (a) with `amount = 0`, output is bit-identical to input; (b) after feeding an impulse at amount 1 and then calling `reverb_process(..., amount = 0)`, a subsequent `amount = 1` run produces no tail above 1e-6 before its own first impulse (Review Focus 3); (c) with a continuing impulse train, output decays to <1e-3 within 2 seconds of the last input and contains no NaN/Inf; (d) a dry+wet mix at amount 0.5 lies between the amount-0 and amount-1 outputs for a steady input; (e) `reverb_new` returns NULL-safe behaviour when allocations fail is not required on host. Call from `main()`.

- [ ] **Step 2: Run it and watch it fail**

Run `tools/tests/run_all.sh`; expected compile/link failure for the missing symbols.

- [ ] **Step 3: Implement the reverb module**

Topology from the spec: 4 input allpasses, then two loops each with 2 allpasses and one LFO-modulated delay; packed `uint16_t` 12-bit ring (16384 entries, 32 KB), single accumulator context so no intermediate float buffers, LFOs advanced once per 32 samples. Write original C; no Mutable code copied. Use plain float maths, clamp states to avoid denormals (FTZ/DAZ is set in Task 1). Add `firmware/main/dsp/reverb.c` to `dsp_units.sh`'s compile line.

- [ ] **Step 4: Wire it into the pipeline and UI**

In `audio_pipeline.c`, create one reverb at startup (log a clear error if allocation fails and continue dry), take the reverb amount in the request block, and after `ring_read(s_out, block, BLOCK)` call `reverb_process(rb, block, BLOCK, amount)` **before** the ×0.5 / tanh / int16 conversion. `block` is already stereo-interleaved, matching the signature. In `ui.c`, route right turns on REVB to `runtime_set_reverb(current ± 0.05f)` clamped 0..1, display `.35`. Keep the R68 yield untouched.

- [ ] **Step 5: Run the host suite and build**

Run `tools/tests/run_all.sh` (all pass, count increased by 5) and `tools/idf.sh build` (green, 0 warnings). Confirm the binary size still fits the app partition.

- [ ] **Step 6: On-target gate (Controller)**

Flash, capture boot: engine `paulstretch n4096 k8 d4`, PSRAM free reduced by ~32 KB, internal free essentially unchanged, largest internal ~78 KB. Listen at amount 0 / 0.3 / 1 both live and frozen; check the 10 s stats lines for underruns 0 and watch for task_wdt (Review Focus 4). If underruns or WDT appear, stop and report — do not tune by guessing.

- [ ] **Step 7: Commit**

Commit `dsp: end-of-chain reverb with amount control and Clouds-derived optimisations`.

---

## Final gate (after all four tasks)

- `tools/tests/run_all.sh` green, host count ≥ 82.
- `tools/idf.sh size` and a full build green.
- One on-target soak with all new amounts at defaults, underruns 0, no WDT, no crackle.
- Then the whole-branch review and finish flow.
