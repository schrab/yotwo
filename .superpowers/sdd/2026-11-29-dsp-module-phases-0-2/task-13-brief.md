### Task 13: Paulstretch core e — golden test against the numpy reference

**Files:**
- Create: `tools/tests/gen_reference.py`
- Create: `tools/tests/testdata/` (`in_stereo.f32`, `ref_out.f32` — generated and **committed**, so the golden test runs without numpy on other machines; ~1.4 MB each)
- Modify: `tools/tests/dsp_test_main.c`, `tools/tests/dsp_units.sh` (pass the testdata dir as argv[1])

**Interfaces:**
- Consumes: the final `ps.c` (D=1 path). Produces: proof the engine matches an independent implementation of the algorithm, per the spec's testing section.

- [ ] **Step 1: Write `tools/tests/gen_reference.py`** (numpy implements the same algorithm with its own random phases):

```python
#!/usr/bin/env python3
# Generates the golden reference for the paulstretch engine test: an 8-second stereo
# test signal and the output of a numpy implementation of the same algorithm
# (Hann analysis + synthesis, K-fold overlap-add, random phases, stretch S).
# Writes plain float32 binaries (interleaved stereo): in_stereo.f32, ref_out.f32.
import numpy as np
import os

N, K, S, FS = 4096, 8, 8, 22050
SECONDS = 8
here = os.path.dirname(os.path.abspath(__file__))
rng = np.random.default_rng(1234)

t = np.arange(FS * SECONDS) / FS
# A structured signal: two tones, a slow sweep, and an amplitude envelope.
lfo = 0.5 + 0.5 * np.sin(2 * np.pi * 0.2 * t)
x = (0.3 * np.sin(2 * np.pi * 110 * t) + 0.25 * np.sin(2 * np.pi * 220.5 * t)
     + 0.2 * np.sin(2 * np.pi * (400 + 300 * t / SECONDS) * t) + 0.15 * rng.standard_normal(len(t)))
x *= lfo
stereo = np.stack([x, np.roll(x, 200)], axis=1).astype(np.float32)
stereo.tofile(os.path.join(here, "testdata", "in_stereo.f32"))

w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N)
hop = N // K
ola = np.zeros(N)
out = []
pos = 0.0
total = len(stereo) - N
while pos + N < total:
    frame = stereo[int(pos):int(pos) + N] * w[:, None]
    spec = np.fft.rfft(frame, axis=0)
    mag = np.abs(spec)                                    # (N/2+1, 2)
    phases = np.exp(2j * np.pi * rng.random(mag.shape))
    y = np.fft.irfft(mag * phases, n=N, axis=0) * w[:, None] * (8 / (3 * K))
    ola += y
    out.append(ola[:hop].copy())
    ola = np.concatenate([ola[hop:], np.zeros(hop)])
    pos += N / (K * S)
out = np.concatenate(out).astype(np.float32)
out.tofile(os.path.join(here, "testdata", "ref_out.f32"))
print(f"wrote in_stereo.f32 ({len(stereo)} frames) and ref_out.f32 ({len(out)} frames)")
```

- [ ] **Step 2: Generate the testdata**

```bash
mkdir -p tools/tests/testdata
PATH="$HOME/bin:$PATH" python tools/tests/gen_reference.py
```

Expected: `wrote in_stereo.f32 (176400 frames) and ref_out.f32 (...)` in seconds.

- [ ] **Step 3: Write the golden test** (append; add `test_ps_golden(argc > 1 ? argv[1] : "tools/tests/testdata");` to `main()` — adjust `main`'s signature to `int main(int argc, char **argv)`; dsp_units.sh's last line becomes `"$OUT" "$(dirname "$0")/testdata"`):

```c
#include <math.h>

static double pearson(const double *a, const double *b, int n)
{
    double ma = 0, mb = 0;
    for (int i = 0; i < n; i++) { ma += a[i]; mb += b[i]; }
    ma /= n; mb /= n;
    double num = 0, da = 0, db = 0;
    for (int i = 0; i < n; i++) {
        num += (a[i] - ma) * (b[i] - mb);
        da += (a[i] - ma) * (a[i] - ma);
        db += (b[i] - mb) * (b[i] - mb);
    }
    return num / sqrt(da * db);
}

static float *read_f32(const char *path, long *n_frames)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long bytes = ftell(f);
    fseek(f, 0, SEEK_SET);
    float *buf = malloc(bytes);
    if (buf && fread(buf, 1, bytes, f) != (size_t)bytes) { free(buf); buf = NULL; }
    fclose(f);
    *n_frames = buf ? bytes / 8 : 0;   // interleaved stereo float32: 8 bytes per frame
    return buf;
}

static void test_ps_golden(const char *dir)
{
    char path[512];
    long in_frames = 0, ref_frames = 0;
    snprintf(path, sizeof(path), "%s/in_stereo.f32", dir);
    float *in = read_f32(path, &in_frames);
    snprintf(path, sizeof(path), "%s/ref_out.f32", dir);
    float *ref = read_f32(path, &ref_frames);
    CHECK("golden testdata present", in && ref && in_frames > 100000 && ref_frames > 10000);
    if (!in || !ref) { free(in); free(ref); return; }

    // The reference was made at FS = 22050, N = 4096, K = 8, S = 8, decim = 1.
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 1, .channels = 2, .sample_rate = 22050 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("golden engine allocs", ps != NULL);
    if (!ps) { free(in); free(ref); return; }
    ps_set_stretch(ps, 8.0f);

    // Run the whole input through, collecting output.
    long cap = 1 << 16, produced = 0;
    float *got = malloc(cap * 2 * sizeof(float));
    long in_pos = 0;
    for (int guard = 0; guard < 1000000; guard++) {
        const int need = ps_input_needed(ps);
        if (need) {
            if (in_pos + need > in_frames) break;   // input exhausted
            ps_feed(ps, in + 2 * in_pos, need);
            in_pos += need;
            continue;
        }
        static float out[512 * 2];
        const int hop = ps_step(ps, out);
        if (!hop) break;
        if (produced + hop > cap) {
            cap *= 2;
            got = realloc(got, cap * 2 * sizeof(float));
        }
        memcpy(got + 2 * produced, out, (size_t)hop * 2 * sizeof(float));
        produced += hop;
    }
    CHECK("golden produced comparable lengths", produced > ref_frames / 3);

    // Band-energy envelopes of both sides (16 bands per 4096-frame window, hop 2048),
    // correlated per band over the shorter of the two. Phase-randomised engines never
    // match in the time domain; band envelopes do.
    const int win = 4096, hop_w = 2048;
    const int wa = (int)(produced / hop_w), wb = (int)(ref_frames / hop_w);
    const int wcount = (wa < wb ? wa : wb) - 1;
    double (*ba)[FEAT_BANDS] = malloc(wcount * sizeof(*ba));
    double (*bb)[FEAT_BANDS] = malloc(wcount * sizeof(*bb));
    float wbuf[4096];
    for (int w = 0; w < wcount; w++) {
        feat_t fa, fb;
        // engine output: average the two channels into one analysis signal
        for (int i = 0; i < win; i++) {
            const long p = 2 * (w * hop_w + i);
            wbuf[i] = 0.5f * (got[p] + got[p + 1]);
        }
        fft_forward(wbuf, win);
        feat_extract(wbuf, win / 2, 22050.0f / win, &fa);
        for (int i = 0; i < FEAT_BANDS; i++) ba[w][i] = fa.bands[i];
        for (int i = 0; i < win; i++) {
            const long p = 2 * (w * hop_w + i);
            wbuf[i] = 0.5f * (ref[p] + ref[p + 1]);
        }
        fft_forward(wbuf, win);
        feat_extract(wbuf, win / 2, 22050.0f / win, &fb);
        for (int i = 0; i < FEAT_BANDS; i++) bb[w][i] = fb.bands[i];
    }
    double sum = 0;
    for (int b = 0; b < FEAT_BANDS; b++) {
        double a[512], c[512];
        for (int w = 0; w < wcount; w++) { a[w] = ba[w][b]; c[w] = bb[w][b]; }
        sum += pearson(a, c, wcount);
    }
    CHECK("golden: mean band correlation > 0.85", sum / FEAT_BANDS > 0.85);
    free(ba); free(bb); free(got); free(in); free(ref);
    ps_free(ps);
}
```

- [ ] **Step 4: Run to green**

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
```

Expected: all suites 0 failed. A correlation failure here means the C engine deviates from the algorithm (window, OLA constant, hop accounting) — fix the engine, not the threshold.

- [ ] **Step 5: Commit**

```bash
git add tools/tests/gen_reference.py tools/tests/testdata tools/tests/dsp_test_main.c tools/tests/dsp_units.sh
git commit -m "dsp: golden test vs numpy paulstretch reference (band-envelope correlation)"
```

---

