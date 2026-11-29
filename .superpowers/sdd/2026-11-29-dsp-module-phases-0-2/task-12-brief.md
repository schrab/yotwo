### Task 12: Paulstretch core d — freeze and analysis decimation, envelope-tested

**Files:**
- Modify: `firmware/main/dsp/ps.c` (freeze behaviour is mostly present from Task 9's accounting; this task verifies `decim > 1` through the real path and fixes what the tests expose)

- [ ] **Step 1: Write the failing tests** (append; add `test_ps_freeze_decim();` to `main()`):

```c
static void test_ps_freeze_decim(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 4, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    static float in[4096 * 2], out[512 * 2];
    uint32_t s = 3;
    for (int i = 0; i < 4096; i++) {
        s = s * 1664525u + 1013904223u;
        const float v = (int32_t)s / 2147483648.0f * 0.3f;
        in[2 * i] = v; in[2 * i + 1] = v;
    }
    ps_t *ps = ps_new(&cfg, &mem);
    ps_set_stretch(ps, 20);
    while (ps_input_needed(ps)) ps_feed(ps, in, ps_input_needed(ps));
    for (int i = 0; i < 8 && !ps_input_needed(ps); i++) ps_step(ps, out);   // warm up

    ps_set_freeze(ps, true);
    CHECK("frozen engine is not hungry", ps_input_needed(ps) == 0);
    static float prev[512 * 2];
    memcpy(prev, out, sizeof(prev));
    int changing = 0;
    for (int i = 0; i < 50; i++) {
        if (ps_step(ps, out) != 512) break;
        double diff = 0;
        for (int j = 0; j < 512 * 2; j++) diff += (out[j] - prev[j]) * (out[j] - prev[j]);
        memcpy(prev, out, sizeof(prev));
        if (diff > 1e-10) changing++;
    }
    CHECK("frozen output keeps evolving (phases re-randomise)", changing >= 45);
    CHECK("frozen engine never asks for input", ps_input_needed(ps) == 0);
    ps_set_freeze(ps, false);
    CHECK("unfreezing resumes feeding", ps_input_needed(ps) > 0);
    ps_free(ps);

    // Decimation: D=4 tracks D=1 in output energy envelope.
    ps_cfg_t c1 = cfg; c1.decim = 1;
    ps_t *pa = ps_new(&c1, &mem), *pb = ps_new(&cfg, &mem);
    ps_set_stretch(pa, 20); ps_set_stretch(pb, 20);
    static float oa[512 * 2], ob[512 * 2];
    double ea[256] = { 0 }, eb[256] = { 0 };
    int wi = 0;
    for (int block = 0; block < 400 && wi < 256; block++) {
        ps_feed(pa, in, 4096);
        ps_feed(pb, in, 4096);
        for (;;) {
            const int need_a = ps_input_needed(pa), need_b = ps_input_needed(pb);
            if (need_a || need_b) break;
            const int ha = ps_step(pa, oa), hb = ps_step(pb, ob);
            if (!ha || !hb) break;
            double sa = 0, sb = 0;
            for (int j = 0; j < 512 * 2; j++) { sa += oa[j] * oa[j]; sb += ob[j] * ob[j]; }
            ea[wi] = sa; eb[wi] = sb;
            wi++;
            break;   // one hop per feed-cycle pair keeps both engines in lockstep
        }
    }
    CHECK("both engines produced", wi == 256);
    double ma = 0, mb = 0;
    for (int i = 0; i < wi; i++) { ma += ea[i]; mb += eb[i]; }
    ma /= wi; mb /= wi;
    double num = 0, da = 0, db = 0;
    for (int i = 0; i < wi; i++) {
        num += (ea[i] - ma) * (eb[i] - mb);
        da += (ea[i] - ma) * (ea[i] - ma);
        db += (eb[i] - mb) * (eb[i] - mb);
    }
    const double corr = num / sqrt(da * db);
    CHECK("D=4 tracks D=1 (envelope corr > 0.98)", corr > 0.98);
    ps_free(pa); ps_free(pb);
}
```

- [ ] **Step 2: Run to verify failure.** Likely failures: the D=4 blend clamping, or the freeze path leaving `d` at 0. Fix the engine, not the thresholds.

- [ ] **Step 3: Run to green**, commit:

```bash
PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh
git add -A
git commit -m "dsp: paulstretch freeze (endless drone) + analysis decimation, envelope-tested"
```

---

