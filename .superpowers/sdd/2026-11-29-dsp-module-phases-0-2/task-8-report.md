# Task 8 report: audio pipeline skeleton + file feeder — sound on the player

Status: COMPLETE, awaiting controller flash + serial verification (and the Step 6 commit).

## Files created

- `firmware/main/dsp/audio_pipeline.h` — verbatim from the brief (Step 1).
- `firmware/main/dsp/file_task.h` — verbatim from the brief (Step 2 header).
- `firmware/main/dsp/file_task.c` — verbatim from the brief EXCEPT the two rulings below (R2 write loop, Task 5 carry-in data_len check). R20 fseek sites are already in the brief text and were transcribed as-is.
- `firmware/main/dsp/audio_pipeline.c` — verbatim from the brief (Step 3).

## Files modified

- `firmware/main/main.c` — added `#include "audio_pipeline.h"` (after `accel.h`, keeping the include block alphabetical) and `audio_pipeline_start();` immediately after `power_init();`, per brief Step 4. Nothing else touched; the pre-existing "starts here from Task 8 on" comment above the idle loop was left exactly as the brief instructed (it is now slightly stale — flagged as a minor concern for the commit step).

## Controller rulings applied

1. **R2 — feeder write-loop fix** (`file_task.c`): the brief's `while (ring_write(s_ring, chunk, (int)n) < (int)n) vTaskDelay(...)` (which would re-write the chunk head after a partial write) was replaced with the ruling's advance-by-written loop:
   ```c
   int written = 0;
   while (written < (int)n) {
       const int w = ring_write(s_ring, chunk + written * 2, (int)n - written);
       written += w;
       if (w == 0) vTaskDelay(pdMS_TO_TICKS(2));
   }
   ```
   (indented to sit inside the fread loop; `chunk + written * 2` offsets int16 pairs = frames).
2. **R20** — both `fseek(f, wi.data_off + 8, SEEK_SET)` sites kept, with the brief's R20 comments (data_off is the chunk header; +8 lands on pcm).
3. **Task 5 carry-in — data_sz wrap**: added one check after `wav_parse` succeeds (placed after the rate/ch/data_len log line, before the R20 fseek):
   ```c
   // a >2 GB declared data size wraps negative on the 32-bit target
   if (wi.data_len <= 0) {
       ESP_LOGE(TAG, "%s: not playable (data length %ld)", path, wi.data_len);
       fclose(f);
       vTaskDelete(NULL);
       return;
   }
   ```
   Log message mirrors the existing refusal style (`"%s: not playable (...)"`); why-comment lowercase.

## Board-API verification (precondition check)

All three functions the pipeline consumes exist in `firmware/main/hardware/board.h` with the expected signatures:
- `esp_err_t board_audio_open(int sample_rate, int channels, int bits)` (line 26)
- `void board_audio_close(void)` (line 27)
- `esp_err_t board_audio_write(int16_t *samples, int len)` (line 29) — "Blocks until queued."

`board_audio_init()` is already called by `main.c` before `audio_pipeline_start()`. No NEEDS_CONTEXT.

Also verified against the committed dsp core: `ring_new/write/read/count/space` (dsp/ring.h), `wav_parse` + `wav_info_t{rate,channels,bits,data_off,data_len}` + `WAV_OK` (dsp/wav.h), `fft_init/forward/backend` (dsp/fft.h), `dsp_malloc_internal/psram/free` (dsp/mem.h). `firmware/main/CMakeLists.txt` registers `SRC_DIRS ... "dsp"`, so the new sources are picked up without a CMake edit.

## Build

First `tools/idf.sh build` failed at link: `undefined reference to audio_pipeline_start` — the incremental build cache had not re-globbed `dsp/` (new files, no CMakeLists change, so no auto-reconfigure). `tools/idf.sh reconfigure` fixed it; no source change was needed. Both new objects then compiled with zero warnings:

```
[4/10] Building C object esp-idf/main/CMakeFiles/__idf_main.dir/dsp/file_task.c.obj
[5/10] Building C object esp-idf/main/CMakeFiles/__idf_main.dir/dsp/audio_pipeline.c.obj
```

Build tail:

```
Project build complete. To flash, run:
idf.py -p PORT flash
```

(Log: /tmp/task8-build2.log; the failed first attempt is /tmp/task8-build.log.)

## Desktop test suite

`tools/tests/run_all.sh`:

```
small units: 4 passed, 0 failed
dsp units: 48 passed, 0 failed
ALL PASSED
```

(Log: /tmp/task8-tests.log.)

## Artifact copy

```
cp firmware/build/yotwo.bin /mnt/c/Users/schra/Developer/yotwo/build/
```

- Windows copy: 424080 bytes, 2026-11-29 21:14
- SHA-256 both sides: `d3e3afa920d7d57d62f94224095d4330fd55a6e8167a57feffd8d57b61b68229` (identical)

## Stopped as instructed

- NOT flashed — controller owns COM11 flashing + serial capture (expected log: `fft selftest (esp-dsp): peak bin 100, want 100: PASS`, then `engine: tone` or `engine: passthrough`).
- NOT committed — Step 6 happens after hardware verification.

## Fix section — R26 (startup race, engine choice)

Hardware verification found the brief's pipeline latched the engine before the feeder ran: the controller's capture shows `I (2473) file: feeding /sdcard/dsp/prekrasnoe-daleko.wav` alongside `I (2473) audio: engine: tone` — `pipeline_task` read `file_input_ring()` microseconds after `file_task_start()`, while the prio-3 feeder had not yet had CPU to opendir/parse. Passthrough was unreachable.

Fix (controller ruling R26, applied verbatim to `firmware/main/dsp/audio_pipeline.c`, replacing the direct `s_in = file_input_ring();` in `pipeline_task`; the `ESP_LOGI(TAG, "engine: %s", ...)` line unchanged):

```c
    // The feeder runs at prio 3 and needs a beat to find and parse the card's wav
    // (measured ~200-300 ms); wait for it before choosing the engine. A card with
    // no wav leaves the ring NULL forever, so this settles at the full timeout.
    for (int i = 0; i < 100 && !file_input_ring(); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_in = file_input_ring();
    const bool tone = s_in == NULL;
```

Rebuild + re-verify after the fix:

- `tools/idf.sh build`: exit 0, no reconfigure needed (existing file modified, no new sources); `audio_pipeline.c.obj` recompiled, zero warnings. Tail: `Project build complete. To flash, run:` (log: /tmp/task8-build3.log).
- `tools/tests/run_all.sh`: `small units: 4 passed, 0 failed` / `dsp units: 48 passed, 0 failed` / `ALL PASSED` (log: /tmp/task8-tests2.log).
- Artifact copy: `firmware/build/yotwo.bin` → `/mnt/c/Users/schra/Developer/yotwo/build/`, 424112 bytes, 2026-11-29 21:20, SHA-256 identical on both sides: `6019c3872f50b05072d2ce673615aa869d2cfde28118daeaf77f25135e129c54`.

## Fix section — R27 + R28 (startup underrun transient, louder output)

Second fix round; both rulings ride in one rebuild, applied to `firmware/main/dsp/audio_pipeline.c` only.

**R27 — startup underrun transient.** The controller's on-target stats (`out 4032/8192, in 262144, underruns 64`) showed the engine started before the feeder's first chunk landed: the first ~64 emits were silence and `s_underruns` latched at 64, which would make Task 14's soak gate (`grep -c "underruns [1-9]"` == 0) fail on every stats line forever. Spliced the ruling's priming wait between R26's `s_in = file_input_ring();` and the unchanged `const bool tone = s_in == NULL;` — it does not change engine selection:

```c
    if (s_in) {
        // the feeder needs a beat to fill its ring; wait for enough to prefill the
        // output ring so the underrun counter measures steady-state health only
        for (int i = 0; i < 200 && ring_count(s_in) < 8192; i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    const bool tone = s_in == NULL;
```

**R28 — louder output (owner request).** Verified the cites first: `firmware/main/hardware/board.c:19` is `static int s_volume = 40;` (never touched by the skeleton) and `board_audio_set_volume(int)` is declared at `board.h:31`. Added immediately after the `board_audio_open` success block (before R26's feeder poll):

```c
    board_audio_set_volume(80);   // no volume UI yet; 80 is the old firmware's limit default
```

Rebuild + re-verify after both rulings:

- `tools/idf.sh build`: exit 0, no reconfigure needed, `audio_pipeline.c.obj` recompiled, zero warnings. Tail: `Project build complete. To flash, run:` (log: /tmp/task8-build4.log).
- `tools/tests/run_all.sh`: `small units: 4 passed, 0 failed` / `dsp units: 48 passed, 0 failed` / `ALL PASSED` (log: /tmp/task8-tests3.log).
- Artifact copy: `firmware/build/yotwo.bin` → `/mnt/c/Users/schra/Developer/yotwo/build/`, 424240 bytes, 2026-11-29 21:31, SHA-256 identical on both sides: `dfbf1c4cc8b81e377b27c7feed7310d44ec8d4b86b7fe8ec27906c603eb9dcef` (supersedes `6019c387...`, which supersedes `d3e3afa9...`).

## Amendment — R28 volume tune (owner request)

`board_audio_set_volume(80);` → `board_audio_set_volume(60);` in `firmware/main/dsp/audio_pipeline.c`, why-comment now `// owner-tuned level until a volume UI exists` (owner found 80 too loud on speakers). Nothing else changed.

- `tools/idf.sh build`: exit 0, `Project build complete.` (log: /tmp/task8-build5.log).
- `tools/tests/run_all.sh`: 4 small + 48 dsp, ALL PASSED (log: /tmp/task8-tests4.log).
- Artifact copy: `yotwo.bin` → `/mnt/c/Users/schra/Developer/yotwo/build/`, 424240 bytes, SHA-256 identical on both sides: `7d182cc77a0594b7706005b5a4e7876f9adc91a1157095644d8d8528efea60b0` (final; supersedes `dfbf1c4c...`).

## Final — Step 6 commit (after hardware verification)

Hardware verification by the controller + owner: card mounts, `fft selftest (esp-dsp): peak bin 100: PASS`, `engine: passthrough`, steady-state `out 4032/8192, in 262144, underruns 0` (R27 proven — counter honest), volume 60 confirmed (R28 amendment).

- Plan checkboxes: Task 8's six steps ticked in `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` (line-targeted edit; `git diff --stat` confirmed exactly 6 lines changed) and included in the commit.
- Staged set verified before commit: the 4 new dsp files, `main.c` (+2 lines), and the plan file — nothing else (`.superpowers/` is gitignored, so this report stayed out).
- Commit: `93b715b` — `dsp: audio pipeline skeleton (tone/passthrough engines, file feeder, FFT selftest) — sound on hardware` (6 files changed, 260 insertions(+), 6 deletions(-)).
- Push: `origin main` `edac3da..93b715b` → https://github.com/schrab/yotwo confirmed.
- Full SHA: `93b715b4494f5e8cf1823ef9c8c77c9148fe3735`.

## Fix section — R29 + R30 + R31 + sanctioned minors (post-review fix round, LANDED)

Post-approval review found two brief-verbatim defects (unexercised by the verified stereo file) plus a warning gap. One ride-along fix round, applied to `firmware/main/dsp/file_task.c`, `firmware/main/dsp/audio_pipeline.c`, `firmware/main/main.c`. Landed as follow-up commit (no amend — `93b715b` was already pushed): `42675ad` — `dsp: feeder mono read, off-speed rate warning, anti-hot-spin delay (review round 1)` (3 files changed, 10 insertions(+), 6 deletions(-)), pushed `origin main` `93b715b..42675ad`. Plan checkboxes untouched (Task 8's six were already done in `93b715b`).

**R29 — mono WAVs lost half their samples** (`file_task.c`). The brief's `fread(chunk, 4, CHUNK, f)` deposited 2n mono samples into slots 0..2n-1 while the duplication loop consumed only slots 0..n-1 as source — half the audio gone, ~21.5 Hz gating. Rewrote the inner read as the ruling's statement (while-loop became a `for(;;)` + break so the line lands verbatim), with a one-line why-comment on the element size:

```c
        for (;;) {
            // element size 2 for mono so the duplication loop sees each sample once;
            // a 4-byte read would leave half the file's samples unread
            const size_t n = fread(chunk, wi.channels == 1 ? 2 : 4, CHUNK, f);
            if (n == 0) break;
```

Stereo path is bit-identical (element size still 4); the duplication loop, `ring_write(s_ring, chunk, n)` and R2's advance-by-written loop are now correct as written (mono n <= CHUNK fills slots 0..2n-1 within `chunk[CHUNK*2]`).

**R30 — non-44.1 kHz files play off-speed silently** (`file_task.c`). Added the ruling's warning immediately after the wav_parse success log, before the data_len refusal:

```c
    if (wi.rate != 44100) ESP_LOGW(TAG, "%d Hz: plays at the wrong speed (output clock is fixed at 44100)", wi.rate);
```

**R31 — read-error path hot-spun** (`file_task.c`). Added unconditionally at the loop-wrap point, after the `ferror`/`clearerr`/R20 `fseek` block:

```c
        vTaskDelay(pdMS_TO_TICKS(100));  // a dying card would otherwise spin here and flood the log
```

**Sanctioned minors:**
- `RING_FRAMES` comment corrected: `// 2^18 stereo int16 frames = 1 MiB of PSRAM, ~5.9 s at 44.1 kHz` (was "≈ 3 s ... 2 MB" — wrong on both size and duration).
- Removed the unused `#include "esp_cpu.h"` from `audio_pipeline.c`.
- main.c stale comment block above the idle loop reworded to: `// The audio pipeline (dsp/) started above; app_main idles here while the audio, // feeder and UI tasks run.`

Rebuild + re-verify:

- `tools/idf.sh build`: exit 0, `file_task.c.obj` and `audio_pipeline.c.obj` recompiled, zero errors/warnings. Tail: `Project build complete. To flash, run:` (log: /tmp/task8-build6.log).
- `tools/tests/run_all.sh`: `small units: 4 passed, 0 failed` / `dsp units: 48 passed, 0 failed` / `ALL PASSED` (log: /tmp/task8-tests5.log).
- Artifact copy: `firmware/build/yotwo.bin` → `/mnt/c/Users/schra/Developer/yotwo/build/`, 424384 bytes, 2026-11-29 21:50, SHA-256 identical on both sides: `cb99afb2fc5c5d4ed954402822cedc4b952b47f714810e01f921b9a655815310` (supersedes `7d182cc7...`).

Note: commit `93b715b` (already pushed) contains the pre-R29 code; this fix round landed as follow-up commit `42675ad` after the scoped re-review.

## Concerns

- Minor: the main.c comment "The audio pipeline (dsp/) starts here from Task 8 on. Until then the player boots to the status screen..." is now stale; brief Step 4 did not authorize touching it, so it was left for the commit step to tidy (one-line comment update or delete).
- Note for future implementers: adding files under an existing SRC_DIRS requires `tools/idf.sh reconfigure` before `build`, or the linker fails with undefined references.
