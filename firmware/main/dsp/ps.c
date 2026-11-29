#include "ps.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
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
    if (!cfg || !mem || !mem->alloc || !mem->release ||
        cfg->n < 2048 || cfg->n > 8192 || (cfg->n & (cfg->n - 1)) ||
        cfg->k < 2 || cfg->k > 16 || cfg->decim < 1 || cfg->decim > 8 ||
        cfg->channels < 1 || cfg->channels > 2) return NULL;
    if (!fft_ready(cfg->n)) return NULL;   // the caller owns the FFT tables
    ps_t *ps = calloc(1, sizeof(*ps));
    if (!ps) return NULL;
    ps->cfg = *cfg;
    ps->mem = *mem;
    ps->nch = cfg->channels;
    ps->stretch = 1.0f;
    ps->win = dsp_malloc_internal((size_t)cfg->n * sizeof(float));
    ps->fftbuf = dsp_malloc_internal((size_t)cfg->n * sizeof(float));
    ps->lut = dsp_malloc_internal((size_t)PS_LUT * 2 * sizeof(float));
    if (!ps->win || !ps->fftbuf || !ps->lut) { ps_free(ps); return NULL; }
    for (int i = 0; i < cfg->n; i++) {
        ps->win[i] = 0.5f - 0.5f * cosf(2.0f * 3.14159265f * i / cfg->n);
    }
    // double here on purpose: the LUT is filled once, its precision is forever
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
    float acc = 0.0f;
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
        ch->acc -= frames;   // may go negative: a credit the next ceil() rounding repays
    }
}

static uint32_t rng_next(uint32_t *s)   // used by the Task 10 phase generator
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
            out[(size_t)j * ps->nch + c] = 0.0f;
        }
        if (!ps->frozen) {
            ch->acc += (float)n / ((float)ps->cfg.k * ps->stretch);
            if (ch->d > 0) ch->d--;
        }
    }
    return hop;
}
