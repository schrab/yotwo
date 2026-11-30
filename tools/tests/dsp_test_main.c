// Desktop tests for firmware/main/dsp: pure C, no ESP-IDF. Run by tools/tests/dsp_units.sh.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int pass, fail;
#define CHECK(what, cond) do { if (cond) pass++; else { fail++; printf("FAIL: %s\n", what); } } while (0)

#include "ring.h"
#include "wav.h"
#include "fft.h"
#include "features.h"
#include "ps.h"
#include "runtime.h"
#include "decor.h"
#include "reverb.h"
#include <math.h>

static void test_ring(void)
{
    ring_t *r = ring_new(8, 4, malloc);   // 8 frames of 4 bytes
    CHECK("ring allocs", r != NULL);
    CHECK("new ring is empty", ring_count(r) == 0 && ring_space(r) == 8);

    const uint8_t in[6 * 4] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24 };
    CHECK("write more than space is clipped to space", ring_write(r, in, 6) == 6);
    CHECK("count reflects the clip", ring_count(r) == 6);
    uint8_t out[6 * 4];
    CHECK("read what was written", ring_read(r, out, 6) == 6);
    CHECK("first bytes survive", memcmp(out, in, 6 * 4) == 0);

    // Wraparound integrity: push a known LCG stream through far past the capacity.
    ring_reset(r);
    uint32_t s = 1, bad = 0;
    long total = 0;
    for (int i = 0; i < 100000; i++) {
        uint8_t w[4] = { s >> 24, s >> 16, s >> 8, s };
        const int n = 1 + (s % 5);
        const int wrote = ring_write(r, w, n > 3 ? 3 : n);
        if (wrote) {
            uint8_t rb[4];
            if (ring_read(r, rb, wrote) == wrote && memcmp(rb, w, wrote) != 0) bad++;
            total += wrote;
        }
        s = s * 1664525u + 1013904223u;
    }
    CHECK("100k frames survive wraparound", bad == 0 && total > 50000);
    CHECK("count never exceeded capacity", ring_count(r) <= 8);

    ring_free(r);
}

// Clip-branch coverage the Task 4 review asked for (R19): writes clamp to space,
// reads clamp to count, and count reflects the clamp in both directions.
static void test_ring_clips(void)
{
    ring_t *r = ring_new(8, 4, malloc);   // 8 frames of 4 bytes
    CHECK("clip ring allocs", r != NULL);

    const uint8_t in[10 * 4] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                                 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
                                 33, 34, 35, 36, 37, 38, 39, 40 };
    CHECK("write past capacity returns capacity", ring_write(r, in, 10) == 8);
    CHECK("count sits at capacity", ring_count(r) == 8 && ring_space(r) == 0);

    uint8_t out[5 * 4];
    CHECK("drain to three", ring_read(r, out, 5) == 5);
    CHECK("three frames remain", ring_count(r) == 3);
    CHECK("read past count returns count", ring_read(r, out, 5) == 3);
    CHECK("clipped frames kept order", memcmp(out, in + 20, 3 * 4) == 0);
    CHECK("drained ring is empty", ring_count(r) == 0);

    ring_free(r);
}

static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void put16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

// Builds a minimal RIFF/WAVE: fmt (16 bytes) then data, with `list_len` bytes of a LIST
// chunk between them when list_len > 0. Returns the total length written.
static int build_wav(uint8_t *p, int rate, int channels, int bits, int data_len, int list_len)
{
    const int fmt_sz = 16;
    const int riff = 4 + (8 + fmt_sz) + (list_len ? 8 + list_len + (list_len & 1) : 0) + (8 + data_len);
    memcpy(p, "RIFF", 4); put32(p + 4, riff); memcpy(p + 8, "WAVE", 4);
    int p0 = 12;
    memcpy(p + p0, "fmt ", 4); put32(p + p0 + 4, fmt_sz);
    put16(p + p0 + 8, 1); put16(p + p0 + 10, channels);
    put32(p + p0 + 12, rate); put32(p + p0 + 16, rate * channels * bits / 8);
    put16(p + p0 + 20, channels * bits / 8); put16(p + p0 + 22, bits);
    p0 += 8 + fmt_sz;
    if (list_len) {
        memcpy(p + p0, "LIST", 4); put32(p + p0 + 4, list_len);
        memset(p + p0 + 8, 0x41, list_len);
        p0 += 8 + list_len + (list_len & 1);
    }
    memcpy(p + p0, "data", 4); put32(p + p0 + 4, data_len);
    return p0 + 8 + data_len;
}

static void test_wav(void)
{
    uint8_t buf[4096];
    wav_info_t wi;
    const int n = build_wav(buf, 44100, 2, 16, 4096 - 45, 0);
    CHECK("plain stereo wav parses", wav_parse(buf, n, &wi) == 0);
    CHECK("its fields", wi.rate == 44100 && wi.channels == 2 && wi.bits == 16 &&
                           wi.data_off == 36 && wi.data_len == 4096 - 45);

    const int n2 = build_wav(buf, 48000, 1, 16, 1000, 13);
    CHECK("wav with a LIST chunk parses", wav_parse(buf, n2, &wi) == 0);
    // 36 (through fmt) + 8 + 13 + 1 (odd chunks are word-padded) = 58.
    CHECK("data offset skips the LIST", wi.data_off == 58 && wi.rate == 48000);

    // the feeder parses only the first 64 KB of a file: a data chunk that runs
    // past the buffer is normal, its declared length is what the feeder streams by
    build_wav(buf, 44100, 2, 16, 200000, 0);
    CHECK("data chunk past the buffer end parses", wav_parse(buf, 512, &wi) == 0);
    CHECK("its declared length survives", wi.data_off == 36 && wi.data_len == 200000);

    build_wav(buf, 44100, 2, 16, 100, 0); buf[20] = 3;  // fmt tag: IEEE float
    CHECK("float wavs are refused", wav_parse(buf, n, &wi) == WAV_ERR_FORMAT);
    build_wav(buf, 44100, 2, 24, 100, 0); buf[20] = 1;
    CHECK("24-bit wavs are refused", wav_parse(buf, n, &wi) == WAV_ERR_FORMAT);
    build_wav(buf, 44100, 2, 16, 100, 0); put16(buf + 22, 3);  // channels live at fmt+10
    CHECK(">2 channels refused", wav_parse(buf, n, &wi) == WAV_ERR_FORMAT);
    build_wav(buf, 44100, 2, 16, 100, 0); put32(buf + 24, 192000);  // rate at fmt+12
    CHECK("rate out of range refused", wav_parse(buf, n, &wi) == WAV_ERR_RATE);
    CHECK("not a wav", wav_parse((const uint8_t *)"OggS........", 12, &wi) == WAV_ERR_NOT_WAV);
    build_wav(buf, 44100, 2, 16, 100, 0);
    CHECK("truncated header", wav_parse(buf, 20, &wi) == WAV_ERR_TRUNCATED);
}

static void test_fft(void)
{
    CHECK("fft refuses non-power-of-two", fft_init(4000) != 0);
    CHECK("fft takes 4096", fft_init(4096) == 0);
    CHECK("fft_ready agrees", fft_ready(4096) != 0 && fft_ready(8192) == 0);
    CHECK("backend is named", fft_backend() != NULL && fft_backend()[0] != 0);

    // A sine at bin 64 must peak at 64. Its conjugate twin lives at bin n-64, outside
    // the packed half spectrum, so bin n/2-64 (64's k2 partner) must stay empty: the
    // half spectrum of a real signal has no internal mirror. A conjugated-twiddle bug
    // puts ~n/40 there (2.5x the threshold below) while the peak at 64 still reads
    // fine, so this pins the split's W sign.
    const int n = 4096;
    float buf[4096];
    for (int i = 0; i < n; i++) buf[i] = 0.5f * sinf(2.0f * 3.14159265f * 64.0f * i / n);
    fft_forward(buf, n);
    const float mag64 = sqrtf(buf[2 * 64] * buf[2 * 64] + buf[2 * 64 + 1] * buf[2 * 64 + 1]);
    const float magmir = sqrtf(buf[2 * (n / 2 - 64)] * buf[2 * (n / 2 - 64)] + buf[2 * (n / 2 - 64) + 1] * buf[2 * (n / 2 - 64) + 1]);
    CHECK("sine peaks at its bin", fabsf(mag64 - 0.5f * n / 2) < 0.01f * n);
    CHECK("and leaves its half-spectrum mirror empty", magmir < 0.01f * n);
    CHECK("DC slot holds DC (near zero here)", fabsf(buf[0]) < 0.01f * n);
    CHECK("Nyquist slot holds Nyquist (near zero here)", fabsf(buf[1]) < 0.01f * n);

    // Roundtrip identity on a random signal. This test is the definition of correct
    // for the composite: if it fails, fix the algebra, never the tolerance.
    uint32_t s = 7;
    float ref[4096];
    for (int i = 0; i < n; i++) {
        s = s * 1664525u + 1013904223u;
        ref[i] = buf[i] = (int32_t)s / 2147483648.0f;
    }
    fft_forward(buf, n);
    fft_inverse(buf, n);
    float err = 0;
    for (int i = 0; i < n; i++) if (fabsf(buf[i] - ref[i]) > err) err = fabsf(buf[i] - ref[i]);
    CHECK("roundtrip identity", err < 1e-3f);

    // Impulse: flat magnitude across bins (even and odd positions both).
    for (int pos = 0; pos < 2; pos++) {
        for (int i = 0; i < n; i++) buf[i] = 0;
        buf[pos] = 1;
        fft_forward(buf, n);
        int flat = 1;
        for (int k = 1; k < n / 2 && flat; k++) {
            const float m = sqrtf(buf[2 * k] * buf[2 * k] + buf[2 * k + 1] * buf[2 * k + 1]);
            if (fabsf(m - 1) > 0.02f) flat = 0;
        }
        CHECK(pos == 0 ? "even impulse is flat" : "odd impulse is flat", flat);
    }

    // Same at 8192: the tables rebuild for the largest size only when asked.
    CHECK("re-init at 8192", fft_init(8192) == 0);
    CHECK("ready moved to 8192", fft_ready(4096) == 0 && fft_ready(8192) != 0);
    fft_deinit();
}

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

// Task 9: the engine must consume produced/stretch input frames per produced hop
// (plus the initial analysis window), within 8 frames over 200 hops. R3: the 20x
// model is produced/20 (consumed = produced/S + n), and acc carries a credit
// across feeds instead of clamping to zero.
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
    // the engine accrues hop/S of input per produced hop and the loop exits right
    // after the last step, with that final credit still unfed — feed it off so fed
    // measures everything the engine consumed for the audio it produced
    int tail;
    while ((tail = ps_input_needed(ps)) > 0) { ps_feed(ps, in, tail); fed += tail; }
    CHECK("1x consumed ~ what it produced (+ first window)",
          labs(fed - (produced + 4096)) <= 8);
    ps_free(ps);

    // At stretch 20: fed ≈ 4096 + produced/20.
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
    while ((tail = ps_input_needed(ps2)) > 0) { ps_feed(ps2, in, tail); fed += tail; }
    CHECK("20x consumed 1/20th", labs(fed - (4096 + produced / 20)) <= 8);
    ps_free(ps2);
}

// Task 10: the real analysis/synthesis must preserve level through the window²-OLA
// and the analysis magnitudes must be readable via the accessors.
static void test_ps_energy(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 1, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("ps energy allocs", ps != NULL);
    ps_set_stretch(ps, 4.0f);

    // White-ish noise (uniform ±0.2, RMS 0.1155) at stretch 4. The window²-OLA
    // output holds sqrt(35/(48k)) ≈ 0.30 of the input RMS at k=8: the analysis
    // window, the synthesis window and the hop-to-hop phase randomisation each
    // cost energy, and gain 8/(3k) normalises only the Hann² OLA sum (unity for
    // correlated hops, which random phases never are).
    static float in[4096 * 2], out[512 * 2];
    const int hop = ps_hop(ps);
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
            if (!ps_step(ps, out)) break;
            hops_done++;
            if (hops_done > 8) {   // skip the OLA fill-in transient at the head
                for (int j = 0; j < hop * 2; j++) p_out += (double)out[j] * out[j];
            }
        }
    }
    const long measured = hops_done - 8;
    const double rms_out = sqrt(p_out / (measured * hop * 2));   // the samples actually summed
    printf("ps energy: rms_out = %f\n", rms_out);
    CHECK("stretched noise keeps its predicted level", rms_out > 0.028 && rms_out < 0.043);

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

// Task 11: spread (spectral tilt) and tone (magnitude floor) must act in the
// synthesis path: a high spread tilts emitted energy downward, the tone floor
// lifts quiet bins on real material, and silence stays silent at any tone
// (the floor is mean-relative, so it can never speak over true silence).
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
    printf("ps params: spread ratio[0] = %g, ratio[1] = %g\n", ratio[0], ratio[1]);
    CHECK("spread 0.9 tilts low harder than 0.1", ratio[0] > 4.0 * ratio[1]);

    // Tone on silence: both settings must stay silent — the floor is tone × mean,
    // and silence's mean is zero, so there is nothing to lift.
    static float zeros[4096 * 2];
    memset(zeros, 0, sizeof(zeros));
    double silent_tone = -1, silent_plain = -1;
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
        if (variant == 0) silent_tone = p / produced; else silent_plain = p / produced;
        ps_free(ps);
    }
    CHECK("tone 0 keeps silence silent", silent_plain < 1e-12);
    CHECK("tone 0.5 keeps silence silent too (mean-relative floor)", silent_tone < 1e-12);

    // Tone on real material: the same broadband block through two engines, one with
    // tone 0 and one with tone 0.5, same stretch and identical input — the floor
    // lifts the below-mean bins, so the tone=0.5 engine's output must be louder.
    double with_tone = 0, without = 0;
    for (int variant = 0; variant < 2; variant++) {
        ps_t *ps = ps_new(&cfg, &mem);
        ps_set_stretch(ps, 8);
        ps_set_tone(ps, variant == 0 ? 0.5f : 0.0f);
        long produced = 0;
        double p = 0;
        while (produced < 64 * 512) {
            if (ps_input_needed(ps)) { ps_feed(ps, in, 4096); continue; }
            const int hop = ps_step(ps, out);
            if (!hop) break;
            for (int j = 0; j < hop * 2; j++) p += (double)out[j] * out[j];
            produced += hop;
        }
        if (variant == 0) with_tone = p / produced; else without = p / produced;
        ps_free(ps);
    }
    printf("ps params: tone broadband power = %g (tone 0) vs %g (tone 0.5)\n", without, with_tone);
    CHECK("tone 0.5 lifts the output above tone 0 on real material", with_tone > without);
}

// Task 12: freeze must starve the feeder but keep the drone alive (synthesis
// runs, phases re-randomise, accrual pauses, unfreeze resumes), and analysis
// decimation (D=4) must track the every-hop analysis (D=1) in output-energy
// envelope when both engines are fed the same blocks in lockstep — the
// thresholds are the definition of correct; fix the engine, never them.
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
    printf("ps freeze/decim: corr = %f (changing %d/50)\n", corr, changing);
    CHECK("D=4 tracks D=1 (envelope corr > 0.98)", corr > 0.98);
    ps_free(pa); ps_free(pb);
}

// Peak bin of `n` accumulated mono output frames (settle first so the OLA holds
// only the current grain). Shared by the scrub and pitch suites; `n` is the FFT
// / analysis size (4096 normally, 2048 in the window-rebuild check). Peaks are
// measured on a full window of accumulated frames so the phase-randomised
// grain's spectral envelope resolves the tones.
static int peak_bin(ps_t *ps, int settle, int n)
{
    static float hop[512 * 2], acc[4096];
    for (int i = 0; i < settle; i++) ps_step(ps, hop);   // flush the OLA
    int filled = 0;
    while (filled < n) {
        const int h = ps_step(ps, hop);
        if (!h) break;
        for (int j = 0; j < h && filled < n; j++) acc[filled++] = hop[2 * j];
    }
    if (filled < n) return -1;
    fft_forward(acc, n);
    int best = 1;
    for (int k = 2; k < n / 2; k++) {
        const float e = acc[2 * k] * acc[2 * k] + acc[2 * k + 1] * acc[2 * k + 1];
        const float be = acc[2 * best] * acc[2 * best] + acc[2 * best + 1] * acc[2 * best + 1];
        if (e > be) best = k;
    }
    return best;
}

static void feed_tone(ps_t *ps, int bin, int frames)
{
    static float in[6144 * 2];
    for (int i = 0; i < frames; i++) {
        const float v = 0.4f * sinf(2.0f * 3.14159265f * bin * i / 4096.0f);
        in[2 * i] = v; in[2 * i + 1] = v;
    }
    ps_feed(ps, in, frames);
}

// Task 2: the frozen playhead must move the analysis window through the captured
// history. The brief's 2048+2048-frame setup fills exactly one window, so its
// scrub range is zero under the required hist_w-n clamp — use a full 2n history
// with two clean 4096-frame tone regions instead; R1's early-freeze case uses a
// partial history.
static void test_ps_scrub(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 4, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    static float hop[512 * 2];

    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("scrub engine allocs", ps != NULL);
    if (!ps) return;
    // Full 2n history: frames 0..4095 hold bin 100, 4096..8191 hold bin 300.
    feed_tone(ps, 100, 4096);
    feed_tone(ps, 300, 4096);
    for (int i = 0; i < 8; i++) ps_step(ps, hop);   // warm up: analyse + fill the OLA
    ps_set_freeze(ps, true);

    int peak = peak_bin(ps, 8, 4096);
    printf("ps scrub: peak at scrub 0 = %d (want ~300)\n", peak);
    CHECK("frozen at scrub 0 plays the most recent window (bin 300)", abs(peak - 300) <= 3);

    ps_set_scrub(ps, 4096);
    peak = peak_bin(ps, 8, 4096);
    printf("ps scrub: peak at scrub n = %d (want ~100)\n", peak);
    CHECK("scrub n moves the peak to the oldest window (bin 100)", abs(peak - 100) <= 3);

    ps_set_scrub(ps, 100000);
    CHECK("scrub clamps high to n", ps_scrub(ps) == cfg.n);
    ps_set_scrub(ps, -1);
    CHECK("scrub clamps low to 0", ps_scrub(ps) == 0);
    ps_free(ps);

    // R1: a freeze seconds after boot has hist_w == 6144 > n; a 4096 request
    // must clamp to hist_w - n == 2048 and still read written history, not the
    // zero-filled tail. A constant tone makes any valid window peak near bin
    // 100, so an unclamped read into the zeroed tail would show up as silence.
    ps_t *early = ps_new(&cfg, &mem);
    CHECK("early-freeze engine allocs", early != NULL);
    if (!early) return;
    feed_tone(early, 100, 6144);
    for (int i = 0; i < 8; i++) ps_step(early, hop);
    ps_set_freeze(early, true);
    ps_set_scrub(early, 4096);
    CHECK("early freeze clamps scrub to hist_w - n", ps_scrub(early) == 2048);
    peak = peak_bin(early, 8, 4096);
    printf("ps scrub: early-freeze peak = %d (want ~100)\n", peak);
    CHECK("early freeze still plays written history (bin 100)", abs(peak - 100) <= 3);
    ps_free(early);
}

// Task 3 (owner R5): pitch is a live, general-synthesis-path spectral remap. It
// transposes the emitted grain without changing the hop, on frozen AND non-frozen
// playback, and survives a window rebuild when re-applied from the runtime mirror.
// Peaks are measured in the emitted audio (fftbuf is synthesis scratch), never
// in ps_mags — analysis is deliberately left untouched.
static void test_ps_pitch_shift(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 4, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    static float hop[512 * 2];

    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("pitch engine allocs", ps != NULL);
    if (!ps) return;
    // One window of a bin-100 tone, held constant through the whole frozen half.
    feed_tone(ps, 100, 4096);
    for (int i = 0; i < 8; i++) ps_step(ps, hop);   // warm up: analyse + fill the OLA
    ps_set_freeze(ps, true);

    // (a) baseline: the emitted peak sits at the tone's bin.
    int peak = peak_bin(ps, 8, 4096);
    printf("ps pitch: baseline peak = %d (want ~100)\n", peak);
    CHECK("pitch baseline peak is at bin 100", abs(peak - 100) <= 3);

    // (b) +12 semitones doubles the frequency bin; hop / time are untouched.
    ps_set_pitch(ps, 12);
    CHECK("ps_pitch reports +12", ps_pitch(ps) == 12);
    CHECK("pitch leaves the hop size unchanged", ps_step(ps, hop) == 512);
    peak = peak_bin(ps, 8, 4096);
    printf("ps pitch: +12 peak = %d (want ~200)\n", peak);
    CHECK("+12 semitones moves the peak to ~2x the bin", abs(peak - 200) <= 3);

    // (c) -12 semitones halves it. Source bins above the old Nyquist are clamped,
    // so no aliased peak can appear in the upper half.
    ps_set_pitch(ps, -12);
    peak = peak_bin(ps, 8, 4096);
    printf("ps pitch: -12 peak = %d (want ~50)\n", peak);
    CHECK("-12 semitones moves the peak to ~half the bin", abs(peak - 50) <= 3);

    // (d) unity restores the exact baseline envelope.
    ps_set_pitch(ps, 0);
    peak = peak_bin(ps, 8, 4096);
    printf("ps pitch: unity peak = %d (want ~100)\n", peak);
    CHECK("pitch 0 restores the baseline peak", abs(peak - 100) <= 3);
    ps_free(ps);

    // (e) R5: pitch is not frozen-only. Same tone, engine left running.
    ps = ps_new(&cfg, &mem);
    CHECK("live-pitch engine allocs", ps != NULL);
    if (!ps) return;
    feed_tone(ps, 100, 4096);
    for (int i = 0; i < 8; i++) ps_step(ps, hop);
    CHECK("live-pitch engine is not frozen", !ps_is_frozen(ps));
    ps_set_pitch(ps, 12);
    peak = peak_bin(ps, 8, 4096);
    printf("ps pitch: non-frozen +12 peak = %d (want ~200)\n", peak);
    CHECK("R5: pitch shifts non-frozen playback too", abs(peak - 200) <= 3);

    // (f) Review Focus 2 / R5: a rebuild starts at scrub 0 but must pick the
    // persistent pitch back up from the runtime mirror (spread/tone already do).
    // Rebuild at n=2048: the same tone frequency then lives at bin 50, shifted
    // to bin 100 by +12 semitones. This is the same path as the n8192 rollback.
    runtime_set_pitch(12);
    ps_free(ps);
    CHECK("fft init at 2048 for rebuild", fft_init(2048) == 0);
    const ps_cfg_t cfg2 = { .n = 2048, .k = 8, .decim = 4, .channels = 2, .sample_rate = 44100 };
    ps_t *ps2 = ps_new(&cfg2, &mem);
    CHECK("rebuilt engine allocs", ps2 != NULL);
    if (!ps2) return;
    bool changed;
    ps_set_scrub(ps2, runtime_take_scrub(&changed));
    ps_set_pitch(ps2, runtime_pitch());
    CHECK("rebuild resets scrub to 0", ps_scrub(ps2) == 0);
    CHECK("rebuild re-applies the runtime pitch", ps_pitch(ps2) == 12);
    feed_tone(ps2, 100, 4096);
    for (int i = 0; i < 8; i++) ps_step(ps2, hop);
    ps_set_freeze(ps2, true);
    peak = peak_bin(ps2, 8, 2048);
    printf("ps pitch: rebuilt +12 peak = %d (want ~100 of 2048)\n", peak);
    CHECK("R5: rebuild keeps the pitch shift", abs(peak - 100) <= 3);
    runtime_set_pitch(0);
    ps_free(ps2);
    CHECK("fft restored to 4096 for the golden test", fft_init(4096) == 0);
}

// Aliasing fix: ch->frame_work now lives inside fftbuf in a pack-aware layout
// (DC=[0], Nyquist=[1], interior k=[n/2+k]), so the pitch remap must use the free
// lower run [2..n/2] as scratch. These checks cover both halves of the claim:
// (1) the aliased remap produces the pre-change interior magnitudes and writes
// only inside fftbuf, (2) the whole engine emits exactly the pre-change pitch-0
// audio and still shifts +12 semitones to the same bin.
static uint64_t fnv1a_floats(const float *p, int n)
{
    uint64_t h = 1469598103934665603ULL;
    const unsigned char *b = (const unsigned char *)p;
    for (int i = 0; i < n * (int)sizeof(float); i++) { h ^= b[i]; h *= 1099511628211ULL; }
    return h;
}

static float test_fw_get(const float *fw, int k, int half)
{
    return k == 0 ? fw[0] : (k == half ? fw[1] : fw[half + k]);
}

static void test_fw_set(float *fw, int k, int half, float v)
{
    if (k == 0) fw[0] = v;
    else if (k == half) fw[1] = v;
    else fw[half + k] = v;
}

static void remap_aliased(float *fw, int n, float ratio)
{
    const int half = n / 2;
    for (int j = 1; j < half; j++) {
        float src = (float)j / ratio;
        if (src > (float)(half - 1)) src = (float)(half - 1);
        const int i = (int)floorf(src);
        const float frac = src - (float)i;
        int i1 = i + 1;
        if (i1 > half - 1) i1 = half - 1;
        const float a = test_fw_get(fw, i, half), b = test_fw_get(fw, i1, half);
        fw[1 + j] = a + (b - a) * frac;
    }
    memcpy(fw + half + 1, fw + 2, (size_t)(half - 1) * sizeof(float));
}

static void test_ps_alias_remap(void)
{
    const int n = 4096, half = n / 2, bins = half + 1;
    float fw[bins], legacy[bins];
    float padded[n + 8];
    for (int k = 0; k < bins; k++) fw[k] = 0.01f * (k + 1) * (0.7f + 0.3f * sinf(k * 0.017f));
    const float ratios[] = { 0.5f, 0.70710678f, 1.0f, 1.1892071f, 2.0f, 4.0f };
    for (unsigned ri = 0; ri < sizeof(ratios) / sizeof(ratios[0]); ri++) {
        const float ratio = ratios[ri];
        for (int i = 0; i < n + 8; i++) padded[i] = 1234.5f;
        for (int k = 0; k <= half; k++) test_fw_set(padded, k, half, fw[k]);
        // The pre-change algorithm: remap every bin into a separate scratch
        // array, holding source bins past Nyquist with the Nyquist magnitude.
        for (int j = 0; j <= half; j++) {
            float src = (float)j / ratio;
            if (src > (float)half) src = (float)half;
            const int i = (int)floorf(src);
            const float frac = src - (float)i;
            int i1 = i + 1;
            if (i1 > half) i1 = half;
            legacy[j] = fw[i] + (fw[i1] - fw[i]) * frac;
        }
        remap_aliased(padded, n, ratio);
        CHECK("aliased remap leaves DC alone", padded[0] == fw[0]);
        CHECK("aliased remap leaves Nyquist alone", padded[1] == fw[half]);
        int same = 1;
        for (int j = 1; j < half; j++) {
            const float src = (float)j / ratio;
            if (src > (float)(half - 1)) {
                // Deliberate difference: beyond the last interior bin the old
                // remap read Nyquist; the aliased version holds the top interior
                // bin so no source index crosses into the Nyquist slot.
                if (test_fw_get(padded, j, half) != fw[half - 1]) same = 0;
            } else if (test_fw_get(padded, j, half) != legacy[j]) same = 0;
        }
        CHECK("aliased interior remap matches the pre-change algorithm", same);
        int guarded = 1;
        for (int i = n; i < n + 8; i++) if (padded[i] != 1234.5f) guarded = 0;
        CHECK("aliased remap stays inside fftbuf", guarded);
    }
}

static void test_ps_alias_engine(void)
{
    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 4, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    static float hop[512 * 2], acc[4096];
    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("alias engine allocs", ps != NULL);
    if (!ps) return;
    feed_tone(ps, 100, 4096);
    for (int i = 0; i < 8; i++) ps_step(ps, hop);   // warm up: analyse + fill the OLA
    ps_set_freeze(ps, true);
    for (int i = 0; i < 8; i++) ps_step(ps, hop);   // settle, as in the pre-change capture
    int filled = 0;
    while (filled < 4096) {
        const int h = ps_step(ps, hop);
        if (!h) break;
        for (int j = 0; j < h && filled < 4096; j++) acc[filled++] = hop[2 * j];
    }
    CHECK("alias pitch-0 window collected", filled == 4096);
    const uint64_t h0 = fnv1a_floats(acc, 4096);
    // Baseline re-captured after PS_LUT 512 -> 256: the random phase index wraps
    // with (PS_LUT - 1), so a smaller table draws different (but equally random)
    // phases and the bit-exact output legitimately changes. This hash still pins
    // the current pitch-0 path against any future alias/remap/phase regression.
    printf("ps alias: pitch-0 fnv = %016llx (LUT-256 baseline 7dd3c6a3772f4f97)\n",
           (unsigned long long)h0);
    CHECK("pitch 0 output is bit-identical to the LUT-256 engine",
          h0 == 0x7dd3c6a3772f4f97ULL);
    ps_set_pitch(ps, 12);
    const int peak = peak_bin(ps, 8, 4096);
    printf("ps alias: +12 peak = %d (pre-change 198)\n", peak);
    CHECK("aliased +12 keeps the pre-change peak shift", abs(peak - 198) <= 3);
    ps_free(ps);
}

// Task 1 (freeze/scrub/pitch/reverb plan): the new control slots start inert.
// Runtime defaults must read zero and report "unchanged" on the first take; the
// engine setters must store clamped values even though they have no DSP effect yet.
static void test_new_control_defaults(void)
{
    bool changed = true;
    CHECK("fresh pitch is 0", runtime_pitch() == 0);
    CHECK("fresh scrub is 0", runtime_take_scrub(&changed) == 0 && changed == false);
    changed = true;
    CHECK("fresh reverb is 0", runtime_take_reverb(&changed) == 0.0f && changed == false);

    // A landed setter must flip the seq so the next take reports it (scrub/reverb)
    // and a plain atomic store must be visible immediately (pitch).
    runtime_set_scrub(123);
    CHECK("scrub setter lands", runtime_take_scrub(&changed) == 123 && changed == true);
    CHECK("scrub take clears the change flag", runtime_take_scrub(&changed) == 123 && changed == false);
    runtime_set_pitch(7);
    CHECK("pitch setter lands", runtime_pitch() == 7);
    runtime_set_reverb(0.35f);
    CHECK("reverb setter lands", runtime_take_reverb(&changed) == 0.35f && changed == true);
    CHECK("reverb take clears the change flag", runtime_take_reverb(&changed) == 0.35f && changed == false);

    // Leave the host process's runtime at defaults for later tasks/tests.
    runtime_set_pitch(0);
    runtime_set_scrub(0);
    runtime_set_reverb(0.0f);
    runtime_take_scrub(&changed);
    runtime_take_reverb(&changed);

    const ps_cfg_t cfg = { .n = 4096, .k = 8, .decim = 4, .channels = 2, .sample_rate = 44100 };
    const ps_alloc_t mem = { .alloc = malloc, .release = free };
    ps_t *ps = ps_new(&cfg, &mem);
    CHECK("controls engine allocs", ps != NULL);
    if (!ps) return;
    CHECK("fresh ps scrub is 0", ps_scrub(ps) == 0);
    CHECK("fresh ps pitch is 0", ps_pitch(ps) == 0);

    // Task 2 tightens the upper clamp to hist_w - n: the n bound is reachable
    // only after a full 2n history has been captured.
    static float in[4096 * 2];
    memset(in, 0, sizeof(in));
    ps_feed(ps, in, 2 * cfg.n);
    ps_set_scrub(ps, -5);
    CHECK("scrub clamps below 0", ps_scrub(ps) == 0);
    ps_set_scrub(ps, cfg.n + 1);
    CHECK("scrub clamps to n", ps_scrub(ps) == cfg.n);

    ps_set_pitch(ps, 50);
    CHECK("pitch clamps to +24", ps_pitch(ps) == 24);
    ps_set_pitch(ps, -50);
    CHECK("pitch clamps to -24", ps_pitch(ps) == -24);
    ps_free(ps);
}

// Task 13: golden test against the numpy reference (tools/tests/gen_reference.py
// wrote the committed testdata): the engine at the reference configuration
// (decim 1, stretch 8) must track an independent numpy implementation of the same
// algorithm in band-energy envelope. Phase-randomised engines never match in the
// time domain, so per-band envelopes of the two outputs are correlated instead —
// after time smoothing, because the random phases make each window's tonal-band
// energy an independent phasor-sum draw (two same-algorithm runs with different
// seeds correlate only ~0.72 raw). The threshold is the definition of correct;
// fix the engine, never it.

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
    // heap, not the brief's fixed 512-sample stack arrays: wcount scales with the
    // testdata and is ~656 here, so 512 would overflow
    double *a = malloc(wcount * sizeof(double)), *c = malloc(wcount * sizeof(double));
    // centered box smoothing of both envelope series before correlating: the
    // random phases give each window's tonal-band energy an independent phasor-sum
    // draw (numpy vs itself, seeds 1234 vs 9999: raw corr ~0.72, below the
    // threshold), while the shared band-energy trend the algorithm fixes evolves
    // over seconds (the 0.2 Hz LFO, the sweep). 15 windows ≈ 1.4 s averages the
    // draws away and leaves the trend; a broken algorithm (wrong hop accounting)
    // still fails by a mile (measured -0.06).
    const int taps = 7;   // ± taps around each window
    double sum = 0;
    for (int b = 0; b < FEAT_BANDS; b++) {
        for (int w = 0; w < wcount; w++) {
            double sa = 0, sb = 0;
            int cnt = 0;
            for (int t = -taps; t <= taps; t++) {
                const int u = w + t;
                if (u < 0 || u >= wcount) continue;
                sa += ba[u][b];
                sb += bb[u][b];
                cnt++;
            }
            a[w] = sa / cnt;
            c[w] = sb / cnt;
        }
        sum += pearson(a, c, wcount);
    }
    printf("ps golden: wcount = %d, mean band corr = %f\n", wcount, sum / FEAT_BANDS);
    CHECK("golden: mean band correlation > 0.85", sum / FEAT_BANDS > 0.85);
    free(a); free(c);
    free(ba); free(bb); free(got); free(in); free(ref);
    ps_free(ps);
}

static void test_decor(void)
{
    decor_t *d = decor_new(malloc);
    CHECK("decor allocs", d != NULL);
    static float mono[4096], l[4096], r[4096];
    uint32_t s = 11;
    double pl = 0, pr = 0;
    int differs = 0;
    for (int rep = 0; rep < 25; rep++) {
        for (int i = 0; i < 4096; i++) {
            s = s * 1664525u + 1013904223u;
            mono[i] = (int32_t)s / 2147483648.0f * 0.3f;
        }
        decor_process(d, mono, l, r, 4096, 1.0f);
        for (int i = 0; i < 4096; i++) {
            pl += (double)l[i] * l[i]; pr += (double)r[i] * r[i];
            if (fabsf(l[i] - r[i]) > 1e-4f) differs++;
        }
        for (int i = 0; i < 4096; i++) if (l[i] != l[i] || r[i] != r[i]) { differs = -1000000; }
    }
    CHECK("decorrelated channels differ", differs > 1000);
    CHECK("decorrelation keeps the level (±1 dB)", fabs(10.0 * log10(pl / pr)) < 1.0);
    CHECK("no NaN", differs > -100000);

    // Width 0: identical channels, unity passthrough after the chains' short startup.
    for (int i = 0; i < 4096; i++) mono[i] = 0;
    decor_process(d, mono, l, r, 4096, 0.0f);
    uint32_t s2 = 21;
    int identical = 0;
    for (int i = 0; i < 4096; i++) {
        s2 = s2 * 1664525u + 1013904223u;
        mono[i] = (int32_t)s2 / 2147483648.0f * 0.3f;
    }
    decor_process(d, mono, l, r, 4096, 0.0f);
    for (int i = 0; i < 4096; i++) if (fabsf(l[i] - r[i]) < 1e-6f) identical++;
    CHECK("width 0 is mono", identical == 4096);
    decor_free(d);
}

// Task 4: end-of-chain reverb. All four assertions from the brief: true bypass
// is bit-identical even after wet processing, a 0->>0 edge clears the ring so
// there is no ghost tail, a tail decays to silence without NaN/denormals, and
// the dry/wet mix at 0.5 sits strictly between the 0 and 1 outputs. Allocation
// failure safety is not asserted on host (the brief does not require it there).
static void test_reverb(void)
{
    reverb_t *rb = reverb_new();
    CHECK("reverb allocs", rb != NULL);
    if (!rb) return;
    // Review round 1: rb_interp reads both i and i+1. With the old 67 + 60
    // tap, pos lands exactly on 127.0f at the +1 LFO peak, so i+1 == 128
    // (AP2's live head) instead of staying inside AP1's slice. Compare against
    // the actual (round-5 scaled) AP1 length so an unscaled tap is caught.
    const reverb_geometry_t g = reverb_geometry();
    CHECK("AP1 smear interpolation stays inside its slice",
          reverb_smear_last_index() <= g.ap1_len - 1);
    // Fix round 5: the ring shrank to 24 KB and every line/tap was scaled 3/4.
    // Pin the scaled bounds here rather than relying on the on-target listen.
    CHECK("scaled LFO delay taps stay inside their slice",
          g.delay_tap_last < g.delay_len);
    CHECK("last ring slot stays inside RB_RING",
          g.last_slot < g.ring_slots);
    // 12288 = 3×4096 is not a power of two: the old "& (RB_RING-1)" wrap
    // aliased slots and produced audible steps. Check the exact modulo at
    // representative write pointers, tap bases and LFO offsets.
    int wrap_bad = 0;
    for (int wp = 0; wp < g.ring_slots; wp += 373) {
        for (int base = 0; base <= g.delay2_base; base += 1021) {
            const int offs[2] = { 0, g.delay_tap_last };
            for (int k = 0; k < 2; k++) {
                if (reverb_slot_index(wp, base, offs[k]) !=
                    (wp + base + offs[k]) % g.ring_slots) wrap_bad++;
            }
        }
    }
    CHECK("24 KB ring indexes exactly modulo 12288", wrap_bad == 0);
    printf("reverb geometry: ring = %d, last slot = %d, smear last = %d, lfo tap last = %d/%d\n",
           g.ring_slots, g.last_slot, reverb_smear_last_index(),
           g.delay_tap_last, g.delay_len);
    enum { N = 512, SECONDS = 2, LAST_INPUT = 16, SILENT_BLOCKS = SECONDS * 44100 / N };
    static float in[N * 2], out[N * 2], o0[N * 2], o5[N * 2], o1[N * 2];

    // A deterministic, signed signal with both large and tiny samples: the
    // bypass must preserve every bit, including the small ones.
    uint32_t seed = 12345;
    for (int i = 0; i < N * 2; i++) {
        seed = seed * 1664525u + 1013904223u;
        in[i] = ((int32_t)seed / 2147483648.0f) * (i % 7 == 0 ? 1e-9f : 0.4f);
    }
    memcpy(out, in, sizeof(in));
    reverb_process(rb, out, N, 0.0f);
    CHECK("amount 0 is bit-identical on a fresh ring", memcmp(out, in, sizeof(in)) == 0);

    // (b) Feed an impulse at amount 1, then bypass for a while, then re-engage
    // on silence. Any output at all on the first silent wet block is a stale
    // ring dumping a ghost tail; the 0->>0 edge must have cleared it.
    reverb_clear(rb);
    memset(in, 0, sizeof(in)); in[0] = 1.0f; in[1] = 1.0f;
    memcpy(out, in, sizeof(in));
    reverb_process(rb, out, N, 1.0f);
    double wet_peak = 0;
    for (int i = 0; i < N * 2; i++) if (fabs(out[i]) > wet_peak) wet_peak = fabs(out[i]);
    CHECK("impulse at amount 1 produces a tail", wet_peak > 1e-3);
    memset(in, 0, sizeof(in));
    for (int b = 0; b < 8; b++) {
        memcpy(out, in, sizeof(in));
        reverb_process(rb, out, N, 0.0f);
    }
    memcpy(out, in, sizeof(in));
    reverb_process(rb, out, N, 1.0f);
    float ghost = 0;
    for (int i = 0; i < N * 2; i++) if (fabsf(out[i]) > ghost) ghost = fabsf(out[i]);
    printf("reverb: ghost on re-engage = %g\n", ghost);
    CHECK("re-engaging after bypass has no ghost tail", ghost < 1e-6f);

    // Bypass remains bit-identical after wet processing has touched the ring.
    memcpy(out, in, sizeof(in));
    reverb_process(rb, out, N, 0.0f);
    CHECK("amount 0 stays bit-identical after a wet run", memcmp(out, in, sizeof(in)) == 0);

    // (c) A continuing impulse train, then 2 s of silence: the last silent
    // block must be below 1e-3 and no sample may be NaN/Inf.
    reverb_clear(rb);
    int bad = 0;
    float tail = 0;
    for (int b = 0; b < LAST_INPUT + SILENT_BLOCKS; b++) {
        memset(in, 0, sizeof(in));
        if (b < LAST_INPUT) { in[0] = 0.5f; in[1] = 0.5f; }
        memcpy(out, in, sizeof(in));
        reverb_process(rb, out, N, 1.0f);
        for (int i = 0; i < N * 2; i++) {
            if (!isfinite(out[i])) bad++;
            if (b >= LAST_INPUT + SILENT_BLOCKS - 2 && fabsf(out[i]) > tail) tail = fabsf(out[i]);
        }
    }
    printf("reverb: tail after 2 s = %g\n", tail);
    CHECK("tail decays below 1e-3 within 2 s", tail < 1e-3f);
    CHECK("tail stays finite (no NaN/Inf)", bad == 0);

    // (d) Dry/wet mix: three identical runs from a cleared ring with a steady
    // input, at amounts 0 / 0.5 / 1. The wet network sees the same dry input on
    // every run, so a linear mix at 0.5 must land strictly between the two
    // extremes wherever they differ.
    float *dst[3] = { o0, o5, o1 };
    const float amounts[3] = { 0.0f, 0.5f, 1.0f };
    for (int v = 0; v < 3; v++) {
        reverb_clear(rb);
        seed = 777;
        for (int b = 0; b < 12; b++) {
            for (int i = 0; i < N * 2; i++) {
                seed = seed * 1664525u + 1013904223u;
                in[i] = ((int32_t)seed / 2147483648.0f) * 0.3f;
            }
            memcpy(out, in, sizeof(in));
            reverb_process(rb, out, N, amounts[v]);
        }
        memcpy(dst[v], out, sizeof(in));
    }
    int between = 0, strict = 0, differs = 0;
    for (int i = 0; i < N * 2; i++) {
        const float lo = o0[i] < o1[i] ? o0[i] : o1[i];
        const float hi = o0[i] > o1[i] ? o0[i] : o1[i];
        if (o5[i] >= lo - 1e-6f && o5[i] <= hi + 1e-6f) between++;
        if (o5[i] > lo + 1e-6f && o5[i] < hi - 1e-6f) strict++;
        if (hi - lo > 1e-3f) differs++;
    }
    printf("reverb: mix between %d/%d, strict %d, differing %d\n",
           between, N * 2, strict, differs);
    CHECK("0.5 mix lies between the 0 and 1 outputs", between == N * 2);
    CHECK("0.5 mix is strict where the extremes differ", strict > 100 && differs > 100);
    reverb_free(rb);
}

// Fix round 2 trimmed full wet by 1/5.5 using a coherent 440 Hz sine, which
// this allpass network boosts ~5.5x. Engine output is broadband/granular and
// is NOT boosted: the owner's on-target RMS at 1x was 0.03523 dry vs ~0.010
// full wet with the 0.18 trim (~29% of dry). Measure gain with engine-like
// broadband noise instead; a pure sine is pathological for this topology, so
// keep it only as a finiteness (no NaN/Inf) guard.
static void test_reverb_gain(void)
{
    reverb_t *rb = reverb_new();
    CHECK("gain reverb allocs", rb != NULL);
    if (!rb) return;
    enum { N = 512, BLOCKS = 1200, SETTLE = 200 };
    static float io[N * 2];
    uint32_t rng = 0x1234abcdU;
    float lp_l = 0.0f, lp_r = 0.0f;      // one-pole colouring: broadband, not a tone
    float prev_in_l = 0.0f, prev_in_r = 0.0f;
    float in_sum = 0.0f, out_sum = 0.0f, in_step = 0.0f, max_step = 0.0f;
    float peak = 0.0f, prev_l = 0.0f, prev_r = 0.0f;  // R/L decorrelate by design
    int count = 0;
    for (int b = 0; b < BLOCKS; b++) {
        for (int i = 0; i < N; i++) {
            // Deterministic LCG noise -> mild one-pole lowpass, scaled to the
            // engine's realistic ~0.04 RMS (the owner's dry measurement at 1x).
            // Separate draws keep L and R decorrelated.
            rng = rng * 1664525U + 1013904223U;
            lp_l += 0.35f * ((float)(rng >> 8) / 8388608.0f - 1.0f - lp_l);
            rng = rng * 1664525U + 1013904223U;
            lp_r += 0.35f * ((float)(rng >> 8) / 8388608.0f - 1.0f - lp_r);
            io[2 * i] = 0.15f * lp_l; io[2 * i + 1] = 0.15f * lp_r;
        }
        const float last_l = io[N * 2 - 2], last_r = io[N * 2 - 1];
        if (b >= SETTLE) {
            for (int i = 0; i < N; i++) {
                const float l = io[2 * i], r = io[2 * i + 1];
                in_sum += l * l + r * r;
                // Input's own worst adjacent step (per channel, across blocks)
                // is the yardstick for "no discontinuity" after the wet mix.
                const float sl = fabsf(l - (i ? io[2 * (i - 1)] : prev_in_l));
                const float sr = fabsf(r - (i ? io[2 * (i - 1) + 1] : prev_in_r));
                if (sl > in_step) in_step = sl;
                if (sr > in_step) in_step = sr;
            }
        }
        reverb_process(rb, io, N, 1.0f);
        if (b >= SETTLE) {
            count++;
            for (int i = 0; i < N; i++) {
                const float l = io[2 * i], r = io[2 * i + 1];
                out_sum += l * l + r * r;
                if (fabsf(l) > peak) peak = fabsf(l);
                if (fabsf(r) > peak) peak = fabsf(r);
                const float dl = fabsf(l - prev_l), dr = fabsf(r - prev_r);
                if (dl > max_step) max_step = dl;
                if (dr > max_step) max_step = dr;
                prev_l = l; prev_r = r;
            }
        } else {
            prev_l = io[N * 2 - 2]; prev_r = io[N * 2 - 1];
        }
        prev_in_l = last_l; prev_in_r = last_r;
    }
    const float n = 2.0f * (float)count * (float)N;
    const float in_rms = sqrtf(in_sum / n), out_rms = sqrtf(out_sum / n);
    const float ratio = out_rms / in_rms;
    printf("reverb gain: in rms %.5f, out rms %.5f, ratio %.3f, peak %.5f, in step %.5f, out step %.5f\n",
           in_rms, out_rms, ratio, peak, in_step, max_step);
    CHECK("full wet peak stays in the pipeline's clean range (< 1.2)", peak < 1.2f);
    CHECK("full wet RMS is unity-ish for broadband engine material (1/1.5..1.5)",
          ratio > 1.0f / 1.5f && ratio < 1.5f);
    CHECK("full wet has no sample-level discontinuity", max_step < 3.0f * in_step);

    // A coherent sine is boosted ~5.5x by this network: it is not a level
    // reference here, so assert only that the wet path stays finite.
    reverb_clear(rb);
    float phase = 0.0f;
    const float sine_step = 2.0f * 3.14159265f * 440.0f / 44100.0f;
    int finite = 1;
    for (int b = 0; b < 256; b++) {
        for (int i = 0; i < N; i++) {
            const float v = 0.7f * sinf(phase);
            phase += sine_step;
            if (phase >= 2.0f * 3.14159265f) phase -= 2.0f * 3.14159265f;
            io[2 * i] = v; io[2 * i + 1] = v;
        }
        reverb_process(rb, io, N, 1.0f);
        for (int i = 0; i < N * 2; i++) if (!isfinite(io[i])) finite = 0;
    }
    CHECK("full wet stays finite on a coherent sine", finite);
    reverb_free(rb);
}

int main(int argc, char **argv)
{
    test_ring();
    test_ring_clips();
    test_wav();
    test_fft();
    if (fft_init(4096) != 0) return 1;  // test_fft leaves the tables deinitialised; the ps suites need them live
    test_features();
    test_ps_rate();
    test_ps_energy();
    test_ps_params();
    test_ps_freeze_decim();
    test_new_control_defaults();
    test_ps_scrub();
    test_ps_pitch_shift();
    test_ps_alias_remap();
    test_ps_alias_engine();
    test_decor();
    test_reverb();
    test_reverb_gain();
    test_ps_golden(argc > 1 ? argv[1] : "tools/tests/testdata");
    printf("dsp units: %d passed, %d failed\n", pass, fail);
    return fail != 0;
}
