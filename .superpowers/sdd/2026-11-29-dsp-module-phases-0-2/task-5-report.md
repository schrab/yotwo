# Task 5 report — WAV parser (`dsp/wav`) + host tests

Commit: `737775f` "dsp: WAV header parser, desktop-tested (PCM16 mono/stereo only)" (pushed to origin main, 4822c08..737775f). Implemented directly by the implementer per the controller's instruction (no subagents).

## TDD evidence

### RED (Step 2) — tests transcribed verbatim, wav.h/wav.c absent

Command: `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh`

```
tools/tests/dsp_test_main.c:11:10: fatal error: wav.h: No such file or directory
   11 | #include "wav.h"
      |          ^~~~~~~
compilation terminated.
cc1: fatal error: firmware/main/dsp/wav.c: No such file or directory
compilation terminated.
exit=1
```

Exactly the failure the brief's Step 2 predicts (`wav.h: No such file`).

### Verbatim brief implementation run (defect evidence)

With the brief's `wav.h`/`wav.c` transcribed word-for-word and the brief's tests verbatim:

```
FAIL: its fields
FAIL: data offset skips the LIST
FAIL: float wavs are refused
FAIL: 24-bit wavs are refused
FAIL: >2 channels refused
FAIL: rate out of range refused
dsp units: 20 passed, 6 failed
exit=1
```

The brief's own test/impl pair cannot go green — five distinct defects, all fixed with recorded rulings (R20–R24, appended to progress.md). See "Rulings" below.

### GREEN (Step 4) — after the recorded fixes

Command: `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh`

```
dsp units: 28 passed, 0 failed
exit=0
```

28 checks = ring 8 (untouched) + R19 clip tests 7 + wav 13.

R19 clip results (new `test_ring_clips()`, all passing):
- `write past capacity returns capacity` — ring_write(r, in, 10) into an empty 8-frame ring returns 8
- `count sits at capacity` — ring_count == 8 && ring_space == 0
- `drain to three` — ring_read(r, out, 5) returns 5 (normal read, count 8 → 3)
- `three frames remain` — ring_count == 3
- `read past count returns count` — ring_read(r, out, 5) from a ring holding 3 returns 3
- `clipped frames kept order` — bytes match in+20 (frames 5–7 intact through the clip)
- `drained ring is empty` — ring_count == 0

Full desktop suite: `tools/tests/run_all.sh` → `small units: 4 passed, 0 failed` / `dsp units: 28 passed, 0 failed` / `ALL PASSED`.

## Files changed (commit 737775f)

- `/home/ubuntu/yotwo/firmware/main/dsp/wav.h` — new, verbatim from the brief.
- `/home/ubuntu/yotwo/firmware/main/dsp/wav.c` — new, brief structure + recorded fixes R20–R24 (see below).
- `/home/ubuntu/yotwo/tools/tests/dsp_test_main.c` — brief's `#include "wav.h"`, `put32/put16/build_wav/test_wav` verbatim; `test_wav();` added to `main()`; new `test_ring_clips()` (R19) + its `main()` call; one one-word test correction (R21) and one new pinned CHECK pair (R24).
- `/home/ubuntu/yotwo/tools/tests/dsp_units.sh` — `firmware/main/dsp/wav.c` added to the compile line (comment already listed wav).
- `/home/ubuntu/yotwo/docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` — Task 5's five checkboxes ticked (same commit, per dispatch).

Existing plan checks untouched: `git diff` on dsp_test_main.c is 84 insertions / 1 deletion, the deletion being the R21 rate-line constant.

## Build result

`tools/idf.sh build` → `Project build complete.` yotwo.bin 0x5f540 bytes, smallest app partition 0x3c0000, 90% free. wav.c compiles clean on target (it is in the dsp source dir).

## Rulings (recorded in progress.md as R20–R24; deviations from the brief, each forced by its evidence)

- **R20 — data_off semantic (CARRY INTO TASK 8).** The brief's impl wrote `data_at = (long)(p + 8)` (payload start: 44/66) but the brief's tests expect 36/58 — the data chunk's own offset — and wav.h's doc says "byte offset of the data chunk". Tests + doc (2 of 3 plan artifacts) win; impl records `(long)p`. CONSEQUENCE: Task 8's `fseek(f, wi.data_off, SEEK_SET)` (initial seek and the loop-wrap seek, plan ~1669/~1697) must become `wi.data_off + 8` — as written it would stream the 8 "data"+size bytes as audio (click every loop). Rule before dispatching Task 8.
- **R21 — rate test constant.** Brief's check expected `WAV_ERR_FORMAT` for rate 192000; the impl returns `WAV_ERR_RATE` (wav.h's enum documents RATE for exactly this; returning FORMAT would make RATE dead). Test constant changed to `WAV_ERR_RATE` (R3-style test-constant fix). One word.
- **R22 — RIFF-size bound on the walk.** The four refuse checks pass `len = n` (4095) over a rebuilt 144-byte wav; the verbatim walk ran into uninitialized stack bytes past the RIFF structure, so verdicts depended on leftover stack garbage (that is why the verbatim run failed six checks, including both positive ones). The walk is now bounded by the declared RIFF size (`end = min(len, 8 + riff)`); trailing buffer junk can no longer decide, and the size comparison is written overflow-safe for the 32-bit target (`sz > end - p - 8`, plus a uint64 riff_end whose cast is guarded by the comparison).
- **R23 — fmt audio-format tag must be 1.** The verbatim impl never read the tag, so "float wavs are refused" was unpassable (tag=3 with bits=16 parsed OK). The fmt branch now returns `WAV_ERR_FORMAT` unless the tag is 1 (PCM). Watch item: WAVE_FORMAT_EXTENSIBLE (0xFFFE) PCM files are also refused; extend later if real SD files use it.
- **R24 — data chunk may run past the buffered prefix.** Verbatim code returned `WAV_ERR_TRUNCATED` whenever the data chunk's declared size exceeded the buffer — i.e. it refused every real file, contradicting the interface line "Task 8 parses its first 64 KB through this" (Task 8's feeder logs `not playable` on any non-OK). Now a cut data chunk records data_at/data_sz and stops the walk (OK); a cut non-data chunk still returns TRUNCATED (the "truncated header" test pins that). Pinned by a new CHECK: 200000-byte data chunk parsed from a 512-byte buffer → OK, data_off 36, data_len 200000.

## Self-review findings / watch items

- R19's third clause (move the `ring_count <= 8` check inside the LCG loop) was NOT applied: the dispatch said "keep the plan's existing checks untouched" and listed only (a)+(b). The post-loop check remains vacuous as written; the new explicit clip tests carry the coverage. If the reviewer disagrees, it is a two-line follow-up.
- Deferred: `data_len` is `long`; on the 32-bit target a data chunk > 2 GB wraps negative (`(long)sz`). Host tests are unaffected (64-bit long). Task 8 should refuse or clamp if such files can occur.
- The refuse checks still pass `len = n` over a shorter rebuilt wav; with R22's RIFF bound this is now deterministic (and arguably tests exactly the "trailing junk must not matter" property).
- `python`/`python3` not needed this task; `~/bin` is empty (the brief's `PATH="$HOME/bin:$PATH"` prefix is harmless).
- progress.md updated outside the commit (git-ignored scratch), per the ledger convention.
