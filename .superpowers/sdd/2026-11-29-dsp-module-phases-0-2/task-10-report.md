# Task 10 report — paulstretch core b: analysis, synthesis, energy test

**Status:** complete. Commit `84eab25` ("dsp: paulstretch analysis/synthesis
(window-FFT-mags, phase LUT, IFFT, OLA), energy-tested"), pushed to `origin/main`
(`a084edc..84eab25`). All seven Task 10 checkboxes ticked in the plan in the same
commit. Working tree clean afterwards.

## TDD evidence

**RED** (test appended, accessors added so the test links, engine still the
Task 9 silence stub):

```
ps energy: rms_out = 0.000000
FAIL: stretched noise keeps its level
FAIL: the drone's energy concentrates near 110 Hz
dsp units: 57 passed, 2 failed
```

The level failure is deterministic (the stub emits zeros). The drone failure in
RED reads the never-analysed magnitude buffer; it goes green with the real
analysis.

**GREEN** (brief's analysis + synthesis implemented verbatim, then the
controller-sanctioned test correction applied — see "Controller ruling" below):

```
ps energy: rms_out = 0.034861
dsp units: 59 passed, 0 failed
```

Measured values from the green run:
- `rms_out = 0.034861` (bounds 0.028–0.043). Closed form for the brief's exact
  algorithm: input RMS 0.11547 (uniform ±0.2) × sqrt(35/(48k)) at k=8 =
  0.11547 × 0.30191 = 0.034865 — agreement within 0.01%. An independent numpy
  simulation of the algorithm written before implementation gave 0.0351.
- Drone concentration: `near > 4·far/(bins−7)` passes (110 Hz sine's mags
  concentrate at bins 8–13, bin 10.2 as designed).

## Files changed

- `firmware/main/dsp/ps.c` — analysis block (last n samples, Hann window,
  fft_forward, magnitude rotation with DC in bin 0 / Nyquist in bin n/2),
  synthesis block (blend when decim>1 using `ch->d` BEFORE the decrement per
  W1 → random phases via the PS_LUT LUT → fft_inverse → win² × 8/(3k) → OLA →
  emit hop), the three accessors, ps_set_stretch NaN guard
  (`(s >= 1.0f) ? s : 1.0f`), and zero-init of `mag_new`/`mag_old` in ps_new
  (see "Beyond-brief additions" below).
- `firmware/main/dsp/ps.h` — accessor declarations with the R7-honest layout
  doc (n/2+1 bins, bin 0 = DC, bin n/2 = Nyquist, explicitly NOT fft.h's packed
  half-spectrum, no feat_extract claim; buffer "holds no analysed frame until
  the first ps_step" instead of the false "NULL before the first analysis" —
  ps_new allocates the buffers, so they are never NULL); `release(NULL)` no-op
  note on ps_alloc_t.
- `tools/tests/dsp_test_main.c` — `test_ps_energy()` appended + call in main(),
  with the controller-approved correction to the RMS line and bounds (below).
- `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` — Task 10's
  seven checkboxes ticked.

## Controller ruling (blocking issue found and escalated mid-task)

The brief's level test cannot pass via any engine fix. Implemented verbatim,
the engine measured `rms_out = 0.788818` — the test divides its power sum
(`hop·2 = 1024` samples per hop × 200 hops = 204,800 values) by
`measured·2 = 400`, a 512x units error (formula is only correct for hop = 1).
Even a perfect unity-level engine would report 2.61 (0.1155 × √512) against
the 0.29 upper bound; the bounds are ±45% around the author's believed "RMS
0.2" input (geometric centre 0.2014), while the LCG's uniform ±0.2 actually
has RMS 0.1155. Verified three ways (C engine 0.034865 true RMS, numpy sim
0.0351, closed form 0.034865) that the verbatim engine matches its
specification before escalating. Escalated via AskUserQuestion; the controller
ruled: **fix the test divisor and recenter bounds honestly; keep the engine
brief-verbatim** (chosen option: "Fix test divisor + honest bounds").

Applied: `rms_out = sqrt(p_out / (measured * hop * 2))` with `hop` hoisted via
`ps_hop(ps)`, bounds (0.028, 0.043), CHECK renamed to "stretched noise keeps
its predicted level", comment stating the sqrt(35/(48k)) ≈ 0.30 physics. The
bounds are tight around the measured value (±23%) — not loosened; the old
(0.14, 0.29) demanded an output 4–8x louder than any correct implementation
of the plan's own algorithm can produce.

## Verification

- `tools/tests/dsp_units.sh`: 59 passed, 0 failed.
- `tools/tests/run_all.sh`: ALL PASSED (small units 4/4, dsp units 59/59).
- `tools/idf.sh build`: project build complete, yotwo.bin 0x679c0 bytes,
  89% of the smallest app partition free.
- Note: the environment's ESP-IDF is at `~/esp/v5.5.6` (AGENTS.md says v5.5.2
  per docs/building.md); the build used what `tools/idf.sh` resolved. Same as
  prior tasks' builds in this clone.

## Beyond-brief additions (all disclosed)

1. **Test correction** — controller-approved (above): divisor + bounds + CHECK
   name + comment; plus a `printf("ps energy: rms_out = %f\n", ...)` diagnostic
   line kept in the suite for future tasks tuning this engine.
2. **mag buffer zero-init in ps_new** — with the brief's three-buffer rotation,
   `mag_old` is never NULL (it only looks NULL after a rotation if the
   buffers started NULL, which crashes the *second* analysis instead), so the
   brief's `ch->mag_old == NULL` blend guard is defensive dead code. Without
   zero-init, the first `decim−1` hops after a cold start blend malloc garbage
   magnitudes → huge/NaN samples. Two memsets in ps_new make the blend read
   zeros until real frames exist. Invisible to Task 10 (decim = 1 never
   blends); protects Task 12's D=4 path.
3. **ps.h ps_mags doc** — replaced the brief's false "NULL before the first
   analysis" clause with the true "valid memory from ps_new but holds no
   analysed frame until the first ps_step" (R7's honesty spirit; the layout
   and no-feat_extract-claim requirements are met as ruled). The ps.c struct
   comment still says "NULL until analysed" from Task 9 — left untouched
   (Task 9's line, cosmetic only); flag for a later doc pass.

## Self-review findings

- W1 preserved: the blend reads `ch->d` before the decrement; at the analysis
  hop w = 0 so the previous frame plays and the fresh one ages in. Not touched.
- Watch item 4 (per-channel `return 0` at `hist_w < n`) left in place; both new
  tests exercise it (the first `ps_input_needed` → feed cycle) with no
  desynchronisation observed.
- The ps.c synthesis comment ("...the COLA constant alone gives unity") is the
  brief's own wording; it is unity only for correlated hops. The test comment
  now records the honest physics. Left as briefed for minimal deviation.
- Task 13 heads-up: its numpy reference applies the synthesis window ONCE
  (`irfft(...) * w * (8/(3K))`) while Task 10's brief (implemented here) uses
  win². Different total windowing (2 vs 3 factors) — the golden test's
  band-envelope Pearson is scale/tilt-tolerant so it will likely still pass,
  but the plan has an internal inconsistency worth knowing about when Task 13
  runs.
- progress.md was missing entries for Tasks 8–9 before this task; appended
  `Task 10: complete (commits a084edc..84eab25)` without backfilling.
