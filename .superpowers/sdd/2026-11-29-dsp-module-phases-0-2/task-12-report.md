# Task 12 report — paulstretch core d: freeze and analysis decimation, envelope-tested

**Status:** complete. Commit `39bda5e` ("dsp: paulstretch freeze (endless drone) +
analysis decimation, envelope-tested"), pushed to `origin/main`
(`314c0d6..39bda5e`). All three Task 12 checkboxes ticked in the plan in the same
commit. Working tree clean afterwards.

## TDD evidence

**RED** (test appended brief-verbatim + `test_ps_freeze_decim();` in `main()`,
engine untouched):

```
ps freeze/decim: corr = 0.879240 (changing 50/50)
FAIL: D=4 tracks D=1 (envelope corr > 0.98)
dsp units: 68 passed, 1 failed
```

All four freeze checks passed in RED (frozen not hungry, changing 50/50 ≥ 45,
never hungry while frozen, unfreeze resumes feeding) — Task 9's freeze
accounting was indeed already correct, as the brief predicted. "both engines
produced" (wi == 256) passed too. The single failure was the D=4-vs-D=1
envelope correlation: 0.879240 < 0.98 — the plan's predicted suspect.

A temporary diagnostic (removed before commit) dumped the head of both energy
envelopes and pinpointed the cause:

```
  head  0: ea       0.0001  eb       0.0000
  head  1: ea       0.0208  eb       0.0000
  head  2: ea       0.3401  eb       0.0026
  head  3: ea       1.5214  eb       0.0460
  head  4: ea       2.4429  eb       0.2846
  head  5: ea       2.7450  eb       0.8905
  head  6: ea       2.6353  eb       1.7595
  head  7: ea       3.1217  eb       2.9105
  head  8: ea       2.6373  eb       2.6311
  head  9: ea       2.8625  eb       2.8620
  head 10: ea       2.7557  eb       2.7557
  head 11: ea       2.9007  eb       2.9007
  means: ma 2.784395 mb 2.757285   da 28.239426 db 46.484140
```

From hop 8 on the engines agree to 3–4 decimals; the entire corr deficit is the
head, where `eb` fades in from silence over ~8 hops while `ea` is at full
energy by hop 3.

**GREEN** (after the engine fix derived below):

```
ps freeze/decim: corr = 1.000000 (changing 50/50)
dsp units: 69 passed, 0 failed
```

corr 1.000000 is the expected outcome, not a tautology: both engines get the
same seeds and draw the same number of RNG values per hop (n/2+1 = 2049 per
channel per step, independent of decim), and in this test every analysis window
is a cyclic rotation of the same 4096-sample block (the 2n history ring always
holds two copies of the fed block), whose magnitude spectrum is identical to
the unrotated one. So with equal magnitude paths the engines are near
bit-identical; the residual differences are FFT rounding on the rotated
windows (ea vs eb agree to ~1e-7 relative from hop 8 on).

## What was fixed in the engine, and the derivation

**The failure was neither blend direction nor clamp (W1) — it was the missing
first partner frame.**

1. **Direction re-derived and kept.** At each analysis hop the buffer rotation
   puts the previous frame in `mag_old`, and w = (D−d)/(D−1) = 0 plays it at
   full weight — the same frame that just played at w = 1 on the d = 1 hop, so
   there is no discontinuity; the fresh frame then fades in across the decim
   period and reaches full weight at d = 1, right before the next analysis.
   Reversing the direction (play the fresh frame immediately, fade toward the
   older one) would regress the played content backwards in time within each
   period. The blend reads `ch->d` before the decrement, per W1 — untouched.
2. **Clamp re-derived and kept.** w = (D−d)/(D−1) exceeds 1 only when d = 0 at
   blend time, which happens only while frozen (analysis skipped, d held);
   there the clamp lands on frame = mag_new — exactly the freeze-drone
   semantics. Within normal operation d ∈ [1, D] at blend time keeps w in
   [0, 1] naturally.
3. **The real defect, derived from the correlation's demand.** The corr
   compares per-hop output energy; D=1 plays `mag_new` from its very first hop.
   D=4's first analysis rotates the zero-initialised `mag_old` (Task 10's
   disclosed zero-init stopgap) into the blend partner slot, so w = 0 plays
   silence and w ramps 0 → 1/(D−1) → … → 1 over the first period: the engine
   fades in from silence over one analysis period plus the OLA fill-in (~8
   hops). Those head hops are large negative outliers in `eb` only: they
   inflate `db` (46.5 vs `da` 28.2, ~1.65×) while contributing no matching
   covariance to `num`, capping corr at 0.879. A fade-in from silence has no
   physical cause — there is no older frame to crossfade *out of* after the
   first analysis — so the fix is to seed `mag_old` with the first analysed
   frame (`memcpy` + `have_prev` flag in ps_step's analysis block). Every
   later period is unchanged: after analysis #2 the rotation supplies the real
   previous frame and the seed never fires again. One blend path is kept (no
   special case in synthesis); the seed makes w = 0 read mag_old = mag_new,
   which is bit-exact to playing mag_new.
4. **Dead stopgap removed.** ps_new's `memset(ch->mag_old, ...)` existed only
   to keep the first blends off malloc garbage (Task 10's "Beyond-brief
   additions" item 2, written to protect this task). With the seed, no code
   path reads `mag_old` before the first analysis writes/seeds it (the blend
   runs only when not frozen and with d > 0 or a same-call analysis; frozen
   synthesis reads `mag_new`), so the memset and its now-false comment were
   replaced by a comment stating the real invariant. `mag_new`'s memset stays:
   a frozen cold start synthesises straight from it and `ps_mags` hands it to
   the viz before any step.

Alternatives considered and rejected: gating the blend on "two analyses have
happened" and using mag_new directly (same test outcome but adds a second
special case in synthesis); seeding at ps_new (impossible — mag_new is zeros
there too, the seed must follow the first real analysis).

**Freeze semantics (watch item 2) verified, not modified:** `ps_input_needed`
returns 0 when frozen; `ps_step` skips analysis and accrual (`acc += …`,
`d--` are inside `if (!frozen)`) but still synthesises with re-randomised
phases each hop (evolving drone); unfreezing resumes from the accrued state.

## Files changed

- `firmware/main/dsp/ps.c` — `have_prev` flag in `struct chan`; first-analysis
  seed of `mag_old` (5-line block in the analysis path with the why-comment);
  ps_new's mag_old memset removed and its comment rewritten to the seed
  invariant. Blend direction/clamp and freeze paths untouched.
- `tools/tests/dsp_test_main.c` — `test_ps_freeze_decim()` appended
  brief-verbatim, plus a 3-line header comment in the file's style and one
  diagnostic `printf("ps freeze/decim: corr = %f (changing %d/50)\n")` kept in
  the suite (same convention as test_ps_energy's rms_out printf); call added
  in `main()`. Thresholds untouched.
- `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` — Task 12's
  three checkboxes ticked.

`dsp_units.sh` unchanged; no new files.

## Verification

- `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh`: 69 passed, 0 failed
  (RED was 68/1).
- `tools/tests/run_all.sh`: ALL PASSED (small units 4/4, dsp units 69/69).
- `tools/idf.sh build`: project build complete.
- Environment note (same as prior tasks in this clone): ESP-IDF resolved at
  `~/esp/v5.5.6`, not the v5.5.2 that docs/building.md names.

## Self-review findings

- RED measured corr 0.879, not the ~0.4 a worst-case hand estimate suggests;
  the OLA running-average smears the fade-in over more hops at lower depth
  than the raw w² frame energies imply. The mechanism (head-only outliers
  inflating db) is confirmed by the diagnostic dump, not assumed.
- The D=1 engine's own head ramp (ea 0.0001 → 2.44 over hops 0–4, the OLA
  fill-in transient) is shared by both engines after the fix, so it lands in
  the covariance term and does not hurt corr.
- The test feeds 4096 frames per hop while stretch 20 only accounts 25.6/hop;
  the credit design (Task 9) makes both engines permanently "ready", which is
  what the brief's lockstep loop relies on. ps_input_needed's credit path is
  thereby exercised on the decim > 1 path for the first time — no
  desynchronisation (wi == 256 passed).
- One blend-path subtlety worth remembering: after the seed, the first period
  plays mag_old (= the fresh frame) at w = 0 and reaches w = 1 at d = 1 — the
  fresh frame therefore spans the whole first period, identical to every later
  period's behaviour. No per-period weighting discontinuity remains anywhere.
- progress.md was appended with `Task 12: complete (commits 314c0d6..39bda5e)`
  (git-ignored scratch, not part of the commit).
