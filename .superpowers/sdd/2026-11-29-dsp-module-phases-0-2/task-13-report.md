# Task 13 report — paulstretch core e: golden test against the numpy reference

**Status: complete.** Commit `4909e45` "dsp: golden test vs numpy paulstretch
reference (band-envelope correlation)", pushed to `origin/main`
(`39bda5e..4909e45`). Task 13's five plan checkboxes ticked in the same commit.

## What was built

- `tools/tests/gen_reference.py` — numpy implementation of the engine's exact
  algorithm (Hann analysis, K-fold OLA, random phases, stretch S), writing the
  two committed testdata files. Deterministic (seed 1234): regenerating in a
  clean directory reproduced both files bit-for-bit (same SHA-256).
- `tools/tests/testdata/in_stereo.f32`, `tools/tests/testdata/ref_out.f32` —
  committed so the golden test runs without numpy.
- `tools/tests/dsp_test_main.c` — `test_ps_golden()` (pearson, read_f32,
  envelope correlation), `main(int argc, char **argv)` +
  `test_ps_golden(argc > 1 ? argv[1] : "tools/tests/testdata")`.
- `tools/tests/dsp_units.sh` — last line passes
  `"$(dirname "$0")/testdata"` to the binary.
- `firmware/main/dsp/ps.c` — ride-along (sanctioned, from Task 12 review): the
  struct comment at the mag pointers is now the one-liner
  "mag_new zeroed until the first analysis, mag_old seeded there, mag_mix
  written before read". Comment only; no code change.
- Plan file: Task 13 checkboxes 1–5 ticked.

`features.h` and `math.h` were already included by dsp_test_main.c, so no
include changes were needed (the brief's snippet repeated them).

## TDD evidence (red → green, plus controls)

1. **Red (as first written per the brief):** `mean band corr = 0.703709` →
   FAIL against the 0.85 threshold.
2. **Debugging (reference/engine match checked first, per the task rules):**
   dumped the engine output to a file (temp harness in /tmp, not committed) and
   analysed both sides in numpy. Levels agree to 0.1% (mono rms engine 0.05055
   vs reference 0.05061); noise-only bands 10–15 correlate 0.975–0.993 raw; the
   decorrelation sits entirely in the tonal bands (110 Hz, 220.5 Hz tones and
   the 400→1000 Hz sweep: 0.25–0.83) with no consistent time lag. A numpy
   replication of the C measurement reproduced the C number exactly
   (0.7037084).
3. **Decisive seed control:** the numpy reference run against ITSELF with a
   different RNG seed (identical algorithm, only the random phases differ) gave
   raw mean corr **0.7246** with the same per-band pattern. Per-window tonal
   band energy is a phasor-sum draw over the K=8 overlapping frames
   (relative std ≈ 1/√8); the two implementations roll independent phases, so
   tonal bands decorrelate while noise bands share the input's noise
   realization. Conclusion: the engine matches the algorithm; the raw
   measurement cannot reach 0.85 for ANY correct implementation of this signal.
4. **Measurement fix, not threshold fix, not engine fix:** the envelope series
   are smoothed over time (centered box, ±7 windows = 15 windows ≈ 1.4 s,
   edge-truncated normalisation) before Pearson. The phasor draws are
   independent window-to-window; the shared band-energy trend (the 0.2 Hz LFO,
   the sweep) evolves over seconds, so smoothing keeps exactly what the
   algorithm fixes. Sweep of M: raw 0.704, M=5 0.866, M=9 0.915, M=15 0.945,
   M=21 0.959, M=33 0.974; longer envelope windows alone (8192/4096) only
   reach 0.789. Chose M=15: comfortable margin with modest smoothing.
5. **Green:** `ps golden: wcount = 656, mean band correlation = 0.944944` —
   73 passed, 0 failed.
6. **Controls through the real C binary** (argv[1] pointing at control dirs):
   - numpy seed-9999 reference (same algorithm): corr 0.9336, exit 0 — PASS,
     proving the margin is not tuned to one phase realization (spread
     engine-vs-ref 0.9449 vs seed pair 0.9336 ≈ 0.011).
   - numpy broken-hop reference (`pos += hop` instead of `N/(K·S)`): corr
     0.0029, exit 1 — FAIL. A real algorithm deviation (the class the brief
     warns about: window, OLA constant, hop accounting) collapses the score.
   - numpy w¹-synthesis reference (the brief's original pre-R33 line): corr
     0.9417, exit 0 — the band-envelope metric is insensitive to the w vs w²
     synthesis nuance (Pearson is per-band scale-invariant). R33 still stands:
     it is an algorithm-fidelity requirement on the reference ("same algorithm
     or the comparison compares cousins"), not something the metric enforces.

## Measured results

- **Mean band correlation (engine vs committed reference): 0.944944**
  (threshold 0.85, wcount 656 windows). Same-algorithm ceiling (numpy vs numpy,
  different seeds): 0.9336–0.9422 depending on pairing; broken-hop control:
  0.0029.

## Testdata

| file | bytes | frames | SHA-256 |
|---|---|---|---|
| in_stereo.f32 | 1,411,200 | 176,400 | 7cb5b5421e682076828558c73fac9be9b68c4ebc029a3c37ce784c00d4db2b28 |
| ref_out.f32 | 10,768,384 | 1,346,048 | 814d4bd4ab5611f1fd7d3482705183740b6281ebd5956674e3f93691525eedc3 |

Note: the plan estimated "~1.4 MB each"; ref_out.f32 is ~10.8 MB because S=8
stretches 8 s of input to ~61 s of reference output (1,346,048 frames). That is
what the brief's generator verbatim produces; committed as-is.

## Deviations from the brief (all recorded in-code as lowercase comments)

1. **R33 (mandatory):** the reference synthesises with
   `w[:, None] ** 2 * (8 / (3 * K))`, citing the engine's window² synthesis
   (`ps.c`: `fftbuf[i] *= win[i] * win[i] * gain`). Everything else in the
   generator is brief-verbatim.
2. **Generator mechanical fix:** the brief's generator cannot run — `ola` is
   1-D while the stereo synthesis frame is (N, 2), so `ola += y` raises
   ValueError. Fixed by making the OLA accumulator (N, 2) and the shift's
   zero-fill (hop, 2). Algorithm unchanged.
3. **Test heap arrays:** the brief's `double a[512], c[512]` stack arrays
   overflow at this testdata size — wcount = min(wa, wb) − 1 = 656 (ref_frames
   1,346,048/2048 − 1; engine produces 1,378,816 frames). Replaced with
   heap-allocated arrays sized wcount, with a comment.
4. **Envelope smoothing (the red→green fix):** centered ±7-window box average
   of both envelope series before Pearson, with a comment citing the seed
   control (~0.72 raw same-algorithm ceiling) and the broken-algorithm control
   (−0.06). Threshold, band structure, window/hop parameters and the engine are
   untouched.
5. Skipped the brief snippet's duplicate `#include <math.h>` (already included
   at the top of dsp_test_main.c) and added one diagnostic printf
   (`wcount`, mean corr) matching the file's existing printf style.

## Build and suite results

- `tools/tests/run_all.sh`: **ALL PASSED** (small units 4 passed 0 failed;
  dsp units 73 passed 0 failed, golden corr 0.944944).
- `tools/idf.sh build`: Project build complete — yotwo.bin 0x679c0 bytes,
  89% of the smallest app partition free. (ps.c change is comment-only; build
  behaviour unchanged.)
- Commit `4909e45` pushed to `origin/main`; working tree clean.
- `.superpowers/sdd/progress.md` updated (git-ignored scratch):
  `Task 13: complete (commits 39bda5e..4909e45)`.

## Self-review findings

- The C measurement reproduces the numpy measurement to 6 decimal places
  (0.703709 raw / 0.944944 smoothed), so the test computes what the analysis
  says it does.
- Memory: all heap allocations freed on every path; `ba`/`bb`/`a`/`c` sized by
  wcount; the envelope windows index within `produced`/`ref_frames` bounds
  (last window frame (wcount−1)·2048 + 4095 < min(produced, ref_frames) − 1).
- `got` grows by doubling to ~2M frames (~16 MB) — fine on the desktop; the
  target never runs this test.
- dsp_units.sh passes an absolute-ish testdata path; the binary's default
  ("tools/tests/testdata") works when run from the repo root, matching the
  brief.
- Concern for the record: the w¹ control passes the metric, so the golden test
  pins trend-level algorithm fidelity (hop accounting, windowing family, OLA
  structure) but not the exact analysis-synthesis windowing exponent. The R33
  ruling keeps the reference honest at the algorithm level; if a future task
  wants that nuance pinned too, a time-domain-agnostic but window-sensitive
  metric (e.g., correlating output-vs-input band-energy RATIOS per band, which
  are not scale-invariant) would do it.
