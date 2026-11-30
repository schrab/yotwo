# Handoff: reverb crackle — unresolved (2026-11-30)

Owner's ruling at the end of a long fix loop: **the root cause was not found**. Document the problem for a fresh agent. Do not treat the current build as accepted with reverb on; it is only accepted with reverb at 0.

## Symptom (owner's words, most recent first)

- "3crackles with reverb non zero" — with any nonzero reverb amount, at 1× stretch.
- Earlier: "micro drops in volume with spikes after restoring level, random around 3-5/second, disappearing when I turn on freeze. Also intensifies when pitch-shifter is active (in freeze pitch shifting is clean). Reverb level is lowering during increasing wet so 100% wet is quieter than dry by approx 40%."
- "When reverb 100% interface can be laggy."
- Controlled test: **much worse at 1× than 40×**; dry (amount 0) is clean at every window size (2048/4096/8192); freezing makes it clean.
- The owner suspects reverb starving CPU, memory speed, I2S/DMA/buffers. That is a hypothesis, not a confirmed cause.

## Current state at HEAD `3436b46`

- All plan tasks 0–4 are committed on `main`. Build green, 0 warnings. Host suite 163/163, golden band corr 0.948477.
- On-target boot (flash verified by hash): `engine: paulstretch n4096 k8 d4`, **`internal free 150719`**, no `reverb did not start` line — the reverb ring is allocated.
- Stats over 45 s: `out 0/512, in 262144, underruns 0, worst step 3.7–4.9M cycles` on every 10 s line; **no task_wdt, no reset** at 8 DMA descriptors.
- The owner still hears crackle with reverb nonzero. The digital evidence does not explain it.

## What has been measured (evidence, not inference)

1. **Software underrun counter is 0** throughout, including during reported crackle. Either the output ring never starves, or the starvation is below the counter's granularity (DMA/I2S level).
2. **No watchdog at 8 DMA descriptors**. At 4 descriptors (`dma_desc_num` 8→4, commit `fbd5e36`) the owner heard dropouts *even with reverb off* and IDLE0 task_wdt fired; 8 was restored and the dropouts with reverb off disappeared. So the DMA depth is load-bearing for clean audio.
3. **Host DSP probes of the actual engine output through the reverb** (`rb_rms_probe.c` pattern: real `ps_step` output, 1200 blocks, amount 0 vs 1) show:
   - amount 0: RMS ~0.0341, sd 0.0009, no dips
   - amount 1 (after wet trim 0.6): RMS ~0.0195, sd 0.0023, **no >2× dips**, peak finite, max sample step ~0.04
   - with a pure sine, the allpass network boosts ~5.5×; with broadband/granular material it does not. That is why the wet trim ended at 0.6 (was 0.18).
4. **Target-side temporary RMS logging** (`diag DIP`, since removed) showed 52 dip events at 2–4/s with reverb on. The same engine with reverb off also had level variation, but at a much higher absolute level. This is the closest measurement to what the owner hears. It does not prove whether the dip is in the DSP output, the I2S driver, or the codec.
5. Boot heap: with 8 descriptors and the current engine, `internal free 150719`, largest internal block 77824. The engine asks ~96 KB after the aliasing and LUT/ring reductions; the reverb ring is 24 KB internal. Both fit.

## What was tried and the result

| Change | Result |
|---|---|
| `RB_WET_SCALE` 0.18 → 0.6 (final-mix wet trim) | Fixed a real 5.5× sine-gain saturation; improved level balance; **crackle persisted** |
| AP1 smear tap 67±60 → 65±59 + static assert | Fixed a real guard-slot read at the LFO peak; **crackle persisted** |
| Reverb ring PSRAM → internal | Removed feeder/PSRAM bus contention (owner's 1× vs 40× test improved); **crackle persisted** |
| Ring 32 KB → 24 KB, network scaled 3/4 | Needed for memory fit; shorter tails; **crackle persisted** |
| `frame_work` aliased into `fftbuf` (pack-aware) | Freed 16 KB with bit-identical pitch-0 output; **crackle persisted** |
| `PS_LUT` 512→256, `OUT_FRAMES` 1024→512 | Freed 6 KB so engine + reverb + 8 DMA descriptors all fit; **crackle persisted** |
| `dma_desc_num` 8→4 | Freed 16 KB but caused dropouts even with reverb off + IDLE0 WDT — **reverted** |
| Fill target changed to `BLOCK` | Fixed window-2048 silence introduced by OUT_FRAMES 512; **crackle persisted** |

Allocation order was tried both ways: engine-first fragmented the heap so the ring failed; ring-first left the engine short (`mag_old alloc failed → tone`). The current engine reductions made engine-first work.

## Strongest remaining hypotheses (unranked — verify, don't assume)

1. **I2S/DMA level**: the software underrun counter counts `ring_read(s_out, ...) < BLOCK`, not DMA descriptor underruns. The I2S driver (`board.c`, `auto_clear = true`, 8×1024 frames) can transmit silence when its descriptor queue empties without incrementing `s_underruns`. Capture at that boundary (driver `on_sent` callback, `i2s_channel_get_buffer_status`, or GPIO/toggle scope trace) before changing DSP.
2. **Core-1 CPU budget**: analysis spikes are 15–20 ms every 4th hop; reverb adds ~2.3 ms per 512-frame write (~20% of one core by the ctag port's measurement). The audio task is prio 23 on core 1 and does not block when production ≈ real time. A high-rate cycle/interval trace during audible crackle would settle this.
3. **PSRAM feeder traffic**: the feeder writes the 2n input history ring in PSRAM at a rate proportional to 1/stretch; the reverb ring is now internal, but `ps_feed`/`analyse` still read PSRAM. The 1×-vs-40× and freeze-results point here, but moving the reverb ring internal did not fully fix it.
4. **Codec/analog path**: not investigated on this machine. If the DSP-side signal is provably clean at the instant of `i2s_channel_write`, the remaining path is driver → ES8388 → amplifier.

## Advice to the next agent

- Start by reproducing with a **high-rate, per-block measurement at the I2S write boundary**, not another DSP change: log `i2s_channel_get_buffer_status()` and max adjacent-sample delta over `block` at 100–500 Hz, with reverb 0 and 0.5, at 1×, while the owner listens. That distinguishes DSP artifact from DMA starvation.
- Everything is reversible via git; use `git log --oneline -20` and the ledger `.superpowers/sdd/2026-11-30-freeze-scrub-pitch-reverb/progress.md` (R1–R11 record every ruling).
- Do not re-add the temporary diagnostic logs; they were removed after capture.
- `tools/backup.sh` is user work; never edit it. Commits go straight to `main`.
- Device on `/dev/ttyUSB0`, esptool `~/.local/bin/esptool` with `--before no_reset --after no_reset write_flash 0x10000 firmware/build/yotwo.bin`; bootloader entry is manual (hold EN, tap RST, release EN). Opening the serial port can boot the chip; coordinate RST taps with the owner.
