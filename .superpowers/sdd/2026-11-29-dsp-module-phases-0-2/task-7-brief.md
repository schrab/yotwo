### Task 7: Audio features (`dsp/features`) + host tests

**Files:**
- Create: `firmware/main/dsp/features.h`, `firmware/main/dsp/features.c`
- Modify: `tools/tests/dsp_test_main.c`, `tools/tests/dsp_units.sh` (add features.c)

**Interfaces:**
- Produces: `#define FEAT_BANDS 16`; `typedef struct { float rms, peak, bands[FEAT_BANDS], centroid; } feat_t;`; `void feat_extract(const float *mags, int nbins, float bin_hz, feat_t *out)` (mags in the `fft.h` packed layout: slot 0 DC, slot 1 Nyquist, 2k/2k+1 = bin k; `nbins` = n/2; bands are **unnormalised mean power** per log-spaced band 30 Hz–14 kHz); `float feat_rms(const float *s, int n)`, `float feat_peak(const float *s, int n)`. Task 8's pipeline fills `feat_t` from engine magnitudes + output samples.

- [ ] **Step 1: Write the failing tests** (append; add features.c to dsp_units.sh):

```c
#include "features.h"

static void test_features(void)
{
    // Sine at bin 150-ish (bin_hz = 44100/4096 ≈ 10.766): 1615 Hz.
    const int n = 4096, nbins = n / 2;
    static float mags[4096];  // packed layout buffer, n floats
    memset(mags, 0, sizeof(mags));
    const float bin_hz = 44100.0f / n;
    const int k0 = (int)(1615.0f / bin_hz);
    mags[2 * k0] = 100; mags[2 * k0 + 1] = 0;
    mags[2 * (nbins - k0)] = 100;  // mirror
    feat_t f;
    feat_extract(mags, nbins, bin_hz, &f);
    int best = 0;
    for (int b = 1; b < FEAT_BANDS; b++) if (f.bands[b] > f.bands[best]) best = b;
    // Band edges are 30·(14000/30)^(b/16): 1615 Hz sits in band 9 or 10.
    CHECK("sine lands in band 9 or 10", best == 9 || best == 10);
    CHECK("other bands are near zero", f.bands[(best + 4) % FEAT_BANDS] < 1e-3f);
    CHECK("centroid sits mid-band-range", f.centroid > 0.5f && f.centroid < 0.72f);

    // DC and Nyquist slots must not leak into the bands.
    mags[0] = 5000; mags[1] = 5000;
    feat_extract(mags, nbins, bin_hz, &f);
    int best2 = 0;
    for (int b = 1; b < FEAT_BANDS; b++) if (f.bands[b] > f.bands[best2]) best2 = b;
    CHECK("DC/Nyquist ignored", best2 == 9 || best2 == 10);

    const float sig[8] = { 1, 1, 1, 1, -1, -1, -1, -1 };
    CHECK("rms of square", fabsf(feat_rms(sig, 8) - 1) < 1e-6f);
    CHECK("peak of square", feat_peak(sig, 8) == 1);
    const float zeros[8] = { 0 };
    CHECK("rms of silence", feat_rms(zeros, 8) == 0);
}
```

- [ ] **Step 2: Run to verify failure.**

- [ ] **Step 3: Write `features.h` / `features.c`**

`features.h`:

```c
#pragma once
// Audio features for the visualiser: loudness, a 16-band log spectrum and a spectral
// centroid, extracted from the paulstretch engine's analysis magnitudes (which are
// already computed — no extra FFT anywhere). Unnormalised: the viz plan decides scaling.
#define FEAT_BANDS 16

typedef struct {
    float rms, peak;
    float bands[FEAT_BANDS];  // mean power per band, 30 Hz .. 14 kHz, log spaced
    float centroid;           // 0..1 across the band range
} feat_t;

void feat_extract(const float *mags, int nbins, float bin_hz, feat_t *out);
float feat_rms(const float *s, int n);
float feat_peak(const float *s, int n);
```

`features.c`:

```c
#include "features.h"

#include <math.h>

#define F_LO 30.0f
#define F_HI 14000.0f

void feat_extract(const float *mags, int nbins, float bin_hz, feat_t *out)
{
    for (int b = 0; b < FEAT_BANDS; b++) out->bands[b] = 0;
    out->centroid = 0;
    if (bin_hz <= 0 || nbins < 2) return;
    float power[FEAT_BANDS] = { 0 };
    float centre_sum = 0, centre_w = 0;
    for (int k = 1; k < nbins - 1; k++) {   // DC (slot 0) and Nyquist (slot 1) stay out
        const float re = mags[2 * k], im = mags[2 * k + 1];
        const float p = re * re + im * im;
        const float f = k * bin_hz;
        if (f < F_LO || f >= F_HI) continue;
        int b = (int)(FEAT_BANDS * logf(f / F_LO) / logf(F_HI / F_LO));
        if (b < 0) b = 0;
        if (b >= FEAT_BANDS) b = FEAT_BANDS - 1;
        power[b] += p;
        centre_sum += (float)k * p;
        centre_w += p;
    }
    for (int b = 0; b < FEAT_BANDS; b++) {
        const float lo = F_LO * powf(F_HI / F_LO, (float)b / FEAT_BANDS);
        const float hi = F_LO * powf(F_HI / F_LO, (float)(b + 1) / FEAT_BANDS);
        const int bins = (int)((hi - lo) / bin_hz) + 1;
        out->bands[b] = power[b] / (bins > 0 ? bins : 1);
    }
    if (centre_w > 0) {
        const float f_c = (centre_sum / centre_w) * bin_hz;
        out->centroid = logf(f_c / F_LO) / logf(F_HI / F_LO);
    }
}

float feat_rms(const float *s, int n)
{
    if (n <= 0) return 0;
    float sum = 0;
    for (int i = 0; i < n; i++) sum += s[i] * s[i];
    return sqrtf(sum / n);
}

float feat_peak(const float *s, int n)
{
    float peak = 0;
    for (int i = 0; i < n; i++) if (fabsf(s[i]) > peak) peak = fabsf(s[i]);
    return peak;
}
```

- [ ] **Step 4: Run to green**, build for target, commit:

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
tools/idf.sh build 2>&1 | tail -3
git add -A
git commit -m "dsp: audio features (16 log bands + centroid from engine magnitudes), desktop-tested"
```

---

