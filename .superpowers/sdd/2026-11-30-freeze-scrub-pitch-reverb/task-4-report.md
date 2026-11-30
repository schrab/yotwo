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
