# Task 2 report — Phase 0 gate: pick N/K/D, record in the spec

Status: DONE
Commit: `d390f08` — "Phase 0 gate: measured FFT budget, chose n/k/decim defaults"
Pushed: `a00fda1..d390f08  main -> main` (https://github.com/schrab/yotwo)

## Decision

Chosen triple: **n = 4096, k = 8, decim = 4**. Neither fallback (K=4, then mono)
is needed: at the gate configuration the measured stereo estimate is 30.7% of
one core, under the 50% budget (source: `tools/bench_fft/RESULTS.md`, Task 1's
on-target run — ESP32-D0WD rev v1.0, the slow case, 240 MHz, ae32 1424 µs at
nc=2048).

## Before / after of the "Stereo budget" bullet

`docs/superpowers/specs/2026-11-29-dsp-module-design.md` (~line 131).

Before:

```markdown
- **Stereo budget** (Qwen's numbers, to be confirmed by the Phase-0
  benchmark): N=4096, K=8 costs ~42 MFLOPS stereo at 44.1 kHz before
  decimation; esp-dsp's ae32 kernels deliver ~80–120 MFLOPS. With
  decimation: roughly 25–33% of one core. Fallback ladder without redesign:
  N=4096/K=8 → N=4096/K=4 → mono + pseudo-stereo decorrelator (short
  allpass/delay pair, `width` parameter).
```

After:

```markdown
- **Stereo budget** (measured on target by the Phase-0 benchmark — Yoto
  Player Gen 2, ESP32-D0WD rev v1.0, 240 MHz; `tools/bench_fft/RESULTS.md`):
  chosen defaults are **n = 4096, k = 8, decim = 4**. The ae32 complex FFT
  at n/2 = 2048 points measures 1424 µs; per hop each channel runs one IFFT
  plus an amortised FFT every 4th block (1424 µs × 1.25 = 1780 µs), so
  sequential stereo costs 3560 µs against the 11.61 ms hop — 30.7% of one
  core, under the 50% budget with headroom. Fallback ladder without
  redesign: N=4096/K=8 → N=4096/K=4 → mono + pseudo-stereo decorrelator
  (short allpass/delay pair, `width` parameter).
```

The Qwen MFLOPS estimates are gone, the measured 1424 µs / 30.7% are in, and
the fallback-ladder reasoning sentence is preserved verbatim.

## Hop-budget arithmetic (Step 2 sanity check)

- Hop: n/K = 4096/8 = 512 samples → 512 / 44100 Hz = 11.610 ms
  → × 240 MHz = 2.786 M cycles per hop. Budget at 50% = 1.393 M cycles.
- Measured ae32 cost at n/2 = 2048 complex points: 1424 µs (RESULTS.md,
  `n=4096 nc=2048 ae32 1424 us`).
- Per channel per hop: IFFT every hop + FFT every 4th block (D=4)
  → 1424 µs × (1 + 1/4) = 1780 µs = 0.4272 M cycles
  = 15.3% of the hop.
- Stereo (L and R sequential on the audio task): 2 × 1780 µs = 3560 µs
  = 0.8544 M cycles.
- 0.8544 M / 2.786 M = **30.7%** — matches RESULTS.md's
  `K=8 D=4: stereo est 30.7% of one core` exactly, so the estimate and the
  arithmetic agree.
- Constraint check: 0.854 M ≤ 1.39 M cycles (50% budget) → **PASS**, ~0.54 M
  cycles (~39% of the hop) spare. The coordinator's framing quoted 1780 µs
  ≈ 15.3%; that is the single-channel per-hop cost — stereo doubles it, and
  even doubled it is well inside budget.
- Fallbacks not needed (for completeness): at K=4 the hop is 23.22 ms and the
  same stereo cost is 15.3% (RESULTS.md agrees), so even the first fallback
  would have passed; the gate is decided at the primary configuration.

## Files changed

- `docs/superpowers/specs/2026-11-29-dsp-module-design.md` — Stereo budget
  bullet rewritten (above).
- `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` — Task 2's
  three step checkboxes ticked (`- [ ]` → `- [x]`), included in the same
  commit per the coordinator's instruction.

No code changed; working tree clean after the push.
