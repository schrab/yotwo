#include "ps.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "fft.h"
#include "mem.h"

// Allocation-failure diagnostics for ps_new, so a NULL from the target names the
// exact buffer that ran out. Compiled out on the host: dsp_units.sh builds this
// file without esp_log.h.
#ifdef ESP_PLATFORM
#include "esp_log.h"
#define PS_LOGE(...) ESP_LOGE("ps", __VA_ARGS__)
#else
#define PS_LOGE(...) do { } while (0)
#endif

// Phase look-up entries. R36 reasoned 1024 was already inaudible; 512 (0.7
// deg) and now 256 (1.4 deg) are further halvings of an inaudible error.
#define PS_LUT 256   // random phases: 2*pi/256 ~ 1.4 deg quantisation, inaudible (R36
                     // reasoned 1024 was inaudible; 512 -> 256 frees 2048 B for reverb;
                     // power of two required: index wraps with (PS_LUT - 1))

struct ps_t {
    ps_cfg_t cfg;
    ps_alloc_t mem;
    float *win;        // n/2+1 floats, internal: the window's first half incl. the 1.0
                       // midpoint; reads above the midpoint use w[n-i] = w[i] (R67,
                       // half-store — the freed ~8 KB funds the driver's BLOCK 512)
    float *fftbuf;     // n floats, internal, shared by both channels; also holds
                       // each channel's frame_work in a pack-aware layout (below)
    float *lut;        // PS_LUT × 2 (cos, sin), internal
    float *tilt;       // n/2+1 bins, internal: the spread multiplier, 1.0 at the neutral 0.5
    uint32_t rng[2];   // xorshift state per channel
    struct chan {
        float *hist;   // 2n floats ring (mem): holds the overlapping analysis windows
        int hist_w;    // frames currently held (up to 2n)
        int hist_pos;  // write index (frames)
        float *ola;    // n floats ring, internal: the overlap-add accumulator, touched every hop
        int ola_head;  // next sample to emit
        float *mag_new, *mag_old;   // mag_new zeroed until the first analysis, mag_old seeded there
        bool have_prev;   // mag_old holds a real frame (seeded at the first analysis)
        float *frame_work;   // ALIAS of fftbuf (allocation base), laid out as
                             // DC=[0], Nyquist=[1], interior k=[n/2+k]: every
                             // magnitude is read by the phase fill before that
                             // slot is written. Never allocated/freed separately.
        int d;         // hops left before the next analysis
        int scrub_applied;  // last playhead offset analysed; -1 forces the first one
        float acc;     // input frames owed until the next analysis
    } ch[2];
    int nch;
    float stretch;
    float spread;      // 0..1, 0.5 neutral
    float tone;        // 0..1: magnitude floor as a fraction of the frame mean
    bool frozen;
    int scrub;         // frozen-only playhead offset (frames, 0..n)
    int pitch_semi;    // transposition (semitones, -24..24); live in both freeze states (R5)
    float pitch_ratio; // cached powf(2, pitch_semi/12), unity at pitch 0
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
    ps->spread = 0.5f;   // neutral: the tilt buffer below starts at unity
    ps->tone = 0.0f;
    ps->pitch_ratio = 1.0f;   // unity at the default pitch 0 (scrub/semi stay 0 via calloc)
    // half-stored: cos is even, so w[n-i] = w[i] for 1 <= i <= n-1; index 0 (no
    // in-range mirror) and the midpoint i = n/2 (its own mirror) must sit in the
    // stored half, hence n/2+1 floats
    ps->win = dsp_malloc_internal((size_t)(cfg->n / 2 + 1) * sizeof(float));
    ps->fftbuf = dsp_malloc_internal((size_t)cfg->n * sizeof(float));
    ps->lut = dsp_malloc_internal((size_t)PS_LUT * 2 * sizeof(float));
    ps->tilt = dsp_malloc_internal((size_t)(cfg->n / 2 + 1) * sizeof(float));
    if (!ps->win) PS_LOGE("win alloc failed (internal)");
    if (!ps->fftbuf) PS_LOGE("fftbuf alloc failed (internal)");
    if (!ps->lut) PS_LOGE("lut alloc failed (internal)");
    if (!ps->tilt) PS_LOGE("tilt alloc failed (internal)");
    if (!ps->win || !ps->fftbuf || !ps->lut || !ps->tilt) { ps_free(ps); return NULL; }
    for (int i = 0; i <= cfg->n / 2; i++) {
        ps->win[i] = 0.5f - 0.5f * cosf(2.0f * 3.14159265f * i / cfg->n);
    }
    // double here on purpose: the LUT is filled once, its precision is forever
    for (int i = 0; i < PS_LUT; i++) {
        const double a = 2.0 * 3.14159265358979323846 * i / PS_LUT;
        ps->lut[2 * i] = (float)cos(a);
        ps->lut[2 * i + 1] = (float)sin(a);
    }
    for (int i = 0; i <= cfg->n / 2; i++) ps->tilt[i] = 1.0f;   // 0.5 = neutral
    ps->rng[0] = 0x9e3779b9u;
    ps->rng[1] = 0xdeadbeefu;
    const size_t bins = cfg->n / 2 + 1;
    for (int c = 0; c < ps->nch; c++) {
        struct chan *ch = &ps->ch[c];
        // hist is the last PSRAM buffer: the feeder writes it and the engine
        // reads it once per decim-th hop (amortised), never per-hop-hot. ola is
        // per-hop-hot — add-loop writes plus emit/zero reads on every hop — so
        // it lives in internal RAM with the mags and tilt: PSRAM misses on this
        // chip cost ~10× the hop budget (measured: worst step 4-5× over from
        // PSRAM state, and freeze-vs-not isolated ola).
        // frame_work aliases fftbuf (Clouds-style scratch reuse): analyse() only
        // uses fftbuf to fill mags, then synthesis turns the same floats into the
        // random-phase packed spectrum. The pack-aware index mapping (fw_get/set
        // below) ensures the ascending phase fill reads every magnitude before
        // writing its packed slot. Saves bins*4 B per channel.
        ch->frame_work = ps->fftbuf;
        ch->hist = ps->mem.alloc((size_t)cfg->n * 2 * sizeof(float));
        ch->ola = dsp_malloc_internal((size_t)cfg->n * sizeof(float));
        ch->mag_new = dsp_malloc_internal(bins * sizeof(float));
        ch->mag_old = dsp_malloc_internal(bins * sizeof(float));
        if (!ch->hist) PS_LOGE("hist alloc failed (psram)");
        if (!ch->ola) PS_LOGE("ola alloc failed (internal)");
        if (!ch->mag_new) PS_LOGE("mag_new alloc failed (internal)");
        if (!ch->mag_old) PS_LOGE("mag_old alloc failed (internal)");
        if (!ch->hist || !ch->ola || !ch->mag_new || !ch->mag_old) {
            ps_free(ps);
            return NULL;
        }
        // Zero the whole history ring at creation (Review Focus 1): a freeze
        // seconds after boot can scrub the not-yet-written part of the 2n ring,
        // and must read silence rather than uninitialised PSRAM. One-time
        // ~64 KB memset, off the per-hop path.
        memset(ch->hist, 0, (size_t)cfg->n * 2 * sizeof(float));
        memset(ch->ola, 0, (size_t)cfg->n * sizeof(float));
        // mag_new must read as silence before the first analysis: a frozen cold
        // start synthesises straight from it and ps_mags hands it to the viz
        // before any step. mag_old is never read before the first analysis
        // seeds it (see ps_step), so it needs no zeroing.
        memset(ch->mag_new, 0, bins * sizeof(float));
        ch->d = 0;
        ch->scrub_applied = -1;    // analyse once on the first frozen step if needed
        ch->acc = (float)cfg->n;   // the first analysis needs a full window
    }
    return ps;
}

void ps_free(ps_t *ps)
{
    if (!ps) return;
    for (int c = 0; c < 2; c++) {
        ps->mem.release(ps->ch[c].hist);
        dsp_free(ps->ch[c].ola);
        dsp_free(ps->ch[c].mag_new);
        dsp_free(ps->ch[c].mag_old);
        // frame_work is an alias of fftbuf, freed once below.
    }
    dsp_free(ps->win);
    dsp_free(ps->fftbuf);
    dsp_free(ps->lut);
    dsp_free(ps->tilt);
    // The FFT tables are the caller's: many engines share one size.
    free(ps);
}

int ps_hop(const ps_t *ps) { return ps->cfg.n / ps->cfg.k; }

int ps_bins(const ps_t *ps) { return ps->cfg.n / 2 + 1; }
const float *ps_mags(const ps_t *ps) { return ps->ch[0].mag_new; }
float ps_bin_hz(const ps_t *ps) { return ps->cfg.sample_rate / ps->cfg.n; }

void ps_set_stretch(ps_t *ps, float s) { ps->stretch = (s >= 1.0f) ? s : 1.0f; }

void ps_set_spread(ps_t *ps, float v)
{
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    ps->spread = v;
    // One-pole tilt: ±18 dB across the analysis band, 0.5 = flat. Inverted on
    // purpose (R4): high spread is the classic paulstretch smear, which wants
    // energy pulled downward — so v > 0.5 attenuates the highs, not the lows.
    const float tilt_db = (0.5f - v) * 36.0f;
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

void ps_set_scrub(ps_t *ps, int frames)
{
    if (frames < 0) frames = 0;
    if (frames > ps->cfg.n) frames = ps->cfg.n;
    // Only captured history may be played back: before the 2n ring fills, the
    // oldest full window starts at hist_w - n. Both channels are fed together,
    // so channel 0's watermark is the shared bound (R1).
    int max_back = ps->ch[0].hist_w - ps->cfg.n;
    if (max_back < 0) max_back = 0;
    if (frames > max_back) frames = max_back;
    ps->scrub = frames;
}

int ps_scrub(const ps_t *ps) { return ps->scrub; }

void ps_set_pitch(ps_t *ps, int semitones)
{
    if (semitones < -24) semitones = -24;
    if (semitones > 24) semitones = 24;
    // The pipeline re-applies this every hop (R5): skip the powf unless the
    // setting actually moved. Creation leaves the pair consistent at (0, 1.0f).
    if (ps->pitch_semi == semitones) return;
    ps->pitch_semi = semitones;
    ps->pitch_ratio = powf(2.0f, (float)semitones / 12.0f);
}

int ps_pitch(const ps_t *ps) { return ps->pitch_semi; }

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

// Window × half-stored Hann → FFT → magnitudes, shared by the normal and the
// frozen-scrub paths. `offset` is how many frames *behind* the newest full
// window to look. It is clamped to the written history here as a second line of
// defence (ps_set_scrub already clamps on the way in): a freeze seconds after
// boot must never read the zero-filled tail of the 2n ring (R1).
static void analyse(ps_t *ps, struct chan *ch, int offset, float *dst)
{
    const int n = ps->cfg.n, ring = 2 * n;
    const int bins = n / 2 + 1;
    if (ch->hist_w < n) { memset(dst, 0, (size_t)bins * sizeof(float)); return; }
    int back = offset < 0 ? 0 : offset;
    const int max_back = ch->hist_w - n;
    if (back > max_back) back = max_back;
    const int start = (ch->hist_pos - n - back + ring) % ring;
    for (int i = 0; i < n; i++) {
        const int wi = i <= n / 2 ? i : n - i;   // w[n-i] = w[i] mirror
        ps->fftbuf[i] = ch->hist[(start + i) % ring] * ps->win[wi];
    }
    fft_forward(ps->fftbuf, n);
    dst[0] = fabsf(ps->fftbuf[0]);       // DC
    dst[n / 2] = fabsf(ps->fftbuf[1]);   // Nyquist
    for (int k = 1; k < n / 2; k++) {
        dst[k] = sqrtf(ps->fftbuf[2 * k] * ps->fftbuf[2 * k] +
                       ps->fftbuf[2 * k + 1] * ps->fftbuf[2 * k + 1]);
    }
}

// frame_work's pack-aware alias. DC and Nyquist occupy the two slots the phase
// fill writes for them ([0] and [1]); interior bin k lives at [n/2+k]. At
// interior step k the phase fill writes [2k] and [2k+1] — indices that earlier
// steps cannot have touched (2k-1 < n/2+k for k < n/2), and for the last bin
// the write happens after this read. So the ascending loop and its RNG draws
// stay exactly as they were before the aliasing: ratio 1 is bit-identical.
static inline float fw_get(const float *fw, int k, int half)
{
    return k == 0 ? fw[0] : (k == half ? fw[1] : fw[half + k]);
}

static inline void fw_set(float *fw, int k, int half, float v)
{
    if (k == 0) fw[0] = v;
    else if (k == half) fw[1] = v;
    else fw[half + k] = v;
}

int ps_step(ps_t *ps, float *out)
{
    const int n = ps->cfg.n, hop = ps_hop(ps);

    for (int c = 0; c < ps->nch; c++) {
        struct chan *ch = &ps->ch[c];
        if (ps->frozen) {
            // A new playhead offset re-analyses the selected window once, on the
            // next hop only: no mag rotation, no d change, no blend. mag_old is
            // deliberately left alone (frozen synthesis reads mag_new alone).
            if (ch->scrub_applied != ps->scrub) {
                analyse(ps, ch, ps->scrub, ch->mag_new);
                ch->scrub_applied = ps->scrub;
            }
        } else if (ch->d == 0) {
            if (ch->hist_w < n) return 0;   // only before the first fill
            // Rotate the magnitude buffers: the frame being computed takes the oldest
            // buffer; the previous newest stays as the interpolation partner.
            float *dst = ch->mag_old;
            ch->mag_old = ch->mag_new;
            ch->mag_new = dst;
            analyse(ps, ch, 0, ch->mag_new);
            ch->d = ps->cfg.decim;
            ch->scrub_applied = ps->scrub;
            if (!ch->have_prev) {
                // the first analysis has no older frame to crossfade out of:
                // seed mag_old with the fresh frame so the first decim period
                // plays at full weight like every later one. Blending from the
                // zero-filled buffer instead fades the engine in from silence
                // over one analysis period, which D=1 never does — the D=4 vs
                // D=1 envelope test reads exactly that as a corr drop.
                memcpy(ch->mag_old, ch->mag_new, (size_t)(n / 2 + 1) * sizeof(float));
                ch->have_prev = true;
            }
        }
        // Synthesis: magnitudes (blended when decimating), random phases, IFFT,
        // window again, overlap-add, emit the hop.
        // Blend, tilt and floor run as two passes over one scratch alias
        // (frame_work, inside fftbuf): the blend is formed per bin on the fly,
        // mag_mix is gone to keep the engine's internal ask small enough for the
        // fragmented heap.
        // w = 1 collapses the blend onto mag_new for the frozen and decim-1
        // paths, which must not read mag_old — it is uninitialised until the
        // first analysis seeds it.
        const bool blend = !ps->frozen && ps->cfg.decim > 1;
        float w = 1.0f;
        if (blend) {
            // Blend the two most recent frames as the newer one ages toward the next
            // analysis. Phases are random anyway; nobody can hear the interpolation.
            w = (float)(ps->cfg.decim - ch->d) / (float)(ps->cfg.decim - 1);
            if (w < 0) w = 0;
            if (w > 1) w = 1;
        }
        const int half = n / 2;
        float *fw = ch->frame_work;
        float mean = 0;
        for (int k = 0; k <= half; k++) {
            const float newest = blend ? ch->mag_old[k] + (ch->mag_new[k] - ch->mag_old[k]) * w
                                       : ch->mag_new[k];
            const float m = newest * ps->tilt[k];
            mean += m;
            fw_set(fw, k, half, m);
        }
        mean /= (float)(half + 1);
        const float floor_mag = ps->tone * mean;
        for (int k = 0; k <= half; k++) {
            const float m = fw_get(fw, k, half);
            fw_set(fw, k, half, m < floor_mag ? floor_mag : m);
        }
        // Pitch (R5): transpose the grain by remapping the magnitude envelope in
        // the GENERAL synthesis path — frozen and non-frozen alike. Phases are
        // random, so the perceived pitch follows the envelope: moving a peak by
        // `ratio` is a true transposition with the hop (hence time) untouched.
        // frame_work lives inside fftbuf, so the remap cannot write into the
        // region it is reading. It uses the LOWER free run [2..half] (exactly
        // half-1 floats: the interior bin count) as scratch, leaving DC=[0] and
        // Nyquist=[1] untouched; the packed spectrum does not exist yet. Unity
        // skips the whole loop, keeping the golden/default sound bit-identical.
        if (ps->pitch_ratio != 1.0f) {
            const float ratio = ps->pitch_ratio;
            for (int j = 1; j < half; j++) {
                float src = (float)j / ratio;
                // A pitch-down reads source bins beyond the last interior bin;
                // there is no source energy up there, so hold the top interior
                // magnitude (also keeps i and i+1 inside the interior layout).
                if (src > (float)(half - 1)) src = (float)(half - 1);
                const int i = (int)floorf(src);
                const float frac = src - (float)i;
                int i1 = i + 1;
                if (i1 > half - 1) i1 = half - 1;
                const float a = fw_get(fw, i, half), b = fw_get(fw, i1, half);
                fw[1 + j] = a + (b - a) * frac;
            }
            memcpy(fw + half + 1, fw + 2, (size_t)(half - 1) * sizeof(float));
        }
        for (int k = 0; k <= half; k++) {
            const uint32_t r = rng_next(&ps->rng[c]);
            const float m = fw_get(fw, k, half);
            if (k == 0) {
                ps->fftbuf[0] = (r & 1) ? m : -m;          // DC: real, random sign
            } else if (k == half) {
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
            const int wi = i <= n / 2 ? i : n - i;   // w[n-i] = w[i] mirror
            const float w = ps->win[wi];
            ps->fftbuf[i] *= w * w * gain;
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
        if (!ps->frozen) {
            ch->acc += (float)n / ((float)ps->cfg.k * ps->stretch);
            if (ch->d > 0) ch->d--;
        }
    }
    return hop;
}
