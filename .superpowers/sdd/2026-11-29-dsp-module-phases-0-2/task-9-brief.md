### Task 9: Paulstretch core a — structure, input accounting, rate test

**Files:**
- Create: `firmware/main/dsp/ps.h`, `firmware/main/dsp/ps.c` (structure + accounting; the DSP block is a zero-fill stub replaced in Task 10)
- Modify: `tools/tests/dsp_test_main.c`, `tools/tests/dsp_units.sh` (add ps.c)

**Interfaces:**
- Consumes: `fft_init/fft_ready` (Task 6 — the caller owns the FFT lifetime; `ps_new` refuses to start without the right tables), `dsp_malloc_internal` (Task 4).
- Produces (final API; later tasks only grow the internals):

```c
typedef struct {
    int n;            // analysis window (2048..8192, power of two)
    int k;            // overlap: hop = n / k
    int decim;        // analysis FFT recomputed every `decim`-th hop (1 = every hop)
    int channels;     // 1 or 2
    float sample_rate; // only used by ps_bin_hz()
} ps_cfg_t;

typedef struct {
    void *(*alloc)(size_t bytes);      // big buffers (history, OLA, mags): PSRAM on target
    void (*release)(void *p);
} ps_alloc_t;

typedef struct ps_t ps_t;

ps_t *ps_new(const ps_cfg_t *cfg, const ps_alloc_t *mem);   // NULL on bad cfg, no tables, or no memory
void ps_free(ps_t *ps);
int ps_input_needed(const ps_t *ps);    // frames to feed before the next step can run (0 = ready)
void ps_feed(ps_t *ps, const float *in, int frames);        // interleaved, `channels` floats per frame
void ps_set_stretch(ps_t *ps, float s); // >= 1
bool ps_is_frozen(const ps_t *ps);
void ps_set_freeze(ps_t *ps, bool on);
int ps_step(ps_t *ps, float *out);      // writes hop × channels floats; returns hop, or 0 if hungry
int ps_hop(const ps_t *ps);
```

- [ ] **Step 1: Write the failing rate test** (append; add `firmware/main/dsp/ps.c` to dsp_units.sh; also add, in `main()`, immediately **after** the `test_fft()` call — test_fft deliberately leaves the tables deinitialised, and the ps suites need them live — the line `if (fft_init(4096) != 0) return 1;`):

```c
#include "ps.h"
#include <math.h>

static void test_ps_rate(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 4, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("ps allocs", ps != NULL);
    CHECK("hop is n/k", ps_hop(ps) == 512);
    CHECK("hungry for a full window at first", ps_input_needed(ps) == 4096);

    static float in[4096 * 2];
    memset(in, 0, sizeof(in));
    long fed = 0, produced = 0;
    static float out[512 * 2];
    // At stretch 1: consumed ≈ produced (plus the initial full window).
    for (int guard = 0; guard < 100000 && produced < 512 * 200; guard++) {
        const int need = ps_input_needed(ps);
        if (need) {
            ps_feed(ps, in, need);
            fed += need;
            continue;
        }
        const int hop = ps_step(ps, out);
        if (hop == 0) break;
        produced += hop;
    }
    CHECK("1x produced", produced == 512 * 200);
    CHECK("1x consumed ~ what it produced (+ first window)",
          labs(fed - (produced + 4096)) <= 8);
    ps_free(ps);

    // At stretch 20: fed ≈ 4096 + produced/160.
    ps_t *ps2 = ps_new(&cfg, &mem);
    CHECK("second engine allocs (fft tables shared)", ps2 != NULL);
    ps_set_stretch(ps2, 20.0f);
    fed = 0; produced = 0;
    for (int guard = 0; guard < 100000 && produced < 512 * 200; guard++) {
        const int need = ps_input_needed(ps2);
        if (need) {
            ps_feed(ps2, in, need);
            fed += need;
            continue;
        }
        const int hop = ps_step(ps2, out);
        if (hop == 0) break;
        produced += hop;
    }
    CHECK("20x produced", produced == 512 * 200);
    CHECK("20x consumed 1/20th", labs(fed - (4096 + produced / 160)) <= 8);
    ps_free(ps2);
}
```

- [ ] **Step 2: Run to verify failure** (`ps.h: No such file`).

- [ ] **Step 3: Write `ps.h`** exactly as the interface block above (plus `#include <stdbool.h>`, `#include <stddef.h>`; doc comments from the block).

- [ ] **Step 4: Write `ps.c`** — structure, history, accounting; the synthesis block is a stub:

```c
#include "ps.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "fft.h"
#include "mem.h"

#define PS_LUT 2048   // phase look-up entries

struct ps_t {
    ps_cfg_t cfg;
    ps_alloc_t mem;
    float *win;        // n floats, internal (multiplied at every analysis and synthesis)
    float *fftbuf;     // n floats, internal, shared by both channels
    float *lut;        // PS_LUT × 2 (cos, sin), internal
    uint32_t rng[2];   // xorshift state per channel
    struct chan {
        float *hist;   // 2n floats ring (mem): holds the overlapping analysis windows
        int hist_w;    // frames currently held (up to 2n)
        int hist_pos;  // write index (frames)
        float *ola;    // n floats ring (mem)
        int ola_head;  // next sample to emit
        float *mag_new, *mag_old, *mag_mix;   // n/2+1 bins each (mem); NULL until analysed
        int d;         // hops left before the next analysis
        float acc;     // input frames owed until the next analysis
    } ch[2];
    int nch;
    float stretch;
    bool frozen;
};

ps_t *ps_new(const ps_cfg_t *cfg, const ps_alloc_t *mem)
{
    if (!mem || !mem->alloc || !mem->release ||
        cfg->n < 2048 || cfg->n > 8192 || (cfg->n & (cfg->n - 1)) ||
        cfg->k < 2 || cfg->k > 16 || cfg->decim < 1 || cfg->decim > 8 ||
        cfg->channels < 1 || cfg->channels > 2) return NULL;
    if (!fft_ready(cfg->n)) return NULL;   // the caller owns the FFT tables
    ps_t *ps = calloc(1, sizeof(*ps));
    if (!ps) return NULL;
    ps->cfg = *cfg;
    ps->mem = *mem;
    ps->nch = cfg->channels;
    ps->stretch = 1;
    ps->win = dsp_malloc_internal((size_t)cfg->n * sizeof(float));
    ps->fftbuf = dsp_malloc_internal((size_t)cfg->n * sizeof(float));
    ps->lut = dsp_malloc_internal((size_t)PS_LUT * 2 * sizeof(float));
    if (!ps->win || !ps->fftbuf || !ps->lut) { ps_free(ps); return NULL; }
    for (int i = 0; i < cfg->n; i++) {
        ps->win[i] = 0.5f - 0.5f * cosf(2.0f * 3.14159265f * i / cfg->n);
    }
    for (int i = 0; i < PS_LUT; i++) {
        const double a = 2.0 * 3.14159265358979323846 * i / PS_LUT;
        ps->lut[2 * i] = (float)cos(a);
        ps->lut[2 * i + 1] = (float)sin(a);
    }
    ps->rng[0] = 0x9e3779b9u;
    ps->rng[1] = 0xdeadbeefu;
    const size_t bins = cfg->n / 2 + 1;
    for (int c = 0; c < ps->nch; c++) {
        struct chan *ch = &ps->ch[c];
        ch->hist = ps->mem.alloc((size_t)cfg->n * 2 * sizeof(float));
        ch->ola = ps->mem.alloc((size_t)cfg->n * sizeof(float));
        ch->mag_new = ps->mem.alloc(bins * sizeof(float));
        ch->mag_old = ps->mem.alloc(bins * sizeof(float));
        ch->mag_mix = ps->mem.alloc(bins * sizeof(float));
        if (!ch->hist || !ch->ola || !ch->mag_new || !ch->mag_old || !ch->mag_mix) {
            ps_free(ps);
            return NULL;
        }
        memset(ch->ola, 0, (size_t)cfg->n * sizeof(float));
        ch->d = 0;
        ch->acc = (float)cfg->n;   // the first analysis needs a full window
    }
    return ps;
}

void ps_free(ps_t *ps)
{
    if (!ps) return;
    for (int c = 0; c < 2; c++) {
        ps->mem.release(ps->ch[c].hist);
        ps->mem.release(ps->ch[c].ola);
        ps->mem.release(ps->ch[c].mag_new);
        ps->mem.release(ps->ch[c].mag_old);
        ps->mem.release(ps->ch[c].mag_mix);
    }
    dsp_free(ps->win);
    dsp_free(ps->fftbuf);
    dsp_free(ps->lut);
    // The FFT tables are the caller's: many engines share one size.
    free(ps);
}

int ps_hop(const ps_t *ps) { return ps->cfg.n / ps->cfg.k; }

void ps_set_stretch(ps_t *ps, float s) { ps->stretch = s < 1.0f ? 1.0f : s; }
bool ps_is_frozen(const ps_t *ps) { return ps->frozen; }
void ps_set_freeze(ps_t *ps, bool on) { ps->frozen = on; }

int ps_input_needed(const ps_t *ps)
{
    if (ps->frozen) return 0;
    float acc = 0;
    for (int c = 0; c < ps->nch; c++) if (ps->ch[c].acc > acc) acc = ps->ch[c].acc;
    const int need = (int)ceilf(acc);
    return need > 0 ? need : 0;
}

void ps_feed(ps_t *ps, const float *in, int frames)
{
    for (int c = 0; c < ps->nch; c++) {
        struct chan *ch = &ps->ch[c];
        for (int i = 0; i < frames; i++) {
            ch->hist[ch->hist_pos] = in[(size_t)i * ps->nch + c];
            if (++ch->hist_pos == ps->cfg.n * 2) ch->hist_pos = 0;
            if (ch->hist_w < ps->cfg.n * 2) ch->hist_w++;
        }
        ch->acc -= frames;
        if (ch->acc < 0) ch->acc = 0;
    }
}

static uint32_t rng_next(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}

int ps_step(ps_t *ps, float *out)
{
    const int n = ps->cfg.n, hop = ps_hop(ps);

    for (int c = 0; c < ps->nch; c++) {
        struct chan *ch = &ps->ch[c];
        if (ch->d == 0 && !ps->frozen) {
            if (ch->hist_w < n) return 0;   // only before the first fill
            // Task 10 replaces this stub with the real analysis (window + FFT + mags).
            ch->d = ps->cfg.decim;
        }
        // Task 10: magnitudes -> phases -> IFFT -> window -> OLA. For now, silence.
        for (int j = 0; j < hop; j++) {
            out[(size_t)j * ps->nch + c] = 0;
        }
        if (!ps->frozen) {
            ch->acc += (float)n / ((float)ps->cfg.k * ps->stretch);
            if (ch->d > 0) ch->d--;
        }
    }
    return hop;
}
```

- [ ] **Step 5: Run to green** — `PATH="$HOME/bin:$PATH" tools/tests/dsp_units.sh` → 0 failed. (If the 1×/20× tolerance trips, the `acc` accounting is wrong — fix the accounting, not the tolerance.)

- [ ] **Step 6: Commit**

```bash
git add -A
git commit -m "dsp: paulstretch core structure + input accounting (rate-tested), synthesis stub"
```

---

