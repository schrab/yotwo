# Task 4 report — end-of-chain reverb with amount control

## Status

Host and build work COMPLETE; the on-target gate is CONTROLLER-OWNED and not performed here (no flashing, per dispatch). Commit: `3e86ac5bc50daf09ef5981210819fbcba6520a7a` — `dsp: end-of-chain reverb with amount control and Clouds-derived optimisations`.

## Implementation

- **New module** `firmware/main/dsp/reverb.h` / `reverb.c`: original plain-C11, float-only, ESP-IDF-header-free Dattorro/Griesinger network — 4 input allpasses, then two feedback loops of 2 allpasses + one LFO-modulated delay (loop A taps del2 and writes del1; loop B taps del1 and writes del2 for natural decorrelation). One accumulator with a single cached read in a small `rb_ctx`; no intermediate float arrays.
- **State homes**: one `uint16_t[16384]` 12-bit packed delay ring (32 KB) from `dsp_malloc_psram`, ~48-byte hot struct (allpass/decay/LFO state, write pointer, last amount) from `dsp_malloc_internal`. Static assert proves the last delay slice ends at 16068 < 16384; the modulated taps (4800 ± 80 in a 5000-slot line, smear 67 ± 60 in a 127-slot line) stay inside their own slices.
- **Packing**: float → int16-clamped ×4096 → uint16 (sign extension carries sign); `rb_pack` clips at ±8, which bounds the feedback loops unconditionally. 12-bit quantisation also flushes tiny tails to exact zero. The loop lowpass states get an explicit 1e-7 denormal flush for the host (target FTZ/DAZ stays untouched in `audio_pipeline.c`).
- **LFO cadence**: two sine LFOs (0.5 Hz / 0.3 Hz) recomputed once per 32-sample sub-block, held across the sub-block; 512 frames = 16 sub-blocks per write.
- **Bypass / edge**: `amount == 0` returns before touching the buffer, ring, pointer or LFO state (bit-identical). A 0→>0 edge calls `reverb_clear` (ring zeroed, pointer/LFO/allpass/decay state reset) so no stale ring dumps a ghost tail. `reverb_new` returns NULL if either allocation fails and frees the first on partial failure; `reverb_process`/`reverb_free`/`reverb_clear` are NULL-safe.
- **Pipeline** (`audio_pipeline.c`): one reverb created at startup with a clear error log and dry fallback if allocation fails; the amount is taken every I2S write (so a detent also lands while paused or in tone mode); `reverb_process(rb, block, BLOCK, amount)` runs immediately after `ring_read`, **before** the ×0.5 gain / tanh / int16 conversion. R68's once-per-second yield and the 150 ms left-turn gate are untouched.
- **UI** (`ui.c`): right turns on REVB change the amount ±0.05, clamped 0..1, mirrored into `runtime_set_reverb`; the existing 4-char `.dd` display shows `.35` at 0.35. SCRB/PITC behaviour is unchanged; two stale "arrives in Task N / inert until Task 4" comments were corrected.
- **Build plumbing**: `reverb.c` added to the `dsp_units.sh` compile line; `firmware/main/CMakeLists.txt` needed no edit (IDF's `SRC_DIRS "dsp"` glob picks it up after a one-time reconfigure).

## Files

- added: `firmware/main/dsp/reverb.h`, `firmware/main/dsp/reverb.c`
- modified: `firmware/main/dsp/audio_pipeline.c`, `firmware/main/ui/ui.c`, `tools/tests/dsp_test_main.c`, `tools/tests/dsp_units.sh`
- not committed / not touched: pre-existing uncommitted edits to `docs/superpowers/plans/2026-11-30-freeze-scrub-pitch-reverb.md` and `docs/superpowers/specs/2026-11-30-freeze-scrub-pitch-design.md`; `tools/backup.sh` untouched.

## TDD evidence

**Step 1–2, RED.** Added `test_reverb()` to `tools/tests/dsp_test_main.c` with all four required assertions plus two guard checks (alloc, impulse produces a tail), then ran:

```
$ tools/tests/run_all.sh
small units: 4 passed, 0 failed
tools/tests/dsp_test_main.c:17:10: fatal error: reverb.h: No such file or directory
compilation terminated.
SOME FAILED
EXIT:1
```

**Step 3, focused GREEN** (`tools/tests/dsp_units.sh`):

```
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1024, differing 1021
dsp units: 126 passed, 0 failed
EXIT:0
```

**Step 5, full suite GREEN** (final, after the last code tweak):

```
$ tools/tests/run_all.sh
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1016, differing 1016
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 126 passed, 0 failed
ALL PASSED
SUITE:0
```

117 baseline → 126 (+9 checks for the four assertions). Golden correlation unchanged at 0.940134; no earlier suite regressed.

**Build**. First `tools/idf.sh build` failed with `undefined reference to reverb_new/reverb_process` because CMake's source glob is evaluated at configure time. After `tools/idf.sh reconfigure`, the target compiler caught `c.lfo1/c.lfo2 may be used uninitialized [-Werror=maybe-uninitialized]` (it cannot prove the first sub-block always takes the LFO-update branch); fixed by seeding the held LFO values from `rb->lfo1/rb->lfo2`. Final:

```
$ tools/idf.sh build
Generated .../firmware/build/yotwo.bin
yotwo.bin binary size 0x6af40 bytes. Smallest app partition is 0x3c0000 bytes. 0x3550c0 bytes (89%) free.
BUILD:0                      # zero warnings, zero errors

$ tools/idf.sh size
IRAM 74007 / 131072 (56.46%)   DRAM 70888 / 180736 (39.22%)
Total image size: 437958 bytes
```

## Self-review

- **Completeness**: all four brief assertions implemented and passing; the fifth (allocation-failure safety) is explicitly not required on host — it is nevertheless handled in code. Pipeline order, runtime slot consumption, UI display and clamp, and CMake/host compile plumbing all present.
- **Quality**: one accumulator and one packed ring, no new internal buffers; delay slices statically bounded; the smear tap was moved from `10 ± 60` to `67 ± 60` after review so a negative LFO swing cannot wrap into a neighbouring delay slice; explicit denormal flush complements (does not duplicate) the target's FTZ/DAZ.
- **Discipline (YAGNI)**: no new parameters, no send/return routing, no visual scrub feedback, no new large buffers; only two genuinely stale comments in files already being edited were corrected.
- **Real test behaviour**: bypass is a byte-for-byte `memcmp` and stays so after a wet run; the ghost check re-engages on silence after eight bypass blocks and measures the actual first wet block (0); the decay check runs 188 blocks (16 impulse + 172 silent) and scans every sample for `isfinite`; the mix check runs three independent cleared-ring passes and verifies strict between-ness only where the extremes actually differ (1016 of 1024 samples), so it cannot pass vacuously. No threshold was changed to make a failing test pass.

## Concerns

- **CPU cost**: the spec's measured rate is ~146 µs per 32-sample block — ~2.3 ms per 512-frame write, ~20% of one core. The network here has a comparable operation count, but that is an inference from the topology, not a measurement on hardware. The on-target soak (amount 0 / 0.3 / 1, live and frozen, underruns 0, no WDT, no crackle, PSRAM down ~32 KB, internal free essentially unchanged) is controller-owned. If underruns or WDT appear, stop and report — do not tune by guessing from the host numbers.
- **Build state**: a one-time `idf.py reconfigure` is needed when adding a `.c` file to the globbed `dsp/` directory; no source change was needed for that, but a fresh clone builds normally.
- No hardware was flashed and no physical steps were taken by this task.


## Fix round 1 — AP1 smear tap reading outside its slice

**Finding.** `reverb.c` (old lines 197-201): the AP1 smear `rb_interp` used `67.0f ± 60.0f`. `rb_interp` reads `i` and `i+1`; with float32 LFO = +1 the offset is exactly `127.0f`, so `i+1 = 128` — the guard slot 127 (never written, reads as 0) and AP2's live head at 128. That produced a ~36 ms diffusion dropout at every 0.5 Hz peak (audible pumping/click). Not Critical (never leaves the 16384 ring) but it broke the stated safety claim and the reverb's core sound.

**Change (scoped to the finding; the two ledgered Minors are untouched).**
- `firmware/main/dsp/reverb.c:56-62`: named constants `RB_SMEAR_OFF 65.0f`, `RB_SMEAR_DEPTH 59.0f` (pos 6..124) plus a `_Static_assert` that `i+1 <= AP1_LEN-1`, so the true bound is enforced at compile time too.
- `firmware/main/dsp/reverb.c:212-215`: the smear call now uses those constants and its comment states the real bound — `i+1 <= 125 < AP1_LEN (127)`, no guard-slot dropout or AP2-head bleed.
- `firmware/main/dsp/reverb.c:151-155` / `firmware/main/dsp/reverb.h:13`: `reverb_smear_last_index()`, a one-line test seam exposing the worst-case `i+1`.
- `tools/tests/dsp_test_main.c:935-940`: new focused assertion `reverb_smear_last_index() <= 126` in `test_reverb()`.

**RED (old 67/60 constants, new assertion):**
```
$ tools/tests/dsp_units.sh
FAIL: AP1 smear interpolation stays inside its slice
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1024, differing 1016
dsp units: 126 passed, 1 failed
EXIT:1
```

**GREEN (fix applied):**
```
$ tools/tests/dsp_units.sh
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1024, differing 1021
dsp units: 127 passed, 0 failed
EXIT:0

$ tools/tests/run_all.sh
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 127 passed, 0 failed
ALL PASSED
SUITE:0

$ tools/idf.sh build
Generated .../firmware/build/yotwo.bin
yotwo.bin binary size 0x6af40 bytes. Smallest app partition is 0x3c0000 bytes. 0x3550c0 bytes (89%) free.
BUILD:0                      # zero warnings, zero errors
```

The existing four reverb assertions still pass unchanged; the on-target soak remains controller-owned and no hardware was flashed.

## Fix round 2 — full-wet gain saturating the pipeline soft clip

**Finding (Important).** Controller listen: "crackling sound, more with reverb full wet". Host probe (original C, 512-frame blocks, 4000 blocks ~= 46 s, 440 Hz sine, `amount = 1`) measured peak 1.0939 at input 0.2 and 3.8539 at input 0.7 — ~5.5x wet gain, while max adjacent sample step was only ~0.226 (no clicks in the signal itself). The pipeline's `x0.5 -> 0.7*tanh(v/0.7) -> int16` stage then saturates on that peak, which is the audible crunch. Amount 0 was clean (true bypass).

**Change (scoped to the finding; round-1 AP1 smear fix and static assert remain; the two ledgered Minors remain out of scope).**
- `firmware/main/dsp/reverb.c:53-64`: new `RB_WET_SCALE 0.18f` (= 1/5.5) with the probe numbers and rationale in a comment. The trim is applied **only at the final mix** — `RB_OUT 2.0f` and `RB_KRT 0.6f` are untouched, because they live inside the feedback loops and set their level and ~1.5 s RT60; scaling there would change the reverb's character. A post-loop scale leaves loop behaviour identical and keeps amount 0 bit-identical (early bypass return).
- `firmware/main/dsp/reverb.c:241,250`: `wet_l`/`wet_r` = `c.acc * RB_WET_SCALE` at the two loop outputs, before the `dry + amount*(wet-dry)` mix. Dry/wet interpolation, bypass edge and decay are unchanged.
- `tools/tests/dsp_test_main.c:1039-1075,1095`: new `test_reverb_gain()` — 440 Hz sine at amplitude 0.7, 1200 blocks of 512 frames (first 200 skipped for fill), `amount = 1`; asserts peak <= 1.1 and per-channel max adjacent step < 0.12 (input sine step ~= 0.044). The step is measured **within each channel**, not across the interleaved L/R boundary: L and R decorrelate by design, so comparing adjacent interleaved samples would wrongly flag a 0.88 "step".

**RED (scale temporarily back to 1.0, corrected test):**
```
$ tools/tests/dsp_units.sh
reverb gain: peak = 3.863527, max step = 0.225035
FAIL: full wet stays near unity gain (<= 1.1)
FAIL: full wet has no sample-level discontinuity
dsp units: 128 passed, 2 failed
EXIT:1
```
(peak and step match the controller's 3.8539 / 0.2257 probe.)

**GREEN (0.18f applied):**
```
$ tools/tests/dsp_units.sh
reverb gain: peak = 0.695435, max step = 0.040506
dsp units: 130 passed, 0 failed
EXIT:0

$ tools/tests/run_all.sh
reverb gain: peak = 0.695435, max step = 0.040506
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 130 passed, 0 failed
ALL PASSED
SUITE:0

$ tools/idf.sh build
Generated .../firmware/build/yotwo.bin
yotwo.bin binary size 0x6af50 bytes. Smallest app partition is 0x3c0000 bytes. 0x3550b0 bytes (89%) free.
BUILD:0                      # zero warnings, zero errors
```

All 127 prior checks stayed green; the suite is now 130 (3 new checks). Golden correlation is unchanged at 0.940134. The controller's ears-on re-soak at 0 / 0.3 / 1 remains the final gate; no hardware was flashed here.

## Fix round 3 — reverb delay ring moved off PSRAM (on-target micro-dropouts)

**Finding (Important, owner-observed).** With reverb on: "micro drops in volume with spikes after restoring level, random around 3-5/second, disappearing when I turn on freeze. Also intensifies when pitch-shifter is active... Interface can be laggy at 100% wet." Worse at 1x than 40x; dry at amount 0 is clean at every window. Diagnosis: the feeder writes the PSRAM input ring at a rate proportional to 1/stretch while the reverb read 32 KB of delay state from PSRAM every audio write; the shared PSRAM bus/cache contends and starves the audio task and UI. Freeze stops the feeder, hence clean. The earlier ctag-derived ~1% PSRAM estimate does not hold under this concurrent load; the host suite cannot see bus contention.

**Change (round-1 AP1 smear fix/static assert and round-2 `RB_WET_SCALE` untouched; the two ledgered Minors still out of scope).**
- `firmware/main/dsp/reverb.c:17,75,153-158`: the 32 KB packed `uint16_t[16384]` delay ring now comes from `dsp_malloc_internal` (was `dsp_malloc_psram`); the small hot struct was already internal and stays so. Comments now state internal RAM and record why PSRAM is not viable (feeder contention at 1x). `reverb.h:2-3` updated likewise. No DSP maths, delay lengths, feedback or wet scale changed.
- `firmware/main/dsp/audio_pipeline.c:134-141`: reverb creation moved from before the feeder wait to immediately AFTER the `ps_new()` block (engine first, reverb second).

**Allocation-order reasoning.** At n=4096/2ch the engine asks for ~119 KB of internal RAM in 12 blocks: `win` 8196, `fftbuf` 16384, `lut` 4096, `tilt` 8196, and per channel `ola` 16384 plus `mag_new`/`mag_old`/`frame_work` 8196 each — the largest blocks are the 16 KB `fftbuf`/`ola`. The boot heap log (taken just before `ps_new`) reported ~147 KB internal free and a ~78 KB largest block. If the reverb took 32 KB first, only ~114 KB would remain for the engine's ~119 KB, risking a NULL from `ps_new` and a silent tone fallback. Engine-first guarantees the engine's 16 KB contiguous blocks are secured first; a reverb allocation failure is logged explicitly (`reverb did not start (memory?); staying dry`) rather than silently degrading the engine. Note the inverse risk: engine-first leaves only ~28 KB by this arithmetic, less than a 32 KB ring, so the controller MUST confirm in the boot capture that the reverb actually started — if `reverb did not start` appears, free internal RAM elsewhere in a later round rather than reverting the ring to PSRAM.

**Covering tests / build (no new host assertion is possible: on the host both allocators are plain `malloc`).**
```
$ tools/tests/run_all.sh
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1024, differing 1017
reverb gain: peak = 0.695435, max step = 0.040506
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 130 passed, 0 failed
ALL PASSED
SUITE:0

$ tools/idf.sh build
Generated .../firmware/build/yotwo.bin
yotwo.bin binary size 0x6afc0 bytes. Smallest app partition is 0x3c0000 bytes. 0x355040 bytes (89%) free.
BUILD:0                      # zero warnings, zero errors
```

**Controller on-target checks (required to close this fix):**
1. Boot capture shows `engine: paulstretch n4096 k8 d4` — NOT `engine: tone`.
2. Boot capture has NO `reverb did not start (memory?); staying dry` line; heap log shows internal free down by ~32 KB versus the PSRAM-ring build while PSRAM free is correspondingly higher.
3. At stretch 1x (worst case) with reverb at amount 1, the micro-dropouts and post-drop level spikes are gone; UI is responsive while turning knobs.
4. Same listen at amount 0 / 0.3 / 1, live and frozen, with pitch shifter on and off; 10 s stats lines show underruns 0 and no task_wdt/reset.

No hardware was flashed by this task.

## Fix round 4 — BLOCKED: the 32 KB internal ring cannot coexist with the n4096 engine

**Status: BLOCKED. No firmware code was changed.** Rounds 1-3 stay intact at HEAD
`0bf3a0f`; the reverb remains dry on target until one of the alternatives below is
chosen and dispatched. I did not apply the requested move because the heap
arithmetic says it replaces a working engine + dry reverb with a tone fallback +
dry reverb, i.e. a strictly worse deliverable.

### The requested move (not applied)

`firmware/main/dsp/audio_pipeline.c:134-141` (the current engine-first
`reverb_new()` + error log) would be relocated to before the `if (s_in) {` engine
block at line 116 — in practice back to the round-3 position at old lines 97-99,
just after `board_audio_set_volume(60)` at line 97. The attached comment would be
rewritten to explain internal-first allocation. Nothing else in the file would
change.

### Why it cannot work — arithmetic

Authoritative numbers, from the owner's current on-target capture
`/tmp/opencode/task4-r6-target.log`:

```
71: I (1318) main: PSRAM 4096 KB, internal free 237675
88: I (2368) audio: internal free 146623, psram free 3088684, largest internal 77824
89: E (2388) audio: reverb did not start (memory?); staying dry
90: I (2388) audio: engine: paulstretch n4096 k8 d4
```

The 237675 B at line 71 is `main:` boot, **before** `display_init`,
`board_audio_init` (I2S/DMA), the task stacks, `fft_selftest`'s 16 KB twiddle
table, and `s_out`. By the time any allocation decision is made inside
`pipeline_task` (line 88, immediately before `ps_new` at line 131) only
**146623 B** of internal 8-bit RAM remains, in a largest block of 77824 B. This
is the number that binds; `dsp_malloc_internal` and the heap log use the exact
same `MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT` pool.

Engine ask at n=4096, k=8, 2 channels (from `ps.c:78-81,109-112`, `bins=2049`):
```
win 8196 + fftbuf 16384 + lut 4096 + tilt 8196 = 36872
per channel: ola 16384 + mag_new 8196 + mag_old 8196 + frame_work 8196 = 40972
2 channels: 81944      (hist is PSRAM via mem.alloc, not counted)
total buffers = 118816; + ps_t (~180) + malloc headers (~8) = ~119004 B
largest single allocation = 16384 B (fftbuf, ola)
```

Reverb ask (`reverb.c:157-166`): 16384 × uint16 = **32768 B** ring + ~40 B hot
struct + headers ~24 B = **~32832 B**.

Combined need = 119004 + 32832 = **151836 B > 146623 B**, a shortfall of
**~5213 B**:

* engine-first (current): 146623 − 119004 = 27619 B left, less than 32832 →
  `reverb did not start`, engine fine.
* reverb-first (requested): 146623 − 32832 = 113791 B left, less than 119004 →
  `paulstretch did not start (memory?)` and `engine: tone`. Loss of one of the
  engine's mag/ola allocations is enough; `ps_new` frees everything and returns
  NULL on any one failure.
* Largest-block reasoning does not rescue it: taking 32832 B from the 77824 B
  block leaves ~44992 B, still above the engine's 16384 B max, so every single
  allocation fits individually — but the **total** is 5213 B short and malloc
  cannot fabricate memory. Order only decides which of the two consumers wins;
  it cannot change the sum.

Moving `reverb_new()` even earlier (start of `pipeline_task`, or `app_main`
right after the 237675 B log) does not help either: `s_out`, the I2S driver, the
FFT table and the task stacks are all consumed before the last allocation
regardless of where the ring is placed, so the total at `ps_new` stays 146623 B.

### Covering tests / build at HEAD (no code change)

```
$ tools/tests/run_all.sh 2>&1 | tail -8
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1024, differing 1017
reverb gain: peak = 0.695435, max step = 0.040506
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 130 passed, 0 failed
ALL PASSED
SUITE_EXIT:0

$ tools/idf.sh build 2>&1 | tail -12
yotwo.bin binary size 0x6afc0 bytes. Smallest app partition is 0x3c0000 bytes. 0x355040 bytes (89%) free.
Project build complete.
BUILD_EXIT:0                      # zero warnings, zero errors
```

130/130 host checks and golden corr 0.940134 unchanged; round-1 AP1 smear fix +
static assert, round-2 `RB_WET_SCALE 0.18f`, amount-0 bypass/clear edge, FTZ/DAZ,
R68's yield, 150 ms gate, SCRB/PITC and `tools/backup.sh` were all left untouched.

### Proposed alternatives (choose one; needs an owner/controller ruling)

1. **Smaller internal ring with proportionally scaled taps (recommended, no new
   RAM needed).** `RB_RING 16384 → 12288` (32 KB → 24 KB) and scale every
   base/length/tap constant in `reverb.c:28-45` and `RB_READ/RB_DEPTH` by 0.75:
   AP1_LEN 95, AP2 96/149, AP3 246/207, AP4 454/315, DAP1A 771/899, DAP1B
   1671/1112, DEL1 2784/3750, DAP2A 6534/968, DAP2B 7503/797, DEL2 8301/3750
   → last slot 12051 < 12288. The round-1 smear assert still passes at the scaled
   constants (`pos` 4.5..93, `i+1` max 94 = AP1_LEN−1). Combined ask = 119004 +
   ~24640 = ~143644 B < 146623 B (~2980 B margin), so either order works; keeping
   the proven engine-first order avoids any risk to `ps_new`. Cost: RT60 drops
   from ~1.5 s to ~1.1 s — needs an ears-on check; round-2 wet trim and bypass
   stay untouched.
2. **Fund the existing 32 KB ring (~6 KB of internal RAM elsewhere).** e.g.
   `OUT_FRAMES 1024 → 512` frees 4096 B of heap (cushion 11.6 ms on top of the
   185 ms DMA buffer) plus the feeder's static `chunk[2048]` (4 KB .bss) moved to
   PSRAM, or `PS_LUT 512 → 256` (−2048 B, 1.4° phase quantisation). Either frees
   enough for both allocations in either order; all three are audible-behaviour
   changes and need owner sign-off. Do not move the ring back to PSRAM — R6's
   contention is the reason it is internal.
3. **Do nothing.** Keep the current known-good engine + dry reverb until a
   later plan funds the memory; the reverb parameter remains inert. Not
   acceptable as a Task 4 deliverable, but better than a tone fallback.

### On-target checks the controller must run after any accepted alternative

1. Boot capture shows BOTH `engine: paulstretch n4096 k8 d4` and no
   `paulstretch did not start (memory?)` line.
2. Boot capture has NO `reverb did not start (memory?); staying dry` line; heap
   log shows internal free down by the ring size versus this build, PSRAM
   correspondingly higher.
3. At stretch 1× (worst case) with reverb at amount 1, the micro-dropouts and
   post-drop level spikes are gone and the UI stays responsive while turning
   knobs.
4. Listen at amount 0 / 0.3 / 1, live and frozen, pitch off and on; the 10 s
   stats lines show underruns 0 with no task_wdt/reset. If underruns or WDT
   appear, stop and report — do not tune from host numbers.

No hardware was flashed by this fix round.

## Fix round 5 — 24 KB internal ring, delay network scaled 3/4 (host/build DONE; target gate controller-owned)

**Status.** Host and build work complete; no hardware was flashed. The owner chose alternative 1 from round 4: shrink the ring to 24 KB and scale the whole delay network so the n4096 engine and the reverb coexist in internal RAM. Engine-first allocation order (`reverb_new()` still after `ps_new()`), internal RAM (R6), the 0.5/0.3 Hz LFOs, all coefficients, round-1 smear fix, round-2 `RB_WET_SCALE 0.18f`, amount-0 true bypass and clear-on-reengage, FTZ/DAZ and R68's yield are untouched. The owner accepted the ~25% shorter tail (~1.1 s RT60).

### Constants table (before → after)

| Constant | Round 1-4 | Round 5 |
|---|---|---|
| `RB_RING` | 16384 slots / 32 KB | **12288 slots / 24 KB** |
| AP1 `BASE` / `LEN` | 0 / 127 | 0 / **95** |
| AP2 | 128 / 199 | **96** / **149** |
| AP3 | 328 / 277 | **245** / **208** |
| AP4 | 606 / 421 | **453** / **316** |
| DAP1A | 1028 / 1199 | **769** / **899** |
| DAP1B | 2228 / 1483 | **1668** / **1112** |
| DEL `LEN` / DEL1 `BASE` | 5000 / 3712 | **3750** / **2780** |
| DAP2A | 8713 / 1291 | **6530** / **968** |
| DAP2B | 10005 / 1063 | **7498** / **797** |
| DEL2 `BASE` | 11069 | **8295** |
| last ring slot used | 16068 | **12044** (< 12288) |
| AP1 head write | 100 | **75** (`AP1_HEAD`) |
| `RB_SMEAR_OFF` / `RB_SMEAR_DEPTH` | 65 / 59 | **49 / 44** (pos 5..93, worst `i+1` = 94 = AP1_LEN−1) |
| `RB_READ` / `RB_DEPTH` | 4800 / 80 | **3600 / 60** (worst `i+1` = 3661 < DEL_LEN 3750) |
| `RB_LFO1` / `RB_LFO2` | 0.5 / 0.3 Hz | unchanged |
| `RB_KAP` / `RB_KLP` / `RB_KRT` / `RB_OUT` / `RB_GAIN` / `RB_WET_SCALE` | 0.625 / 0.7 / 0.6 / 2.0 / 0.5 / 0.18 | unchanged |

Every line's base from AP2 onward is the previous base + its scaled length; AP1 alone keeps a one-slot guard before AP2 because its smear tap is the only one that can read one slot past its own slice. New `_Static_assert`s bound every slice against the next base, both interpolation taps (including the `i+1` neighbour) against their line, the AP1 head write, and the last slot against `RB_RING`.

### Memory arithmetic

```
engine (n4096, k8, 2ch, from ps.c):  119004 B   (118816 buffers + ps_t + headers)
reverb ring: 12288 × uint16 =         24576 B
reverb hot struct + malloc headers:  ~    64 B
                                     ---------
combined need:                       ~143644 B
internal free at ps_new (target):     146623 B
margin:                               ~  2979 B
```

Both allocations fit with either order; the proven engine-first order is kept so `ps_new` can never be starved.

### Non-power-of-two ring trap (found and fixed during this round)

12288 = 3×4096 is **not** a power of two, so the old `& (RB_RING-1)` indexing (and a first attempt that masked with the next power of two then subtracted once) aliased ring slots and produced large signal steps. `rb_index()` now wraps by two conditional subtracts, exact for every tap sum because a static assert bounds those sums below `2*RB_RING`; `c.wp` decrements with an explicit `c.wp ? c.wp-1 : RB_RING-1`. This was caught by the round-2 gain test, not by a guess.

### Covering tests and build (commands + output)

RED — scaled constants but the old bitmask wrap still in place:
```
$ tools/tests/dsp_units.sh
reverb gain: peak = 1.047062, max step = 0.957250
FAIL: full wet has no sample-level discontinuity
dsp units: 131 passed, 1 failed
EXIT:1
```
RED — after a single-subtract wrap through the next power of two:
```
reverb gain: peak = 1.013323, max step = 0.669312
FAIL: full wet has no sample-level discontinuity
dsp units: 131 passed, 1 failed
EXIT:1
```
GREEN — exact modulo, plus the new wrap/geometry checks:
```
$ tools/tests/run_all.sh
reverb geometry: ring = 12288, last slot = 12044, smear last = 94, lfo tap last = 3661/3750
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1024, differing 1023
reverb gain: peak = 0.978135, max step = 0.038368
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 133 passed, 0 failed
ALL PASSED
SUITE_EXIT:0

$ tools/idf.sh build
Generated .../firmware/build/yotwo.bin
yotwo.bin binary size 0x6b4c0 bytes. Smallest app partition is 0x3c0000 bytes. 0x354b40 bytes (89%) free.
Project build complete.
BUILD_EXIT:0                      # zero warnings, zero errors
```
130 → 133 checks (last slot inside `RB_RING`, LFO taps inside `DEL_LEN`, exact modulo at wrap boundaries); the round-1 smear assertion is now checked against the scaled `AP1_LEN`, so it cannot pass vacuously. Gain/smear assertions, golden correlation 0.940134 and all earlier suites stay green. The pre-existing uncommitted edits to the plan and spec files were left untouched; `tools/backup.sh` untouched.

### Controller on-target checks (required to close this fix)

1. Boot capture shows `engine: paulstretch n4096 k8 d4` (NOT `engine: tone`) and no `paulstretch did not start (memory?)` line.
2. Boot capture has NO `reverb did not start (memory?); staying dry`; internal free is ~24 KB below the dry build (8 KB less than the 32 KB-ring build).
3. At stretch 1× with reverb on (amount 1), the micro-dropouts and post-drop level spikes are gone and the UI stays responsive while turning knobs.
4. Listen at amount 0 / 0.3 / 1, live and frozen, pitch off and on; 10 s stats lines show underruns 0 with no task_wdt/reset. If underruns or WDT appear, stop and report — do not tune from host numbers.

No hardware was flashed by this fix round.

## Fix round 6 — allocate the 24 KB ring before the engine (R8 breaker exception)

**Status.** Host and build work complete; no hardware was flashed. Controller ruling R8 reverses round 4/5's engine-first order, which was only correct for the now-rejected 32 KB ring. With the 24 KB ring (round 5) total memory fits in either order, but the target boot proved engine-first fails on *contiguity*: the second boot logged `internal free 146623, psram free 3088612, largest internal 77824`, then `reverb did not start (memory?); staying dry`, while still logging `engine: paulstretch n4096 k8 d4`. The engine's 12 internal allocations fragment the heap after `ps_new`, leaving no contiguous ~24 KB block even though total free is ample. The cause is fragmentation, not total memory. No DSP maths, coefficients, ring geometry, LFOs, wet scale, amount-0 bypass/clear edge, FTZ/DAZ or R68's yield were touched.

### Exact move (file:line)

`firmware/main/dsp/audio_pipeline.c`: the `reverb_t *rb = reverb_new();` call, its error log and the explanatory comment block were moved from **old lines 134-143** (immediately after the `if (s_in)` engine block, `ps_new()` at old line 131) to **new lines 116-127** — inserted directly after `ps_t *ps = NULL;` (line 115) and before `if (s_in) {` (line 128). The ring is now taken before the engine (and before the mono decorrelator at line 139) while the heap still holds its large contiguous block. The comment was rewritten to record that the order is chosen for fragmentation, not total size. `bool tone = ps == NULL;` (line 146) and everything below it are unchanged; no other file was edited.

### Memory arithmetic — the engine's 16 KB single ask still fits

At the engine decision point the boot log reports 146623 B internal free in a largest contiguous block of 77824 B — the same `MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT` pool `dsp_malloc_internal` draws from.

Engine ask at n=4096, k=8, 2 channels (`ps.c:78-81,109-112`; PS_LUT 512, bins 2049):
```
win 8196 + fftbuf 16384 + lut 4096 + tilt 8196 = 36872
per channel: ola 16384 + mag_new 8196 + mag_old 8196 + frame_work 8196 = 40972
2 channels: 81944   (hist = 2n floats/ch is PSRAM via mem.alloc, not internal)
buffers 118816 + ps_t (~180) + headers (~8) = ~119004 B
largest single allocation = 16384 B (fftbuf, ola)
```

Ring-first (the new order):
```
ring take:                     24576 B  (12288 x uint16)
largest block after ring:  77824 - 24576 = 53248 B
engine largest single ask:           16384 B < 53248 B  -> fits
total left for engine:     146623 - 24576 = 122047 B
engine total:                         ~119004 B
margin:                                ~3043 B
```

Every engine allocation fits individually and the total fits with ~3 KB to spare, so `ps_new` is not starved into the tone fallback. Engine-first failed for a different reason: after 12 engine allocations the largest block fell below the ~24 KB ring ask, so `reverb_new()` returned NULL while total free was still ample. Order decides which consumer gets the contiguous block; the 24 KB ring + ~119 KB engine sum fits in either order, unlike the rejected 32 KB ring.

### Covering tests and build (commands + output)

```
$ tools/tests/run_all.sh
ps pitch: non-frozen +12 peak = 198 (want ~200)
reverb geometry: ring = 12288, last slot = 12044, smear last = 94, lfo tap last = 3661/3750
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1024, differing 1023
reverb gain: peak = 0.978135, max step = 0.038368
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 133 passed, 0 failed
ALL PASSED
SUITE_EXIT:0

$ tools/idf.sh build
Generated .../firmware/build/yotwo.bin
yotwo.bin binary size 0x6b450 bytes. Smallest app partition is 0x3c0000 bytes. 0x354bb0 bytes (89%) free.
Project build complete.
BUILD_EXIT:0                      # zero warnings, zero errors (verified with a warning grep)
```

133/133 host checks and golden correlation 0.940134 are unchanged. No host assertion can observe the on-target allocation order (both host allocators are plain `malloc`), so the proof is the arithmetic above plus the controller's boot capture. The pre-existing uncommitted edits to the plan and spec files were left untouched; `tools/backup.sh` untouched. Commit subject: `dsp: allocate reverb ring before engine to beat heap fragmentation` (this fix's commit).

### Controller on-target checks (required to close this fix)

1. Flash only the app at `0x10000` (see `AGENTS.md`; no 3.3 V/5 V from the adapter, EN/RST manual bootloader entry, `--before no_reset --after no_reset`) and capture the second boot. It MUST show `engine: paulstretch n4096 k8 d4` (NOT `engine: tone`, no `paulstretch did not start (memory?)`) AND have NO `reverb did not start (memory?); staying dry` line. The heap log should now read ~122 KB internal free / ~53 KB largest block at the engine point (down ~24 KB from before the ring).
2. One listen at stretch 1x with reverb on (amount 1): check for micro-dropouts / post-drop level spikes and UI lag while turning knobs. This fix addresses allocation order only; any recurrence is a separate finding.
3. Confirm the 10 s stats lines still show underruns 0 with no task_wdt/reset.

No hardware was flashed by this fix round.

## Round 6 re-review (controller dispatch, faa6c38..48cba3e)

Reviewed the single commit `48cba3e` (`dsp: allocate reverb ring before engine to beat heap fragmentation`) once via `review-faa6c38..48cba3e.diff`, and cross-checked the resulting source at `firmware/main/dsp/audio_pipeline.c:100-189,300-319` plus `firmware/main/dsp/reverb.c:255-258`. Read-only: no firmware, git state, index, HEAD or branch was touched; no subagent spawned.

### Finding Verdict
- **[allocate reverb ring before engine to beat fragmentation]** — ADDRESSED. `firmware/main/dsp/audio_pipeline.c:126` now calls `reverb_t *rb = reverb_new();` with its error log at line 127, placed immediately after `ps_t *ps = NULL;` (line 115) and **before** the `if (s_in) {` engine block at line 128 (`ps_new()` at line 143). The old post-engine allocation block (former lines 134-143) is removed in the same hunk. The fragmentation rationale is recorded in the new comment at lines 116-125. The diff contains exactly one hunk in this file (`@@ -106,48 +106,50 @@`); every other line is unchanged context.

Confirmation of the required invariants:
- **Ring before engine.** Yes: `reverb_new()` at 126 precedes `ps_new()` at 143 (and the mono `decor_new()` at 139).
- **No use-before-init / stale pointer.** `rb` is declared at function scope (126) and referenced exactly once more, at line 310 inside the steady-state loop, well after initialization. No access before assignment.
- **Engine-failure → tone intact.** `bool tone = ps == NULL;` at line 146 and the `engine: tone` / `engine: paulstretch` logs at 148-149 are unchanged; `ps_new()` and its `paulstretch did not start (memory?)` log remain at 143-144.
- **Reverb-failure → dry intact.** `if (!rb) ESP_LOGE(...); staying dry` at 127 is present, and `reverb_process()` is NULL-safe (`reverb.c:257`, `if (!rb || frames <= 0) return;`), so a failed ring leaves every write dry.
- **Earlier fixes untouched.** The single hunk touches only the reverb allocation/comment; R68's once-per-second yield (`audio_pipeline.c:325-326`), PITC handling (230), `runtime_pause()` gate (159), the `cur_n` 4096/8192 crackle comment (113-114), FTZ/DAZ, the 150 ms left-turn gate and SCRB (in other files) are not in the diff and remain as at base. Round 1/2/5 fixes are outside this hunk.

### New Breakage in the Fix Diff
None.

### Out-of-Scope Observations
Non-blocking. (1) The heap log at `audio_pipeline.c:130-133` now executes after the ring is taken, so it will read ~122 KB free / ~53 KB largest block rather than the pre-ring ~146.6 KB / ~77.8 KB — this is the expected consequence of the reorder and matches the controller's check #1, not a regression. (2) Whether the reordered allocation actually eliminates the on-target `reverb did not start (memory?)` failure cannot be proven by host tests (plain `malloc` on host); it rests on the implementer's arithmetic (ring 24,576 B; engine ~119,004 B with a 16,384 B largest ask; 53,248 B largest block after the ring) plus the controller's on-target boot capture, which remains the closing gate. (3) No hardware was flashed by this round.

### Verdict
**Fix round:** All findings addressed, no new Critical/Important breakage.

## Fix round 7 — alias `frame_work` into `fftbuf` (controller dispatch, 48cba3e..HEAD)

### Exact change

- `firmware/main/dsp/ps.c:45-46` — `chan.frame_work` documented as an ALIAS of
  `fftbuf`, never allocated/freed separately. `ps.c:32-33`, `ps.c:112-117` —
  `fftbuf` doc and `ps_new` set `ch->frame_work = ps->fftbuf`; the per-channel
  `dsp_malloc_internal(bins*4)` and its NULL check/log are gone. `ps.c:153-156`
  — `ps_free` no longer frees the alias (fftbuf is freed once below).
- **Deviation from the prescribed lower-region mapping (important).** The brief
  specified `frame_work[k] == fftbuf[k]` with the upper region as remap scratch.
  That is *not* lifetime-safe: the phase fill writes packed bin k into
  `fftbuf[2k]`/`[2k+1]` while still reading `frame_work[k]` from `fftbuf[k]`, so
  from k=2 on it overwrites magnitudes that have not yet been read. A prototype
  of that exact mapping produced garbage (emitted peak bin 1 instead of ~100,
  pitch-12 peak 3 instead of ~200). The shipped implementation keeps the same
  zero-extra-buffer goal with a **pack-aware alias**: `fw_get`/`fw_set`
  (`ps.c:282-295`) place DC at `fftbuf[0]`, Nyquist at `fftbuf[1]` and interior
  bin k at `fftbuf[n/2+k]`. In the unchanged ascending phase-fill loop
  (`ps.c:396-406`), interior step k writes only `[2k]`/`[2k+1]`, which no
  earlier step touched (`2k-1 < n/2+k`); for the last bin the write follows the
  read in the same iteration. DC/Nyquist write back to their own slots. The RNG
  draw order is untouched, so pitch 0 is bit-identical (FNV below).
- `ps.c:336-370` — blend/tilt/floor use `fw_set`/`fw_get` instead of
  `ch->frame_work[k]`; `ps.c:369-396` — the remap uses the free LOWER run
  `fftbuf[2..n/2]` (exactly `n/2-1` floats) as scratch, leaves DC/Nyquist
  untouched, clamps sources to the last interior bin and copies back to
  `fftbuf[n/2+1..n-1]`; ratio 1 still skips the whole loop.
- Comment-only updates: `firmware/main/dsp/ps.h:19-22`,
  `firmware/main/dsp/reverb.c:9-11,198` and
  `firmware/main/dsp/audio_pipeline.c:116-125` now quote the ~103 KB engine ask.
- `tools/tests/dsp_test_main.c:690-803,1233-1234` — new focused tests:
  `test_ps_alias_remap` compares the aliased interior remap against the
  pre-change full-buffer formula for six ratios (0.5, 0.7071, 1, 1.1892, 2, 4),
  asserts DC/Nyquist are untouched and a canary past `fftbuf[n]` is not written;
  `test_ps_alias_engine` asserts the frozen bin-100 engine's 4096-frame pitch-0
  output FNV-1a equals `7ab19df47ee9ada3` — captured from the *pre-change*
  binary with the same harness — and that pitch +12 still peaks at bin 198.
  No existing assertion was weakened. Reverb ring, `ps_mags`, golden test,
  freeze/scrub and all R4/R5/R6 behaviour are unchanged. No further aliasing
  (`lut`/`win`) was attempted: no provably safe, host-tested opportunity.

### Memory arithmetic (unchanged reverb ring — 24 KB)

```
old engine (n4096, k8, stereo, bins 2049):
  win 8196 + fftbuf 16384 + lut 4096 + tilt 8196 = 36872
  per channel: ola 16384 + mag_new 8196 + mag_old 8196 + frame_work 8196 = 40972
  2 channels 81944 + 36872 = 118816 + ps_t/headers ~188 = ~119004 B
remove 2 x frame_work (2 x 8196)                    = -16392 B
new engine                                          = ~102612 B
largest single ask                                  = 16384 B (fftbuf/ola)
```

At the engine decision point (ring-first): 146623 B internal free / 77824 B
largest block before the ring; ring takes 24576 B; 122047 B total remain and
53248 B largest block. Engine ~102612 B leaves ~19435 B (~19 KB) total; its
16384 B largest ask fits. Engine-first now also fits in total
(146623 - 102612 - 24576 = 19435 B), since the engine is 16392 B smaller and
two allocations fewer. The 24 KB ring was NOT shrunk (still 12288 uint16 slots).

### Verification (commands + output)

```
$ tools/tests/run_all.sh
ps pitch: +12 peak = 200 (want ~200)          # unchanged
ps alias: pitch-0 fnv = 7ab19df47ee9ada3 (pre-change 7ab19df47ee9ada3)
ps alias: +12 peak = 198 (pre-change 198)
ps golden: wcount = 656, mean band corr = 0.940134   # unchanged
dsp units: 161 passed, 0 failed              # 133 before + 28 new checks
ALL PASSED
SUITE_EXIT:0

$ tools/idf.sh build
Generated .../firmware/build/yotwo.bin
yotwo.bin binary size 0x6b4a0 bytes. Smallest app partition is 0x3c0000 bytes. 0x354b60 bytes (89%) free.
Project build complete.
BUILD_EXIT:0        # warning/error grep count = 0
```

Pre-change FNV was captured by compiling the same deterministic setup against
the unmodified `ps.c` (`pitch 0: peak=99 fnv=7ab19df47ee9ada3`); after the fix
the same harness prints the identical pitch-0 hash and pitch-12 peak 198.

### Controller on-target checks (required to close this fix)

1. App-only flash at `0x10000` (AGENTS.md: manual EN/RST bootloader entry,
   never adapter 3.3 V/5 V, `--before no_reset --after no_reset`). Second boot
   MUST show `engine: paulstretch n4096 k8 d4` (NOT `engine: tone`) and MUST NOT
   show `reverb did not start (memory?); staying dry`. Heap log at the engine
   point should read ~122 KB internal free / ~53 KB largest block.
2. Listen at stretch 1× with reverb on (amount 1): reverb audible, no
   micro-dropouts, level spikes or UI lag while turning knobs.
3. 10 s stats: underruns 0, no task_wdt/reset.

No hardware was flashed by this fix round. Pre-existing uncommitted edits to
the plan and spec files were left untouched; `tools/backup.sh` untouched.

## Fix round 8 — halve I2S DMA descriptors (16 KB) and restore engine-first allocation

**Status.** Host and build work complete; no hardware was flashed. Controller
ruling after round 7: with the aliased engine, the on-target boot still logged
`mag_old alloc failed` → `engine: tone` while the reverb took its 24 KB internal
ring first. The remaining safe lever is the I2S DMA descriptor count; with that
memory freed the engine can take first claim on contiguous blocks again. No DSP
maths, coefficients, ring geometry, LFOs, wet scale, amount-0 bypass/clear edge,
FTZ/DAZ, R68's one-per-second yield, the 150 ms gate, SCRB/PITC or
`tools/backup.sh` were touched.

### Exact changes (file:line)

1. `firmware/main/hardware/board.c:140-148` — `chan_cfg.dma_desc_num = 8` → `4`
   at line 148; `dma_frame_num` stays `1024` at line 149. The comment now states
   the new cushion: 4 × 1024 = 4096 frames ≈ 93 ms at 44.1 kHz stereo, still
   ample against the ~17-20 ms analysis spikes that motivated the original deep
   cushion, and notes the 16 KB freed for the reverb. No other I2S/codec setting
   changed.
2. `firmware/main/dsp/audio_pipeline.c:134-146` — `reverb_t *rb = reverb_new();`
   at line 145 and its `reverb did not start (memory?); staying dry` log at line
   146 were moved from before `if (s_in) {` to immediately after the `ps_new()`
   block, so the engine allocates first. The ring is unchanged (12288 uint16 =
   24 KB, internal RAM) and the dry fallback is untouched: `reverb_process` is
   NULL-safe, and `bool tone = ps == NULL;` at line 147 plus everything below it
   are unchanged. The rationale comment was rewritten to describe the new order
   (aliased engine ~102 KB + 16 KB DMA saving now leaves room for both) and to
   record that ring-first was only needed while the ring was 32 KB.

### Memory arithmetic

The DMA descriptors are internal, DMA-capable allocations, so halving their
count frees internal RAM at boot:

```
DMA saving:  8 x 1024 frames x 4 B/frame (stereo int16) = 32768 B
             4 x 1024 frames x 4 B/frame                 = 16384 B
             freed                                      = 16384 B (16 KB)

Baseline at the engine decision point (last on-target capture):
             internal free 146623 B, largest block 77824 B
After descriptor halving (arithmetic; no new boot capture here):
             internal free ~162007 B, largest block ~94208 B

Engine (n4096, k8, 2ch, frame_work aliased into fftbuf):  ~102612 B (~102.4 KB)
  largest single ask: 16384 B (fftbuf / ola)
Reverb ring: 12288 x uint16 = 24576 B (24 KB) + hot struct/headers ~64 B

Engine-first:
  162007 - 102612 = 59395 B left for the reverb
  reverb ~24640 B fits -> ~34755 B (~34 KB) total headroom
  16384 B engine ask fits the ~94208 B largest block
Combined need: 102612 + 24640 = 127252 B < 162007 B
```

Ring-first would now also fit in total, but engine-first is restored so the
engine's ~102 KB of internal allocations — and in particular `mag_old` — can
never be starved of a contiguous block; a reverb failure stays a logged,
non-fatal dry fallback.

### Covering tests and build (commands + output)

```
$ tools/tests/run_all.sh
...
ps alias: pitch-0 fnv = 7ab19df47ee9ada3 (pre-change 7ab19df47ee9ada3)
ps alias: +12 peak = 198 (pre-change 198)
reverb geometry: ring = 12288, last slot = 12044, smear last = 94, lfo tap last = 3661/3750
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1024, differing 1023
reverb gain: peak = 0.978135, max step = 0.038368
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 161 passed, 0 failed
ALL PASSED
SUITE_EXIT:0

$ tools/idf.sh build
Generated .../firmware/build/yotwo.bin
yotwo.bin binary size 0x6b500 bytes. Smallest app partition is 0x3c0000 bytes. 0x354b00 bytes (89%) free.
Project build complete.
BUILD_EXIT:0        # warning/error grep count = 0
```

161/161 host checks and golden correlation 0.940134 are unchanged from round
7. No host assertion can observe on-target heap layout (both allocators are
plain `malloc` on the host), so the proof rests on the arithmetic above plus the
controller's boot capture. The pre-existing uncommitted edits to the plan and
spec files were left untouched; `tools/backup.sh` untouched.

### Controller on-target checks (required to close this fix)

1. App-only flash at `0x10000` (AGENTS.md: manual EN/RST bootloader entry,
   never adapter 3.3 V/5 V, `--before no_reset --after no_reset`). The second
   boot MUST show `engine: paulstretch n4096 k8 d4` (NOT `engine: tone`, no
   `mag_old alloc failed` / `paulstretch did not start (memory?)`) and MUST NOT
   show `reverb did not start (memory?); staying dry`.
2. Listen once at stretch 1× with reverb on (amount 1): reverb audible, no
   micro-dropouts, no post-drop level spikes, and the UI stays responsive while
   turning knobs.
3. Confirm the 10 s stats lines still show underruns 0 with no new
   underruns and no task_wdt/reset.

No hardware was flashed by this fix round.

## Fix round 9 — `RB_WET_SCALE 0.6` from the controller's on-target RMS diagnostic

**Status.** Code, host tests and build complete; no hardware flashed. Only
`firmware/main/dsp/reverb.c` (`RB_WET_SCALE` + its comment) and
`tools/tests/dsp_test_main.c` (`test_reverb_gain`) changed. Rounds 1/2/5/7/8
stay intact: AP1 smear tap + static assert, 24 KB internal ring with the 3/4
delay geometry and exact non-power-of-two wrap, pack-aware `frame_work` alias,
engine-first allocation, 4 I2S DMA descriptors, amount-0 true bypass and
clear-on-reengage, FTZ/DAZ, R68's yield, 150 ms gate, SCRB/PITC. The engine and
UI were not touched.

### On-target RMS evidence (controller, 1× stretch, reverb on)

Temporary per-block RMS logging in `audio_pipeline.c` (controller instrumentation,
uncommitted, left untouched and excluded from this commit):

- amount 0.00: avg RMS 0.03523, min 0.01261, max 0.06141
- amount 1.00: avg RMS ~0.010, min ~0.003, max ~0.030, with 52 `diag DIP`
  events at 2-4/s (RMS dropping >50% below a moving reference) — the owner's
  "micro drops in volume with spikes after restoring level, 3-5/second".
- Owner: 100% wet is ~40% quieter than dry.

Full wet / dry ≈ 0.010 / 0.03523 ≈ 0.28. The relative variation is inherent to
the engine's grains and is audible mainly because the wet path is far too
quiet. Round 2's 0.18 was calibrated with a coherent 440 Hz sine that this
allpass network boosts ~5.5×; broadband/granular engine output is not boosted,
so the same trim leaves full wet at ~29% of dry. `0.18 × (0.03523 / 0.010) ≈
0.63`, so 0.6 puts full wet near unity for real material.

### Change

- `firmware/main/dsp/reverb.c:84-95` — `RB_WET_SCALE 0.18f` → `0.6f`. The
  comment now records that 0.18 was sine-specific and that 0.6 is set from the
  owner's on-target broadband RMS measurement. The scale is still applied
  **only at the final mix** (`wet_l`/`wet_r` after each loop's delay write);
  `RB_OUT 2.0f`, `RB_KRT 0.6f` and all loop constants are unchanged, so loop
  character, RT60 and amount-0 bit-identical bypass are preserved.
- `tools/tests/dsp_test_main.c` — `test_reverb_gain()` now uses deterministic
  LCG noise through a mild one-pole lowpass (0.15 × filtered noise, L/R
  decorrelated, ~0.04 RMS like the engine) and asserts: output peak < 1.2
  (pipeline clean range before ×0.5), full-wet/input RMS ratio in 1/1.5..1.5,
  and no output sample step above 3× the input's own worst step. A separate
  256-block coherent-sine pass asserts only that every sample is finite; the
  old ≤1.1 sine peak bound is removed because a pure sine is pathological for
  this network.

### Verification (commands + output)

RED — new broadband assertions with the old 0.18 trim:
```
$ tools/tests/dsp_units.sh
reverb gain: in rms 0.03991, out rms 0.00962, ratio 0.241, peak 0.04947, in step 0.09564, out step 0.02711
FAIL: full wet RMS is unity-ish for broadband engine material (1/1.5..1.5)
dsp units: 162 passed, 1 failed
```
The 0.241 host ratio matches the on-target ~0.28, confirming the cause.

GREEN — 0.6 applied:
```
$ tools/tests/dsp_units.sh
reverb gain: in rms 0.03991, out rms 0.03206, ratio 0.803, peak 0.16491, in step 0.09564, out step 0.09035
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 163 passed, 0 failed
EXIT:0

$ tools/tests/run_all.sh
reverb gain: in rms 0.03991, out rms 0.03206, ratio 0.803, peak 0.16491, in step 0.09564, out step 0.09035
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 163 passed, 0 failed
ALL PASSED
SUITE_EXIT:0

$ tools/idf.sh build
Generated .../firmware/build/yotwo.bin
yotwo.bin binary size 0x6b760 bytes. Smallest app partition is 0x3c0000 bytes. 0x3548a0 bytes (89%) free.
Project build complete.
BUILD_EXIT:0        # warning/error grep count = 0
```
161 → 163 checks (one new RMS-ratio assertion, one sine-finiteness assertion;
the old sine peak/step checks were replaced). Golden correlation unchanged at
0.940134. The build was of the working tree including the controller's
temporary diagnostic block, which is deliberately not part of the commit; the
size difference from round 8's 0x6b500 is that instrumentation. The
pre-existing uncommitted plan/spec edits and `tools/backup.sh` were untouched.

### Controller on-target checks (required to close this fix)

1. App-only flash at `0x10000` (AGENTS.md: manual EN/RST bootloader entry,
   never adapter 3.3 V/5 V, `--before no_reset --after no_reset`). The second
   boot MUST still show `engine: paulstretch n4096 k8 d4` (NOT `engine: tone`,
   no allocation-failure lines) and MUST NOT show
   `reverb did not start (memory?); staying dry`.
2. At stretch 1× with reverb on, the `diag rms` line at amount 1.00 should now
   be close to the amount 0.00 baseline (~0.035 vs ~0.010 before), i.e. 1× wet
   level comparable to dry, without full-scale clipping or crackle.
3. The `diag DIP` events should be substantially reduced from the 52 events
   logged with 0.18 (the level variation is inherent to the grains; the point
   is that it is no longer amplified by a ~3.5× too-quiet wet path). Listen at
   amount 0 / 0.3 / 1, live and frozen, with the pitch shifter on and off;
   10 s stats lines must still show underruns 0 and no task_wdt/reset.

No hardware was flashed by this fix round.

## Fix round 10 — final memory balance: LUT 256 + output ring 512 (engine + reverb coexist)

**Status.** Code, host tests and build complete; no hardware was flashed here. The
controller restored `dma_desc_num = 8` locally before dispatch and I kept it at 8
(the 8-descriptor / 32 KB internal DMA buffer is required for clean audio — the
owner heard micro-dropouts at 4 descriptors even with reverb OFF). This round
funds the 24 KB reverb ring from two other internal allocations instead: the
phase LUT and the output ring. No DSP maths, coefficients, ring geometry, LFOs,
wet scale, amount-0 bypass/clear edge, pack-aware `frame_work` alias, engine-first
order, FTZ/DAZ, R68's once-per-second yield, 150 ms gate, SCRB/PITC or
`tools/backup.sh` were touched. The fill/drain loop and `HIGH_WATER = OUT_FRAMES/2`
logic are unchanged (`HIGH_WATER` is now 256 automatically).

### Exact changes (file:line)

1. `firmware/main/dsp/ps.c:21-25` — `PS_LUT 512` → **256** at line 23. The comment
   now records that R36 reasoned 1024 was inaudible, 512 (0.7 deg) and now 256
   (2*pi/256 ~ 1.4 deg) are further halvings of an inaudible quantisation error,
   that this frees 256 x 2 floats = **2048 B** of internal RAM for the reverb ring,
   and that the table must stay a power of two because the phase index wraps with
   `(PS_LUT - 1)` (`ps.c:404`).
2. `firmware/main/dsp/audio_pipeline.c:24-29` — `OUT_FRAMES 1024` → **512** at line
   29 (float stereo, ~11.6 ms). The comment now states that the 8-descriptor
   185 ms DMA buffer still dominates jitter cushion, that the step cost is ~2-3 ms,
   and that halving frees **4096 B** of internal RAM for the reverb; the stale
   "~129 KB engine ask" was replaced by the actual ~102 KB after the alias.
   `HIGH_WATER` (line 37) stays `OUT_FRAMES/2` = 256; `ring_new(OUT_FRAMES, 8, ...)`
   (line 94) and the fill/drain loop (line 159) are untouched.
3. `firmware/main/hardware/board.c:140-149` — the controller's local
   `dma_desc_num = 8` is kept at line 149. The comment now states the real cushion
   (8 x 1024 = 8192 frames ~ 185 ms), records that 4 descriptors (93 ms) caused
   owner-heard micro-dropouts even with reverb OFF, and that the 32 KB internal
   DMA allocation is therefore non-negotiable; the reverb is funded by the two
   reductions above instead.
4. `tools/tests/dsp_test_main.c:794-801` — the `test_ps_alias_engine` bit-exact
   pitch-0 FNV baseline was re-captured `7ab19df47ee9ada3` → `7dd3c6a3772f4f97`
   and the assertion/comment updated (LUT-256 baseline). This is not a weakened
   assertion: the smaller LUT changes which random phase index is drawn (`(r>>1) &
   (PS_LUT-1)`), so the bit-exact output legitimately changes; the hash still pins
   the current pitch-0 path against any future alias/remap/phase regression. The
   assertion is still a strict equality, and the +12 peak guard is unchanged.

### Memory arithmetic

LUT saving = (512 - 256) x 2 floats x 4 B = 2048 B (2 KB); output-ring saving =
(1024 - 512) frames x 2 floats x 4 B = 4096 B (4 KB); total freed = **6144 B (6 KB)**.

```
engine after frame_work alias (n4096, k8, 2ch):  ~102612 B (~102.4 KB)
  - phase LUT 512 -> 256                          -  2048 B
  - OUT_FRAMES 1024 -> 512                        -  4096 B
new engine + output-ring ask:                     ~  96468 B (~96.4 KB)
reverb: 12288 x uint16 = 24576 B + struct/headers ~    64 B (~24 KB)
combined need:                                    ~ 121108 B
internal free at engine point (on-target, 8 desc): 147139 B
left over:                                        ~  26031 B (~26 KB)
```

Largest internal block on target is 77824 B; the engine's largest single ask is
16384 B (fftbuf / ola) and the ring needs one contiguous 24576 B block — both fit
comfortably. Engine-first order is kept so `mag_old` and the engine's other
contiguous blocks can never be starved; a reverb failure remains a logged,
non-fatal dry fallback.

### Covering tests and build (commands + output)

RED — before the FNV baseline was re-captured (the only failure):
```
$ tools/tests/run_all.sh
ps alias: pitch-0 fnv = 7dd3c6a3772f4f97 (pre-change 7ab19df47ee9ada3)
FAIL: pitch 0 output is bit-identical to the pre-change engine
ps alias: +12 peak = 201 (pre-change 198)
ps golden: wcount = 656, mean band corr = 0.948477
dsp units: 162 passed, 1 failed
SOME FAILED
```

GREEN — final, both edits plus the re-captured baseline:
```
$ tools/tests/run_all.sh
small units: 4 passed, 0 failed
ps pitch: +12 peak = 201 (want ~200)
ps pitch: -12 peak = 50 (want ~50)
ps pitch: non-frozen +12 peak = 202 (want ~200)
ps alias: pitch-0 fnv = 7dd3c6a3772f4f97 (LUT-256 baseline 7dd3c6a3772f4f97)
ps alias: +12 peak = 201 (pre-change 198)
reverb geometry: ring = 12288, last slot = 12044, smear last = 94, lfo tap last = 3661/3750
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1024, differing 1021
reverb gain: in rms 0.03991, out rms 0.03206, ratio 0.803, peak 0.16491, in step 0.09564, out step 0.09035
ps golden: wcount = 656, mean band corr = 0.948477
dsp units: 163 passed, 0 failed
ALL PASSED

$ tools/idf.sh build
yotwo.bin binary size 0x6b4f0 bytes. Smallest app partition is 0x3c0000 bytes. 0x354b10 bytes (89%) free.
Project build complete.
BUILD_EXIT:0        # forced full recompile; warning/error grep count = 0
```

163/163 host checks green. Pitch tests all still pass (+12 = 201, -12 = 50,
non-frozen +12 = 202, rebuilt +12 = 101, alias +12 = 201). The golden band
correlation moved from 0.940134 to 0.948477 — the band-envelope test is
phase-randomisation-tolerant (> 0.85) and the new value is slightly higher, not
a regression; the change is the expected consequence of drawing different random
phase indices from the smaller table. Pre-existing uncommitted plan/spec edits
and `tools/backup.sh` were left untouched.

### Controller on-target checks (reported by controller; closing this fix)

1. Second-boot capture shows BOTH `engine: paulstretch n4096 k8 d4` (no `engine:
   tone`, no `paulstretch did not start (memory?)`) and NO `reverb did not start
   (memory?); staying dry` line.
2. `chan_cfg.dma_desc_num = 8` confirmed retained in the flashed build (the
   185 ms / 32 KB DMA cushion); the reverb ring is the 24 KB internal one.
3. At stretch 1x, reverb OFF is clean (no micro-dropouts) and reverb ON is
   audible; no task_wdt/reset and 10 s stats show underruns 0.

No hardware was flashed by this fix round.

## Fix round 11 — fill the output ring to a full BLOCK, not to the old watermark

**Finding (Important, review of `8de98c3`).** Reducing `OUT_FRAMES` 1024→512 makes
the output ring capacity (512) equal `BLOCK` (512), and the fill watermark
`OUT_FRAMES - HIGH_WATER` becomes 256. The window knob exposes 2048, whose engine
hop is 2048/8 = 256 frames. One hop fills the ring to only 256; the fill loop then
exits (`space = 256`, not `> 256`) and `ring_read(s_out, block, BLOCK=512)` at
:302 returns 256 < 512 → every block is counted as an underrun and the entire
block is memset to silence. Before this diff (`OUT_FRAMES=1024`) two 256-frame
hops filled 512 and the read succeeded. Net: window 2048 now produces continuous
silence, a reachable UI setting.

**Exact change — `firmware/main/dsp/audio_pipeline.c` only.**
- Removed `#define HIGH_WATER (OUT_FRAMES / 2)` (old line 36). No firmware or host
  test references it now; older plans/reports keep their historical text.
- Fill loop (old lines 157-158):
  ```c
  // Keep the output ring above its watermark, then emit one block to the I2S.
  while (ring_space(s_out) > OUT_FRAMES - HIGH_WATER) {
  ```
  became:
  ```c
  // Queue a full BLOCK before emitting one to the I2S. The old watermark
  // test stopped after a single n2048 hop (256 frames), one short of the
  // BLOCK read, so window 2048 counted every block as an underrun and
  // silenced it. Fill until BLOCK is actually available instead. The
  // space guard still keeps a step wider than the free space from writing
  // a partial hop; tone/pause write BLOCK directly, hence the guard uses
  // BLOCK while tone (ps may be NULL there).
  while (ring_count(s_out) < BLOCK && ring_space(s_out) >= (tone ? BLOCK : ps_hop(ps))) {
  ```
  `tone` (not `ps == NULL`) is the guard authority deliberately: on the
  "engine lost; tone until reboot" rollback `ps` can remain a dangling freed
  pointer, so `tone ? BLOCK : ps_hop(ps)` avoids dereferencing it while giving the
  correct guard in both modes. The hop is read inside the condition, so a window
  rebuild that changes the hop mid-loop is picked up on the next iteration.

**Window-2048 reasoning.** `WINDOW[] = {2048, 4096, 8192}` in `ui.c`; with k=8 the
engine hop is `n/8`. At n=2048 the hop is 256 — exactly half of `BLOCK`/ring
capacity. The old condition exited once `ring_space <= 256`, i.e. after one hop,
leaving `ring_count == 256`; `ring_read(BLOCK)` then returned 256, so every write
was an underrun and a full block of silence (continuous silence at that setting).
With the new condition: n=2048 (hop 256) enters at count 0/space 512, writes 256
(count 256/space 256), re-tests `256 < 512 && 256 >= 256` → enters again, writes
256 (count 512/space 0), exits on `512 < 512 == false`, and the 512-frame read
succeeds — two hops per block, as before `OUT_FRAMES` was halved. n=4096 (hop
512) does one iteration to reach 512. Tone and pause write `BLOCK` directly and
exit after one iteration. The `ring_space >= hop` guard is retained so a step
wider than the free space cannot write a partial hop (`ring_write` would clamp).

**Everything else untouched.** `OUT_FRAMES` stays 512 (the 4 KB saving is kept);
8 DMA descriptors, `PS_LUT` 256, engine-first allocation, the 24 KB reverb ring
and its round 1/2/5/7/9/11 fixes, gain staging/tanh clip, read/write code, R68's
once-per-second yield, FTZ/DAZ, the 150 ms gate, SCRB/PITC and `tools/backup.sh`
are unchanged. The pre-existing uncommitted plan/spec edits were left alone.

### Verification (commands + output)

```
$ tools/tests/run_all.sh
...
ps alias: pitch-0 fnv = 7dd3c6a3772f4f97 (LUT-256 baseline 7dd3c6a3772f4f97)
ps alias: +12 peak = 201 (pre-change 198)
reverb geometry: ring = 12288, last slot = 12044, smear last = 94, lfo tap last = 3661/3750
reverb: ghost on re-engage = 0
reverb: tail after 2 s = 0
reverb: mix between 1024/1024, strict 1024, differing 1021
reverb gain: in rms 0.03991, out rms 0.03206, ratio 0.803, peak 0.16491, in step 0.09564, out step 0.09035
ps golden: wcount = 656, mean band corr = 0.948477
dsp units: 163 passed, 0 failed
ALL PASSED
SUITE_EXIT:0

$ tools/idf.sh build
[4/9] Building C object esp-idf/main/CMakeFiles/__idf_main.dir/dsp/audio_pipeline.c.obj
...
Generated /home/schrab/Projects/yotwo/firmware/build/yotwo.bin
yotwo.bin binary size 0x6b4e0 bytes. Smallest app partition is 0x3c0000 bytes. 0x354b20 bytes (89%) free.
Project build complete.
BUILD_EXIT:0        # warning/error grep count = 0
```

163/163 host checks green; golden correlation unchanged at 0.948477. No host
assertion can observe the target-only fill loop (host builds exclude
`audio_pipeline.c`), so the proof is the trace above plus the controller's
on-target listen.

### Controller on-target checks (required to close this fix)

1. App-only flash at `0x10000` (AGENTS.md: manual EN/RST bootloader entry, never
   adapter 3.3 V/5 V, `--before no_reset --after no_reset`). Second boot MUST show
   `engine: paulstretch n4096 k8 d4` (NOT `engine: tone`) and MUST NOT show
   `reverb did not start (memory?); staying dry`.
2. Turn the window knob to **2048**: it MUST produce sound, not continuous
   silence; 10 s stats lines should show underruns 0 (no per-block underrun
   storm). Return to 4096/8192 and confirm no regression.
3. At stretch 1×, reverb OFF is clean (no micro-dropouts) and reverb ON is
   audible; no task_wdt/reset.

No hardware was flashed by this fix round.

**Out-of-scope observation.** The third window, 8192, has a 1024-frame hop, which
cannot fit in the 512-frame output ring; with the required
`ring_space >= hop` guard that setting stays silent. It is unchanged by this fix
and already known not to fit internal RAM on target (R36/R67), so the rebuild
rolls back to 4096 before the loop can see it. Supporting 8192 would need a
multi-block hop write/read redesign and is deferred, not attempted here.
