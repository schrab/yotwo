### Task 4: SPSC frame ring (`dsp/ring`) + host tests

**Files:**
- Create: `firmware/main/dsp/mem.h`, `firmware/main/dsp/mem.c`, `firmware/main/dsp/ring.h`, `firmware/main/dsp/ring.c`
- Create: `tools/tests/dsp_units.sh`, `tools/tests/dsp_test_main.c`
- Modify: `firmware/main/CMakeLists.txt` (add `dsp` to SRC_DIRS/INCLUDE_DIRS), `tools/tests/run_all.sh` (add dsp_units.sh)

**Interfaces:**
- Produces: `void *dsp_malloc_internal(size_t)`, `void *dsp_malloc_psram(size_t)`, `void dsp_free(void *)`; `ring_t *ring_new(int frames, int frame_bytes, void *(*alloc)(size_t))`, `void ring_free(ring_t *)`, `int ring_write(ring_t *, const void *, int frames)` (returns frames written, ≤ requested), `int ring_read(ring_t *, void *, int frames)` (returns frames read), `int ring_count(const ring_t *)`, `int ring_space(const ring_t *)`, `void ring_reset(ring_t *)`. Tasks 8 and 14 rely on these exact names.

- [ ] **Step 1: Write the failing tests** — create `tools/tests/dsp_test_main.c`:

```c
// Desktop tests for firmware/main/dsp: pure C, no ESP-IDF. Run by tools/tests/dsp_units.sh.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int pass, fail;
#define CHECK(what, cond) do { if (cond) pass++; else { fail++; printf("FAIL: %s\n", what); } } while (0)

#include "ring.h"

static void test_ring(void)
{
    ring_t *r = ring_new(8, 4, malloc);   // 8 frames of 4 bytes
    CHECK("ring allocs", r != NULL);
    CHECK("new ring is empty", ring_count(r) == 0 && ring_space(r) == 8);

    const uint8_t in[6 * 4] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24 };
    CHECK("write more than space is clipped to space", ring_write(r, in, 6) == 6);
    CHECK("count reflects the clip", ring_count(r) == 6);
    uint8_t out[6 * 4];
    CHECK("read what was written", ring_read(r, out, 6) == 6);
    CHECK("first bytes survive", memcmp(out, in, 6 * 4) == 0);

    // Wraparound integrity: push a known LCG stream through far past the capacity.
    ring_reset(r);
    uint32_t s = 1, bad = 0;
    long total = 0;
    for (int i = 0; i < 100000; i++) {
        uint8_t w[4] = { s >> 24, s >> 16, s >> 8, s };
        const int n = 1 + (s % 5);
        const int wrote = ring_write(r, w, n > 3 ? 3 : n);
        if (wrote) {
            uint8_t rb[4];
            if (ring_read(r, rb, wrote) == wrote && memcmp(rb, w, wrote) != 0) bad++;
            total += wrote;
        }
        s = s * 1664525u + 1013904223u;
    }
    CHECK("100k frames survive wraparound", bad == 0 && total > 50000);
    CHECK("count never exceeded capacity", ring_count(r) <= 8);

    ring_free(r);
}

int main(void)
{
    test_ring();
    printf("dsp units: %d passed, %d failed\n", pass, fail);
    return fail != 0;
}
```

Create `tools/tests/dsp_units.sh`:

```sh
#!/bin/sh
# Desktop tests of the dsp/ core (ring, wav, fft, features, ps): plain C11, no ESP-IDF.
set -e
cd "$(dirname "$0")/../.."
OUT="${TMPDIR:-/tmp}/yotwo_dsp_units"
cc -std=c11 -w -O1 -Ifirmware/main/dsp -o "$OUT" \
   tools/tests/dsp_test_main.c \
   firmware/main/dsp/mem.c firmware/main/dsp/ring.c -lm
"$OUT"
```

- [ ] **Step 2: Run to verify the tests fail**

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
```

Expected: compile error, `ring.h: No such file`.

- [ ] **Step 3: Write `firmware/main/dsp/mem.h` and `mem.c`**

`mem.h`:

```c
#pragma once
// Memory with a stated home. The FFT hot path must stay in internal RAM (PSRAM is
// cache-mapped SPI and misses deadlines); file buffers belong in PSRAM. On the desktop
// both are plain malloc, so the dsp core is host-testable.
#include <stddef.h>

void *dsp_malloc_internal(size_t bytes);
void *dsp_malloc_psram(size_t bytes);
void dsp_free(void *p);
```

`mem.c`:

```c
#include "mem.h"
#include <stdlib.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"

void *dsp_malloc_internal(size_t bytes)
{
    // MALLOC_CAP_8BIT keeps the rev-1.0 aligned-access IRAM corner out of play.
    return heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void *dsp_malloc_psram(size_t bytes)
{
    return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void dsp_free(void *p) { free(p); }  // heap_caps memory is freed by free()

#else

void *dsp_malloc_internal(size_t bytes) { return malloc(bytes); }
void *dsp_malloc_psram(size_t bytes) { return malloc(bytes); }
void dsp_free(void *p) { free(p); }

#endif
```

- [ ] **Step 4: Write `firmware/main/dsp/ring.h` and `ring.c`**

`ring.h`:

```c
#pragma once
// Single-producer / single-consumer frame ring, lock-free on one writer + one reader
// (the file task writes, the audio task reads). Free-running indices with
// acquire/release, as proven in ctag-tbd's SDAudio. Capacity must be a power of two.
#include <stddef.h>

typedef struct ring ring_t;

ring_t *ring_new(int frames, int frame_bytes, void *(*alloc)(size_t bytes));
void ring_free(ring_t *r);
// Writes at most `frames`; returns how many were written (0 if full).
int ring_write(ring_t *r, const void *data, int frames);
// Reads at most `frames`; returns how many were read (0 if empty).
int ring_read(ring_t *r, void *out, int frames);
int ring_count(const ring_t *r);
int ring_space(const ring_t *r);
void ring_reset(ring_t *r);
```

`ring.c`:

```c
#include "ring.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct ring {
    uint8_t *buf;
    int cap, frame_bytes, mask;
    atomic_int w, r;  // free-running frame indices
};

ring_t *ring_new(int frames, int frame_bytes, void *(*alloc)(size_t bytes))
{
    if (frames < 2 || (frames & (frames - 1)) || frame_bytes < 1 || !alloc) return NULL;
    ring_t *r = alloc(sizeof(ring_t));
    if (!r) return NULL;
    r->buf = alloc((size_t)frames * frame_bytes);
    if (!r->buf) {
        free(r);
        return NULL;
    }
    r->cap = frames;
    r->frame_bytes = frame_bytes;
    r->mask = frames - 1;
    atomic_init(&r->w, 0);
    atomic_init(&r->r, 0);
    return r;
}

void ring_free(ring_t *r)
{
    if (!r) return;
    free(r->buf);
    free(r);
}

int ring_write(ring_t *r, const void *data, int frames)
{
    const int space = ring_space(r);
    if (frames > space) frames = space;
    if (frames <= 0) return 0;
    const int w = atomic_load_explicit(&r->w, memory_order_relaxed);
    const uint8_t *src = data;
    const int tail = r->cap - (w & r->mask);
    const int first = frames < tail ? frames : tail;
    memcpy(r->buf + (size_t)(w & r->mask) * r->frame_bytes, src, (size_t)first * r->frame_bytes);
    memcpy(r->buf, src + (size_t)first * r->frame_bytes, (size_t)(frames - first) * r->frame_bytes);
    atomic_store_explicit(&r->w, w + frames, memory_order_release);
    return frames;
}

int ring_read(ring_t *r, void *out, int frames)
{
    const int count = ring_count(r);
    if (frames > count) frames = count;
    if (frames <= 0) return 0;
    const int rd = atomic_load_explicit(&r->r, memory_order_relaxed);
    uint8_t *dst = out;
    const int tail = r->cap - (rd & r->mask);
    const int first = frames < tail ? frames : tail;
    memcpy(dst, r->buf + (size_t)(rd & r->mask) * r->frame_bytes, (size_t)first * r->frame_bytes);
    memcpy(dst + (size_t)first * r->frame_bytes, r->buf, (size_t)(frames - first) * r->frame_bytes);
    atomic_store_explicit(&r->r, rd + frames, memory_order_release);
    return frames;
}

int ring_count(const ring_t *r)
{
    // Each side reads its own index relaxed and the other's possibly stale: the diff
    // only ever understates, which is safe for both.
    return atomic_load_explicit(&r->w, memory_order_relaxed) -
           atomic_load_explicit(&r->r, memory_order_relaxed);
}

int ring_space(const ring_t *r) { return r->cap - ring_count(r); }

void ring_reset(ring_t *r)
{
    atomic_store_explicit(&r->w, atomic_load_explicit(&r->r, memory_order_relaxed), memory_order_release);
}
```

- [ ] **Step 5: Run the tests until green**

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
```

Expected: `dsp units: ... passed, 0 failed`.

- [ ] **Step 6: Wire into the build and the suite**

`firmware/main/CMakeLists.txt` becomes:

```cmake
idf_component_register(SRC_DIRS "dsp" "hardware" "ui"
                       INCLUDE_DIRS "." "dsp" "hardware" "ui")
```

(The `dsp` directory exists from here on; later tasks only add files.)

`tools/tests/run_all.sh` gains one line before the status check:

```sh
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh || status=1
```

- [ ] **Step 7: Target build + full suite + commit**

```bash
tools/idf.sh build 2>&1 | tail -3                 # expect Project build complete.
PATH="$HOME/bin:$PATH" tools/tests/run_all.sh     # expect ALL PASSED
git add -A
git commit -m "dsp: SPSC frame ring + internal/PSRAM allocator, desktop-tested"
```

---

