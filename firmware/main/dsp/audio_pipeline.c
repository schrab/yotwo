#include "audio_pipeline.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "board.h"
#include "decor.h"
#include "fft.h"
#include "file_task.h"
#include "mem.h"
#include "ps.h"
#include "reverb.h"
#include "ring.h"
#include "runtime.h"

static const char *TAG = "audio";

#define FS 44100
// 512 frames = ~11.6 ms of jitter cushion on top of the 8-descriptor 185 ms
// DMA buffer, which still dominates; with the hot state fully internal the
// steps run ~2-3 ms. Halved from 1024 to free 4096 B of internal RAM for the
// reverb's 24 KB ring (the old ~129 KB engine ask is stale — the pack-aware
// frame_work alias brought it to ~102 KB).
#define OUT_FRAMES 512             // float stereo; ~11.6 ms
#define BLOCK 512                  // frames per i2s_channel_write: one full engine hop per
                                   // driver-lock take. R65's listening ladder, final: 64
                                   // crackled, 256 audibly better, 512 now affordable —
                                   // funded by half-storing the engine's Hann window
                                   // (w[n-i] = w[i], win holds n/2+1 floats: ~8 KB freed,
                                   // +3 KB of it spent here on block + pcm)
// Every engine config below uses k=8 and at most two channels; the window knob
// tops out at RUNTIME_MAX_N (8192, runtime.h). These bounds feed both the configs
// and the static asserts on the hop buffers: a future k/window change must grow
// those buffers in the same commit instead of silently decaying into bss.
#define PS_K         8
#define PS_MAX_CH    2
#define PS_HOP_FRAMES (RUNTIME_MAX_N / PS_K)

// the spec's fallback rung: flipped to 1 only if stereo ever stops fitting — the
// owner rejected it as a crackle fix (R67), so it ships 0. At 1 the engine runs
// one channel and a decorrelator widens its hop at the output stage; at 0 that
// state compiles out entirely.
#define PS_MONO 0
#if PS_MONO
static decor_t *s_decor;           // mono engine -> pseudo-stereo at the output stage
static float decor_r[1024];        // decor's right output for one hop: at the largest
                                   // window, hop = n/k = 8192/8 = 1024 mono frames
_Static_assert(sizeof(decor_r) / sizeof(decor_r[0]) >= PS_HOP_FRAMES,
               "decor_r too small for the largest n/k hop");
#endif

static ring_t *s_out;              // engine → I2S, float stereo, internal RAM
static ring_t *s_in;               // file → engine, int16 stereo, PSRAM
static atomic_int s_underruns;
static volatile int s_cycles_max;  // worst ps_step cost since the last log line

// Tone fallback: a soft 220 Hz sine pair, slightly detuned, so a card-less player
// still proves the whole output chain by ear.
static float s_phase;
static void tone_render(float *out, int frames)
{
    for (int i = 0; i < frames; i++) {
        s_phase += 2.0f * 3.14159265f * 220.0f / FS;
        if (s_phase > 2.0f * 3.14159265f) s_phase -= 2.0f * 3.14159265f;
        const float a = 0.2f * sinf(s_phase);
        out[2 * i] = a;
        out[2 * i + 1] = 0.2f * sinf(s_phase * 1.003f);
    }
}

static void pipeline_task(void *arg)
{
    (void)arg;
    // Xtensa FCR: enable FTZ (bit 14) and DAZ (bit 15) at audio-task entry so the
    // decaying allpass/delay states of the end-of-chain reverb (Task 4) flush
    // underflow to zero instead of trapping into denormal microcode. This is a
    // read-modify-write: the FCR also carries the float rounding mode and other
    // bits the rest of the DSP path relies on (Review Focus 5). rur/wur are the
    // user-register accessors for FCR (ur 232) on this core.
    uint32_t fcr;
    __asm__ __volatile__("rur.FCR %0" : "=a"(fcr));
    fcr |= (1u << 14) | (1u << 15);
    __asm__ __volatile__("wur.FCR %0" :: "a"(fcr));
    static float block[BLOCK * 2];          // internal: converted and written every loop
    static int16_t pcm[BLOCK * 2];
    s_out = ring_new(OUT_FRAMES, 8, dsp_malloc_internal);
    if (!s_out || board_audio_open(FS, 2, 16) != ESP_OK) {
        ESP_LOGE(TAG, "output chain dead");
        vTaskDelete(NULL);
        return;
    }
    board_audio_set_volume(60);   // owner-tuned level until a volume UI exists
    // The feeder runs at prio 3 and needs a beat to find and parse the card's wav
    // (measured ~200-300 ms); wait for it before choosing the engine. A card with
    // no wav leaves the ring NULL forever, so this settles at the full timeout.
    for (int i = 0; i < 100 && !file_input_ring(); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_in = file_input_ring();
    if (s_in) {
        // the feeder needs a beat to fill its ring; wait for enough to prefill the
        // output ring so the underrun counter measures steady-state health only
        for (int i = 0; i < 200 && ring_count(s_in) < 8192; i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    static const ps_alloc_t mem = { .alloc = dsp_malloc_psram, .release = dsp_free };
    int cur_n = 4096;   // the selftest left these tables live; R68 owner-verified
                        // crackle-free at 4096 and 8192 once the per-hop stall is gone
    ps_t *ps = NULL;
    if (s_in) {
        const ps_cfg_t cfg = { .n = cur_n, .k = PS_K, .decim = 4, .channels = PS_MONO ? 1 : PS_MAX_CH, .sample_rate = FS };
        ESP_LOGI(TAG, "internal free %u, psram free %u, largest internal %u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
#if PS_MONO
        // the decorrelator is the mono engine's output stage: created before the
        // engine so a decor failure falls to tone without holding an engine
        // allocation. mono roughly halves the engine's internal ask, which funds
        // the decor block many times over.
        s_decor = decor_new(dsp_malloc_internal);
        if (!s_decor) ESP_LOGE(TAG, "decorrelator did not start (memory?)");
        else
#endif
        ps = ps_new(&cfg, &mem);
        if (!ps) ESP_LOGE(TAG, "paulstretch did not start (memory?)");
    }
    // End-of-chain reverb (Task 4): the 24 KB packed ring (12288 uint16) and the
    // small hot state both live in internal RAM — PSRAM contends with the 1x
    // feeder and caused on-target micro-dropouts. Allocate AFTER the engine now:
    // aliasing frame_work into fftbuf cut the engine to ~102 KB and halving the
    // I2S descriptors freed another 16 KB, so the engine (~102.4 KB) plus the
    // ring (~24 KB) fit in the enlarged internal pool, with the engine taking
    // first claim on the contiguous blocks its 16 KB fftbuf/ola asks need.
    // Ring-first was only a workaround for the 32 KB ring; with 24 KB it still
    // cost a mag_old block and dropped the engine to tone on target.
    // A reverb failure is non-fatal: reverb_process is NULL-safe, so the player
    // simply stays dry.
    reverb_t *rb = reverb_new();
    if (!rb) ESP_LOGE(TAG, "reverb did not start (memory?); staying dry");
    bool tone = ps == NULL;
    float stretch = runtime_take_stretch();
    if (tone) ESP_LOGI(TAG, "engine: tone");
    else ESP_LOGI(TAG, "engine: paulstretch n%d k8 d4", cur_n);

    TickType_t last_log = xTaskGetTickCount();
    TickType_t last_yield = last_log;
    for (;;) {
        // Queue a full BLOCK before emitting one to the I2S. The old watermark
        // test stopped after a single n2048 hop (256 frames), one short of the
        // BLOCK read, so window 2048 counted every block as an underrun and
        // silenced it. Fill until BLOCK is actually available instead. The
        // space guard still keeps a step wider than the free space from writing
        // a partial hop; tone/pause write BLOCK directly, hence the guard uses
        // BLOCK while tone (ps may be NULL there).
        while (ring_count(s_out) < BLOCK && ring_space(s_out) >= (tone ? BLOCK : ps_hop(ps))) {
            if (tone) {
                tone_render(block, BLOCK);
                ring_write(s_out, block, BLOCK);
            } else if (runtime_pause()) {
                memset(block, 0, sizeof(block));   // paused: silence, engine intact
                ring_write(s_out, block, BLOCK);
            } else {
                // Apply pending requests, then slew the stretch toward its target.
                const int wn = runtime_take_window();
                if (wn && wn != cur_n) {
                    const int old_n = cur_n;
                    ps_free(ps);
                    const ps_cfg_t cfg = { .n = wn, .k = PS_K, .decim = 4, .channels = PS_MONO ? 1 : PS_MAX_CH, .sample_rate = FS };
                    if (fft_init(wn) == 0 && (ps = ps_new(&cfg, &mem)) != NULL) {
                        cur_n = wn;
                    } else {
                        // ps dangles between the ps_free above and the re-assignment
                        // below; that is safe only because nothing dereferences it in
                        // between, and if the rollback also fails, tone=true skips
                        // every ps dereference from here on.
                        ESP_LOGE(TAG, "n%d rebuild refused, rolling back to n%d", wn, old_n);
                        cur_n = old_n;
                        if (fft_init(cur_n) != 0 ||
                            (ps = ps_new(&(ps_cfg_t){ .n = cur_n, .k = PS_K, .decim = 4, .channels = PS_MONO ? 1 : PS_MAX_CH, .sample_rate = FS }, &mem)) == NULL) {
                            ESP_LOGE(TAG, "engine lost; tone until reboot");
                            tone = true;
                            break;
                        }
                    }
                    ps_set_stretch(ps, stretch);
                    // a fresh engine starts at defaults: re-apply the owner's tuned
                    // spread/tone/frozen unconditionally — the seq-take counters
                    // already match the latest seq, so a plain take would claim
                    // "unchanged" and the tuned values would never re-apply (F2)
                    bool reapplied;
                    const float sp = runtime_take_spread(&reapplied);
                    ps_set_spread(ps, sp);
                    const float tn = runtime_take_tone(&reapplied);
                    ps_set_tone(ps, tn);
                    // R5: pitch is a persistent global setting, so re-apply it
                    // here too — this covers the n8192 fail/rollback path, where
                    // a fresh engine would otherwise fall back to unity.
                    ps_set_pitch(ps, runtime_pitch());
                    // the mirror is the freeze authority at a rebuild (F2), and a
                    // freeze edge latched alongside the window request is already
                    // counted in it — so the edge is consumed, never re-applied: a
                    // plain toggle would apply the same press a second time and
                    // leave engine vs mirror inverted for every later press and
                    // rebuild. mirror read and edge consume sit back-to-back; the
                    // xor scheme cannot shrink that straddle window further.
                    const bool frozen = runtime_frozen();
                    runtime_take_freeze();
                    ps_set_freeze(ps, frozen);
                    ESP_LOGI(TAG, "window %s %d, spread %d.%02d, tone %d.%02d%s (brief gap while the OLA refills)",
                             cur_n == wn ? "->" : "stays", cur_n,
                             (int)sp, (int)(sp * 100.0f + 0.5f) % 100,
                             (int)tn, (int)(tn * 100.0f + 0.5f) % 100,
                             ps_is_frozen(ps) ? ", frozen" : "");
                } else if (runtime_take_freeze()) {
                    ps_set_freeze(ps, !ps_is_frozen(ps));
                }
                // A left-turn while frozen lands a new playhead offset; ps_step
                // re-runs one FFT on the next hop only, not on every hop.
                bool scrub_changed;
                const int scrub = runtime_take_scrub(&scrub_changed);
                if (scrub_changed) ps_set_scrub(ps, scrub);
                // spread/tone apply only when the knobs moved them (seq-compare):
                // ps_set_spread recomputes the whole tilt table, never per step
                bool changed;
                const float sp = runtime_take_spread(&changed);
                if (changed) ps_set_spread(ps, sp);
                const float tn = runtime_take_tone(&changed);
                if (changed) ps_set_tone(ps, tn);
                // Pitch is a plain atomic (no seq): read it every hop so a right-
                // encoder detent on PITC lands live, frozen or not (R5). ps_set_pitch
                // caches the ratio, so unity costs one compare and nothing else.
                ps_set_pitch(ps, runtime_pitch());
                const float target = runtime_take_stretch();
                stretch += (target - stretch) * 0.02f;   // ~slew over half a second
                ps_set_stretch(ps, stretch);

                // Feed what the engine asks for, in sub-chunks (ps_feed appends).
                const int need = ps_input_needed(ps);
                int fed = 0;
                while (fed < need) {
                    static int16_t raw[2048];            // 1024 stereo int16 frames
                    static float fbuf[2048];
                    const int want = need - fed < 1024 ? need - fed : 1024;
                    if (ring_count(s_in) < want) break;  // feeder behind: ride the ring
                    ring_read(s_in, raw, want);
#if PS_MONO
                    // the feeder doubles mono wavs to stereo before the ring; the
                    // mono engine wants the average back, which restores the source
                    for (int i = 0; i < want; i++)
                        fbuf[i] = (raw[2 * i] + raw[2 * i + 1]) / 65536.0f;
#else
                    for (int i = 0; i < want * 2; i++) fbuf[i] = raw[i] / 32768.0f;
#endif
                    ps_feed(ps, fbuf, want);
                    fed += want;
                }
                if (fed < need) break;

                // ps_step writes hop × channels floats with hop = n/k. Every
                // config here uses k=8 and the window table stops at 8192, so
                // the largest hop is 8192/8 × 2ch = 2048 floats. An n=8192
                // engine cannot fit internal RAM today (R36/R67), but sizing for
                // the whole table keeps a future heap change or a bigger window
                // from turning a knob turn into silent bss corruption.
                static float hopbuf[2048];
                _Static_assert(sizeof(hopbuf) / sizeof(hopbuf[0]) >= PS_HOP_FRAMES * PS_MAX_CH,
                               "hopbuf too small for the largest n/k x channels hop");
                const uint32_t t0 = esp_cpu_get_cycle_count();
                const int hop = ps_step(ps, hopbuf);
                const uint32_t dt = esp_cpu_get_cycle_count() - t0;
                if ((int)dt > s_cycles_max) s_cycles_max = (int)dt;
                // R68: the per-analysis-hop vTaskDelay(1) lived here and WAS the
                // crackle — a 10 ms stall ~20x/s, longer than one 23.2 ms DMA
                // descriptor when stacked on the step. Yielding once a second
                // below keeps IDLE1 (task_wdt) and the UI alive without the
                // near-continuous stall.
#if PS_MONO
                if (hop) {
                    // both allpass chains run the same mono hop, width 1 — the
                    // fallback exists to decorrelate. the left output lands back
                    // in hopbuf (each index is read before it is written) and the
                    // pair interleaves through block in BLOCK slices, so no third
                    // full-hop buffer is needed
                    decor_process(s_decor, hopbuf, hopbuf, decor_r, hop, 1.0f);
                    for (int done = 0; done < hop; done += BLOCK) {
                        const int n = hop - done < BLOCK ? hop - done : BLOCK;
                        for (int j = 0; j < n; j++) {
                            block[2 * j] = hopbuf[done + j];
                            block[2 * j + 1] = decor_r[done + j];
                        }
                        ring_write(s_out, block, n);
                    }
                } else break;
#else
                if (hop) ring_write(s_out, hopbuf, hop); else break;
#endif
            }
        }
        if (ring_read(s_out, block, BLOCK) < BLOCK) {
            atomic_fetch_add(&s_underruns, 1);
            memset(block, 0, sizeof(block));     // a hole, not a hang
        }
        // Reverb is end of chain and independent of the engine: take its amount
        // on every write (so a knob detent also lands while paused/in tone mode)
        // and render it before the existing gain staging and tanh clip. The
        // module owns its own 0->>0 clear edge, so the seq flag is unused here.
        bool reverb_changed;
        const float reverb_amount = runtime_take_reverb(&reverb_changed);
        (void)reverb_changed;
        reverb_process(rb, block, BLOCK, reverb_amount);
        for (int i = 0; i < BLOCK * 2; i++) {
            float v = block[i] * 0.5f;   // spec gain staging: engines land at ±0.5, not ±1
            // soft clip applied unconditionally (F3, amending R38's branched knee):
            // the branch jumped ~24% at ±0.7 (0.7 in, 0.7·tanh(1) ≈ 0.53 out);
            // tanh everywhere is continuous, near-linear below the knee, asymptotic
            // to ±0.7
            v = 0.7f * tanhf(v / 0.7f);
            pcm[i] = (int16_t)(v * 32767.0f);
        }
        board_audio_write(pcm, sizeof(pcm));     // blocking: this is the clock

        // R68: one short sleep per second keeps IDLE1 (and its task_wdt check)
        // alive. The removed per-hop sleep was the crackle; this cadence is
        // 20x sparser and sits inside the 185 ms DMA cushion.
        if (xTaskGetTickCount() - last_yield >= pdMS_TO_TICKS(1000)) {
            last_yield = xTaskGetTickCount();
            vTaskDelay(1);
        }

        if (xTaskGetTickCount() - last_log >= pdMS_TO_TICKS(10000)) {
            last_log = xTaskGetTickCount();
            ESP_LOGI(TAG, "out %d/%d, in %d, underruns %d, worst step %d cycles",
                     ring_count(s_out), OUT_FRAMES, s_in ? ring_count(s_in) : -1,
                     atomic_load(&s_underruns), s_cycles_max);
            // Reset to a per-interval max: a running max let boot outliers pose
            // as the steady-state worst step, and the soak gate needs the
            // interval's max.
            s_cycles_max = 0;
        }
    }
}

// Boot self-test of the target FFT backend: a sine at bin 100 must peak at bin 100.
// The tables it builds stay live: the pipeline's engine needs fft_ready(4096).
static void fft_selftest(void)
{
    if (fft_init(4096) != 0) {
        ESP_LOGE(TAG, "fft init failed");
        return;
    }
    static float buf[4096];
    for (int i = 0; i < 4096; i++) buf[i] = sinf(2.0f * 3.14159265f * 100.0f * i / 4096.0f);
    fft_forward(buf, 4096);
    int best = 1;
    for (int k = 2; k < 2048; k++) {
        if (buf[2 * k] * buf[2 * k] + buf[2 * k + 1] * buf[2 * k + 1] >
            buf[2 * best] * buf[2 * best] + buf[2 * best + 1] * buf[2 * best + 1]) best = k;
    }
    ESP_LOGI(TAG, "fft selftest (%s): peak bin %d, want 100: %s", fft_backend(), best,
             best == 100 ? "PASS" : "FAIL");
}

void audio_pipeline_start(void)
{
    fft_selftest();
    file_task_start();
    xTaskCreatePinnedToCore(pipeline_task, "audio", 4096, NULL, 23, NULL, 1);
}
