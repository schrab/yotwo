#pragma once
// Paulstretch engine. The caller owns the FFT tables (fft_init/fft_ready — many
// engines share one size) and feeds interleaved input frames; the engine emits hop
// frames per ps_step at the configured stretch. The interfaces here are final —
// later tasks only grow the internals (analysis/synthesis, spread/tone, bins).
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    int n;            // analysis window (2048..8192, power of two)
    int k;            // overlap: hop = n / k
    int decim;        // analysis FFT recomputed every `decim`-th hop (1 = every hop)
    int channels;     // 1 or 2
    float sample_rate; // only used by ps_bin_hz()
} ps_cfg_t;

typedef struct {
    // mem.alloc provides the input history only (read once per decim-th hop,
    // amortised); the engine allocates everything else from internal RAM —
    // the half-stored window, fft buffer (also aliased as the per-channel
    // frame_work scratch), phase lut, mags, tilt and the OLA accumulator: PSRAM
    // misses on this chip cost ~10× the hop budget.
    void *(*alloc)(size_t bytes);
    void (*release)(void *p);          // must be a no-op for NULL
} ps_alloc_t;

typedef struct ps_t ps_t;

ps_t *ps_new(const ps_cfg_t *cfg, const ps_alloc_t *mem);   // NULL on bad cfg, no tables, or no memory
void ps_free(ps_t *ps);
int ps_input_needed(const ps_t *ps);    // frames to feed before the next step can run (0 = ready)
void ps_feed(ps_t *ps, const float *in, int frames);        // interleaved, `channels` floats per frame
void ps_set_stretch(ps_t *ps, float s); // >= 1
void ps_set_spread(ps_t *ps, float v);  // 0..1, 0.5 neutral
void ps_set_tone(ps_t *ps, float v);    // 0..1
// Frozen-grain controls. Stored/clamped here but inert until Tasks 2/3 wire
// the scrub analysis offset and the pitch bin remap; the getters expose the
// stored values for the host tests (the struct stays opaque).
void ps_set_scrub(ps_t *ps, int frames);     // clamps 0..n
int ps_scrub(const ps_t *ps);
void ps_set_pitch(ps_t *ps, int semitones);  // clamps -24..24
int ps_pitch(const ps_t *ps);
bool ps_is_frozen(const ps_t *ps);
void ps_set_freeze(ps_t *ps, bool on);
int ps_step(ps_t *ps, float *out);      // writes hop × channels floats; returns hop, or 0 if hungry
int ps_hop(const ps_t *ps);

// Magnitudes of channel 0's newest analysis frame: n/2+1 bins, bin 0 = DC, bin
// n/2 = Nyquist, bin k = the k-th bin. NOT fft.h's packed half-spectrum —
// unpacking that for feat_extract is the viz plan's job. The buffer is valid
// memory from ps_new but holds no analysed frame until the first ps_step.
int ps_bins(const ps_t *ps);            // n/2 + 1
const float *ps_mags(const ps_t *ps);   // see above; read-only
float ps_bin_hz(const ps_t *ps);        // one bin's width in Hz, from ps_cfg_t.sample_rate
