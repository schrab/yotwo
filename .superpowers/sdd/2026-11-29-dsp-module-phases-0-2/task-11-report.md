# Task 11 report: paulstretch core c — spread and tone parameters

Commit `314c0d6` — `dsp: paulstretch spread (spectral tilt) and tone (magnitude floor) parameters`,
pushed to `origin/main` (range `84eab25..314c0d6`). Task 11's three plan checkboxes
ticked in the same commit; `.superpowers/sdd/progress.md` appended (git-ignored scratch).

## TDD evidence

**RED** — after appending `test_ps_params()` to `tools/tests/dsp_test_main.c`
(spread half brief-verbatim, tone half rewritten per ruling R5) and adding the
`ps_set_spread` / `ps_set_tone` declarations to `firmware/main/dsp/ps.h`, the
suite failed to link:

```
$ tools/tests/dsp_units.sh
/usr/bin/ld: dsp_test_main.c:(.text+0x1f0f): undefined reference to `ps_set_spread'
/usr/bin/ld: dsp_test_main.c:(.text+0x1fc7): undefined reference to `ps_set_tone'
/usr/bin/ld: dsp_test_main.c:(.text+0x2134): undefined reference to `ps_set_tone'
collect2: error: ld returned 1 exit status
```

**GREEN** — after implementing in `firmware/main/dsp/ps.c`:

```
$ tools/tests/dsp_units.sh
ps energy: rms_out = 0.034861
ps params: spread ratio[0] = 0.255748, ratio[1] = 0.00436142
ps params: tone broadband power = 0.00519948 (tone 0) vs 0.00529383 (tone 0.5)
dsp units: 63 passed, 0 failed
```

## Measured values from the green run

- Spread: `ratio[0] / ratio[1] = 0.255748 / 0.00436142 ≈ 58.6` — far above the
  test's `> 4.0` threshold. spread 0.9 (downward tilt, R4) puts ~59x more
  low-band relative energy into the emitted audio than spread 0.1.
- Tone on silence: both engines measured output power `0` exactly
  (both `< 1e-12` checks pass) — the mean-relative floor is `tone × 0 = 0` on
  silence, so silence stays silent at any tone.
- Tone on broadband material: per-sample power `0.00519948` at tone 0 vs
  `0.00529383` at tone 0.5 — strictly greater (+1.8%), as the floor lifts the
  below-mean bins. Both engines share the same LCG input, stretch, config and
  rng seeds, so the only difference is the floor application.

## Files changed

- `firmware/main/dsp/ps.c` — struct gains shared `float *tilt`, per-channel
  `float *frame_work`, fields `float spread, tone`; `ps_new` initialises
  spread=0.5 / tone=0, allocates `tilt` (filled with 1.0f) and `frame_work` via
  `ps->mem.alloc` (PSRAM class) with NULL checks; `ps_free` releases both;
  `ps_set_spread` (R4-inverted tilt) and `ps_set_tone` bodies; synthesis path
  computes the tilted frame's mean, `floor_mag = tone × mean`, writes
  tilted+floored magnitudes into `ch->frame_work`, and the phase loop now reads
  `ch->frame_work[k]`.
- `firmware/main/dsp/ps.h` — added `ps_set_spread` / `ps_set_tone` declarations
  (they were not present from Task 9 despite the plan's claim; brief says add
  them there if not).
- `tools/tests/dsp_test_main.c` — appended `test_ps_params()`, call added to
  `main()` after `test_ps_energy()`.
- `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` — Task 11's
  three step checkboxes ticked.

## Controller rulings applied

1. **R4** — `ps_set_spread` uses `tilt_db = (0.5f - v) * 36.0f` (inverted from
   the brief's `(v - 0.5f)`), so high spread pulls energy downward, matching the
   brief-verbatim test ("spread 0.9 tilts low harder than 0.1"). A why-comment
   in the body records the deliberate inversion.
2. **R5** — the brief's unachievable "tone raises the floor on silence" CHECK is
   replaced by three checks: silence+tone 0 silent (`< 1e-12`), silence+tone 0.5
   silent (`< 1e-12`, pins the mean-relative floor), and broadband tone 0.5
   power strictly greater than tone 0 with identical input/stretch.
   `ps_set_tone` body kept brief-verbatim.
3. **Ride-along (Task 10 review)** — struct comment for
   `mag_new/mag_old/mag_mix` changed from "NULL until analysed" to
   "zeroed until analysed".

## Build and suite results

- `tools/tests/dsp_units.sh`: 63 passed, 0 failed.
- `tools/tests/run_all.sh`: small units 4 passed 0 failed + dsp units 63/0 —
  **ALL PASSED**.
- `tools/idf.sh build`: Project build complete (ESP-IDF v5.5.2).

## Self-review findings

- `frame_work` never leaks into the analysis path: the phase loop and the
  tilt/floor scratch are the only readers/writers, and `frame` (possibly the
  read-only `mag_mix`) is never mutated.
- `ps_set_spread` divides `tilt_db * (float)k` by `ps->cfg.n / 2` — the float
  numerator promotes the int divisor; matches the brief verbatim.
- Both new buffers are covered by the `ps_new` OOM checks and `ps_free`;
  `ps->mem.release` must tolerate NULL per `ps_alloc_t`'s contract (and on this
  path they are only released after being assigned, so no dangling frees).
- rng consumption is identical between the two tone-comparison engines (one
  `rng_next` per bin per hop regardless of magnitude), so the strict `>` is a
  true apples-to-apples comparison.
- The tone lift measured on white noise is modest (+1.8%): broadband noise has
  most bins near the frame mean, so the 0.5×mean floor only catches the
  below-mean tail. On tonal/sparse material the effect will be much larger;
  the test only requires strict inequality.
- No deviations from the brief beyond the two rulings; no other files touched.

## Concerns

None blocking. One observation for later tasks: `ps_set_spread` calls
`powf` 2049 times per invocation (UI knob turn) — negligible at knob-event
rate, but if a later task animates spread per-block it may want a cheaper
curve.
