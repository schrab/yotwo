# Freeze Scrub + Pitch Shift + Reverb — design (2026-11-30)

## Intent

Add three things to the shipped DSP firmware, in an order where each step can be tested before the next:

1. A live playhead that scrubs through the short captured phrase while frozen.
2. A true pitch shifter for the frozen grain — pitch up without any time change.
3. A reverb as an end-of-chain effect with an amount control, plus a small set of transferable optimisations from the MIT-licensed Clouds/Elements ports in `ctag-tbd`.

No new buttons, no modifiers. Normal (non-frozen) playback keeps its current sound except for the reverb when the amount is above zero.

The owner's words: "small continuous movements through a short captured phrase — no jumps, just buffer scrub"; "pitch up means pitch up. no speed change, just changing the pitch"; "i need control for reverb amount. the reverb is end of chain effect"; "implement in the order where every step can be tested."

## Goals

- Left encoder turn, while frozen: scrub the analysis window continuously through the captured history.
- Right encoder turn, while frozen: pitch-shift the frozen grain continuously, time unchanged.
- Both controls live the instant freeze is entered; no parameter cycling needed. On unfreeze, stretch and the previous active parameter return, pitch and scrub reset to zero.
- Reverb: wet/dry amount on every sample sent to I2S, live or frozen; independent of freeze, survives unfreeze; zero = fully dry.
- Take the three transferable optimisations that matter here: FTZ/DAZ on the Xtensa, 32-sample block rendering with block-rate LFO updates, and scratch aliasing between mutually exclusive states.
- Internal RAM is the binding constraint (~146 KB free after engine, largest block ~78 KB). No large new internal allocations; PSRAM only for streaming buffers whose access is sequential.
- Every step independently testable: host checks first, then an on-target flash and listening check per step.
- Normal playback, the golden test and the R68 crackle fix stay behaviourally unchanged when all new amounts are at zero.

## Non-goals / anti-goals

- Reverb only applies at the output stage — no per-grain or per-engine send, no send/return routing.
- Scrub without freeze. Pitch shift DOES apply to non-frozen playback (owner R5 below).
- Jumping between whole tracks or growing the capture beyond the existing history ring.
- Viz/sensors/RF, `level`/`width`, resampling, extensible WAV (later plans).
- Clouds' SWAR correlator, fixed-point grain phases, texture banks and parameter interpolators — they solve problems this engine does not have.
- Changing freeze/pause semantics, the stretch or window tables, or the 4-character display layout.

## Facts this design builds on

- `ps->hist` is `2n` floats per channel (8192 frames ≈ 186 ms at n=4096, 44.1 kHz) in PSRAM, written by `ps_feed` at `hist_pos`. Normal analysis reads the last `n` frames: `start = (hist_pos - n + 2n) % 2n`.
- `ps_input_needed()` returns 0 when frozen, so the pipeline stops feeding and **the history ring is not overwritten during freeze** — the captured phrase is already stable, with no snapshot buffer or record-stop crossfade needed. (This corrects an earlier guess.)
- Frozen synthesis skips analysis, keeps `mag_new`, randomises phases each step and overlap-adds. `frame_work` (n/2+1 floats) and `fftbuf` (n floats) are internal scratch that can be reused inside a step.
- UI has six right-press parameters {SLOW, WIND, SPRD, TONE, VOLU, TRAC}; after the owner change it gains `SCRB` (and `PITC`/`REVB` from the scaffolding task). Left press toggles freeze, left hold toggles pause, left turn sets stretch while live, right turn changes the active parameter. Display is two rows, 4 characters each (R54/R55).
- Requests cross from UI (core 0) to audio (core 1) through `runtime.*` atomics with seq counters. The R68 one-per-second yield is load-bearing for IDLE1's 15 s WDT check and stays.
- Recon of `ctag-tbd` (all Mutable DSP headers MIT, Copyright 2014 Emilie Gillet): Clouds' spectral mode remaps magnitude bins and advances phases by a pitch ratio while the STFT hop is unchanged; its texture bank crossfades between short magnitude-frame snapshots. Reverb is a Dattorro/Griesinger allpass network: 4 input diffusers plus two loops of 2 allpasses and 1 delay, with LFO taps. Clouds uses `FxEngine<16384, FORMAT_12_BIT>` = **32 KB** of packed state; Elements uses 64 KB. Measured on this ESP32 class: **35,000 cycles ≈ 146 µs per 32-sample block**, ~20% of Elements' DSP. The ctag port deliberately puts the large delay buffer in **PSRAM** (sequential access, ~1% penalty) while keeping hot state in internal DRAM; moving the DSP object itself to PSRAM doubled render cost and starved I2S DMA. `FxEngine` packs floats into uint16 (12/16-bit), chains operations through one accumulator with no temporary buffers, and advances LFOs once per 32 samples.
- No SIMD is used in those ports (`USE_ARM_FFT` is commented out); all algorithms are plain C.

## Decisions (mine unless the owner overrides)

- **Pitch:** ±24 semitones, continuous in the engine, one semitone per right-encoder detent; 0 = unity; displayed `0`, `+12`, `-7`.
- **Scrub:** 0..n frames behind the current analysis window (≈93 ms travel at n=4096), 128 frames (≈2.9 ms) per left-encoder detent, clamped at both ends. Both channels scrub together.
- **Owner change (2026-11-30, mid-execution):** while frozen the **left encoder turn controls pitch**, not scrub. Scrub stays available as a right-encoder parameter named `SCRB`, selected with right press and adjusted with right turn. Rationale from the owner: "when freezed left encoder only controlling pitch... we already can select any parameter with right encoder." No separate readout; visual scrub feedback is deferred to the viz plan.
- **Scrub is a position, not an auto-scan:** holding a knob still holds a position.
- **Encoder glitch suppression:** the left encoder's worn switch fires phantom presses while rotating, which toggled freeze and made the display flap between `PITC` and `SLOW`. Ignore `L_PRESS`/`L_HOLD` events for 150 ms after the last `L_TURN`. The owner explicitly chose this gate over leaving it as a hardware-only issue.
- **Reset on unfreeze:** scrub → 0, previous active parameter restored; **pitch persists** so it can colour normal playback too; reverb amount is untouched. Owner R5 (2026-11-30): "Enable live pitch" after being told the remap costs zero memory and only a few tenths of a millisecond per hop.
- **Reverb:** a `REVB` entry in the right-press cycle, 0..1 in 0.05 steps, displayed `.35`; 0 = bypass (no processing at all). It processes the float stereo block **before** the existing ×0.5 gain and tanh soft clip, so the codec still sees a bounded level. The 32 KB 12-bit state uses **internal RAM for both the delay ring and the hot state** (R6 supersedes the earlier PSRAM choice — see below). Amount is independent of freeze and survives unfreeze.
- **Wet level:** an explicit `RB_WET_SCALE 0.18f` at the final mix compensates the measured ~5.5× raw wet gain; `RB_OUT`/`RB_KRT` feedback is untouched.
- **R6 (on-target, supersedes the ctag-derived PSRAM choice):** the owner heard random micro-dropouts (~3–5/s) with recovery spikes whenever reverb was on, worse at 1× than 40×, absent when frozen, worse with live pitch, and with UI lag at full wet. That pattern is feeder/PSRAM contention: the feeder writes the input ring in PSRAM while the reverb reads its delay ring there. Move the reverb ring to internal RAM. Cost: ~32 KB of the ~146 KB internal headroom; verify the engine still starts (reverb is allocated before `ps_new` in `pipeline_task`) and, if allocation fails, allocate the reverb AFTER the engine instead.
- **Optimisations to take:** (a) set FTZ/DAZ on the Xtensa at audio-task entry so decaying IIR/allpass states don't fall into denormal microcode; (b) render the reverb in 32-sample blocks with LFOs advanced once per block; (c) alias scratch buffers that are mutually exclusive in time (reverb scratch and engine scratch never overlap in the same call). Everything else in Clouds is left alone.
- **Licence:** no Mutable code is copied verbatim; the implementation is original C informed by MIT-licensed ideas. If verbatim code is later taken, retain the MIT notice.

## Builder-check resolutions (my calls)

These were the four things a builder would otherwise have to guess. None changes what the owner asked for.

1. **Window rebuild while frozen:** right-press stays unlocked, so WIND is reachable mid-freeze. `ps_new` creates scrub=0; **pitch is now a persistent global setting (R5)**, so re-apply it from the runtime mirror after a rebuild (like spread/tone) — including the n8192 fail/rollback path. Scrub is not carried across because its offset is measured against a history window whose `n` just changed. No freeze lock in the UI cycle.
2. **Freeze side effects:** UI-local. Selecting PITC, saving/restoring the active parameter and zeroing pitch/scrub happen in `ui.c` at L_PRESS, not in the audio task. The active parameter and its display are UI state; the existing freeze edge may lag a tick without making those actions wrong. No new runtime feedback slots.
3. **Early freeze / partial history:** `hist` is allocated but not zeroed today, and analysis starts at `hist_w >= n`, not `2n`. Zero the hist buffers in `ps_new` (a one-time ~64 KB PSRAM memset, cheap) and clamp scrub to `hist_w - n` so a freeze seconds after boot can never read unwritten PSRAM.
4. **Reverb re-engagement:** clear the delay ring on the 0→>0 amount edge. True bypass at 0 must not leave stale samples that dump as a ghost tail when the effect returns.

## How it works

### Step 1 — FTZ/DAZ and reverb-ready scaffolding (testable first)

- At audio-task entry, set the Xtensa FCR FTZ and DAZ bits (from `main/SPManager.cpp`'s pattern) so float underflow flushes to zero. No audible change with current code, but a prerequisite for stable reverb tails.
- Add the `runtime` slots, `ps` state fields and UI cycle entries as inert zeroes/no-ops, and put the UI-local freeze side effects in `ui.c` (select PITC on L_PRESS, restore the saved parameter and zero pitch/scrub on exit). Host suite must stay 78/78 and the boot log unchanged. This step is the cheap checkpoint before any DSP changes.

### Step 2 — Scrub (frozen only)

- Add `int scrub` to `ps_t` (frames, 0..n) and `void ps_set_scrub(ps_t *, int)`. Zero `hist` in `ps_new` and clamp scrub to `hist_w - n` (builder resolutions 2 and 3) so early freezes read only written history. A window rebuild starts at scrub 0 with the new engine.
- Factor the existing analysis body (window × half-stored Hann → FFT → magnitudes) into `static void analyse(ps_t *, struct chan *, int offset, float *dst)`.
  - Normal path: rotate `mag_old`/`mag_new` as today, then `analyse(..., 0, ch->mag_new)`, set `d = decim`.
  - Frozen scrub path: on a changed offset, `analyse(..., scrub, ch->mag_new)` directly — no rotation, no `d` change, no blend. Window start `(hist_pos - n - scrub + 2n) % 2n`; `mag_old` untouched. **Correction (Task 2 review):** the original `+ scrub` formula contradicted "frames *behind* the current window" and pointed into the zero-filled tail at the clamp; the sign is minus. Knob-up increases the offset and moves toward older captured frames.
- Cross-task: `runtime_set_scrub` / `runtime_take_scrub(&changed)` using the seq-counter pattern; the audio task applies it in the existing request block. One extra FFT only on a detent, not per hop.
- UI: left turn while frozen changes scrub ±128 frames, clamped; left turn while not frozen is unchanged stretch.

### Step 3 — Pitch shift (frozen only)

- Add `int pitch_semi` and a cached float `ratio` to `ps_t`; `ps_set_pitch` clamps ±24 and recomputes `ratio = powf(2, semi/12)`. A window rebuild resets pitch to 0 with the new engine.
- In the **general synthesis path (frozen and non-frozen)**, after tilt+floor has produced `frame_work`, remap bins into `fftbuf` as scratch (it is about to be overwritten by the random-phase spectrum): for each destination bin `j`, `src = j / ratio`, `i = floor(src)`, `frac = src - i`, `scratch[j] = lerp(frame_work[i], frame_work[min(i+1, n/2)], frac)`; copy back before the existing phase-fill loop. Ratio 1 skips the remap entirely.
- Random phases mean perceived pitch follows the magnitude envelope, so moving peaks by `ratio` is a true transposition with no time change. This is Clouds' spectral-mode principle minus coherent phase advance.
- Cross-task: `runtime_set_pitch` / `runtime_pitch` as a plain atomic int (applied every frozen step, no seq needed).
- UI: right turn while frozen (PITC active) changes pitch ±1 semitone, clamped. On freeze entry save the active index and select PITC; on exit restore it and zero pitch/scrub.

### Step 4 — Reverb (end of chain)

- Implement a small Dattorro network in original C: 4 input allpasses, two loops each of 2 allpasses + one modulated delay, LFO taps updated once per 32 samples. State: a packed 12-bit `uint16_t` delay ring in PSRAM (32 KB) plus a small internal struct for allpass coefficients, accumulator and LFO phases.
- `reverb_process(float *l, float *r, int frames, float amount)` processes one 32-sample sub-block at a time; at amount 0 it returns immediately (true bypass), and a 0→>0 edge clears the delay ring first (builder resolution 4) so no ghost tail is dumped.
- Wire into `audio_pipeline.c` after `ring_read(s_out, block, BLOCK)` and before the ×0.5 / tanh / int16 conversion, so wet and dry both pass the existing gain staging. BLOCK 512 frames = 16 sub-blocks per write (~2.3 ms at the measured rate).
- Cross-task: `runtime_set_reverb(float)` / `runtime_take_reverb(bool *changed)` with the seq-counter pattern; UI `REVB` parameter in 0.05 steps.
- Watch items: the extra ~2.3 ms per write against the 11.61 ms hop budget; allpass state must never denormal (step 1); reverb scratch must not overlap engine scratch (decision above).

## Testing (one gate per step)

- Step 1: host suite 78/78 unchanged; boot log identical; an on-target flash with no audible change.
- Step 2: host checks — inject a tone via `ps_feed`, freeze, set two scrub offsets, assert different deterministic `ps_mags` sets and clamping, including clamping to `hist_w - n` on an early freeze before the ring fills; pitch/scrub at zero leave golden corr 0.940134. On target: freeze, scrub both directions, listen for smooth movement with no click.
- Step 3: host checks — +12 semitones moves the dominant peak to ~2× its bin, -12 to ~0.5×; time/hop unchanged. On target: freeze, pitch up/down, listen for transposition with no speed change; unfreeze restores stretch.
- Step 4: host checks — reverb at 0 is bit-identical pass-through; a 0→>0 edge clears the ring (no stale ghost tail); at >0 the tail decays to zero with no NaN/denormal; wet/dry mix matches the amount. On target: listen at amount 0/.3/1, confirm no new crackle, no WDT, underruns 0, and engine still `paulstretch n4096`.
- After all steps: rerun full host suite and a short on-target soak before finishing.

## Resource impact

- Scrub + pitch: `ps_t` grows by ~12 bytes; `runtime.c` by a few atomics. No new buffers, no PSRAM in the per-hop engine path, no FFT size change.
- Reverb: 32 KB packed delay ring in PSRAM (leaves the engine's internal heap alone), small internal hot struct, ~2.3 ms per 512-frame write (~20% of one core). Core 1 has headroom between analysis spikes but this is the first addition that meaningfully spends it; on-target verification is mandatory.
- Golden test, FFT singleton, R68 yield and all hardware invariants unchanged when new amounts are zero.

## Left to the builder / plan

- Exact helper factoring in `ps.c`, safe reuse of `fftbuf` as remap scratch, and the reverb's coefficient set and packed-ring indexing.
- Whether to debounce scrub detents in UI or engine (FFT-per-detent is cheap either way).
- Any visual scrub indication — explicitly deferred, not required.
- The concrete per-step test additions and the on-target flash order, to be set out in the implementation plan.
