### Task 2: Phase 0 gate — pick N/K/D, record in the spec

**Files:**
- Modify: `docs/superpowers/specs/2026-11-29-dsp-module-design.md` (the "Stereo budget" bullet)

**Interfaces:**
- Produces: the chosen default `n`, `k`, `decim` that Tasks 9–14 build against; the measured numbers cited in the spec.

- [ ] **Step 1: Read the benchmark table from `tools/bench_fft/RESULTS.md`**

Decision rule (from the spec): stereo must fit in **< 50%** of one core at N=4096/K=8/D=4; fallbacks N=4096/K=4/D=4, then mono (Task 15). Record the chosen triple as **n = ..., k = ..., decim = ...** in the spec bullet, together with the measured ae32 microseconds at that size (replace the Qwen estimates in that paragraph — keep the reasoning sentence).

- [ ] **Step 2: Sanity-check the choice against the hop budget**

At n=4096, K=8: hop = 512 samples = 11.61 ms = 2.79 M cycles at 240 MHz. The measured per-hop cost (IFFT every hop + FFT every 4th) must be ≤ 1.39 M cycles (50%). If it is not, drop to K=4 (hop 23.2 ms) and re-check; if neither fits, stop and report — the spec's fallback ladder is mono (Task 15), never PSRAM-resident FFT.

- [ ] **Step 3: Commit**

```bash
git add docs/superpowers/specs/2026-11-29-dsp-module-design.md
git commit -m "Phase 0 gate: measured FFT budget, chose n/k/decim defaults"
```

---

