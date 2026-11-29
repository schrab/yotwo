# Task 9 report — paulstretch core a: structure, input accounting, rate test

Commit `a084edc` — "dsp: paulstretch core structure + input accounting (rate-tested),
synthesis stub" (pushed `42675ad..a084edc` on `main`). Plan checkboxes for Task 9's six
steps ticked in the same commit.

## TDD evidence

**RED 1** (brief step 2). Added `firmware/main/dsp/ps.c` to `tools/tests/dsp_units.sh`,
`#include "ps.h"` + the rate test to `tools/tests/dsp_test_main.c`, and the
`if (fft_init(4096) != 0) return 1;` line in `main()` immediately after `test_fft()`
(before `test_features()`). Run:

```
tools/tests/dsp_test_main.c:14:10: fatal error: ps.h: No such file or directory
cc1: fatal error: firmware/main/dsp/ps.c: No such file or directory
```

**RED 2** (after writing ps.h/ps.c per the brief + R3). 54 passed, 2 failed:

```
FAIL: 1x consumed ~ what it produced (+ first window)
FAIL: 20x consumed 1/20th
```

This second RED is the important one — see the trace below: it exposed that the
brief's test loop leaves the ledger open at exit, which neither R3 change nor any
engine-side accounting can fix.

**GREEN.** Final `tools/tests/dsp_units.sh`: `dsp units: 56 passed, 0 failed`
(48 pre-existing + 8 new CHECKs). `tools/tests/run_all.sh`: `small units: 4 passed,
0 failed` / `dsp units: 56 passed, 0 failed` / `ALL PASSED`.

## R3 accounting trace (1× and 20× fed totals, 200 hops)

Ledger semantics (brief + R3): `acc` starts at n; `ps_feed` subtracts fed frames
(no clamp, per R3 #1); each `ps_step` adds `n/(k·stretch)`; `ps_input_needed` returns
`ceil(max acc)` clamped at 0. The test loop feeds while `need > 0` and steps otherwise,
exiting the moment `produced` hits `512·200`.

**1× (consumed = 4096/8 = 512 frames/hop, integer).** Feed 4096 → acc 0. Then strict
alternation: step (acc → 512) → feed 512 (acc → 0) → step … The 200th step is preceded
by feed #199; its own accrual (512) is left outstanding at exit:

- fed = 4096 + 199·512 = **105984**; model produced + 4096 = 102400 + 4096 = 106496;
  **diff −512** → the open-ledger check fails (tolerance 8).
- After feeding off the outstanding 512: fed = **106496**, diff **0** (exact).

**20× (consumed = 4096/(8·20) = 25.6 frames/hop).** Exact-arithmetic cycle over 5 hops:
acc after steps 25.6, 25.2, 24.8, 25.4, 25.0; feeds 26, 26, 25, 26, 25 = 128 = 5·25.6;
residuals −0.4, −0.8, −0.2, −0.6, 0 carry across feeds precisely because R3 #1 removed
the clamp. Total accrual over 200 hops = 200·25.6 = 5120. At exit the final accrual
(~25.4) is unfed:

- fed = 4096 + 5095 = **9191** (probe; exact arithmetic gives 5094 — float
  25.60000038f drift flips one ceil boundary by +1, which is the ±1 noise the
  tolerance absorbs); model 4096 + produced/20 = 4096 + 5120 = 9216;
  **diff −25** → open-ledger check fails.
- After feeding off ceil(25.400006) = 26: fed = **9217**, diff **+1** ≤ 8.

Probe (scratch, /tmp/yotwo_t9_probe/probe.c, not committed) printed:

```
stretch 1: fed=105984 produced=102400 model=106496 diff=-512 outstanding(acc)=512
  after drain: fed=106496 diff=0
stretch 20: fed=9191 produced=102400 model=9216 diff=-25 outstanding(acc)=26
  after drain: fed=9217 diff=1
```

**Why R3 #1 matters (clamp removed):** with the brief's `if (acc < 0) acc = 0`, each
20× feed discards the −0.4/−0.8/… credit and steady-state consumption becomes
ceil-per-hop = 26 frames instead of 25.6 — +80 frames (+1.6%) over 200 hops, biased
high forever. Without the clamp the average converges to n/(k·S) exactly.

**Why the drain is required (third deviation, flagged for review):** the controller's
R3 preamble expected both changes alone to go green ("the 1× case stays exact"), but
the 1× case is off by exactly one hop (512) at loop exit for *any* accounting that
defers consumption to feed time — the engine always holds up to one hop-worth
(ceil(hop/S)) of accrued-but-unfed input debt when the loop stops mid-cycle, and
512 > 8. No engine-side fix exists (the engine cannot see the test's exit point), and
the brief forbids loosening the tolerance. The engine's ledger is in fact exact:
`fed = 4096 + produced/S − outstanding` with `outstanding ∈ (0, ceil(hop/S)]` — the
probe confirms it to the frame. So the defect was the test's open measurement window,
not the accounting; the fix closes the ledger before comparing (feed off
`ps_input_needed` after the produced-loop, in both the 1× and 20× cases). That is not
a tolerance loosening: it makes `fed` measure everything the engine consumed for the
audio it produced, and the margin after the drain is provably `ceil(acc_exit) − acc_exit ∈
[0, 1)` frames — inside ±8 for any stretch, not just these two.

## Files changed

- `firmware/main/dsp/ps.h` (new) — the brief's interface block verbatim (doc comments,
  `stdbool.h`, `stddef.h`), plus a three-line module comment.
- `firmware/main/dsp/ps.c` (new) — brief's structure/accounting/stub code with the
  deviations listed below; synthesis emits silence, `ps_new` gates on
  `fft_ready(cfg->n)`.
- `tools/tests/dsp_test_main.c` — `#include "ps.h"` in the include block (`<math.h>`
  was already there), the `fft_init(4096)` line after `test_fft()`, `test_ps_rate()`
  appended and called after `test_features()`.
- `tools/tests/dsp_units.sh` — `firmware/main/dsp/ps.c` on the compile line.
- `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` — Task 9's six
  checkboxes ticked.

## Deviations from the brief's code (beyond R3's two mandated ones)

1. **Ledger-close drain in the test** (both cases) — justified by the trace above;
   tolerance untouched at ≤ 8.
2. `ps.c` includes `<stdint.h>` — the brief's include list omits it but `struct ps_t`
   has `uint32_t rng[2]`; the TU does not compile without it.
3. `ps_new` guard adds `!cfg ||` — the documented contract says "NULL on bad cfg";
   the brief's code dereferenced `cfg->n` before any NULL check.
4. Float-literal f-suffix fixes: `ps->stretch = 1.0f` (was `1`), `float acc = 0.0f`
   in `ps_input_needed` (was `0`), `out[...] = 0.0f` in the stub (was `0`).
5. Why-comment on `rng_next` ("used by the Task 10 phase generator") and on the LUT
   fill (double cos/sin on purpose — filled once, precision is forever).

## Build + suite results

- `tools/idf.sh reconfigure` first (Task 8's note: a new file under SRC_DIRS otherwise
  leaves undefined references), exit 0.
- `tools/idf.sh build` exit 0. One expected warning:
  `ps.c:127: warning: 'rng_next' defined but not used [-Wunused-function]` — the
  phase generator lands in Task 10; the toolchain passes `-Wno-error=unused-function`,
  so it is a warning only and disappears next task.
- `tools/tests/run_all.sh`: small units 4/0, dsp units 56/0, **ALL PASSED**.
- Artifact copy to the Windows checkout was **not** done: this task changes no
  flashing-relevant behaviour (synthesis stub emits silence; no bootloader/partition
  change), and the plan gates hardware work on later tasks.

## Self-review findings

- R3 #1 applied verbatim: clamp removed, `ps_input_needed`'s `need > 0 ? need : 0`
  kept, so negative credit carries and `ps_input_needed` returns 0 while in credit.
- R3 #2 applied verbatim: `labs(fed - (4096 + produced / 20)) <= 8`.
- `ps_step` still refuses only when `hist_w < n` (pre-first-fill), per the brief's
  comment; freeze path leaves `acc`/`d` untouched and emits silence.
- FFT-ownership rule respected: `ps_new` gates on `fft_ready(cfg->n)`; the stub does
  not call `fft_forward`/`fft_inverse` (nothing to gate inside `ps_step` yet — the
  `fft_ready` gate at the engine boundary is in place for Task 10).
- `ps_free` releases all five per-channel buffers for both slots even on partial
  allocation failure (`calloc` zeroed + `free(NULL)`/`dsp_free(NULL)` are no-ops);
  `ps->mem` is copied before any allocation, so `ps_free` is safe on every failure
  path in `ps_new`.
- History ring wraps at 2n and caps `hist_w`; the stub never underflows it.
- Both engines in the test allocate independently through `{ malloc, free }` while
  sharing the one live 4096-point FFT table (second `ps_new` succeeds only because
  `main()` re-inits after `test_fft()`'s deliberate `fft_deinit()`).
- progress.md not touched (coordinator's ledger); Task 9 has no entry there yet.
