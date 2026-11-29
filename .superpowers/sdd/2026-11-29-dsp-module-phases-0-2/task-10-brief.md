### Task 10: Paulstretch core b — analysis, synthesis, energy test

**Files:**
- Modify: `firmware/main/dsp/ps.c` (replace the stub with the real DSP), `firmware/main/dsp/ps.h` (add magnitude accessors)
- Modify: `tools/tests/dsp_test_main.c`

**Interfaces:**
- Produces: `int ps_bins(const ps_t *ps)` (n/2+1), `const float *ps_mags(const ps_t *ps)` (channel 0's newest analysis frame, bin 0 = DC, bin n/2 = Nyquist — the layout `feat_extract` consumes; NULL before the first analysis), `float ps_bin_hz(const ps_t *ps)` (uses `ps_cfg_t.sample_rate`).

- [ ] **Step 1: Write the failing tests** (append; add `test_ps_energy();` to `main()`):

```c
static void test_ps_energy(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 1, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("ps energy allocs", ps != NULL);
    ps_set_stretch(ps, 4.0f);

    // White-ish noise at RMS 0.2 in; the window²-OLA output keeps that level.
    static float in[4096 * 2], out[512 * 2];
    uint32_t s = 99;
    double p_out = 0;
    long hops_done = 0;
    for (int block = 0; block < 300 && hops_done < 208; block++) {
        for (int i = 0; i < 4096; i++) {
            s = s * 1664525u + 1013904223u;
            const float v = (int32_t)s / 2147483648.0f * 0.2f;
            in[2 * i] = v; in[2 * i + 1] = v;
        }
        ps_feed(ps, in, 4096);
        for (;;) {
            if (ps_input_needed(ps)) break;
            const int hop = ps_step(ps, out);
            if (!hop) break;
            hops_done++;
            if (hops_done > 8) {   // skip the OLA fill-in transient at the head
                for (int j = 0; j < hop * 2; j++) p_out += (double)out[j] * out[j];
            }
        }
    }
    const long measured = hops_done - 8;
    const double rms_out = sqrt(p_out / (measured * 2));
    CHECK("stretched noise keeps its level", rms_out > 0.14 && rms_out < 0.29);

    // A 110 Hz sine stays a 110 Hz-ish drone: the analysis magnitudes must concentrate
    // near bin 10 (110 / (44100/4096) ≈ 10.2).
    for (int i = 0; i < 4096; i++) {
        const float v = 0.4f * sinf(2.0f * 3.14159265f * 110.0f * i / 44100.0f);
        in[2 * i] = v; in[2 * i + 1] = v;
    }
    for (int block = 0; block < 40; block++) {
        ps_feed(ps, in, 4096);
        for (;;) {
            if (ps_input_needed(ps)) break;
            if (!ps_step(ps, out)) break;
        }
    }
    double near = 0, far = 0;
    const int bins = ps_bins(ps);
    for (int k = 1; k < bins; k++) {
        const float m = ps_mags(ps)[k];
        if (k >= 8 && k <= 13) near += m * m; else far += m * m;
    }
    CHECK("the drone's energy concentrates near 110 Hz",
          near > 4.0 * far / (bins - 7));
    ps_free(ps);
}
```

- [ ] **Step 2: Run to verify failure** (the stub emits silence; the level test fails).

- [ ] **Step 3: Replace the stub in `ps_step` with the real DSP.** The analysis block (inside `if (ch->d == 0 && !ps->frozen)`, replacing the `Task 10 replaces this stub` comment):

```c
            // Analysis: the last n samples, windowed, FFT'd, magnitudes kept.
            const int start = (ch->hist_pos - n + 2 * n) % (2 * n);
            for (int i = 0; i < n; i++) {
                ps->fftbuf[i] = ch->hist[(start + i) % (2 * n)] * ps->win[i];
            }
            fft_forward(ps->fftbuf, n);
            // Rotate the magnitude buffers: the frame being computed takes the oldest
            // buffer; the previous newest stays as the interpolation partner.
            float *dst = ch->mag_old;
            ch->mag_old = ch->mag_new;
            ch->mag_new = dst;
            ch->mag_new[0] = fabsf(ps->fftbuf[0]);       // DC
            ch->mag_new[n / 2] = fabsf(ps->fftbuf[1]);   // Nyquist
            for (int k = 1; k < n / 2; k++) {
                ch->mag_new[k] = sqrtf(ps->fftbuf[2 * k] * ps->fftbuf[2 * k] +
                                       ps->fftbuf[2 * k + 1] * ps->fftbuf[2 * k + 1]);
            }
            ch->d = ps->cfg.decim;
```

- [ ] **Step 4: The synthesis block** — replacing the zero-fill stub (the `Task 10: magnitudes -> ...` comment line), after the analysis block:

```c
        // Synthesis: magnitudes (blended when decimating), random phases, IFFT,
        // window again, overlap-add, emit the hop.
        const float *frame;
        if (ch->mag_old == NULL || ps->frozen || ps->cfg.decim == 1) {
            frame = ch->mag_new;
        } else {
            // Blend the two most recent frames as the newer one ages toward the next
            // analysis. Phases are random anyway; nobody can hear the interpolation.
            float w = (float)(ps->cfg.decim - ch->d) / (float)(ps->cfg.decim - 1);
            if (w < 0) w = 0;
            if (w > 1) w = 1;
            for (int k = 0; k <= n / 2; k++) {
                ch->mag_mix[k] = ch->mag_old[k] + (ch->mag_new[k] - ch->mag_old[k]) * w;
            }
            frame = ch->mag_mix;
        }
        for (int k = 0; k <= n / 2; k++) {
            const uint32_t r = rng_next(&ps->rng[c]);
            const float m = frame[k];
            if (k == 0) {
                ps->fftbuf[0] = (r & 1) ? m : -m;          // DC: real, random sign
            } else if (k == n / 2) {
                ps->fftbuf[1] = (r & 1) ? m : -m;          // Nyquist: real, random sign
            } else {
                const int li = (r >> 1) & (PS_LUT - 1);
                ps->fftbuf[2 * k] = m * ps->lut[2 * li];
                ps->fftbuf[2 * k + 1] = m * ps->lut[2 * li + 1];
            }
        }
        fft_inverse(ps->fftbuf, n);
        // Window again, and normalise: Hann² summed over k hops is the constant 3k/8.
        // (fft_inverse already divided by n, so the COLA constant alone gives unity.)
        const float gain = 8.0f / (3.0f * ps->cfg.k);
        for (int i = 0; i < n; i++) {
            ps->fftbuf[i] *= ps->win[i] * ps->win[i] * gain;
        }
        for (int j = 0; j < n; j++) {
            ch->ola[(ch->ola_head + j) % n] += ps->fftbuf[j];
        }
        for (int j = 0; j < hop; j++) {
            const int idx = (ch->ola_head + j) % n;
            out[(size_t)j * ps->nch + c] = ch->ola[idx];
            ch->ola[idx] = 0;
        }
        ch->ola_head = (ch->ola_head + hop) % n;
```

then the existing accounting (`acc +=`, `d--`) stays as-is after the emit. Note the blend uses `ch->d` **before** the decrement, which the code order above already guarantees.

- [ ] **Step 5: Add the accessors** to `ps.c` (+ declarations in `ps.h`):

```c
int ps_bins(const ps_t *ps) { return ps->cfg.n / 2 + 1; }
const float *ps_mags(const ps_t *ps) { return ps->ch[0].mag_new; }
float ps_bin_hz(const ps_t *ps) { return ps->cfg.sample_rate / ps->cfg.n; }
```

- [ ] **Step 6: Run to green.** The level test's bounds are not loosened; a failure means the OLA constant or the window ordering is wrong — fix that.

- [ ] **Step 7: Commit**

```bash
git add -A
git commit -m "dsp: paulstretch analysis/synthesis (window-FFT-mags, phase LUT, IFFT, OLA), energy-tested"
```

---

