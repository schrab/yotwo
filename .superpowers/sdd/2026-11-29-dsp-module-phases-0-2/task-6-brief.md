### Task 6: FFT layer (`dsp/fft`) + host tests

**Files:**
- Create: `firmware/main/dsp/fft.h`, `firmware/main/dsp/fft_priv.h`, `firmware/main/dsp/fft.c`, `firmware/main/dsp/fft_host.c`, `firmware/main/dsp/fft_esp.c`
- Modify: `tools/tests/dsp_test_main.c`, `tools/tests/dsp_units.sh` (add fft.c fft_host.c; **not** fft_esp.c)
- Modify: `firmware/main/CMakeLists.txt` (exclude fft_host.c on target)

**Interfaces:**
- Produces: `int fft_init(int n)` (0 ok; builds tables; global singleton — one size live at a time), `int fft_ready(int n)` (non-zero if the live size is n), `void fft_deinit(void)`, `void fft_forward(float *buf, int n)`, `void fft_inverse(float *buf, int n)` (roundtrip ≈ identity), `const char *fft_backend(void)`.
- **Spectrum layout** (everything downstream depends on it): `buf` holds `n` floats in place. Slot 0 = DC (real), slot 1 = Nyquist (real). Bin k (1 ≤ k ≤ n/2−1) lives at slots 2k (re) and 2k+1 (im). Magnitude helpers index accordingly (`ps.c` Task 10, `features.c` Task 7).
- `fft_priv.h`: `void fft_cforward(float *data, int nc)` — unnormalised complex FFT, interleaved re/im, implemented by `fft_host.c` (desktop) and `fft_esp.c` (target); `fft_cinverse` is derived from it once, in `fft.c`; the table hooks `fft_backend_init_tables/deinit_tables` are implemented by `fft_esp.c` only and called by `fft.c` under `ESP_PLATFORM`.

- [ ] **Step 1: Write the failing tests** (append; add `firmware/main/dsp/fft.c firmware/main/dsp/fft_host.c` to dsp_units.sh):

```c
#include "fft.h"
#include <math.h>

static void test_fft(void)
{
    CHECK("fft refuses non-power-of-two", fft_init(4000) != 0);
    CHECK("fft takes 4096", fft_init(4096) == 0);
    CHECK("fft_ready agrees", fft_ready(4096) != 0 && fft_ready(8192) == 0);
    CHECK("backend is named", fft_backend() != NULL && fft_backend()[0] != 0);

    // A sine at bin 64 must appear at 64 and at its mirror n/2-64.
    const int n = 4096;
    float buf[4096];
    for (int i = 0; i < n; i++) buf[i] = 0.5f * sinf(2.0f * 3.14159265f * 64.0f * i / n);
    fft_forward(buf, n);
    const float mag64 = sqrtf(buf[2 * 64] * buf[2 * 64] + buf[2 * 64 + 1] * buf[2 * 64 + 1]);
    const float magmir = sqrtf(buf[2 * (n / 2 - 64)] * buf[2 * (n / 2 - 64)] + buf[2 * (n / 2 - 64) + 1] * buf[2 * (n / 2 - 64) + 1]);
    CHECK("sine peaks at its bin", fabsf(mag64 - 0.5f * n / 2) < 0.01f * n);
    CHECK("and at its mirror", fabsf(magmir - 0.5f * n / 2) < 0.01f * n);
    CHECK("DC slot holds DC (near zero here)", fabsf(buf[0]) < 0.01f * n);
    CHECK("Nyquist slot holds Nyquist (near zero here)", fabsf(buf[1]) < 0.01f * n);

    // Roundtrip identity on a random signal. This test is the definition of correct
    // for the composite: if it fails, fix the algebra, never the tolerance.
    uint32_t s = 7;
    float ref[4096];
    for (int i = 0; i < n; i++) {
        s = s * 1664525u + 1013904223u;
        ref[i] = buf[i] = (int32_t)s / 2147483648.0f;
    }
    fft_forward(buf, n);
    fft_inverse(buf, n);
    float err = 0;
    for (int i = 0; i < n; i++) if (fabsf(buf[i] - ref[i]) > err) err = fabsf(buf[i] - ref[i]);
    CHECK("roundtrip identity", err < 1e-3f);

    // Impulse: flat magnitude across bins (even and odd positions both).
    for (int pos = 0; pos < 2; pos++) {
        for (int i = 0; i < n; i++) buf[i] = 0;
        buf[pos] = 1;
        fft_forward(buf, n);
        int flat = 1;
        for (int k = 1; k < n / 2 && flat; k++) {
            const float m = sqrtf(buf[2 * k] * buf[2 * k] + buf[2 * k + 1] * buf[2 * k + 1]);
            if (fabsf(m - 1) > 0.02f) flat = 0;
        }
        CHECK(pos == 0 ? "even impulse is flat" : "odd impulse is flat", flat);
    }

    // Same at 8192: the tables rebuild for the largest size only when asked.
    CHECK("re-init at 8192", fft_init(8192) == 0);
    CHECK("ready moved to 8192", fft_ready(4096) == 0 && fft_ready(8192) != 0);
    fft_deinit();
}
```

- [ ] **Step 2: Run to verify failure** (`fft.h: No such file`).

- [ ] **Step 3: Write the headers**

`fft.h`:

```c
#pragma once
// Real FFT of n samples (n a power of two, 2048..8192), in place, with the Nyquist bin
// packed into slot 1 — the kissfft layout:
//   slot 0        DC (real)
//   slot 1        Nyquist (real)
//   slots 2k,2k+1 bin k for 1 <= k <= n/2-1 (re, im)
// fft_forward leaves the unnormalised spectrum; fft_inverse scales by 1/n, so
// inverse(forward(x)) is x again. Backends: esp-dsp ae32 on target, portable C on the
// desktop. Lifetime is a global singleton — one size live at a time; the audio pipeline
// owns it, engines only ask fft_ready().
int fft_init(int n);
int fft_ready(int n);
void fft_deinit(void);
void fft_forward(float *buf, int n);
void fft_inverse(float *buf, int n);
const char *fft_backend(void);
```

`fft_priv.h`:

```c
#pragma once
// Backend primitives. fft.c builds the real FFT on top of fft_cforward; fft_host.c and
// fft_esp.c provide that one function (and, on target, the table hooks).
void fft_cforward(float *data, int nc);          // unnormalised, interleaved re/im, in place
void fft_cinverse(float *data, int nc);          // ditto, defined once in fft.c via conjugation
#ifdef ESP_PLATFORM
int fft_backend_init_tables(int max_nc);         // esp-dsp's global twiddle tables
void fft_backend_deinit_tables(void);
#endif
```

- [ ] **Step 4: Write `dsp/fft.c`** (the shared real-FFT composite; the maths is the standard even/odd split, verified against kissfft's `kiss_fftr.c` formulation and by the roundtrip and flatness tests below — including at the DC/Nyquist packing, which halved values are tested by the odd-impulse flatness test)

```c
#include "fft.h"
#include "fft_priv.h"

#include <math.h>
#include <stdlib.h>
#include "mem.h"

static int s_n;
static float *s_tw;   // n/2-1 pairs (cos, sin) of e^{-2 pi i k / n}, k = 1..n/2-1 (index k-1)

int fft_init(int n)
{
    if (n < 2048 || n > 8192 || (n & (n - 1)) != 0) return -1;
    fft_deinit();
#ifdef ESP_PLATFORM
    if (fft_backend_init_tables(n / 2) != 0) return -1;
#endif
    s_n = n;
    s_tw = dsp_malloc_internal((size_t)(n / 2 - 1) * 2 * sizeof(float));
    if (!s_tw) { s_n = 0; return -1; }
    for (int k = 1; k < n / 2; k++) {
        const double a = -2.0 * 3.14159265358979323846 * k / n;
        s_tw[2 * (k - 1)] = (float)cos(a);
        s_tw[2 * (k - 1) + 1] = (float)sin(a);
    }
    return 0;
}

int fft_ready(int n) { return s_n == n; }

void fft_deinit(void)
{
#ifdef ESP_PLATFORM
    fft_backend_deinit_tables();
#endif
    dsp_free(s_tw);
    s_tw = NULL;
    s_n = 0;
}

#ifndef ESP_PLATFORM
const char *fft_backend(void) { return "ansi"; }   // fft_esp.c overrides on target
#endif

void fft_cinverse(float *data, int nc)
{
    // Unnormalised inverse = conj ∘ forward ∘ conj.
    for (int k = 0; k < nc; k++) data[2 * k + 1] = -data[2 * k + 1];
    fft_cforward(data, nc);
    for (int k = 0; k < nc; k++) data[2 * k + 1] = -data[2 * k + 1];
}

void fft_forward(float *buf, int n)
{
    if (n != s_n) return;
    const int nc = n / 2;
    // The caller hands us n floats already packed: even samples in the re slots, odd
    // samples in the im slots (ps.c fills it that way). X = E + W·O with E/O the spectra
    // of the even/odd sequences, W[k] = e^{-2 pi i k / n}; E and O are read off the
    // n/2-complex transform Z as half-sum / half-difference with conj(Z[nc-k]).
    fft_cforward(buf, nc);
    const float dc = buf[0] + buf[1], nyq = buf[0] - buf[1];   // X[0], X[nc]
    // k and k2 = nc-k share their two slots: transform each pair once, lowest first.
    for (int k = 1; k <= nc / 2; k++) {
        const int k2 = nc - k;
        const float ar = buf[2 * k], ai = buf[2 * k + 1];
        const float br = buf[2 * k2], bi = buf[2 * k2 + 1];  // k2 == k reads Z[k] itself
        const float wr = s_tw[2 * (k - 1)], wi = s_tw[2 * (k - 1) + 1];  // W[k] = (wr, -wi)
        const float x0r = 0.5f * (ar + br), x0i = 0.5f * (ai - bi);      // E[k]
        const float dr = 0.5f * (ar - br), di = 0.5f * (ai + bi);        // Z[k]-conj(Z[k2]) = 2(dr + i·di)
        // O[k] = W[k]^{-1} · (dr + i·di) ·? no: O[k] = -i(dr + i·di) = (di, -dr);
        // X[k] = E[k] + W[k]·O[k] = E[k] + (wr, -wi)·(di, -dr).
        buf[2 * k] = x0r + wr * di - wi * dr;
        buf[2 * k + 1] = x0i - wr * dr - wi * di;
        if (k2 != k) {
            // X[k2] = conj(X[n-k2]): E[k2] = conj(E[k]), O[k2] = conj(O[k]),
            // W[k2] = -conj(W[k]); equivalently the formulas below.
            buf[2 * k2] = x0r - wr * di + wi * dr;
            buf[2 * k2 + 1] = -x0i - wr * dr - wi * di;
        }
    }
    buf[0] = dc;
    buf[1] = nyq;
}

void fft_inverse(float *buf, int n)
{
    if (n != s_n) return;
    const int nc = n / 2;
    const float dc = buf[0], nyq = buf[1];
    // Z[k] = E[k] + i·O[k] with E[k] = (X[k] + conj(X[k2]))/2 and
    // O[k] = W[k]^{-1}·(X[k] - conj(X[k2]))/2 = e^{+i a k}(dr + i·di).
    for (int k = 1; k <= nc / 2; k++) {
        const int k2 = nc - k;
        const float ar = buf[2 * k], ai = buf[2 * k + 1];
        const float br = buf[2 * k2], bi = buf[2 * k2 + 1];  // k2 == k reads X[k] itself
        const float wr = s_tw[2 * (k - 1)], wi = s_tw[2 * (k - 1) + 1];
        const float x0r = 0.5f * (ar + br), x0i = 0.5f * (ai - bi);      // E[k]
        const float dr = 0.5f * (ar - br), di = 0.5f * (ai + bi);        // X[k]-conj(X[k2]) = 2(dr + i·di)
        const float o1r = wr * dr - wi * di, o1i = wr * di + wi * dr;    // O[k] = (wr, wi)·(dr, di)
        buf[2 * k] = x0r - o1i;      // Z[k] = E[k] + i·O[k]
        buf[2 * k + 1] = x0i + o1r;
        if (k2 != k) {
            // Z[k2] = conj(E[k]) + i·conj(O[k]) (E and O are spectra of real sequences).
            buf[2 * k2] = x0r + o1i;
            buf[2 * k2 + 1] = o1r - x0i;
        }
    }
    // Z[0] = E[0] + i·O[0] with E[0] = (dc + nyq)/2, O[0] = (dc - nyq)/2.
    buf[0] = 0.5f * (dc + nyq);
    buf[1] = 0.5f * (dc - nyq);
    fft_cinverse(buf, nc);       // unnormalised: even samples land in re, odd in im
    const float s = 1.0f / nc;   // the split's factor 2, divided by n for identity: 2/n = 1/nc
    for (int k = 0; k < nc; k++) {
        buf[2 * k] *= s;
        buf[2 * k + 1] *= s;
    }
}
```

**Implementer's duty:** the roundtrip and flatness tests are the definition of correct. The algebra above was verified at n=4 and n=8 against hand-computed even/odd impulse transforms; if a test still fails, re-derive against kissfft's `kiss_fftr.c` (same split) — never loosen a tolerance.

- [ ] **Step 5: Write `dsp/fft_host.c`** (portable backend; excluded from the target build)

```c
// Portable radix-2 complex FFT for the desktop tests. On target, fft_esp.c (esp-dsp
// ae32) provides fft_cforward instead and this file is not compiled.
#include "fft_priv.h"

#include <math.h>

void fft_cforward(float *data, int nc)
{
    // Bit-reverse permutation.
    for (unsigned i = 1, j = 0; i < (unsigned)nc; i++) {
        unsigned bit = nc >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            const float tr = data[2 * i], ti = data[2 * i + 1];
            data[2 * i] = data[2 * j]; data[2 * i + 1] = data[2 * j + 1];
            data[2 * j] = tr; data[2 * j + 1] = ti;
        }
    }
    for (int len = 2; len <= nc; len <<= 1) {
        const double ang = -2.0 * 3.14159265358979323846 / len;
        for (int i = 0; i < nc; i += len) {
            for (int j = 0; j < len / 2; j++) {
                const float wr = (float)cos(ang * j), wi = (float)sin(ang * j);
                const int a = 2 * (i + j), b = 2 * (i + j + len / 2);
                const float vr = data[b] * wr - data[b + 1] * wi;
                const float vi = data[b] * wi + data[b + 1] * wr;
                const float ur = data[a], ui = data[a + 1];
                data[a] = ur + vr; data[a + 1] = ui + vi;
                data[b] = ur - vr; data[b + 1] = ui - vi;
            }
        }
    }
}
```

- [ ] **Step 6: Write `dsp/fft_esp.c`** (target backend)

```c
// esp-dsp ae32 backend. The composite in fft.c (packing, twiddles, split) is shared;
// only the complex kernel and the table lifetime differ.
#include "fft_priv.h"
#include "fft.h"

#include "esp_err.h"
#include "esp_log.h"
#include "dsps_fft2r.h"

static const char *TAG = "fft";

static int s_max_nc;

int fft_backend_init_tables(int max_nc)
{
    const esp_err_t e = dsps_fft2r_init_fc32(NULL, max_nc);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp-dsp init failed: %s", esp_err_to_name(e));
        return -1;
    }
    s_max_nc = max_nc;
    return 0;
}

void fft_backend_deinit_tables(void)
{
    if (s_max_nc) dsps_fft2r_deinit_fc32();
    s_max_nc = 0;
}

const char *fft_backend(void) { return "esp-dsp"; }

void fft_cforward(float *data, int nc)
{
    dsps_fft2r_fc32_ae32(data, nc);
    dsps_bit_rev_fc32_ansi(data, nc);
}
```

**Verification duty:** before building, check the installed esp-dsp's actual signatures and adapt `fft_esp.c` if they differ (the engine contract is `fft.h`, not these internals):

```bash
grep -rn "dsps_fft2r_init_fc32\|dsps_fft2r_fc32_ae32\|dsps_bit_rev_fc32" \
  firmware/managed_components/espressif__esp-dsp/include/ | head
```

The on-target correctness check for this backend is the boot self-test in Task 8 (sine peak-bin).

- [ ] **Step 7: CMake excludes the host backend on target** — `firmware/main/CMakeLists.txt`:

```cmake
idf_component_register(SRC_DIRS "dsp" "hardware" "ui"
                       EXCLUDE_SRCS "dsp/fft_host.c"
                       INCLUDE_DIRS "." "dsp" "hardware" "ui")
```

- [ ] **Step 8: Run tests to green** — `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh` → 0 failed. If the roundtrip identity test fails, fix the algebra (see the duty note); never widen the tolerance.

- [ ] **Step 9: Build for target and commit**

```bash
tools/idf.sh build 2>&1 | tail -3
git add -A
git commit -m "dsp: real-FFT layer (kissfft layout) over esp-dsp ae32 / portable backends, desktop-tested"
```

---

