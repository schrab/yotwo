# FINAL whole-branch review — fix report (2026-11-30)

BASE = `78212cb8df90f1dfe3228d8cb45e3c23d6490baa` (`main`, clean before edits).
Rulings R1-R68 read first. R67 (stereo) and R68 (one 10 ms yield/second, no
per-hop `vTaskDelay`, `ui_task` on core 0) are untouched: shipped audio control
flow and arithmetic are byte-for-byte unchanged.

## Finding 1 — IMPORTANT: latent hop-buffer overflow (fixed)

- `firmware/main/dsp/audio_pipeline.c:229-231`: `static float hopbuf[1024]` →
  `hopbuf[2048]`, plus `_Static_assert(sizeof(hopbuf)/sizeof(hopbuf[0]) >=
  PS_HOP_FRAMES * PS_MAX_CH, "hopbuf too small for the largest n/k x channels hop")`.
  ps_step writes `hop` × channels floats; the largest hop this pipeline can build
  is `n/k = 8192/8 = 1024` frames → 2048 floats at 2ch.
- `:39-41`: new `PS_K 8`, `PS_MAX_CH 2`, `PS_HOP_FRAMES (RUNTIME_MAX_N / PS_K)`,
  used at all three config sites (`:106`, `:145`, `:156`) so k/channels and the
  guard cannot drift apart.
- `:50-53`: `decor_r[512]` → `decor_r[1024]` under `PS_MONO`, plus its own
  `_Static_assert(... >= PS_HOP_FRAMES)`. `PS_MONO` ships 0, so this costs
  nothing in the default build.
- `firmware/main/dsp/runtime.h:7-9`: shared `RUNTIME_MAX_N 8192` bound;
  `firmware/main/ui/ui.c:39-41`: the WINDOW table's largest entry now uses that
  constant, so the bound is the largest window actually offered by the UI.
- `:223-228`: comment now states the invariant honestly (n/k × channels, and
  n=8192 cannot fit internal RAM today per R36/R67) — the old self-contradicting
  "2048-float sizing was dead weight" text is gone.
- ELF check: `hopbuf$2` is `0x2000` bytes (2048 floats). Static `.bss` delta
  +4096 B; decor_r delta 0 at the shipped `PS_MONO=0`.

## Finding 2 — IMPORTANT: AGENTS.md described the pre-DSP tree (fixed)

- Rewritten in place: `AGENTS.md:6-20` ("What this project is" = shipped DSP
  firmware, no OTA UI), `:23-39` ("Current work" = all 16 tasks shipped, owner
  accepted R68, spec/plan as history, ledger R1-R68 binding, commits straight to
  main by owner choice, deferred/parked items), `:41-70` (repository layout —
  abspresso/web/setup/ui_core/simulator removed, vestigial tools noted),
  `:72-96` (build/test on Linux `~/Projects/yotwo`, 78 host checks, `/dev/ttyUSB0`
  app-only flash with `~/.local/bin/esptool ... --before no_reset --after
  no_reset write_flash 0x10000 firmware/build/yotwo.bin`), `:98-118` (hardware
  and serial safety rules preserved).
- Still-true safety facts kept verbatim in substance: manual EN/RST bootloader
  sequence, never connect adapter 3.3/5 V, keep on charge while flashing,
  115200 only, GPIO 12/0/2 strapping, partition map, back up before flashing and
  keep backups private. COM11-good / COM6-corrupt notes retained as a historical
  Windows-clone compatibility note (`:88-95`). Audiobook release/OTA flow reduced
  to one honest line (`:96-97`).

## Finding 3 — MINOR: stale comments (fixed, wording only)

- `audio_pipeline.c:223-228`: "funds BLOCK 256" claim replaced with the true
  n/k × channels bound (see Finding 1).
- `firmware/main/dsp/ps.h:18-21`: allocator doc now lists the `lut` and says
  "fft buffer" instead of the vague "fft scratch".
- `firmware/main/dsp/audio_pipeline.h:3-5`: no longer advertises a passthrough
  engine; describes paulstretch from card + tone fallback + window rebuild.

## Finding 4 — MINOR: temporary diagnostics still at INFO (fixed, no event changes)

- `firmware/main/hardware/input.c:14-17`: file-local `#define INPUT_DEBUG 0`.
  `:67-73`: the per-event log (and its name table) compiled out at 0.
  `:132-140`: the per-change `iox changed` log compiled out at 0.
  Kept `:123` (rate-limited `iox_read failed` warning, WDT-relevant) and `:131`
  (1/s `iox raw` dump) with corrected why-comments.
- `firmware/main/ui/ui.c:18-20`: file-local `#define UI_DRAW_DEBUG 0`.
  `:49-57`, `:92-97`, `:119-121`: draw breadcrumbs and `ui idle 5s` compiled out.
  Kept `power off`, `ui up` and the no-controls warning. No handling, timing or
  queue logic changed.

## Finding 5 — MINOR: soak waiver and plan status (fixed)

- `tools/bench_fft/RESULTS.md:38`: "runs after battery charging" → "waived by the
  owner (R66)", with the acceptance basis named.
- `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md:3`: one-line status
  banner — all 16 tasks shipped at `35125db`, checkboxes are history, ledger
  R1-R68 binding. Historical checkboxes not retro-ticked.

## Finding 6 — MINOR: vestigial sdkconfig comments (fixed, no values changed)

- `firmware/sdkconfig.defaults:22-27`, `:30`, `:57-58`, `:61-62`, `:65-66`:
  ABSpresso/TLS-handshake/LWIP-socket rationale replaced with current DSP
  reasons (or an explicit "carried over, leave alone" note). Every `CONFIG_*`
  value byte-identical.

## Verification

```
$ tools/idf.sh build 2>&1 | tail -40
...
[8/14] Building C object esp-idf/main/CMakeFiles/__idf_main.dir/dsp/audio_pipeline.c.obj
[13/14] Linking CXX executable yotwo.elf
Successfully created esp32 image.
Generated /home/schrab/Projects/yotwo/firmware/build/yotwo.bin
yotwo.bin binary size 0x6a2d0 bytes. Smallest app partition is 0x3c0000 bytes.
0x355d30 bytes (89%) free.
Project build complete.
```
No compiler warnings; the two new `_Static_assert`s pass.

```
$ tools/tests/run_all.sh 2>&1 | tail -30
small units: 4 passed, 0 failed
ps golden: wcount = 656, mean band corr = 0.940134
dsp units: 78 passed, 0 failed
ALL PASSED
```
78/78 — identical to the base count; no host-compiled DSP file changed
(`runtime.h`'s added macro is inert on the host path).

## Concerns

- **hopbuf +4096 B static internal `.bss`**: R68's boot measured ~150751 B
  internal free with the engine already started; simple subtraction puts this
  build at ~146655 B. The n=4096 engine still fits by total size, but
  largest-block fragmentation cannot be checked without hardware. The
  controller **must reflash and verify** the boot log says
  `engine: paulstretch n4096 k8 d4` (not tone) before accepting this change; if
  it latches tone, free internal RAM elsewhere rather than shrinking hopbuf
  back below the bound or shipping a tone fallback.
- `RUNTIME_MAX_N` is a compile-time bound shared by ui.c and audio_pipeline.c;
  no runtime clamp was added to `runtime_set_window()` — that would change
  control flow, which this fix round forbids. A future UI adding a window >8192
  must grow both buffers (the comment at `ui/ui.c:39-40` says so).
- Parked findings left alone as instructed: freeze xor-edge/mirror straddle,
  `s_unplayable[]`, level/width/viz/sensors/RF/resampling/WAV scope, and
  `tools/backup.sh` (user work, untouched). No hardware access, no history
  mutation, no flash.
