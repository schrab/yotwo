# Task 7 report: audio features (`dsp/features`) + host tests

Commit: `edac3da` — "dsp: audio features (16 log bands + centroid from engine magnitudes), desktop-tested", pushed to `origin/main` (`086a17f..edac3da`).

## TDD evidence

**RED** — before any implementation existed:

- Appended `test_features()` verbatim to `tools/tests/dsp_test_main.c` (include `"features.h"` after `#include "fft.h"`, function after `test_fft()`, `test_features();` added in `main()`), and added `firmware/main/dsp/features.c` to `tools/tests/dsp_units.sh`'s compile line.
- `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh` failed to compile, as required:
  `cc1: fatal error: firmware/main/dsp/features.c: No such file or directory` plus
  "request for member 'bands' in something not a structure or union" (no `feat_t`).

**GREEN** — after writing `features.h` / `features.c`:

- `dsp units: 48 passed, 0 failed` (41 before, 7 new checks: band placement, band isolation, centroid range, DC/Nyquist exclusion, rms/peak of a square, rms of silence).

## One environment bug found and fixed (not in the brief's code)

The first GREEN run still failed to compile, with glibc internals exploding
(`__GLIBC_USE` undefined inside `/usr/include/stdio.h`). Root cause: `dsp_units.sh`
passed `-Ifirmware/main/dsp`, and `-I` directories are searched for **angle**
includes too — so glibc headers' own `#include <features.h>` resolved to our new
`firmware/main/dsp/features.h`, which has none of glibc's `__GLIBC_USE` machinery.
Every libc system header in the TU broke; the cascade also hit `features.c`'s
`<math.h>`.

Fix: `-Ifirmware/main/dsp` → `-iquote firmware/main/dsp` in `tools/tests/dsp_units.sh`
(with a lowercase/why comment in the script). Safe because the module's convention is
already strict: all project headers are quote-included, all libc headers angle-included
(verified by grep across `firmware/main/dsp/*`). No header rename needed — the brief's
filenames and verbatim `#include "features.h"` stand. `features.h`/`features.c` are
byte-identical to the plan's code blocks (verified programmatically; test block also
verbatim — a diff against the whole file shows changes only in the pre-existing
surrounding suites/main).

## Files changed

- Created `firmware/main/dsp/features.h`, `firmware/main/dsp/features.c` — verbatim from the brief (float-only with `f` suffixes, lowercase/why comments).
- Modified `tools/tests/dsp_test_main.c` — verbatim test block, call in `main()`.
- Modified `tools/tests/dsp_units.sh` — added `features.c` to the compile line; `-I` → `-iquote` (the glibc-shadowing fix).
- Modified `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` — ticked Task 7's four step checkboxes (in the same commit).

## Target build

`tools/idf.sh build` — succeeded. First attempt compiled but skipped `features.c`:
ESP-IDF's `SRC_DIRS "dsp"` glob is evaluated at configure time, so a brand-new source
file isn't picked up incrementally. Forced a reconfigure (`touch firmware/main/CMakeLists.txt`,
content untouched) and rebuilt — `dsp/features.c.obj` produced with `feat_extract`,
`feat_peak`, `feat_rms` as global symbols (checked with xtensa `nm`); `yotwo.bin` links.
No CMakeLists edit needed (`SRC_DIRS` picks it up automatically at configure time).

## Full suite

`tools/tests/run_all.sh` → `small units: 4 passed, 0 failed` / `dsp units: 48 passed, 0 failed` / **ALL PASSED**.

## Self-review findings

- Contract from Task 6's review respected: `feat_extract` reads whatever buffer it is handed; the header comment already says magnitudes come from the engine, and nothing in this plan wires features (R6) — no caller exists yet, so the "callers pass engine magnitudes only after checking `fft_ready()`" obligation lands with the viz plan.
- Brief's interface sentence "Task 8's pipeline fills feat_t" ignored per R6 (coordinator instruction) — nothing wires `feat_t` anywhere in this commit; library code + tests only.
- `features.c` includes only `<math.h>` per the brief; it never needs `memset` (the test's `memset` is served by the test file's own `string.h`).
- Deviations from the brief's literal text: only the `dsp_units.sh` `-iquote` change (compile impossibility otherwise on glibc hosts) and the `touch` to reconfigure the target build (no file content change). Both documented above.
- `progress.md` updated: `Task 7: complete (commits 086a17f..edac3da)`.
- Working tree clean after commit; push confirmed `086a17f..edac3da main -> main`.
