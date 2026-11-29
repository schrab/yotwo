# yotwo DSP module: generative audio + 16×16 visualisation — design

Date: 2026-11-29. Status: approved design, not yet implemented.

## Goal

Replace the yotwo audiobook firmware with a dedicated **generative-audio DSP
module**: the player becomes a multi-engine generative synth. SD-card audio is
the input source, the LED matrix visualises the sound, and the two encoders,
accelerometer, light sensor and nearby-RF activity drive parameters in
realtime. Engine #1 is **paulstretch** (extreme time-stretch), chosen to
validate the FFT/CPU/memory budget that every later engine shares.

Hardware: Yoto Player Gen 2 — ESP32-D0WD (rev 1.0 and 3.0 units exist), 8 MB
flash, 8 MB PSRAM (4 MB mapped, 40 MHz), ES8388 codec (I2S master, playback
only — there is no data-in pin, so this is inherently a generator, not a
live-fx box), 4× HT16D35x LED drivers, LIS2DH12 accelerometer, light sensor on
GPIO36, SD card in SPI mode. Pin map: `firmware/main/hardware/pins.h` and
`docs/hardware.md`.

## Decisions

| Question | Decision |
|---|---|
| Relationship to the audiobook firmware | **Replace it.** The device is a dedicated module. |
| Vision | **Multi-engine generative synth.** Paulstretch is engine #1 and the budget probe. |
| Audio target | **44.1 kHz full stereo** (see "Stereo budget" below); mono + pseudo-stereo kept as an engine config fallback. |
| Radio | **Promiscuous-mode RF sniffer** as a modulation source only (MAC/RSSI). No connectivity: no netif, no lwIP sockets, no OTA. |
| Visualisation | **Rings / pulsing organics** (see viz section). |
| UI | **New purpose-built UI** with the viz as the always-live base layer. |
| Paulstretch implementation | **Own engine on esp-dsp** (`dsps_fft2r_fc32_ae32`), [libpaulstretch](https://github.com/olilarkin/libpaulstretch) used as algorithmic reference in host tests, not vendored. Vendoring was rejected: its bundled KissFFT backend is ~3–4× slower than esp-dsp's ae32 kernels and would push mono over budget on its own; the esp-dsp adapter it would then need is more work than writing the engine. It also sidesteps the GPL-2/3 mixing question for published releases. |

## What is kept / dropped from the firmware

**Kept** (proven on hardware): `hardware/board.c` (ES8388 init, I2S master,
185 ms DMA buffer), `display.c`, `iox.c`, `input.c` (PCNT encoders + expander
buttons), `accel.c`, `battery.c`, `power.c`, `ring.c`, `storage.c` (SD-SPI,
bounce-buffer reads), `ui/gfx.c` (framebuffer + 3×5 font).

**Dropped**: all of `abspresso/`, `setup/`, `web/`, OTA, `cards`,
`favourites`, `offline`, `cover16`, `names`, NFC.

**Unchanged**: bootloader, partition table, cable-flash and backup flow
(`tools/flash.sh` etc.). Updates are cable flashes; with no Wi-Fi connectivity
there is no OTA. `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` is removed — with a
single cable-flashed app there is no second image to roll back to, and the
rollback state machine would otherwise need explicit validation calls.

**New code** in three directories:

- `firmware/main/dsp/` — engine framework, shared FFT utility, paulstretch engine.
- `firmware/main/viz/` — audio feature extraction, matrix renderer.
- `firmware/main/mod/` — sensor smoothing, RF-sniffer source, LFOs, param slots.

## Task architecture

Audio never blocks on anything except the I2S write (ctag-tbd's discipline:
audio-side takes no locks; control-side waits; cross-task data via atomics).

| Task | Core | Prio | Role |
|---|---|---|---|
| audio | 1 | 23 | blocking `i2s_channel_write` from the internal output ring; engine render; viz features; per-block cycle budget measured and logged |
| viz | 1 | 4 | renders 16×16 frames at 30 fps; the **single writer** of the display |
| input | 1 | 4 | 20 ms poll: PCNT encoders + IO-expander buttons (existing code, priority kept) |
| file | 0 | 3 | WAV parse + SPSC ring feeder into PSRAM (ctag-tbd `SDAudio` pattern) |
| ui | 0 | 3 | overlay/page state only; the viz task composites it, so the display stays single-writer |
| sensors | 0 | 2 | LIS2DH12 at 25 Hz, light ADC at ~10 Hz, battery; smooths into mod sources |
| rf-sniffer | 0 | 2 | drains the promiscuous frame FIFO, builds RF modulation features |

## Memory plan

PSRAM is cache-mapped SPI and not DMA-capable: **nothing in the DSP hot path
touches it**. Input/file buffering is PSRAM's job.

| Buffer | Size | Where |
|---|---|---|
| FFT scratch (N/2 complex float, shared L/R) | 16 KB (N=4096) | internal |
| esp-dsp twiddle + bit-reverse tables | ~24 KB | internal |
| Window table (Hann, half stored) | 8–16 KB | internal |
| Random-phase LUT (2048-entry cos/sin) | 16 KB | internal |
| OLA accumulators (2 × N float) | 32 KB | internal |
| Output ring to I2S | ~64 KB | internal |
| Input PCM ring (SPSC, several seconds) | ~1.4 MB | PSRAM |
| WAV read buffer (bounce-buffered, as `storage.c` does) | 4–64 KB | PSRAM |
| Promiscuous frame FIFO | ~1 KB | internal |

Stripping Wi-Fi-connect/TLS/lwIP-sockets returns over 100 KB of internal RAM
on top of the ~130–150 KB the DSP infrastructure needs; the radio stays
initialised in promiscuous mode (~40–50 KB internal held). Total is inside the
~280 KB of DRAM available with RF enabled. `CONFIG_SPIRAM_SPEED_40M` stays
(rev 1.0 silicon); fine, since the hot path never reads PSRAM.

## Engine framework

Each engine exposes:

- `init(config)` / `deinit()`.
- `render(out_ring, frames)` — pulls from the input ring, pushes to the output ring.
- A **parameter table**: 16–32 named slots, each a float 0–1 with a per-slot
  slew constant, so knob/sensor jumps never zipper. `mod/` writes slots; the
  audio task reads them lock-free each block.

An engine registry lets the UI list engines. Engines run sequentially on the
audio task. Phase 1 ships exactly one engine (`paulstretch`); a later
granular/drone engine plugs in without touching the audio task.

Gain staging: engine outputs are scaled to ±0.5 before int16 conversion, with
a soft-clip at the output (the ctag-tbd Elements lesson: an engine exceeding
±1 becomes harsh intermod distortion at the codec's clamp). The ES8388's
volume registers stay the master volume.

## Paulstretch engine

Per output hop (N/K samples), per channel:

```
window Hann → real FFT via N/2-complex trick (dsps_fft2r_fc32_ae32)
magnitudes |X| kept → new phases = phase-LUT[xorshift] → IFFT → Hann again → overlap-add
```

- **Stereo**: L and R processed sequentially on the audio task, shared
  twiddle/window tables, independent random phases per channel (that
  decorrelation is the paulstretch stereo character). No cross-core FFT
  choreography.
- **Analysis decimation**: the input advances only N/(K·S) samples per output
  block (≈26 samples at S=20, N=4096, K=8), so consecutive analysis windows
  are ~99% identical. The analysis FFT is recomputed every D-th block (D=4
  default) and magnitudes are linearly interpolated between — inaudible under
  randomised phases, ~40% total FFT-cost saving. This is what fits stereo at
  44.1 kHz on one core.
- **Stereo budget** (measured on target by the Phase-0 benchmark — Yoto
  Player Gen 2, ESP32-D0WD rev v1.0, 240 MHz; `tools/bench_fft/RESULTS.md`):
  chosen defaults are **n = 4096, k = 8, decim = 4**. The ae32 complex FFT
  at n/2 = 2048 points measures 1424 µs; per hop each channel runs one IFFT
  plus an amortised FFT every 4th block (1424 µs × 1.25 = 1780 µs), so
  sequential stereo costs 3560 µs against the 11.61 ms hop — 30.7% of one
  core, under the 50% budget with headroom. Fallback ladder without
  redesign: N=4096/K=8 → N=4096/K=4 → mono + pseudo-stereo decorrelator
  (short allpass/delay pair, `width` parameter).
- **Parameters** (initial set, all mod-mappable): `stretch` (1–40×, log),
  `window` (4096/8192 switch), `spread` (one-pole spectral tilt on magnitudes
  before the IFFT), `tone` (magnitude floor = tonal-vs-noise balance),
  `width`, `level`. End-of-file: loop by default; stop-when-done as an option.

## Viz

The audio task publishes a feature struct via atomics: RMS + peak (per block),
16 log-spaced band magnitudes + spectral centroid (per analysis hop, smoothed
attack/release — magnitudes are free from the paulstretch FFT; **no extra FFT
anywhere**).

The viz task renders at 30 fps into the `gfx` framebuffer: concentric rings
around centre, radius/brightness driven by the RMS envelope, hue drifting with
spectral centroid, a slow breathing LFO, band magnitudes subtly modulating
ring thickness. UI overlays are composited into the same frame before one
`display_push`; `display_push` already skips unchanged chips, so a mostly
static frame is cheap. A full-frame push costs ~2 ms of SPI + ~2.5 ms of I2C
chip-select traffic at today's 100 kHz I2C.

## Mod sources

- **Sensors**: LIS2DH12 read at 25 Hz with X/Y tilt from the gravity vector
  (continuous two-axis source, e.g. filter/spread; the face-down gesture keeps
  its existing meaning); light sensor (GPIO36, ADC1_CH0) at ~10 Hz, smoothed —
  room brightness as a macro parameter and as the matrix's brightness floor.
  Fixed assignment table per engine in phase 1 (no mod-matrix UI).
- **RF sniffer** (`mod/rfscan.c`): at boot, `esp_wifi_init` **without netif**,
  start idle, `esp_wifi_set_promiscuous(true)`. Channel dwell/hop loop
  (`esp_wifi_set_channel`, 100–300 ms per 2.4 GHz channel). The promiscuous
  callback runs in the Wi-Fi task context and does almost nothing: timestamp +
  RSSI + source MAC into a small lock-free FIFO. The sniffer task builds
  features: device count (fresh vs remembered MACs in a window), per-device
  RSSI trails (hash MAC → slot), total frame activity, channel occupancy; MAC
  hashes double as seeds/offsets for generative drift. Filter default
  MGMT + DATA with rate-limited aggregation (data frames catch phones moving
  through the room); MGMT-only is the fallback if the callback rate hurts.
- **BLE scan** (`mod/rfscan.c`, phase 4b, config-gated): NimBLE, OBSERVER role
  only, 0 connections, host allocations partly in PSRAM — roughly 40–60 KB
  DRAM and 15–20 KB IRAM scan-only. Accepted only if the heap watermark and
  IRAM linker check pass (yotwo's IRAM overflowed once already; the BT
  controller eats IRAM). Radio time is **software time-multiplexed**: the BLE
  scanner pauses promiscuous mode during its scan windows (e.g. 200 ms every
  ~2 s; the Wi-Fi stream stays ~90% continuous), avoiding the coexistence
  module entirely. BLE-only — Bluetooth Classic would need Bluedroid, too
  heavy for this board's IRAM. A clean cut if RAM/IRAM say no: the sniffer's
  feature interface is radio-agnostic.
  With RF on, `esp_random()` is true hardware RNG — entropy for the
  generative side, which the offline plan would have had to fake.

## Purpose-built UI

The viz is always the base layer. Overlays are compact pages driven by state,
not separate draw paths:

- **Param page** for the current engine: right knob scrolls the param list,
  press enters value-edit, turn adjusts, hold backs out; the edited param
  shows as a bar/ring in the matrix.
- **File page**: WAVs listed from the SD card, right knob + press.
- **System page**: volume limit, brightness, rf-sniffer on/off.

Left knob = volume everywhere; press = **freeze** (the engine's input position
stops advancing — for paulstretch, an endless sustained drone; press again to
resume), hold = pause/stop. Overlays auto-fade after a few idle seconds,
returning to pure viz.

## Testing

- **Host tests** (`tools/tests`, no hardware): paulstretch core golden-tested
  against reference paulstretch output on the desktop (same N/K/S, correlation
  check), SPSC ring, mod smoothing/slew, COLA window correctness.
- **Viz simulator** (like `tools/ui_sim`): renders frames to terminal/PPM from
  the same `viz/` code.
- **On-target**: the per-block cycle-budget logger (ctag-tbd's
  `esp_cpu_get_cycle_count()` pattern), plus a periodic "audio healthy" stat
  (ring watermarks, underrun count).

## Phases

0. **FFT benchmark on target**: ae32 vs KissFFT, N=2048/4096/8192, internal
   RAM, cycle counts logged. Decides N/K/D defaults and stereo viability.
1. **Skeleton**: stripped firmware boots — board/display/input/accel/light/SD
   up, sine through the ring pipeline, budget logging working.
2. **Paulstretch stereo engine** + param framework. Acceptance: 20× stretch
   from SD, 10 minutes glitch-free, budget log < 50%.
3. **Viz + sensors + overlays**.
4. **RF-sniffer modulation** (Wi-Fi promiscuous) + NVS presets.
4b. **BLE scan** added behind a config flag, gated on measured heap watermark
    and IRAM headroom.
5. **Second engine** (granular/drone) — extension point, out of scope here.

## Non-goals

Live audio input (the hardware has no I2S data-in pin), any network
connectivity beyond sniffing, OTA updates, NFC/cards, and the Audiobookshelf
client are all out of scope. The audiobook firmware remains in git history and
in the pre-DSP releases.

## Risks and fallbacks

- **Benchmark says ae32 is slower than estimated** → K=4 (still stereo, ~30%)
  → mono + pseudo-stereo (engine config, no redesign). The Phase-0 benchmark
  gates before any engine code is written.
- **Promiscuous callback rate hurts** → MGMT-only filter; the feature builder
  already rate-limits.
- **Internal RAM shortfall** → OLA accumulators and the output ring move to
  PSRAM as a last resort (sequential access, ~6 MB/s is enough for OLA); the
  FFT scratch and tables never move.
- **BLE does not fit** (DRAM or IRAM) → phase 4b stays Wi-Fi-only; the
  sniffer feature interface is unchanged.
- **PSRAM cache-workaround cost on rev 1.0** — the rev-1 unit is the one to
  benchmark on first; rev 3.0 results will be better.
