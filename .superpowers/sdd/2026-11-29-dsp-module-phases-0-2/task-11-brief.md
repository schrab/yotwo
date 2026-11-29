### Task 11: Paulstretch core c — spread and tone parameters

**Files:**
- Modify: `firmware/main/dsp/ps.c` (`ps_set_spread`, `ps_set_tone` bodies; tilt + floor application in the synthesis path; `tilt` and `frame_work` buffers)

**Interfaces:**
- Produces: working `spread` (0..1, 0.5 neutral; ±18 dB one-pole tilt across the analysis band) and `tone` (0..1; raises the magnitude floor toward `tone × mean(mag)` — the tonal-vs-noise balance). Declarations were already in `ps.h` from Task 9's interface — add them there if not:

```c
void ps_set_spread(ps_t *ps, float v);   // 0..1, 0.5 neutral
void ps_set_tone(ps_t *ps, float v);     // 0..1
```

- [ ] **Step 1: Write the failing tests** (append; add calls to `main()`):

```c
static void test_ps_params(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 1, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    static float in[4096 * 2], out[512 * 2];

    // Broadband input; a high spread must tilt energy downward relative to a low one.
    uint32_t s = 5;
    for (int i = 0; i < 4096; i++) {
        s = s * 1664525u + 1013904223u;
        const float v = (int32_t)s / 2147483648.0f * 0.3f;
        in[2 * i] = v; in[2 * i + 1] = v;
    }
    double ratio[2];   // low-band / high-band energy of the emitted audio, per setting
    for (int variant = 0; variant < 2; variant++) {
        ps_t *ps = ps_new(&cfg, &mem);
        ps_set_stretch(ps, 8);
        ps_set_spread(ps, variant == 0 ? 0.9f : 0.1f);
        // Accumulate one window of steady-state output, then FFT it.
        static float acc[4096];
        long filled = 0;
        while (filled < 4096) {
            if (ps_input_needed(ps)) { ps_feed(ps, in, 4096); continue; }
            const int hop = ps_step(ps, out);
            if (!hop) break;
            for (int j = 0; j < hop && filled < 4096; j++) acc[filled++] = out[2 * j];
        }
        fft_forward(acc, 4096);
        double lo = 0, hi = 0;
        for (int k = 2; k < 40; k++) lo += acc[2 * k] * acc[2 * k] + acc[2 * k + 1] * acc[2 * k + 1];
        for (int k = 500; k < 2047; k++) hi += acc[2 * k] * acc[2 * k] + acc[2 * k + 1] * acc[2 * k + 1];
        ratio[variant] = lo / (hi + 1e-30);
        ps_free(ps);
    }
    CHECK("spread 0.9 tilts low harder than 0.1", ratio[0] > 4.0 * ratio[1]);

    // Tone: silent input with tone=0.5 must produce an audible floor; tone=0, silence.
    double with_tone = 0, without = 0;
    static float zeros[4096 * 2];
    memset(zeros, 0, sizeof(zeros));
    for (int variant = 0; variant < 2; variant++) {
        ps_t *ps = ps_new(&cfg, &mem);
        ps_set_stretch(ps, 8);
        ps_set_tone(ps, variant == 0 ? 0.5f : 0.0f);
        long produced = 0;
        double p = 0;
        while (produced < 64 * 512) {
            if (ps_input_needed(ps)) { ps_feed(ps, zeros, 4096); continue; }
            const int hop = ps_step(ps, out);
            if (!hop) break;
            for (int j = 0; j < hop * 2; j++) p += (double)out[j] * out[j];
            produced += hop;
        }
        if (variant == 0) with_tone = p / produced; else without = p / produced;
        ps_free(ps);
    }
    CHECK("tone raises the floor on silence", with_tone > 1e-9 && with_tone > 100 * without);
    CHECK("tone 0 keeps silence silent", without < 1e-12);
}
```

(These tests use the shared `fft_init(4096)` tables already live in `main()`.)

- [ ] **Step 2: Implement.** `ps_new` gains one shared `tilt` buffer and, per channel, a `frame_work` bins buffer (replace the per-channel `tilt` mentioned nowhere in Task 9's struct — add `float *tilt;` to `struct ps_t` (shared) and `float *frame_work;` to `struct chan`):

```c
    ps->tilt = ps->mem.alloc((size_t)(cfg->n / 2 + 1) * sizeof(float));
    ...
    for (int i = 0; i <= cfg->n / 2; i++) ps->tilt[i] = 1.0f;   // 0.5 = neutral
    ...
    ch->frame_work = ps->mem.alloc(bins * sizeof(float));
```

`ps_set_spread` / `ps_set_tone`:

```c
void ps_set_spread(ps_t *ps, float v)
{
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    ps->spread = v;
    // One-pole tilt: ±18 dB across the analysis band, 0.5 = flat.
    const float tilt_db = (v - 0.5f) * 36.0f;
    for (int k = 0; k <= ps->cfg.n / 2; k++) {
        ps->tilt[k] = powf(10.0f, tilt_db * (float)k / (ps->cfg.n / 2) / 20.0f);
    }
}

void ps_set_tone(ps_t *ps, float v)
{
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    ps->tone = v;
}
```

(add `float spread, tone;` to `struct ps_t`, initialised to 0.5 and 0 in `ps_new`.)

In the synthesis path, between the frame selection and the phase loop:

```c
        // Spectral tilt and the tone floor, into scratch (frame may be the read-only mix).
        float mean = 0;
        for (int k = 0; k <= n / 2; k++) mean += frame[k] * ps->tilt[k];
        mean /= (float)(n / 2 + 1);
        const float floor_mag = ps->tone * mean;
        for (int k = 0; k <= n / 2; k++) {
            float m = frame[k] * ps->tilt[k];
            if (m < floor_mag) m = floor_mag;
            ch->frame_work[k] = m;
        }
```

and the phase loop reads `ch->frame_work[k]` instead of `frame[k]`.

- [ ] **Step 3: Run to green**, commit:

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
git add -A
git commit -m "dsp: paulstretch spread (spectral tilt) and tone (magnitude floor) parameters"
```

---

