// End-of-chain reverb, original C11. The idea is the Dattorro/Griesinger
// topology (4 input diffusers, then two loops of 2 allpasses + 1 LFO-modulated
// delay) with the accumulator-chain / packed-state tricks from the MIT-licensed
// Clouds port: no intermediate float buffers, one shared accumulator, 12-bit
// uint16 delay state, LFOs advanced once per 32 samples. No Mutable code is
// copied. DSP maths is float-only and ESP-IDF-header-free so this compiles both
// on the target and under the plain-cc host suite.
//
// Fix round 5: the packed ring is 12288 slots (24 KB) in internal RAM, down
// from 16384 (32 KB), because the n4096 engine needed ~119 KB of the ~146.6 KB
// internal headroom (~103 KB now that frame_work aliases fftbuf). Every
// delay-line base/length and every tap offset/depth
// was scaled by the same 3/4 so the topology, relative tap positions and LFO
// excursions stay consistent. The owner accepted the ~25% shorter tail;
// engine, I2S and phase precision are untouched.
#include "reverb.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "mem.h"

enum {
    RB_RING = 12288,                 // 12288 × uint16 = 24 KB, internal RAM
    RB_SUB = 32                      // frames per LFO update
};
// Each delay line owns a contiguous slice of the ring. Bases/lengths are
// compile-time constants: an index is (write_ptr + base + offset) modulo
// RB_RING (rb_index below; 12288 is not a power of two), which makes every
// line a normal circular buffer (offset k is the sample from k frames ago)
// and keeps the whole network in a single ring. The long delays
// include room for the LFO excursion: read at RB_READ ± RB_DEPTH, both inside
// DEL_LEN. Round 5 scaled every base and length by 3/4; AP1 keeps a one-slot
// guard before AP2 because its smear tap alone can read past its own slice.
enum {
    AP1_BASE = 0,     AP1_LEN = 95,
    AP2_BASE = 96,    AP2_LEN = 149,
    AP3_BASE = 245,   AP3_LEN = 208,
    AP4_BASE = 453,   AP4_LEN = 316,
    DAP1A_BASE = 769, DAP1A_LEN = 899,
    DAP1B_BASE = 1668, DAP1B_LEN = 1112,
    DEL1_BASE = 2780,  DEL_LEN = 3750,
    DAP2A_BASE = 6530, DAP2A_LEN = 968,
    DAP2B_BASE = 7498, DAP2B_LEN = 797,
    DEL2_BASE = 8295,
    AP1_HEAD = 75                    // AP1 smear write offset, inside AP1_LEN
};
// Last slot used = DEL2_BASE + DEL_LEN - 1 = 12044, inside the 12288 slots.
_Static_assert(DEL2_BASE + DEL_LEN <= RB_RING, "reverb delay slices overrun the ring");
_Static_assert(AP2_BASE >= AP1_BASE + AP1_LEN + 1, "AP1 smear needs a guard slot before AP2");
_Static_assert(AP3_BASE >= AP2_BASE + AP2_LEN, "AP2 slice overlaps AP3");
_Static_assert(AP4_BASE >= AP3_BASE + AP3_LEN, "AP3 slice overlaps AP4");
_Static_assert(DAP1A_BASE >= AP4_BASE + AP4_LEN, "AP4 slice overlaps DAP1A");
_Static_assert(DAP1B_BASE >= DAP1A_BASE + DAP1A_LEN, "DAP1A slice overlaps DAP1B");
_Static_assert(DEL1_BASE >= DAP1B_BASE + DAP1B_LEN, "DAP1B slice overlaps DEL1");
_Static_assert(DAP2A_BASE >= DEL1_BASE + DEL_LEN, "DEL1 slice overlaps DAP2A");
_Static_assert(DAP2B_BASE >= DAP2A_BASE + DAP2A_LEN, "DAP2A slice overlaps DAP2B");
_Static_assert(DEL2_BASE >= DAP2B_BASE + DAP2B_LEN, "DAP2B slice overlaps DEL2");

#define RB_PI     3.14159265358979323846f
#define RB_LFO1   (RB_PI * 64.0f / 44100.0f)   // 0.5 Hz × 32 frames
#define RB_LFO2   (RB_PI * 38.4f / 44100.0f)   // 0.3 Hz × 32 frames

#define RB_KAP    0.625f   // allpass diffusion coefficient
#define RB_KLP    0.7f     // decay lowpass in each loop
#define RB_KRT    0.6f     // loop feedback: ~1.1 s RT60 at the scaled loop length
                           // (~1.5 s before round 5; the owner accepted the shorter tail)
#define RB_GAIN   0.5f     // input gain: the engine lands at +-0.5, not +-1
#define RB_OUT    2.0f     // wet makeup gain after each delay write
#define RB_DEPTH  60.0f    // LFO excursion in frames on each long delay
#define RB_READ   3600.0f  // nominal tap inside DEL_LEN (= 3750)
#define RB_Q      4096.0f  // 12-bit fixed point: +-8.0 full scale

// Every interpolation reads i and i+1. These asserts bound both modulated
// taps to their own slices, including the +1 neighbour at the LFO peak.
_Static_assert((int)(RB_READ - RB_DEPTH) >= 0, "LFO delay tap index goes negative");
_Static_assert((int)(RB_READ + RB_DEPTH) + 1 <= DEL_LEN - 1,
               "LFO delay interpolation escapes its slice");
_Static_assert(AP1_HEAD <= AP1_LEN - 1, "AP1 head write escapes its slice");
_Static_assert(RB_RING - 1 + DEL2_BASE + (int)(RB_READ + RB_DEPTH) + 1 < 2 * RB_RING,
               "reverb tap arithmetic exceeds the wrap range");

// Full-wet output trim, applied ONLY at the final mix: RB_OUT's 2.0 makeup and
// RB_KRT's 0.6 feedback live inside the loops and set their level and RT60
// (~1.1 s after round 5's 3/4 scaling), so changing them would alter the
// reverb's character. A post-loop scale leaves loop behaviour untouched and
// amount-0 bypass stays bit-identical.
// Round 2 calibrated 0.18 (= 1/5.5) with a coherent 440 Hz sine, which this
// allpass network boosts ~5.5x (host probe: amplitude 0.7 -> peak 3.8539,
// enough to saturate the pipeline's x0.5 -> 0.7*tanh(v/0.7) clip and crackle).
// Real engine material is broadband/granular and is NOT boosted: the owner's
// on-target RMS at 1x was 0.03523 dry vs ~0.010 at full wet with 0.18 (~29% of
// dry), matching the host broadband probe's 0.241 ratio. 0.18 x (0.035/0.010)
// ~= 0.63, so 0.6 puts full wet near unity for the material the engine actually
// produces; a coherent sine is deliberately not the level reference here.
#define RB_WET_SCALE 0.6f     // owner's on-target broadband RMS ratio, not the sine probe

#define RB_SMEAR_OFF   49.0f   // AP1 smear tap centre, in frames (65 * 3/4)
#define RB_SMEAR_DEPTH 44.0f   // LFO excursion, in frames: pos 5..93 (59 * 3/4)
// rb_interp reads i and i+1, so even when pos lands on an integer at the +1
// LFO peak the neighbour read must stay inside AP1's 0..94 slots — never the
// unwritten guard at 95 (a dropout) or AP2's live head at 96.
_Static_assert((int)(RB_SMEAR_OFF - RB_SMEAR_DEPTH) >= 0,
               "AP1 smear tap index goes negative");
_Static_assert((int)(RB_SMEAR_OFF + RB_SMEAR_DEPTH) + 1 <= AP1_LEN - 1,
               "AP1 smear interpolation escapes its delay slice");

struct reverb {
    uint16_t *ring;      // internal RAM, 24 KB (12288 slots)
    int wp;              // ring write pointer (newest sample slot)
    uint32_t sample;     // running frame count, for the 32-frame LFO cadence
    float phase1, phase2;
    float lfo1, lfo2;
    float lp1, lp2;      // loop lowpass states
    float last_amount;   // for the 0->>0 clear edge
};

typedef struct {
    uint16_t *buf;
    int wp;
    float acc;           // the one accumulator every operation chains through
    float prev;          // last unpacked delay read (for allpass feedback)
    float lfo1, lfo2;    // held for the whole 32-frame sub-block
} rb_ctx;

// 12-bit signed fixed point in a uint16: int16 sign extension carries the sign
// and the low 12 bits carry the magnitude. Values beyond the +-8 range clip,
// which also keeps the feedback loops unconditionally bounded.
static inline uint16_t rb_pack(float v)
{
    int32_t q = (int32_t)(v * RB_Q);
    if (q > 32767) q = 32767;
    if (q < -32768) q = -32768;
    return (uint16_t)q;
}
static inline float rb_unpack(uint16_t u) { return (float)(int16_t)u / RB_Q; }

static inline unsigned rb_index(int wp, int base, int off)
{
    unsigned idx = (unsigned)(wp + base + off);
    // RB_RING = 3×4096 is not a power of two: a mask cannot wrap it. Every tap
    // sum is below 2*RB_RING (asserted), so two conditional subtracts give an
    // exact modulo without a hardware divide on every tap.
    if (idx >= (unsigned)RB_RING) idx -= (unsigned)RB_RING;
    if (idx >= (unsigned)RB_RING) idx -= (unsigned)RB_RING;
    return idx;
}
static inline uint16_t *rb_slot(rb_ctx *c, int base, int off)
{
    return &c->buf[rb_index(c->wp, base, off)];
}
static inline void rb_add(rb_ctx *c, float v, float scale) { c->acc += v * scale; }
static inline void rb_read(rb_ctx *c, int base, int off, float scale)
{
    const float v = rb_unpack(*rb_slot(c, base, off));
    c->prev = v;
    c->acc += v * scale;
}
static inline void rb_write(rb_ctx *c, int base, int off, float scale)
{
    *rb_slot(c, base, off) = rb_pack(c->acc);
    c->acc *= scale;
}
// Schroeder allpass: read the tail with coefficient a, write the sum into the
// head, then add the unscaled tail back. Flipping a's sign gives the other
// allpass polarity used by the two feedback loops.
static inline void rb_allpass(rb_ctx *c, int base, int len, float a)
{
    rb_read(c, base, len - 1, a);
    rb_write(c, base, 0, -a);
    c->acc += c->prev;
}
static inline void rb_interp(rb_ctx *c, int base, float off, float lfo, float depth, float scale)
{
    const float pos = off + depth * lfo;
    const int i = (int)pos;
    const float frac = pos - (float)i;
    const float a = rb_unpack(*rb_slot(c, base, i));
    const float b = rb_unpack(*rb_slot(c, base, i + 1));
    const float v = a + (b - a) * frac;
    c->prev = v;
    c->acc += v * scale;
}
static inline float rb_lp(float *state, float in)
{
    *state += RB_KLP * (in - *state);
    // Explicit denormal flush: the target sets FTZ/DAZ (audio_pipeline.c), the
    // host does not, and a tiny non-zero state must not linger in the tail.
    if (fabsf(*state) < 1e-7f) *state = 0.0f;
    return *state;
}

reverb_t *reverb_new(void)
{
    reverb_t *rb = dsp_malloc_internal(sizeof(*rb));
    if (!rb) return NULL;
    // Internal RAM, not PSRAM: the feeder writes the input ring in PSRAM at a
    // rate proportional to 1/stretch, and the reverb would read its delay state
    // there on every audio write. On target the two contend for the shared
    // bus/cache at 1x (micro-dropouts + UI lag; freeze stops the feeder and the
    // dropouts vanish). The 24 KB ring fits after the engine's ~103 KB; the
    // small hot struct stays internal too.
    uint16_t *ring = dsp_malloc_internal((size_t)RB_RING * sizeof(*ring));
    if (!ring) { dsp_free(rb); return NULL; }
    memset(rb, 0, sizeof(*rb));
    rb->ring = ring;
    reverb_clear(rb);
    return rb;
}

int reverb_smear_last_index(void)
{
    // rb_interp reads i and i+1; expose the worst case for the host suite.
    return (int)(RB_SMEAR_OFF + RB_SMEAR_DEPTH) + 1;
}

reverb_geometry_t reverb_geometry(void)
{
    // Expose the scaled ring/network bounds to the host suite; the compile-time
    // asserts above enforce them for every build.
    reverb_geometry_t g;
    g.ring_slots = RB_RING;
    g.last_slot = DEL2_BASE + DEL_LEN - 1;
    g.ap1_len = AP1_LEN;
    g.delay_len = DEL_LEN;
    g.delay_tap_last = (int)(RB_READ + RB_DEPTH) + 1;
    g.delay2_base = DEL2_BASE;
    return g;
}

int reverb_slot_index(int wp, int base, int off)
{
    // Host-test seam for the exact modulo above, including wrap boundaries.
    return (int)rb_index(wp, base, off);
}

void reverb_free(reverb_t *rb)
{
    if (!rb) return;
    dsp_free(rb->ring);
    dsp_free(rb);
}

void reverb_clear(reverb_t *rb)
{
    if (!rb) return;
    memset(rb->ring, 0, (size_t)RB_RING * sizeof(*rb->ring));
    rb->wp = 0;
    rb->sample = 0;
    rb->phase1 = 0.0f;
    rb->phase2 = 0.0f;
    rb->lfo1 = 0.0f;
    rb->lfo2 = 0.0f;
    rb->lp1 = 0.0f;
    rb->lp2 = 0.0f;
    rb->last_amount = 0.0f;
}

void reverb_process(reverb_t *rb, float *io, int frames, float amount)
{
    if (!rb || frames <= 0) return;
    if (amount <= 0.0f) { rb->last_amount = 0.0f; return; }  // true bypass
    if (amount > 1.0f) amount = 1.0f;
    if (rb->last_amount <= 0.0f) reverb_clear(rb);           // 0->>0 edge
    rb->last_amount = amount;

    rb_ctx c;
    c.buf = rb->ring;
    c.wp = rb->wp;
    c.lfo1 = rb->lfo1;
    c.lfo2 = rb->lfo2;

    for (int start = 0; start < frames; start += RB_SUB) {
        const int n = frames - start < RB_SUB ? frames - start : RB_SUB;
        // Two cosine-ish LFOs, stepped once per 32 frames and held. sinf here
        // costs 2 trig calls per sub-block, not per sample.
        if ((rb->sample & (RB_SUB - 1)) == 0) {
            c.lfo1 = sinf(rb->phase1);
            c.lfo2 = sinf(rb->phase2);
            rb->phase1 += RB_LFO1;
            rb->phase2 += RB_LFO2;
            if (rb->phase1 >= RB_PI * 2.0f) rb->phase1 -= RB_PI * 2.0f;
            if (rb->phase2 >= RB_PI * 2.0f) rb->phase2 -= RB_PI * 2.0f;
        }
        for (int i = 0; i < n; i++) {
            float *const s = io + 2 * (start + i);
            c.wp = c.wp ? c.wp - 1 : RB_RING - 1;   // modulo 12288, not a power of two
            c.acc = 0.0f;
            c.prev = 0.0f;

            // Slowly move the first diffuser's short tap for extra smearing.
            // 49 +- 44 gives pos 5..93, so i+1 <= 94 = AP1_LEN-1 (95):
            // no guard-slot dropout or AP2-head bleed at the LFO peak.
            rb_interp(&c, AP1_BASE, RB_SMEAR_OFF, c.lfo1, RB_SMEAR_DEPTH, 1.0f);
            rb_write(&c, AP1_BASE, AP1_HEAD, 0.0f);
            rb_add(&c, (s[0] + s[1]) * RB_GAIN, 1.0f);

            rb_allpass(&c, AP1_BASE, AP1_LEN, RB_KAP);
            rb_allpass(&c, AP2_BASE, AP2_LEN, RB_KAP);
            rb_allpass(&c, AP3_BASE, AP3_LEN, RB_KAP);
            rb_allpass(&c, AP4_BASE, AP4_LEN, RB_KAP);
            const float apout = c.acc;

            // Loop A -> left: long delay, decay LP, two allpasses, write back.
            c.acc = apout;
            rb_interp(&c, DEL2_BASE, RB_READ, c.lfo2, RB_DEPTH, RB_KRT);
            c.acc = rb_lp(&rb->lp1, c.acc);
            rb_allpass(&c, DAP1A_BASE, DAP1A_LEN, -RB_KAP);
            rb_allpass(&c, DAP1B_BASE, DAP1B_LEN, RB_KAP);
            rb_write(&c, DEL1_BASE, 0, RB_OUT);
            const float wet_l = c.acc * RB_WET_SCALE;

            // Loop B -> right, tapped from loop A's delay: naturally decorrelated.
            c.acc = apout;
            rb_interp(&c, DEL1_BASE, RB_READ, c.lfo1, RB_DEPTH, RB_KRT);
            c.acc = rb_lp(&rb->lp2, c.acc);
            rb_allpass(&c, DAP2A_BASE, DAP2A_LEN, RB_KAP);
            rb_allpass(&c, DAP2B_BASE, DAP2B_LEN, -RB_KAP);
            rb_write(&c, DEL2_BASE, 0, RB_OUT);
            const float wet_r = c.acc * RB_WET_SCALE;

            const float dry_l = s[0], dry_r = s[1];
            s[0] = dry_l + amount * (wet_l - dry_l);
            s[1] = dry_r + amount * (wet_r - dry_r);
        }
        rb->sample += (uint32_t)n;
    }
    rb->wp = c.wp;
}
