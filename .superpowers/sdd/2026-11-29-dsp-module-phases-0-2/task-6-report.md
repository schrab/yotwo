# Task 6 report: real-FFT layer (`dsp/fft`) + host tests

**Status: complete.** Commit `086a17f` — "dsp: real-FFT layer (kissfft layout) over esp-dsp ae32 / portable backends, desktop-tested" (pushed to `origin/main`; replaced an earlier push `92e442e` via amend + `--force-with-lease` within the minute, comment-only diff, to fix a wrong magnitude fraction in a comment).

## TDD evidence

**RED** — after appending the brief's `test_fft()` (with includes) to `tools/tests/dsp_test_main.c` and adding `firmware/main/dsp/fft.c firmware/main/dsp/fft_host.c` to `tools/tests/dsp_units.sh`:

```
$ PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
tools/tests/dsp_test_main.c:12:10: fatal error: fft.h: No such file or directory
cc1: fatal error: firmware/main/dsp/fft.c: No such file or directory
cc1: fatal error: firmware/main/dsp/fft_host.c: No such file or directory
```

Exactly the brief's Step 2 prediction.

**GREEN** — after writing the five dsp files and the CMake exclude:

```
$ PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
dsp units: 41 passed, 0 failed

$ PATH="$HOME/bin:$PATH" tools/tests/run_all.sh
small units: 4 passed, 0 failed
dsp units: 41 passed, 0 failed
ALL PASSED
```

(13 new checks: refuse/accept, ready, backend name, sine peak, mirror, DC slot, Nyquist slot, roundtrip, even/odd impulse flatness, re-init 8192, ready moved.)

## esp-dsp signature check (verification duty)

The brief's grep path `firmware/managed_components/espressif__esp-dsp/include/` does not exist; the actual header is `firmware/managed_components/espressif__esp-dsp/modules/fft/include/dsps_fft2r.h` (esp-dsp 1.4.0 per `firmware/dependencies.lock`). Exact declarations found:

- `modules/fft/include/dsps_fft2r.h:61` — `esp_err_t dsps_fft2r_init_fc32(float *fft_table_buff, int table_size);` (NULL buff = internal allocation)
- `:73` — `void dsps_fft2r_deinit_fc32(void);`
- `:94-95` — `esp_err_t dsps_fft2r_fc32_ansi_(float *data, int N, float *w);` / `esp_err_t dsps_fft2r_fc32_ae32_(float *data, int N, float *w);`
- `:103` — `#define dsps_fft2r_fc32_ae32(data, N) dsps_fft2r_fc32_ae32_(data, N, dsps_fft_w_table_fc32)` (2-arg name is a function-like macro, as the task context said)
- `:126` — `esp_err_t dsps_bit_rev_fc32_ansi(float *data, int N);`
- `modules/fft/include/dsps_fft2r_platform.h:13` — `#define dsps_fft2r_fc32_ae32_enabled 1` (kernel built for this ESP32 target)

**Adaptations to `fft_esp.c`: none — verbatim from the brief.** The 2-arg `dsps_fft2r_fc32_ae32(data, nc)` call expands via the macro exactly as intended.

Extra semantics verified in the esp-dsp sources (all compatible with the brief's code):

- `dsps_fft2r_init_fc32(NULL, table_size)` allocates `table_size` floats and supports complex kernels at N = table_size (a kernel of size nc needs nc/2 complex twiddles = nc floats); `fft_backend_init_tables(n/2)` therefore exactly covers the nc = n/2 kernel. `table_size` ≤ `CONFIG_DSP_MAX_FFT_SIZE` (8192, set in `sdkconfig.defaults` by Task 3).
- `dsps_fft2r_deinit_fc32` resets both `dsps_fft2r_mem_allocated` and `dsps_fft2r_initialized`, so the test's init→deinit→re-init (4096→8192) cycle works (init is a no-op returning ESP_OK if still initialized — without deinit's reset the second init would silently keep the first table).
- The component manager adds manifest-declared deps automatically (`tools/bench_fft/main` builds with no `REQUIRES`), so `dsps_fft2r.h` resolves in `firmware/main` without a CMake change.

## Algebra: one bug found in the brief's fft.c, fixed at the root

The brief's `fft_init` built `s_tw` from `a = -2.0·π·k/n` (an `e^{-2πik/n}` table), but every butterfly line and comment in the brief (`W[k] = (wr, -wi)` forward, `O[k] = (wr, wi)·(dr, di)` inverse) is coherent only with an `e^{+2πik/n}` table. With the brief's table, forward computed `X[k] = E[k] + conj(W[k])·O[k]` — not the true DFT. Proven numerically against numpy before touching anything:

- brief's code: bin 64 of the sine = 1019.07 (true 1024), bin n/2−64 = 100.37 (true ~1e-13), max deviation from the true packed DFT ≈ 99.9.
- The bug survives roundtrip (the forward/inverse pair is self-consistent) and impulse flatness (magnitude-only) — the brief's binding tests could not catch it; only the sine's mirror bin does.

**Fix: one sign** — `a = 2.0·π·k/n` in `fft_init` (all butterfly lines verbatim; three comment lines corrected/cohered; the why is in the code and in the plan's Task 6 execution notes). After the fix, verified against numpy on random LCG signals:

- forward == true packed DFT: max slot error 8.7e-6 (n=2048), 6.1e-5 (n=4096), 2.4e-5 (n=8192) — float-precision exact; sine bin 64 = 1023.99994, mirror = 6.7e-05.
- roundtrip max err ≤ 4.8e-7 at all three sizes (tolerance 1e-3, untouched).

## Test amendment (unsatisfiable check, documented)

The brief's Step 1 check `and at its mirror` expected n/4 at bin n/2−64 for a real bin-64 sine. That is mathematically impossible: the tone's conjugate twin sits at bin n−64 = 4032, outside the packed half spectrum, so the true DFT holds ~0 at bin 1984 (numpy: 1.1e-13). It fails against the buggy code (100.37, observed) *and* against any correct FFT (~0). No tolerance was loosened; the check was amended to the true-DFT fact with the same threshold constant:

```c
CHECK("and leaves its half-spectrum mirror empty", magmir < 0.01f * n);
```

which pins the layout contract AND regresses against the conjugated-twiddle bug (its ≈ n/40 value, 2.5× the threshold, fails it). Every other check is verbatim. Deviations are recorded in the plan file right after Task 6's checkboxes ("Task 6 execution notes") where Task 7/9/10 implementers will read them.

## Build result

```
$ tools/idf.sh build   → success (flash command printed)
$ ls firmware/build/esp-idf/main/CMakeFiles/__idf_main.dir/dsp/
fft.c.obj  fft_esp.c.obj  mem.c.obj  ring.c.obj  wav.c.obj   # no fft_host.c.obj
```

`CMakeLists.txt` keeps the standing "."-first order: `SRC_DIRS "." "dsp" "hardware" "ui" EXCLUDE_SRCS "dsp/fft_host.c" INCLUDE_DIRS "." "dsp" "hardware" "ui"`.

## Files changed (commit 086a17f, 9 files, +298/−10)

- Created: `firmware/main/dsp/fft.h`, `fft_priv.h`, `fft.c`, `fft_host.c`, `fft_esp.c`
- Modified: `tools/tests/dsp_test_main.c` (includes + test_fft + main call), `tools/tests/dsp_units.sh` (compile line, not fft_esp.c), `firmware/main/CMakeLists.txt`, `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` (9 checkboxes + execution notes)

## Self-review findings

- In-place safety: the k ↔ nc−k pairs are disjoint across loop iterations (k ≤ nc/2), slots 0/1 are read before and written after the loops, and the `k2 != k` guard prevents double writes at k = nc/2.
- `fft_init(4000)` fails before touching backend or table state; failed table allocation resets `s_n` (and a later `fft_deinit` releases the esp-dsp tables).
- Float-only rule: the two deliberate `double`s (twiddle generation in `fft_init`, per-len angle in `fft_host.c`) are kept exactly as the brief wrote them; every other literal carries an f suffix.
- One comment nit caught and fixed by amend: the mirror-bug magnitude is ≈ n/40 (100.37 of 4096), not the "~n/5" I first wrote.
- `progress.md` (git-ignored scratch) was missing; reconstructed Tasks 1–5 ranges from the review-diff filenames and appended `Task 6: complete (commits 737775f..086a17f)`.
- On-target numerical validation of the ae32 path remains Task 8's boot self-test (sine peak-bin), as the brief states; the desktop suite exercises the identical composite with the portable backend.
