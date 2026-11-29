# Task 4 report: SPSC frame ring (`dsp/ring`) + host tests

Commit: `4822c08` — `dsp: SPSC frame ring + internal/PSRAM allocator, desktop-tested`
Pushed to `origin/main` (`7b3db69..4822c08`).

## TDD evidence

### RED (before implementation)

Command (Step 2, run after creating only the test files):

```sh
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
```

Output:

```
tools/tests/dsp_test_main.c:10:10: fatal error: ring.h: No such file or directory
   10 | #include "ring.h"
      |          ^~~~~~~~
compilation terminated.
cc1: fatal error: firmware/main/dsp/mem.c: No such file or directory
compilation terminated.
cc1: fatal error: firmware/main/dsp/ring.c: No such file or directory
compilation terminated.
exit=1
```

Matches the brief's expectation (`ring.h: No such file`).

### GREEN (after implementation)

Command (Step 5):

```sh
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
```

Output:

```
dsp units: 8 passed, 0 failed
exit=0
```

One intermediate compile error on the first GREEN attempt: the brief's `ring.c`
uses `uint8_t` without including `<stdint.h>` (host GCC's `stdatomic.h` does not
pull it in). Fixed by adding `#include <stdint.h>` — see deviations below.

## Files changed

Created (verbatim from the plan unless noted):

- `firmware/main/dsp/mem.h` — byte-identical to plan block
- `firmware/main/dsp/mem.c` — byte-identical to plan block
- `firmware/main/dsp/ring.h` — byte-identical to plan block
- `firmware/main/dsp/ring.c` — plan block + one added line `#include <stdint.h>`
- `tools/tests/dsp_test_main.c` — byte-identical to plan block
- `tools/tests/dsp_units.sh` — byte-identical to plan block (made executable, mode 755)

Modified:

- `firmware/main/CMakeLists.txt` — `SRC_DIRS "." "dsp" "hardware" "ui"`,
  `INCLUDE_DIRS "." "dsp" "hardware" "ui"` (see deviations on SRC_DIRS order)
- `tools/tests/run_all.sh` — added `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh || status=1`
  before the status check, replacing the "added by Task 4" placeholder comment
- `firmware/main/main.c` — `#include "ring.h"` → `#include "hardware/ring.h"` with a
  why-comment (see deviations)
- `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` — Task 4's seven
  checkboxes ticked (`- [ ]` → `- [x]`), included in the commit

## Build + full suite

- `tools/idf.sh build` → `Project build complete.` (ESP-IDF v5.5.6 as installed at
  `~/esp/v5.5.6`; `dsp/mem.c` compiles its `ESP_PLATFORM` branch —
  `esp-idf/main/CMakeFiles/__idf_main.dir/dsp/mem.c.obj` built clean)
- `PATH="$HOME/bin:$PATH" tools/tests/run_all.sh` →

  ```
  small units: 4 passed, 0 failed
  dsp units: 8 passed, 0 failed
  ALL PASSED
  ```

## Verbatim check

Extracted each fenced code block from the plan's Task 4 section (lines 652-931)
and diffed against the written files:

- `dsp_test_main.c`, `dsp_units.sh`, `mem.h`, `mem.c`, `ring.h`: byte-identical.
- `ring.c`: identical except the added `#include <stdint.h>`.
- CMakeLists/run_all/main.c edits as described above.

## Deviations from the brief (and why)

1. **`ring.c`: added `#include <stdint.h>`.** The plan's `ring.c` block uses
   `uint8_t` but includes only `stdatomic.h`/`stdlib.h`/`string.h`; it does not
   compile standalone with host GCC (verified in the first GREEN attempt). The
   include is also correct/harmless on target. Everything else in the file is
   verbatim.

2. **`CMakeLists.txt`: kept `.` first in SRC_DIRS.** The brief's snippet shows
   `SRC_DIRS "dsp" "hardware" "ui"`, but dropping `.` would stop `main.c` (at the
   component root) from being compiled at all. The task context instructed "note
   `.` stays first", so the result is `SRC_DIRS "." "dsp" "hardware" "ui"`.
   INCLUDE_DIRS matches the brief exactly. The two pre-existing comment lines were
   retained (the brief's snippet shows only the register call, not the full file).

3. **`main.c`: disambiguated the LED-ring include.** Wiring `dsp` into INCLUDE_DIRS
   ahead of `hardware` made `main.c`'s bare `#include "ring.h"` (Task 3 skeleton,
   meaning the LED ring) resolve to `dsp/ring.h` instead of `hardware/ring.h`;
   the first target build failed with `implicit declaration of function 'ring_init'`.
   Fixed by changing it to `#include "hardware/ring.h"` (plus a one-line
   why-comment). No other file was affected: `hardware/ring.c`, `hardware/board.c`
   and `dsp/ring.c` resolve `"ring.h"` from their own directories first, so they
   were and remain correct. Alternative fixes (renaming `dsp/ring.h` — forbidden,
   Task 8/14 rely on these names; or reordering INCLUDE_DIRS — fragile, and the
   brief fixes the order) were rejected. Later tasks adding `dsp/` headers should
   watch for further basename collisions with `hardware/`/`ui/` headers.

4. **`run_all.sh`: replaced the placeholder comment** `# dsp/ tests are added by
   Task 4 onwards as dsp_units.sh.` with the actual invocation line (the comment's
   promise is now fulfilled; keeping both would read oddly). The added line itself
   is byte-identical to the brief.

## Self-review findings

- `ring_free` frees with plain `free()` even when the ring was built with a custom
  `alloc` (e.g. `dsp_malloc_internal`): correct on both platforms since
  `heap_caps_malloc` memory is freed by `free()` (per `mem.c`'s comment) and the
  host branch uses malloc/free. Only asymmetric allocators would break; none
  exist in the codebase.
- `ring_reset` stores `r = w` while only the producer/consumer quiesce; fine for
  the intended single-task reset usage.
- No float literals added; comments lowercase and explain why; GPL-3.0 headers not
  required (repo's existing dsp-level files carry none; Task 3 skeleton files use
  plain file comments).
- Test's LCG wraparound check exercises write-clipping, read-clipping and
  reset; capacity-8 power-of-two guard is indirectly covered by `ring_new`'s
  validation, not directly tested — acceptable, matches the brief's test exactly.
