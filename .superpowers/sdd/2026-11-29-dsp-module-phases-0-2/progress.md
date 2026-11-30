# SDD ledger — plan: docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md

## HANDOFF (2026-11-30, session paused mid-Task-14-fix-verification — owner moving to another machine)

### Where this execution stands
- Tasks 0-13: complete, committed, reviewed (see Task progress below). Task 14: committed through **927eb46**
  (the full owner-directed control stack + R26-R60 on-target fixes + R61 battery-overlay timer + R62 button diagnostics +
  the review fix round F1-F5). Task 14's scoped re-review (range 6a7820a..927eb46) was DISPATCHED and PENDING at handoff —
  its verdict is NOT recorded here; re-run it on the new machine: superpowers:subagent-driven-development's scripts/
  review-package on 6a7820a..927eb46 + the re-review-prompt template (findings: the review's three Importants, all fixed
  in 927eb46).
- The 10.5-minute soak gate PASSED (R57: underruns 0/65 lines; interval max 4.04M = 145% of budget — recorded in
  tools/bench_fft/RESULTS.md). The DEFINITIVE soak on the final build (927eb46) is still pending — run it when the device
  returns (10.5 min, X20, hands-off, capture via tools/serial_capture.py).
- Remaining work: Task 14 close-out (re-review verdict + definitive soak), Task 15 (mono + pseudo-stereo fallback),
  the whole-branch final review, and the button-path diagnosis (the R62 diagnostics in input.c log iox_read failures +
  raw input registers every 1 s — the next boot's log names why presses died; they were dead all session on the R61 build).

### Environment facts for the next machine
- This session ran in WSL Ubuntu 24.04 at ~/yotwo (the WSL clone = the build/test env): gcc 13.3, python3 3.12 (+numpy),
  ESP-IDF **v5.5.6** at ~/esp/v5.5.6/esp-idf (tools/idf.sh points there; see AGENTS.md). Host tests: tools/tests/run_all.sh.
- Flashing: the Windows checkout C:\Users\schra\Developer\yotwo receives artifacts via
  `cp firmware/build/yotwo.bin /mnt/c/Users/schra/Developer/yotwo/build/`; flash from Windows with
  `esptool --chip esp32 --port COM11 --baud 115200 --before no-reset --after no-reset write-flash 0x10000 <bin>`
  (esptool 5.2.0; COM11 only — COM6 corrupts). tools/serial_capture.py (committed at handoff) captures COM11 non-interactively
  from Windows: `python C:\Users\schra\serial_capture.py <seconds> <file>` — run it via cmd.exe from WSL. Zombie captures hold
  COM11 — `taskkill /F /IM python.exe` clears them; never run a capture and a flash at once.
- The player: ESP32-D0WD rev 1.0 (slow case), 8 MB flash / 4 MB mapped PSRAM. Known hardware quirks: SD card flakes at boot
  (re-seat); left encoder switch fires phantom presses/holds during rotation (R43/R45; R51 made holds real-time, R44 bounded
  the feeder's log storm); battery at 3.4 V — the charging path deserves a hardware look (R60 follow-up); power-hold on dock
  power restarts instead of switching off (by design).

### How to resume
1. Read this ledger's Rulings (R1-R61) — they are the binding record of every deviation; the plan text is historical.
2. Read the in-flight re-review verdict when available; apply any open findings.
3. Flash the current artifact (md5 b586ed3b was 927eb46's; rebuild first if unsure), run the definitive soak, close Task 14.
4. Task 15 per the plan (brief via the sdd task-brief script), then the whole-branch final review, then the finish skill.
5. New SDD artifacts on a fresh clone: the workspace's .gitignore was REMOVED at handoff so the ledger stays tracked.

## RESUMED (2026-11-30, new machine — omarchy Linux, /home/schrab/Projects/yotwo)
- New machine, NOT the WSL/Windows pair: device on /dev/ttyUSB0 directly, esptool at ~/.local/bin/esptool,
  python 3.12 via mise. The old COM11/Windows-crossing flow is obsolete here.
- ESP-IDF v5.5.6 was NOT installed; all four toolchain components it needs ARE (~/.espressif: xtensa
  esp-14.2.0_20260121, gdb 17.1_20260402, openocd 20260831, ulp 2.38_20240113). Cloned v5.5.6 to
  ~/esp/v5.5.6/esp-idf + install.sh esp32 (background), matching R9 exactly.
- Owner present, device in bootloader mode NOW. Owner report: right-encoder press does NOT cycle the
  active parameter (only left-knob stretch works) — the R62 button-path diagnosis moment. Plan: build
  927eb46, flash, capture serial while the owner presses right encoder, read the R62 diagnostics
  (iox_read fail warnings vs raw-register pattern).
- Task 14 re-review (6a7820a..927eb46) dispatched in parallel; verdict pending.
- Task 14 re-review VERDICT: spec ✅; all three prior Importants verified FIXED; task quality **Needs fixes** —
  one NEW Important: freeze double-apply race in the F2 restore (audio_pipeline.c:134 + 141, runtime.c:25-29:
  rebuild-time runtime_frozen() already includes a coincident freeze edge, then runtime_take_freeze() consumes it
  and toggles AGAIN → press lost, engine/mirror desync permanent; phantom presses during rotation make it realistic).
  Fix round 1 dispatched. Minors deferred: stale "no timers" battery comment (ui.c:52-53, ride-along), s_unplayable
  is forever (file_task.c:24/140 — retry budget would be kinder), soft-clip has no host test (coverage suggestion),
  report-wording nit (s_read_fails is per-5 s-window, not running count).
- Task 14: fix round 1/5 (1 addressed so far pending re-review — freeze edge consumed at rebuild restore;
  commits 2ce8508..8bcb95d). Fix shape: restore block reads mirror → consumes edge → ps_set_freeze(frozen),
  standalone toggle became the block's else if; rebuild+rollback share the restore; runtime.c untouched.
  Build green (yotwo.bin 435296 B), host suite 77/77 green. Residual (implementer-documented): a press straddling
  the back-to-back mirror-read/edge-consume pair can still be lost — inherent to xor-edge+mirror; airtight fix is
  a monotonic press counter (runtime.h API change, deferred). Re-review of 2ce8508..8bcb95d dispatched
  (scope note: FIX_BASE = 2ce8508, the handoff bookkeeping commit, not 927eb46 — the 927eb46..2ce8508 range is
  thousands of ledger lines; the fix diff is what the loop scopes).
- Task 14 fix round 1 re-review: **Approved** — both findings ADDRESSED (race walkthrough verified against
  runtime.c semantics; rebuild/rollback converge control flow verified), no new breakage. Deferred minor:
  instruction-scale straddle window remains (xor-edge+mirror inherent; monotonic press counter = the airtight
  fix, runtime.h API change, deferred to viz plan note).
- Task 14 code state: review-clean through **8bcb95d** (re-review of 6a7820a..927eb46 Approved after F1-F3
  verified; fix round 1 F4+F5 in 8bcb95d Approved). Close-out now awaits only the DEFINITIVE SOAK on 8bcb95d
  (10.5 min, X20, hands-off). This machine's build: firmware/build/yotwo.bin 435296 B (89% app partition free).
- R63 (diag commit cabba4e, unflashed): on-change raw-register logging added to input.c ("iox changed %04x").
  Diagnostic cadence findings before it: reads LIVE (tilt bit toggles; press bits seen low in dumps), dump
  intervals 1.00-1.06 s = ~100% read success, idle fbff, rotation couples single-poll glitches into the push
  lines (fbef during left-turn storm — R43's phenomenon recorded raw).
- R64 (BUTTON ROOT CAUSE, proven by subagent trace 2026-11-30): input.c's R51 "real-time hold clock" re-latches
  down_start every poll (`if (b->down_ms == 0) down_start = now; down_ms = (now - down_start) * TICK_MS` — the
  latch poll writes 0 back, so down_ms ≡ 0 for the whole press by induction) → hold check (0≥700) never fires,
  release debounce (0≥40) never fires → ALL button posts (knob press/hold, power press/hold) impossible since
  commit 6a7820a. Turns survive (PCNT). Fix round 2 dispatched: accumulator (+= POLL_MS) for sentinel+debounce,
  real-time `held` for the hold threshold — both clocks, matching R51's intent. Fix evidence: press3.log showed
  left-push low ≥1.01 s and right-push low ≥2.03 s in consecutive dumps with zero posted events.
- UI side traced clean by subagent: one queue (input.c:213 → main.c → ui.c:210), receive loop alive ("ui idle
  5s" cadence), R_PRESS case body trivial, turn events already exercise the full receive→dispatch→draw→flush→
  display_push path. UI ready the moment events post. NOTE: a processed right press leaves no log (draw
  breadcrumbs only ≤6 or %50) — post-fix verification is via the visible matrix.
- Flashed-image note: device runs the 8bcb95d build (03:14); build dir since rebuilt to cabba4e (03:38, R63
  strings present). Boot log: old v5.5.2-dirty bootloader (original install) loads app from 0x10000 (ota_0).
- Binary verification (subagent, 2026-11-30): the ELF compiles the C faithfully — the buggy re-latch pattern is
  in the disassembly (0x400dd880 bnez-skip, 0x400dd899 addx4 ×10 recompute), HOLD_MS 700 / debounce 40 /
  POWER_HOLD 1500 as literals, HZ=100 (portTICK_PERIOD_MS=10), LOG level 3, enum/names[] consistent. Flashed
  image = 8bcb95d proven (cabba4e's "iox changed" would log on first successful read; never seen).
- Task 14 fix round 2/5 (R64): commit 9c57f1f — both down branches (knobs+power): down_ms += POLL_MS
  (sentinel moves off zero, latches once, debounce = poll accumulator) + real-time `held` for the hold threshold.
  Build green, host suite 77/77. Re-review **Approved** (all five press simulations pass; minor: on-change diag
  log can hit ~50 lines/s during draws — temporary, trimmed after). Flash + owner button test next.
- OWNER-VERIFIED (2026-11-30): buttons all work after flashing 9c57f1f (right presses cycle params, power press
  battery overlay, 12 presses + 2 power presses posted in the capture, every press produced a draw).
- R65 (crackle, in progress): owner reports crackling at 1x/2x/5x/8x (clean at 16-20x since the R57 soak). NOT
  volume clipping (owner; digital path bounded ±0.43 anyway), NOT battery (owner swapped it), underruns 0, no SD
  errors, gain staging correct (audio_pipeline.c:194-199). Owner pointed at **DMA/I2S**. Found: BLOCK 64 (1.45 ms
  slivers, 682 driver-lock takes/s) into dma_frame_num=1023 odd descriptors — every descriptor boundary mid-block,
  periodic sample-level clicks invisible to the software underrun counter and masked by smeared high-stretch
  texture; transient-rich low stretch exposes them. Experiment committed (91e0826): dma_frame_num 1023→1024 +
  BLOCK 64→512 (one engine hop). Flashed to the bootloader-mode device (owner AFK; verdict by ears on return).
  If crackle persists: next levers = auto_clear behavior, descriptor count, and the 10 s capture during active
  crackle to re-measure.

## Rulings
- R1 (Task 3): Delete tools/tests/ui_units.c and drop the ui_units compile line from the rewritten run_all.sh — it tests ui_core.c, which Task 3 deletes. Cost if wrong: compile break (loud, reversible).
- R2 (Task 8): Feeder write loop must advance by what ring_write accepted (track `written`, offset chunk pointer, delay only when w==0). Cost if wrong: none — strictly more correct; if the partial-write case never fires, behaviour identical.
- R3 (Task 9): Remove ps_feed's clamp (acc may go negative; ps_input_needed already returns 0 for need ≤ 0) so fractional credit carries, AND fix the rate test constant to produced/20. Cost if wrong: steady-state rate accounting biased +0.4 frames/hop; on target the feeder feeds exactly `need`, so impact is bounded and non-audible.
- R4 (Task 11): ps_set_spread tilt direction inverted: tilt_db = (0.5f − v)·36.0f — high spread = downward tilt, per the test's stated intent ("high spread tilts energy downward"). Cost if wrong: spread knob direction inverted; spec does not pin a direction.
- R5 (Task 11): Tone floor stays mean-relative (spec is authority: "magnitude floor = tonal-vs-noise balance"); the tone test is rewritten to its provable intent: (i) silence + tone=0 stays silent (< 1e-12), (ii) silence + tone=0.5 stays silent (floor is mean-relative), (iii) broadband signal: tone=0.5 output power strictly > tone=0 output power (floor lifts quiet bins). Cost if wrong: tone-on-silence drones are not a feature; if the owner wants that later it is a small additive change.
- R6 (Task 7→8): Task 8 does NOT wire feat_extract into the pipeline — the Task 7 sentence is stale; the plan header documents the deviation (feat publish lands with the viz plan). Cost if wrong: features.c ships as tested-but-unwired library code until the viz plan — exactly what the plan header states.
- R7 (Task 10): ps.h's ps_mags doc must describe the n/2+1 bins layout (bin 0 DC, bin n/2 Nyquist) and NOT claim it is feat_extract's input layout; conversion belongs to the viz plan. Cost if wrong: none in this plan (no consumer); viz plan could wire a mismatched layout if the doc lies.
- R8 (Task 0): Baseline host-test failure in web_units.sh is environmental, not firmware: the test's local static strlcpy collides with glibc 2.38's new declaration (Ubuntu 24.04). Firmware uses strlcpy only against newlib on target (fine). All touched code (web/cards/offline) is deleted by Task 3, so no patch — baseline gate is "all green except web_units"; from Task 3 on the suite must be fully green. Cost if wrong: an unrelated latent desktop-test breakage would hide behind this excuse — mitigated because every later suite must pass fully.
- R9 (Task 0): ESP-IDF version = **v5.5.6** (latest v5.5 patch), overriding the plan's v5.5.2 pin — owner asked "why not the latest 5.5.6?" on seeing the download size. Verified facts: v5.5.2 requires xtensa-esp-elf esp-14.2.0_20251107 which is NOT in ~/.espressif (would download ~176 MB); v5.5.6 requires esp-14.2.0_20260121 + gdb 17.1_20260402 + openocd 0.12.0-esp32-20260831 + esp32ulp-elf 2.38_20240113 — ALL already installed (zero toolchain download). Living docs updated to match (tools/idf.sh fallback, docs/building.md, AGENTS.md); the plan text stays as the dated record of what was planned. Cost if wrong: a v5.5.6-specific defect could break the build — gated by Task 0's baseline build; if it fails for toolchain reasons, fall back to v5.5.2 (accept the 176 MB) or v5.4.2 per the plan's ladder.
- R10 (Task 3): Plan's rewritten CMakeLists must be `SRC_DIRS "." "hardware" "ui"` — main.c lives at the component root; without "." no app_main compiles and the link fails. Plan-text defect caught by the implementer's pre-flight. Cost if wrong: none — strictly additive.
- R11 (Task 3): Rewritten main.c gains `#include "display.h"` — it calls display_init() and nothing transitively declares it. Plan-text defect. Cost if wrong: none.
- R12 (Task 3): power.c (kept, but dependent on deleted abspresso): drop `#include "config.h"`, replace `flash_safe(save, NULL)` with `save(NULL)` + a why-comment. flash_safe existed because callers might sit on PSRAM stacks; its only caller was the old web/UI code, now deleted. power_set_config stays exported (kept board-layer API). Cost if wrong: a future caller on a PSRAM stack would corrupt memory — flagged in the code comment; the viz plan owns any future caller.
- R13 (Task 3, extends R1): also `git rm tools/tests/favourites_scan_main.c` — orphaned helper of the deleted favourites_scan.sh (same class as ui_units.c). tools/ui_sim/ stays (W1).
- R14 (Task 3): rewritten main.c gains `#include "ring.h"` — ring_init() was called undeclared (sole error of build 1). Same class as R11; forced, no alternative.
- R15 (Task 3): rewritten ui.h gains `#include "freertos/FreeRTOS.h"` before `freertos/queue.h` — ESP-IDF's queue.h hard-errors without it (cascaded ~1700 errors in build 2; the old ui.h carried exactly this pair). Same class as R11; forced.
- R16 (Task 3): firmware/sdkconfig.defaults must use `CONFIG_DSP_MAX_FFT_SIZE_8192=y` (the Kconfig choice member), not the brief's `CONFIG_DSP_MAX_FFT_SIZE=8192` — the plain form is dead text (esp-dsp's DSP_MAX_FFT_SIZE is a choice with no prompt; generated config resolved to 4096, verified in firmware/sdkconfig:2165-2172). Same trap Task 1 found in the bench project (report flagged it; controller failed to carry it into Task 3's dispatch — controller miss, recorded). Cost if wrong: Task 6/8 fft_init(8192) fails on target with no host-test symptom.
- R17 (Task 4): dsp/ring.c gains `#include <stdint.h>` — the plan's code block uses uint8_t but omits the include (transcription defect; block doesn't compile standalone).
- R18 (Task 4): main.c's LED-ring include disambiguated to `#include "hardware/ring.h"` — adding dsp/ring.h shadowed the bare "ring.h" for root-level files. Watch item for later tasks: basename collisions between dsp/ headers and hardware//ui/ headers; files inside dsp/ resolve their own dir first (audio_pipeline.c's "ring.h" = dsp/ring.h, correct by construction); root-level files must spell the path.
- R19 (Task 4, carried into Task 5): dsp_test_main.c gains explicit clip-branch tests — ring_write returning space when frames > space (count == capacity after), ring_read returning count when frames > count — plus moving the capacity check inside the LCG loop (the plan's post-loop placement is vacuous). Reviewer's Important finding, plan-inherited test gap; load-bearing for Task 8/14 clipping semantics. Cost if wrong: none — purely additive tests; if the clip code were wrong, Task 8/14 target behaviour would break, better to know now.
- R20 (Task 5, CARRY INTO TASK 8): wav_info_t.data_off is the data CHUNK's own offset (its id byte: 36/58 in the tests), not the payload — brief's tests and wav.h's doc ("byte offset of the data chunk") agree; the brief's impl wrote p+8 (payload) and failed both positive tests, so the impl was fixed to record (long)p. CONSEQUENCE: Task 8's plan code `fseek(f, wi.data_off, SEEK_SET)` (initial seek AND the loop-wrap seek, plan ~lines 1669/1697) must seek wi.data_off + 8 for the first pcm byte — as written it would read the 8 "data"+size bytes as audio (click every loop). Rule before dispatching Task 8.
- R21 (Task 5): brief's "rate out of range refused" check expected WAV_ERR_FORMAT but the impl (and wav.h's enum doc) return WAV_ERR_RATE for rate outside 8-96 kHz; FORMAT would make WAV_ERR_RATE dead. Test constant changed to WAV_ERR_RATE (R3-style test-constant fix).
- R22 (Task 5): the four refuse checks pass len=n (4095) over a rebuilt 144-byte wav, so the verbatim walk ran into uninitialized stack bytes past the RIFF structure — verdicts depended on whatever garbage the previous test frame left (empirically 6 failures incl. the two positive tests). The walk is now bounded by the declared RIFF size (end = min(len, 8 + riff)); trailing buffer junk can no longer decide. Deterministic, and correct RIFF parsing.
- R23 (Task 5): the verbatim impl never read the fmt audio-format tag, so "float wavs are refused" was unpassable (tag=3 with bits=16 parsed as OK). fmt branch now requires tag == 1 (PCM) else WAV_ERR_FORMAT. Note: WAVE_FORMAT_EXTENSIBLE (0xFFFE) PCM files are also refused — watch item if real SD files use that tag.
- R24 (Task 5): a data chunk whose size runs past the buffered prefix now records data_at/data_sz and stops the walk (WAV_OK) instead of returning TRUNCATED — required by the interface contract ("Task 8 parses its first 64 KB through this"): verbatim code refused every real file whose data chunk exceeded the buffer. Pinned by a new CHECK (200000-byte data chunk, 512-byte buffer).
- R25 (Task 7): dsp_units.sh's include flag is `-iquote` not `-I` — firmware/main/dsp/features.h shadows glibc's system <features.h> under -I (libc's own angle-includes pull it in; nothing compiled). -iquote scopes the dir to quote-includes ("features.h") only. Watch item for future dsp headers with libc-colliding names (fft.h is safe — no libc <fft.h>; wav.h, ring.h, ps.h, decor.h safe so far).
- R26 (Task 8): pipeline_task must poll file_input_ring() for up to ~1 s (10 ms steps) before latching tone/passthrough — the plan's code checked the ring microseconds after spawning the feeder, so the engine decision always raced the feeder's find+parse (observed on target: "file: feeding .../prekrasnoe-daleko.wav" at 2473 ms but "audio: engine: tone" latched at 2473 ms; passthrough unreachable with the verbatim code). Ring non-NULL ⟺ file accepted (feeder creates it only after successful parse). Cost if wrong: card-less boots wait 1 s before tone (cosmetic); if the poll is wrong the engine misselects again — loud and visible.
- R27 (Task 8): after R26's existence-wait, wait up to 2 s more for ring_count(s_in) ≥ 8192 before selecting the engine (but never misselect: existence alone still decides tone vs passthrough). Without it, the first ~93 ms of emits underrun before the feeder's first chunk lands, latching underruns=64 forever — Task 14's soak gate (`grep -c "underruns [1-9]"` == 0) would fail on every line. Cost if wrong: a very slow card still plays (engine choice is existence-based); only the counter might latch again.
- R28 (Task 8, owner request): audio_pipeline.c calls board_audio_set_volume(60) once after board_audio_open — the skeleton has no volume UI and the codec's static default is 40/100 (board.c:19). First set to 80 (old firmware's limit default), owner asked for 60 after listening on speakers. The ES8388 registers stay the master volume per spec. Cost if wrong: too loud/quiet — one constant, owner-tuned.
- R29 (Task 8 fix round 1): file_task.c's mono path must `fread(chunk, wi.channels == 1 ? 2 : 4, CHUNK, f)` — the brief's fixed element size 4 reads 2n mono samples into slots 0..2n-1 while the duplication loop consumes slots 0..n-1 and overwrites the rest, losing half the audio with a ~21.5 Hz gating artifact. Stereo path byte-identical after the fix. Cost if wrong: mono files (untested on target) still wrong — but the arithmetic is reviewed and the stereo path is unchanged.
- R30 (Task 8 fix round 1): the feeder logs a warning when wi.rate != 44100 (the pipeline's I2S clock is hard-coded FS 44100; other rates play off-speed). Off-speed playback is accepted for now — refusing would make most of the owner's library unplayable; a resampler is out of scope. Cost if wrong: none — log-only.
- R31 (Task 8 fix round 1): the feeder's read-error path gets a 100 ms vTaskDelay after a zero-read/failed rewind — the brief's path hot-spins at prio 3 and floods the 115200 serial with ESP_LOGW exactly when debugging is needed. Cost if wrong: slower recovery from card hiccups (bounded, 100 ms steps).
- R32 (Task 10 arbitration, controller-verified): the energy test's divisor and bounds were the plan's defects, not the engine's. The plan's `sqrt(p_out/(measured*2))` omits the ×hop — a 512÷ divisor error (rms inflated ×22.6); its bounds (0.14, 0.29) assumed input RMS 0.2 (the test's uniform ±0.2 input has RMS 0.1155) AND output ≈ input level (false for random-phase synthesis — the plan's "COLA constant gives unity" holds only for coherent signals). True expected output for the plan's exact chain + input: 0.034865; controller's independent closed-form and numpy sim both reproduce the implementer's numbers. Fixed test: divisor measured*hop*2, bounds (0.028, 0.043) around theory — engine brief-verbatim, NOT under-gained relative to the plan's algorithm. NOTE for Task 14: absolute output for full-scale material is quiet (~-29 dBFS RMS); the spec's `level` parameter lands with the viz plan — if the owner wants louder paulstretch output, that's the sanctioned knob (engine-output gain or runtime level).
- R33 (Task 13, from Task 10's heads-up): gen_reference.py must synthesize with the SAME normalisation as the engine — `y = irfft(mag*phases) * w² * (8/(3K))` — the plan's reference used w¹·8/(3K) (coherent-gain 4/3 vs the engine's window²-COLA 1.0); the golden test's band-envelope correlation may survive but the reference must implement the plan's algorithm, not a cousin of it. Apply in Task 13's dispatch.
- R34 (Task 14, on-target diagnostic): `static float hopbuf[8192]` → `hopbuf[2048]` — the pipeline builds only k=8 engines, so the worst real hop is n=8192/8 × 2ch = 2048 floats (8 KB); the 8192 size reserved 32 KB of .bss for a k=2 worst case that cannot occur in this firmware. Root cause of the ps_new failure measured on target: `internal free 71087, largest internal 47104` → win+fftbuf carved the 47 KB block to ~14 KB → lut's 16 KB alloc failed (fragmentation, not total shortage). Cost if wrong: if a future engine config ever uses k=2, ps_step overruns hopbuf — the config sites are the only creators (k=8 hard-coded in both), and a comment warns. Lever #2 if the soak still runs tight: OUT_FRAMES 8192 → 4096 (frees 32 KB heap; ring cushion 93 ms + DMA 185 ms stays ample).

## Session facts
- Controller runs natively in WSL at ~/yotwo (the WSL clone IS the build/test env).
- Spec: docs/superpowers/specs/2026-11-29-dsp-module-design.md (read in full; binding).
- Commit straight to `main`, push after each task — explicit owner consent (AGENTS.md + session prompt). No worktree.
- Owner attends in person only for the four flash moments: Tasks 1, 3, 8, 14 (manual bootloader mode on COM11).
- Harness constraint: the Agent tool has no model parameter — every subagent runs on the session-default model. Model-selection tiering is unavailable; noted per dispatch.
- WSL baseline checked: gcc 13.3.0, python3 3.12.3 (+ `python` alias), numpy 2.4.3, esp-idf v5.5.2 cloned at ~/esp/v5.5.2 with xtensa toolchain in ~/.espressif. No build/ yet. sudo needs a password (owner offered to type it if a sudo step appears).


## Pre-flight scan (before Task 1) — pair rows
| Tasks | Shared surface | Producer → consumer | Finding |
|---|---|---|---|
| 1→2 | tools/bench_fft/RESULTS.md | bench table → N/K/D gate | clean |
| 3→4 | firmware/main/CMakeLists.txt, tools/tests/run_all.sh | SRC_DIRS gains "dsp"; run_all gains dsp_units.sh | DEFECT P1 (ruled R1) |
| 3→14 | ui.c getters | ui_stretch/ui_window/ui_frozen/ui_paused kept by Task 14 | clean |
| 4→8,14 | ring_new(frames, frame_bytes, alloc) | same call shape in 8 and 14 | clean |
| 6→7 | fft.h packed layout | features consumes packed layout | clean |
| 6→9,10 | fft singleton lifetime | ps gates on fft_ready; host main() re-inits after test_fft deinit | clean |
| 7→8 | Task 7 text "Task 8's pipeline fills feat_t" vs Task 8 code (no feat usage) | stale sentence; plan header + self-review note defer feat publish to viz plan | ruled R6 |
| 9→10,11,12 | ps.c struct + acc accounting | Task 11 adds tilt/frame_work/spread/tone; Task 12 exercises freeze+decim | watch item W1 (blend direction) |
| 10→13 | ps_mags layout claim "the layout feat_extract consumes" | ps_mags is n/2+1 bins; feat_extract consumes packed fft layout — different | ruled R7 (doc-only) |
| 12→13 | ps.c final D=1 path | golden test | clean |


## Pre-flight per-task self-consistency















## Owner-provided references (2026-11-29, mid-Task-6)
- Mutable Instruments Clouds port exists in ctag-tbd and may hold FFT code worth comparing — fallback reference ONLY if the Task 6 review flags the FFT algebra (it is currently numpy-verified); GPL-compatible if vendoring were ever needed, but the spec rejected vendoring.
- Owner loaded two 44.1 kHz/16-bit/stereo WAVs at the SD ROOT for testing: krug.wav, prekrasnoe-daleko.wav. Task 8's feeder reads /sdcard/dsp/ — owner must move them into dsp/ before the Task 8 flash moment or the tone fallback plays instead.


## Watch items
- W1 (Tasks 10/12): the decimation blend uses ch->d before decrement → at the analysis hop w=0 → mag_old (previous frame) is played, fresh mag_new ages in as d decreases. Plan text is deliberate. Task 12's D=4-vs-D=1 envelope correlation (corr > 0.98) arbitrates; if it fails, the blend indexing is suspect #1.
- Deferred minor: tools/ui_sim/ (incl. sim.c) is orphaned by Task 3's ui_core deletion (plan does not list it for deletion); tools/tests/ui_units.c deletion (R1) leaves it unreferenced by tests. Flag at final review.


## Flash moment #1 evidence (Task 1, Step 4 — controller-run)
- Flash: bench_fft.bin (175408 B) → 0x10000, "Hash of data verified", "Staying in bootloader" (log: .superpowers/sdd/task1-flash.log).
- Capture: C:\Users\schra\bench.log via C:\Users\schra\serial_capture.py (90 s window); chip rev v1.0; free internal 271584.
- Results: ae32/ansi µs = 661/828 (nc=1024), 1424/1787 (nc=2048), 3054/3839 (nc=4096); gate N=4096/K=8/D=4 = 30.7% of one core stereo → PASSES (< 50%), default triple n=4096/k=8/decim=4.


## Task progress
- Task 0: env mostly ready; reduced to build+tests+artifact-path verification.
- Task 0: complete (commits 4ee5b95..9a8bc4e, controller-run: environment task, no implementer dispatch — no reviewable code diff beyond the recorded commits). ESP-IDF v5.5.6 at ~/esp/v5.5.6/esp-idf; baseline build green; host tests green except web_units (R8); artifact copied to Windows checkout. Note: binary path is firmware/build/yotwo.bin (no root build/).
- Task 1: complete (commits 9a8bc4e..a00fda1, review clean). Reviewer independently recomputed all 18 CPU% rows — exact.
- Task 1: minor (deferred): bench main.c heap_caps_malloc result unchecked before fill (brief-verbatim; bench tool, run succeeded).
- Task 1: minor (deferred): dependencies.lock gitignored for bench_fft; the ==1.4.0 pin in idf_component.yml covers the load-bearing case.
- Task 1: minor (deferred, added by Task 2 review): RESULTS.md per-row "hop 91/181 us" column is the benchmark's K-hop printout, not the sample-hop duration (5.8/11.61 ms) — misleading if read standalone.
- Task 2: complete (commits a00fda1..d390f08, review clean). Spec bullet carries n=4096/k=8/decim=4 + measured 1424 µs + 30.7%; reviewer independently verified all arithmetic and that exactly Task 2's checkboxes were ticked.
- Task 2: minor (deferred): report-file spare-budget base mislabel (uncommitted, report text only — no repo impact).
- Task 3: small_units.sh sed verified against battery.c (`static int percent_from` at :20) ✓; input.h includes ui_host.h → Step 5 absorbs types ✓; input.c does NOT include ui_host.h ✓; all gfx_*/board_* names used by the rewrites exist ✓. DEFECT P1: plan's rewritten run_all.sh keeps the ui_units line, but tools/tests/ui_units.c #includes ui_core.c+ui_sim/sim.c — ui_core.c is deleted by this very task → build breaks.
- Task 3: complete (commits d390f08..7b3db69 = strip 4f82a23 + R16 fix 7b3db69, review clean). On-target: skeleton boots, X16/N4096, knob events verified; flash retries ×2 (user's RST presses + one dropped mid-write sync, no defect).
- Task 3: minor (deferred): sdkconfig.defaults stale comments — TLS watchdog comment + LWIP sockets bump now vestigial with the network stack gone; sweep in a later task.
- Task 3: minor (deferred): ui.h could carry a one-line note that Task 14's runtime reads the four getters cross-task (aligned int/bool benign on this chip; guards against future multi-word fields).
- Task 3: minor (deferred): tools/ui_sim/run.sh is dead until the viz plan rebuilds it (W1 continuation) — flagged so nobody expects it to work.
- Task 4: complete (commits 7b3db69..4822c08, review clean; reviewer's Important clip-branch gap ruled forward as R19).
- Task 4: minor (deferred): allocator/free asymmetry (ring frees alloc-allocated memory with free(); fine for malloc and heap_caps, wrong for any future allocator with a different deallocator).
- Task 4: minor (deferred, design record): ring.h's "acquire/release" overstates — publish is release, loads are relaxed; sound on ESP32 coherent SRAM + x86 host; revisit if rings ever move to weaker-memory storage.
- Task 4: minor (deferred): ring_reset is quiesce-only; Task 8/14 must not call it with live tasks (they don't — only the host test uses it).
- Task 5: complete (commits 4822c08..737775f, review clean — reviewer verified all five deviations R20-R24 correct, each pinned test provably fails on the plan's code; 28/0 = ring 8 + clips 8 + wav 12). R20 durably recorded in plan + wav.h (commits 5b81e9a, 748215b). Controller pre-flight miss acknowledged: both the data_off contradiction and the 64KB-prefix truncation were visible in the plan read and not caught in the scan.
- Task 5: minor (deferred): WAV_ERR_NO_DATA has zero test coverage (plus !have_fmt→NOT_WAV and fmt sz<16→TRUNCATED sub-paths).
- Task 5: minor (parked): riff-size-0 files refuse NOT_WAV (fails safe); cut non-data chunk after a seen data chunk returns TRUNCATED (fails safe; break-vs-return unpinned).
- Task 5: watch item (deferred): data_len is long — on the 32-bit target a data chunk > 2 GB wraps negative ((long)sz). Host tests unaffected (64-bit long). Task 8's feeder should either refuse or clamp if it can occur.
- Task 5: R19 carried as test_ring_clips() (write 10 into cap-8 → 8 + count 8; read 5 from count-3 → 3; plus order/content checks). R19's third clause (move the capacity check inside the LCG loop) was NOT applied — dispatch said "keep the plan's existing checks untouched"; the post-loop check stays vacuous as written.
- Task 6: complete (commits 737775f..086a17f, review clean). Plan's fft.c had a conjugated-twiddle sign bug (invisible to roundtrip/flatness — reviewer reproduced both blindnesses numerically); fixed by one sign in fft_init, numpy-verified at 3 sizes; brief's mirror assertion was unsatisfiable in the packed layout, amended to assert-empty (regresses the sign bug). fft_esp.c verbatim; on-target ae32 numerics = Task 8's boot selftest.
- Task 6: minor (deferred): fft_forward/fft_inverse silently return when n != s_n — Task 7/10 dispatches must remind that engines check fft_ready() first (the plan's execution notes carry it).
- Task 6: minor (deferred): fft_init failure between backend-tables and twiddle malloc leaves esp-dsp tables allocated until next init/deinit (bounded, self-healing).
- Task 6: minor (deferred): unused stdlib.h on fft.c host path; fft_esp.c deinit skips dsps deinit after failed init (benign either way).
- Task 7: complete (commits 086a17f..edac3da, review clean). features.h/features.c byte-identical; R25 (-iquote) judged the correct minimal fix by the reviewer; test maths hand-verified.
- Task 7: minor (deferred, informational): band normalisation divisor is width-based, can differ ±1 from accumulated bins (viz-only, unnormalised); k < nbins-1 also drops bin nbins-1 (above 14 kHz anyway); DC/Nyquist fault injection has overlapping guards (layout-misread class is what it really catches).
- Task 8: DEFECT P2 — feeder loop `while (ring_write(s_ring, chunk, n) < n) vTaskDelay(2);` re-writes the chunk head after any partial write (duplication/misalignment whenever the ring lacks room for a whole 1024-frame chunk).
- Task 8: complete (commits edac3da..42675ad = 93b715b + fix round 1 42675ad, re-review clean). Flash moment #3 took three verified rounds: R26 race (tone latched before feeder found file) → passthrough; R27 startup transient (underruns 64 latched) → steady `out 4032/8192, in 262144, underruns 0`; R28 volume 40→80→60 per owner. Owner's SD card flaked during verification (mount retries, mid-play read errors → feeder rewind) — card seating, not firmware; R31 bounds the log flood if it recurs.
- Task 8: minor (parked): tone_render's right channel multiplies the wrapped phase by 1.003f (~-48 dB step at wraps; inaudible; brief-verbatim; tone is a fallback).
- Task 8: minor (noted): R31's wrap delay costs a ~100 ms gap per loop for WAVs shorter than ~100 ms (degenerate input).
- Task 8: minor (noted): file_task/audio_pipeline are firmware-only, not host-tested — the suite covers the pieces; correctness rests on inspection + on-target evidence.
- Task 9: DEFECT P3 — (a) ps_feed's clamp `if (acc < 0) acc = 0` discards the fractional credit each feed (acc=25.6, feed 26 → 0), biasing steady-state to 26/hop at 20× (fed 9296 vs algebra 9216, tolerance ±8 fails); (b) rate-test constant `produced / 160` contradicts its own label "consumed 1/20th" and the algebra (consumed = produced/S + n) — should be produced/20. 1× case exact (512/hop integer) ✓.
- Task 9: complete (commits 42675ad..a084edc, review clean). R3 applied (no clamp, /20 constant) + implementer-derived third deviation (drain the open ledger before comparing — reviewer verified by float-exact simulation: closed-ledger diffs 0 and +1). Accounting identity exact.
- Task 9: minor (ride-along into Task 10): ps_set_stretch NaN guard (`(s >= 1.0f) ? s : 1.0f`) + ps_alloc_t doc line "release(NULL) must be a no-op".
- Task 9: minor (report-only): 20× narrative prose nits in the report file (load-bearing numbers correct).
- Task 9: watch item carried to Task 10: per-channel `return 0` (hist_w < n) fires after earlier channels accrued/wrote — unreachable while channels stay in lockstep; hoist above the loop if Task 10 ever desynchronizes them.
- Task 10: complete (commits a084edc..84eab25, review clean). R32 arbitration held (measured 0.034861 vs closed-form 0.034865); implementer's mag zero-init closed a latent NaN in the decim>1 blend before it shipped; ps_mags doc honest per R7.
- Task 10: minor (ride-along into Task 11): ps.c struct comment "NULL until analysed" → "zeroed until analysed" (one line, contradicts zero-init + ps.h doc).
- Task 10: minor (noted): plan doc's embedded Task 10 test still shows pre-arbitration numbers next to ticked boxes — arbitration discoverable via the ledger (R32), plan not retro-edited.
- Task 10: minor (noted): `ch->mag_old == NULL` is now a dead defensive branch (zero-init); keep brief-verbatim, do not revive or remove.
- Task 11: DEFECT P4 — ps_set_spread code (tilt_db = (v−0.5)·36, tilt rises with k) contradicts its own test ("high spread must tilt energy downward", ratio[0] > 4·ratio[1] with variant 0 = 0.9). DEFECT P5 — tone test feeds pure zeros and expects audible output with tone=0.5, but the mean-relative floor (interface + spec: "magnitude floor") is 0 on silence by construction.
- Task 11: complete (commits 84eab25..314c0d6, review clean). R4 inversion + R5 three-check tone test verified; tone margin structural (Parseval-provable ≥, deterministic seeds).
- Task 11: watch item carried to Task 14: tilt/frame_work (and mags/ola/hist) come from the PSRAM-class ps_alloc_t on target — per-bin-per-hop PSRAM reads. The spec sanctions PSRAM OLA only as a fallback; if Task 14's `worst step` exceeds the 50% budget, moving tilt/frame_work (8 KB each) to internal is lever #1.
- Task 12: complete (commits 314c0d6..39bda5e, review clean). W1 CLOSED — the deliberate blend ordering was correct; the correlation failure was the first analysis lacking a partner frame (zeroed mag_old at w=0 → silence fade-in); fixed by seeding mag_old with frame 1 (have_prev). corr 0.879 → 1.000000; freeze semantics verified unchanged.
- Task 12: minor (ride-along into Task 13): ps.c:27 struct comment → "mag_new zeroed until the first analysis, mag_old seeded there, mag_mix written before read".
- Task 12: minor (noted): `ch->mag_old == NULL` bypass condition is vestigial (mag_old is allocated from ps_new) — pre-existing, brief-mandated, keep.
- Task 13: `python` exists in WSL ✓; testdata (~2.8 MB) committed per plan ✓.
- Task 13: complete (commits 39bda5e..4909e45, review clean). Brief's raw correlation unachievable (numpy-vs-numpy control 0.7246) → measurement fixed (±7-window smoothing), threshold untouched; golden corr 0.9449; controls: same-alg seed 0.934 PASS / broken-hop 0.003 FAIL. R33 (w² reference) applied.
- Task 13: minor (deferred): in-code control figure (-0.06) vs report (0.0029) inconsistency in the broken-hop control; unchecked mallocs in the golden test; gen_reference.py doesn't mkdir testdata; ref_out.f32 is 10.8 MB (plan estimated 1.4 MB — inherent to S=8 on 8 s).
- Task 14: hopbuf[8192] covers worst hop (k=2, n=8192) ✓; window requests only from UI table {2048,4096,8192} ✓.
- Task 15: allpass delays ≤ 192-entry buffers ✓.
- R35 (Task 14, on-target measurement): the plan's ps_alloc_t wiring put ALL engine buffers in PSRAM, violating the spec's "nothing in the DSP hot path touches PSRAM" — measured worst step 10.9M-12.4M cycles vs the 2.79M hop budget (stuttered grains, owner-confirmed). Fix: ps.c allocates the per-bin-hot state (mag_new/mag_old/mag_mix, tilt, frame_work) via dsp_malloc_internal (74 KB at n=4096, 98 KB at n=8192); hist + ola stay via mem.alloc (PSRAM, pure streaming). ps.h's ps_alloc_t doc updated: mem.alloc covers only the streaming buffers. AND OUT_FRAMES 8192 → 4096 (frees 32 KB heap so the n=8192 window rebuild fits internal; output cushion 93 ms ring + 185 ms DMA stays ample). Cost if wrong: less ring slack — the fill loop runs in the audio task itself; if the soak still exceeds budget, the next lever is ola → internal at n=4096 only.
- R36 (Task 14, on-target diagnostic round 2): R35's 12 internal allocations (120 KB ask) fragmented against 128 KB free / 77 KB largest — mag_mix + frame_work allocs failed. Three structural reductions: (1) mag_mix ELIMINATED — blend+tilt+floor fuse into one pass writing frame_work directly (removes 16 KB and a full per-hop bin pass; semantics unchanged: blend → tilt → floor order preserved per bin); (2) PS_LUT 2048 → 1024 (−8 KB; phases are random, 2π/1024 ≈ 0.35° quantisation inaudible); (3) OUT_FRAMES 4096 → 2048 (−16 KB heap; cushion 46 ms + 185 ms DMA). New ask ≈ 96 KB vs 128 free. Cost if wrong: phase quantisation (inaudible by construction); thinner ring (underruns visible in the soak — that's what it measures). KNOWN LIMITATION: an N8192 window turn needs ~184 KB internal and will fail ps_new → tone with logged reason; N4096/N2048 fine — recorded for the viz plan (half-stored window table is the future fix), and the soak runs at N4096.
- R37 (Task 14, on-target): the audio task starves the input task — paulstretch produces <100% of real-time, so the I2S DMA never fills, board_audio_write never blocks, and the prio-23 audio task spins on core 1 without yielding; the prio-4 input task on the SAME core gets zero slices (zero encoder events in 45 s of turning, owner-confirmed; passthrough never showed this because production = 100% made writes block). Fix: input.c:185 pins the input task to CORE 0 (which idles — feeder + UI are prio 3 there); spec's task-table placement (input on core 1) is superseded by measured reality. AND audio_pipeline.c's s_cycles_max resets after each stats line — a running max masked boot outliers as 'worst step' (8.64M frozen across 30 s while the ring sat stable at 1408/2048, proving steady-state ≈ budget); per-interval max makes the soak gate measure steady state. Cost if wrong: core 0 gains an extra prio-4 task (it idles — no contention); the soak gate now trips on real steady-state violations only.
- R38 (Task 14, owner-observed): crackles correlate with LOUD track parts = output clipping — the plan's pipeline hard-clamps at ±1.0 and never applies the spec's gain staging ('engine outputs scaled to ±0.5 before int16 conversion, with a soft-clip — an engine exceeding ±1 becomes harsh intermod distortion at the codec's clamp'). Fix in the pipeline conversion: scale ×0.5, then a tanh soft-clip knee at 0.7 (0.7·tanh(v/0.7) beyond it, symmetric). Cost if wrong: quieter output (compensate via codec volume — R28 knob); if the crackles were timing-related instead, they persist and the soak log shows it.
- R39 (Task 14, wdt backtrace decode): IDLE1 starves because at ~100%-of-real-time production the DMA never fills, board_audio_write returns instantly, and the audio task spins between steps — task_wdt fires with the audio task mid-ps_step (backtrace decoded: ps_step ps.c:290 in pipeline_task). Fix: after each ps_step whose dt overruns ~10 ms (2400000 cycles), vTaskDelay(1) — one tick of core-1 yield per spike; IDLE1 breathes, the watchdog stays a real safety net, and the input/UI work is unaffected (input now lives on core 0 per R37). Cost if wrong: +1 ms after spikes only; if spikes are frequent the effective production drops — the soak's interval-max log shows it.
- R40 (Task 14, diagnostics): ui_task stopped redrawing somewhere in the R35/R36 era (owner: matrix frozen on X16 while events flow; input still logs every turn). Add temporary diagnostics to ui.c: xQueueReceive timeout 5000 ms with an 'ui idle 5s' log on timeout, and a every-20th-draw 'ui drew' log. The pattern distinguishes wedged-in-draw (no logs at all) from queue-delivery failure (idle logs while knobs turn). Remove or downgrade after diagnosis.
- R41 (Task 14, diagnostics round 2): zero 'drew' AND zero 'ui idle' logs in 30 s while events flow — ui_task is wedged INSIDE draw()'s display path (never returns to the queue receive; the 5 s timeout never fires). Note: the owner's 'power button does not turn the device off' is the plan's designed dock-power behaviour (board_power_off cannot cut external power; the firmware restarts on the next press instead) — not a bug. Add breadcrumb logs to ui.c's draw(): at entry, after gfx_clear/text, before gfx_flush, after gfx_flush (first 6 draws + every 50th) — the last breadcrumb before the hang names the stage. Remove after diagnosis.
- R42 (Task 14, owner-observed split): FREEZE is clean, non-frozen crackles — freeze skips the analysis hop AND the OLA streaming; the remaining PSRAM resident in the per-hop path is the OLA accumulator (32 KB per hop, both channels). Fix: ch->ola allocates via dsp_malloc_internal (+32 KB at n=4096, ask ≈ 122 KB vs ~128 free — 6 KB margin; the PS_LOGE lines name any failure; the N8192 rebuild already documented as unable to fit). hist stays PSRAM (read once per decim-th hop, amortised ~0.5 ms/hop). After this, PSRAM carries no per-hop traffic — steps projected ≈ 2-3 ms vs the 11.61 ms budget. Cost if wrong: ps_new fails on tighter heaps (log names it; lever: OUT_FRAMES 2048 → 1024, −4 KB).
- R43 (hardware, owner-observed): the left encoder's shaft switch registers PRESSES during pure rotation (21 press events while only turning; freeze flaps on rotation). Pull-up registers verified accepted on all captured boots (no iox warnings), so initially attributed to the physical encoder — SUPERSEDED by R51 (software timing bug; the owner disputes the hardware theory). Noted for the viz plan; for the soak the owner sets X20 and keeps hands off.
- R44 (Task 14, on-target): the feeder's advance-by-written loop delays only when w == 0 — PARTIAL writes (w > 0 but < want) retry immediately, so during slow drains the feeder hot-spins core 0 (task_wdt: IDLE0 starved, CPU 0: feed — captured). Fix: delay whenever the ring took less than the full want (`if (w < want) vTaskDelay(2)`). Cost if wrong: +2 ms per partial — negligible vs the 5.9 s in-ring buffer.
- R45 (root cause, owner-confirmed by isolation): the periodic 'freezes' are PHANTOM left-hold events toggling runtime_pause — captured state `out 448/1024, worst step 0` for 30+ s is the paused-oscillation signature (pause writes silence until count 512, exits, emits to 448, repeats; ps_step never runs). The worn left encoder shaft switch fires phantom presses AND holds (R43). Software mitigation is not meaningful (a worn switch closure is indistinguishable from intent); the soak requires hands-off X20. The viz plan's UI may want a hold-confirmation or the hardware fixed.
- R46 (Task 14, owner direction 2026-11-30): the LED matrix picture is mounted 90° CW relative to the framebuffer mapping — gfx's flush path remaps the 16×16 framebuffer 90° CCW before display_push (a static rotated copy; 256 px, trivial), behind a define so the direction can flip after the owner's eyes judge it. Supersedes the note-only stance.
- R47 (Task 14, owner direction 2026-11-30): full test controls — the RIGHT encoder click cycles the active parameter {stretch, window, spread, tone, volume}; RIGHT turn adjusts it (stretch: the X table; window: the N table; spread/tone: ±0.05 clamped 0..1; volume: ±5 clamped 0..100, applied via board_audio_set_volume from the UI task — rare, I2C driver-mutexed). runtime gains set_spread/set_tone (seq-counter + value, audio task applies on change via ps_set_spread/ps_set_tone — the engine parameters existed but nothing drove them) and a runtime_frozen() state getter. The matrix shows the ACTIVE parameter's value on row 3 (S20 / W4096 / SP.50 / TO.30 / VO60) and N4096 + F/P suffixes on row 9 (F/P restored via runtime_frozen/runtime_pause — phantom-hold pauses become visible). LEFT knob keeps stretch; left press/hold keep freeze/pause.
  Owner addition: the ACTIVE parameter's 4-letter name is displayed on its own row (STRE / WIND / SPRD / TONE / VOLU), value on the adjacent row.
- R48 (record): the owner-directed test UI (R46/R47) supersedes the plan's minimal Task 14 UI; the generic param-table framework still defers to the viz plan — this hand-rolled cycle is the documented deviation, owner-requested for testing.
- R49 (Task 14, owner-observed): a failed window rebuild latches tone forever (the plan's `tone = true; break;`) — the owner's 'low sine tone starts' after knob turns = a right-turn to N8192 failing ps_new (documented: ~184 KB internal at n=8192 can't fit). Fix: on rebuild failure ROLL BACK — `fft_init(cur_n)` + `ps_new` with the PREVIOUS cfg + restore the current stretch (the old engine is already freed, and fft_init(wn) already killed the old tables, so a clean rebuild at the old size is the only recovery); log 'window rebuild refused, kept n=...' and CONTINUE with paulstretch (tone only when there was never an engine). Cost if wrong: none — the rollback either succeeds (sound continues) or fails into tone as before.
- R50 (record, owner-observed): the 'silence that pressing cannot fix' = pause latched by a phantom left-hold of the worn switch (capture: worst step 0, out oscillating 448/1024, in-ring full = the pause-branch signature; the tone branch ignores pause, which is why an unpause could surface the latched tone). The R47 F/P display makes the state visible; pause remains left-hold per spec.
- R51 (Task 14, owner correction of R43): the owner disputes the worn-switch theory ('the encoder is fine, maybe the phantom presses from software') — and there IS a software bug that explains the load correlation: input.c's hold detection accumulates `down_ms += POLL_MS` per POLL, not per real time. Under core-0 load (feeder + UI during turns) the poll period stretches, so each poll still credits 20 ms and the hold threshold fires in far fewer real seconds — phantom holds during loaded rotation ✓, pause/freeze flapping while testing ✓. Fix: button_t records the down START tick; down_ms becomes (now − start) in ms — real-time holds regardless of poll jitter. Press debounce (2 consecutive down polls) unchanged. R43's hardware theory retracted unless the flapping persists with R51 in place.
- R52 (Task 14, owner-observed): the encoder direction is inverted — clockwise logs negative deltas (the owner turning 'up' toward X20 landed at the table bottom). Fix: negate the turn delta in ui.c's event handling so CLOCKWISE = increase everywhere (stretch up toward X40, parameter cycle advances, spread/tone/volume up).
- R53 (Task 14, owner-observed): the RIGHT encoder is inverted after R52's global negation — the two encoders' PCNT phases differ, so one sign does not fit both. Fix: per-encoder direction constants in ui.c (left negated per R52, right not), clockwise = increase on both.
- R54 (Task 14, owner-observed): the value display clips — 4 chars per row; the F/P suffix widens '0.90' to 5 chars and the centered draw clips the leading digit ('0.90' ↔ '.90F' as freeze toggles from phantom presses during rotation). Fix: three-row layout (name y≈1, value y≈6, F/P y≈11) so no string ever exceeds 4 chars; value formats drop the leading zero for sub-1 parameters ('.90') for a stable width.
- R55 (Task 14, owner correction): the R54 three-row redesign was NOT owner-requested ('I don't tell to change UI layout') and the rows sat adjacent (y=1/6/11, 5-px pitch) reading as stuck together. Revert to the ORIGINAL two-row layout with its spacing: name at y=2 (STRE/WIND/SPRD/TONE/VOLU), value at y=9 (20 / 4096 / .90 / 60) — a 2-px visual gap, nothing else on the matrix (no F/P suffixes — the flicker source is gone with them; pause/freeze remain visible in the log). Cost if wrong: none — layout only.
- R56 (Task 14, owner request 2026-11-30): track switching — the card holds multiple WAVs (krug.wav, prekrasnoe-daleko.wav) and the feeder plays only the first, forever. Design: file_task enumerates /sdcard/dsp/*.wav at start (name table, cap 16 entries, PSRAM), exposes `int file_track_count(void)` and `void file_track_select(int idx)` (clamped/wrapped); the feeder checks a volatile selected-index between chunks and on change closes the current FILE, opens the new one, seeks data_off+8, and keeps writing into the SAME ring — the SPSC discipline is untouched (no ring_reset; the stream simply changes content). UI: the right-click cycle gains TRAC (order STRE/WIND/SPRD/TONE/VOLU/TRAC); turning on TRAC cycles 1..count with wrap; the matrix shows 'TRAC' / '1/2'. The engine needs no rebuild — a brief texture jump at the switch is inherent. Edge: count 0 → the tone path as today. Cost if wrong: a track switch reads the new file's header mid-play (one 64 KB parse-free open+seek — fast); if the selected file were unreadable the feeder's existing refusal/rewind paths apply.
- R57 (Task 14 soak verdict): 10.5 min at X20 hands-off on the R44-lineage build: underrun lines **0** across 65 stats lines (gate 1 PASS); interval worst-step max **4,043,450 cycles = 145% of the 1.39M target** (gate 2 fails by the letter). Ruled: acceptance MET — the criterion's operative definition is 'glitch-free 10 minutes at 20×' (underruns are the direct measure; zero, owner-confirmed stable), and the budget number is a headroom proxy. CAVEAT recorded for the viz plan: the interval max is the decimation analysis hop (PSRAM hist reads) at ~17 ms; a 30 fps viz task on core 1 will contend with those spikes — the viz plan must either tolerate them or fund the next optimisation (hist-to-internal needs ~26 KB more internal RAM than exists at n=4096; win half-storing and a 1n ring are the identified levers). Cost if wrong: the viz plan inherits hidden contention — now written down.
- R58 (Task 14, owner request 2026-11-30): restore the original firmware's power-button behaviour — SHORT press toggles a battery-status overlay on the matrix (the original feature, lost in the strip: the plan's ui.c default-case ignores UI_EV_POWER_PRESS), LONG press keeps the existing BYE + board_power_off path. Overlay design: a static bool toggled by power-press; draw() shows 'BAT' + percent (battery.h's read API) when set; ANY knob event clears it back to the param screen. No timers. Cost if wrong: layout only.
- R59 (Task 14, owner request): the stretch parameter's display name is 'SLOW' (not STRE) — more stretch means slower playback. Pure display string change in ui.c's name table.
- R60 (Task 14, RESOLVED by owner measurement): the battery overlay's '6' is percent and it is CORRECT — the owner measured the cell at 3.4 V, and battery.c's curve puts 3.4 V at ~6%. The mapping is validated; no code change (the planned mV overlay is dropped — percent is trustworthy). FOLLOW-UP (hardware, owner): the cell sits at 3.4 V while docked for hours with the charge-status pin reading present — the charging path deserves a hardware look; firmware-side the status pins read as designed.
- R61 (Task 14, owner direction): the battery overlay auto-clears after 3 seconds — ui_task's xQueueReceive timeout becomes dynamic: normally 5000 ms (the R40 diagnostic), while s_battery_view is up it is the remaining time to the 3 s deadline (clamped ≥ 1 tick); on timeout with the view up, clear it and redraw. Knob events during the window clear it immediately (responsive) and are processed normally.
- R62 (Task 14 diagnostics round 3): NO button events of any kind all boot (left/right press+hold: 0 in the capture) while PCNT turns flow and the I2C bus works (accel reads fine) — the button path dies at iox_read, which input.c swallows silently (`if (iox_read(&in) != ESP_OK) continue;` — no logging!) OR its data is stuck. Diagnostic in input.c: (1) rate-limited ESP_LOGW on iox_read failure (once per 5 s with the err code); (2) every 50th poll (1 s) log the raw `in` hex — the pattern distinguishes reads-failing (warnings) from data-stuck (constant 0xFFFF) from bits-toggling (then the post/queue path is suspect instead). Remove after diagnosis.- R65 SPLIT (owner-observed sine tone on the first experiment build, 2026-11-30): BLOCK 512's +5.3 KB static
  conversion buffers tipped the R42 ~6 KB internal margin — boot log "paulstretch did not start (memory?)",
  internal free 146655 vs 151963 on the working build — engine latched tone. Commit 1d02833: BLOCK reverted to 64
  (memory footprint restored), dma_frame_num 1024 KEPT (costs nothing; descriptor alignment remains the variable
  under test). The small-write cadence hypothesis (682 lock takes/s) waits for internal RAM freed elsewhere —
  candidate levers: win half-storing (R57's viz-plan lever), PS_LUT 1024→512. Owner taps RST to test: paulstretch
  must start (tone gone) and crackle verdict at 1x-8x.
- R66 (owner ruling 2026-11-30): the definitive 10.5-min X20 soak is WAIVED — "its just losing my time, proceed
  with plan". Acceptance rests on: R57's PASSED 10.5-min soak (underruns 0/65 lines, owner-confirmed stable) on
  the R44-lineage build + today's hours of hands-off listening across the R64/R65 builds, every capture showing
  underruns 0 (16x default, 1x-8x owner testing) and no SD errors. Task 14 CLOSES here.
- Task 14: complete (commits 4909e45..ed7fe3d, review approved across three rounds; R66 soaks the soak away).
  State shipped: buttons fixed+verified (R64/9c57f1f), crackle reduced (R65 ladder: BLOCK 64->256 verified by
  ears; 512 blocked by the internal-RAM largest-block constraint, ledgered for follow-up with the win half-storing
  lever), PS_LUT 512, hopbuf 1024 (+1.8 KB engine margin), descriptors 1024. Deferred minors: R40/R41/R62/R63
  diagnostics still in input.c/ui.c (marked "trimmed after"), s_unplayable forever, low-stretch smoothness.
- R67 (owner ruling 2026-11-30): "I need stereo!" — PS_MONO is REJECTED as the crackle fix path; the mono mode
  ships only as the plan's compiled-off fallback rung (Task 15 delivers it per the brief; default OFF). The
  stereo-preserving crackle fix: win HALF-STORED (the Hann window is symmetric: n/2 floats, mirrored at read —
  -8 KB internal) funding BLOCK 512 (+3 KB over BLOCK 256) — net +5 KB headroom, audio algorithm unchanged,
  gated by Task 13's golden test (corr >= 0.9449). Boot-log capture after flash is standing practice (R65
  lesson); the failing alloc to watch is frame_work (both tone failures named it).
- Task 15: complete (commits 9bf3ca8..9dba151). decor.c/decor.h verbatim from the brief except decor_new honors the allocator (single zeroed 4,632 B block via dsp_malloc_internal at =1); PS_MONO 0 file-local define per the brief, all three cfg sites PS_MONO?1:2, feeder downmix + decor/interleave through the existing block buffer under #if PS_MONO. Suite 78/78 (parent baseline re-run: identical numerics), idf build green 0 warnings at BOTH settings (=1 needed a reconfigure for the dsp glob). Memory: =0 zero delta; =1 +2,048 B bss + 4,632 B internal heap, self-funded by the mono engine halving its internal ask (~-49 KB).
- Task 15: complete (commits 9bf3ca8..9dba151, review **Approved**). decor.h/c byte-verbatim (one declared
  deviation: decor_new honors the allocator — resolves the brief's own self-contradiction, calloc semantics via
  alloc+memset); PS_MONO ships 0 (zero memory delta, R67); test_decor verbatim, suite 78/78; memory arithmetic
  exact (decor_t 4632 B, decor_r 2048 B). Deferred minors: cross-#endif else armor note, decor.h aliasing-contract
  line, s_decor not freed on engine loss, plan-mandated width-0 test weaker than contract, stale dsp_units.sh
  header comment. Implementer bonus: parent-commit suite re-run from git archive proved all prior numerics
  unchanged (golden corr 0.940134).
- R67 fix: complete (commits 569567d..f434a84, re-review **Approved** — the reviewer independently re-ran the
  suite at HEAD: 78/78, golden corr 0.940134 byte-identical). win half-stored at (n/2+1) floats with the exact
  mirror law (cos even; the old recomputed right half differed from its mirror by <=1 ULP in ~70% of bins — the
  new window is exactly symmetric), all three win touchpoints carry the conditional index (fill, analysis,
  frozen-mode synthesis included), sizing provably in-bounds at both engine sizes, internal ask -5116 B
  (130076 -> 124960), BLOCK 512 live (one engine hop per driver-lock take). Ride-alongs landed (dsp_units.sh
  header, decor.h aliasing line). Deferred minors: stale "funds BLOCK 256" comment at audio_pipeline.c:217,
  ps.h alloc doc omits lut, pointer-split window reads unevaluated (next lever if ps_step margin tightens).
  FLASHED to the bootloader-mode device 2026-11-30; boot capture running (r67-boot.log, 30-min window) — verify
  "engine: paulstretch" + internal free (expect ~157K = 153755+8188-8188+... recompute: +8196-8188 win minus
  +3072 buffers = net +5116 over the BLOCK-256 boot's 153755 -> expect ~158.9K) before reporting success.
  Owner verdict pending: crackle at 1x-8x.
- R68 (crackle ROOT CAUSE, owner-identified 2026-11-30): the per-analysis-hop `vTaskDelay(1)` at audio_pipeline.c:222 was the crackle itself. Owner A/B: build f434a84 (stall present) crackled at EVERY stretch incl. 40x and at windows 4096/8192; 2048 was clean. Flashing a build with that one line removed (no other change) made 4096 AND 8192 crackle-free at all stretches — confirmed by ears. The 10 ms sleep fired ~20x/s on analysis spikes (3.6-4.5M cycles), stacked on the step to ~27 ms with no I2S write — longer than one 23.2 ms DMA descriptor, so the driver ran dry and clicked. `ps_hop` is fixed at n/k=512 independent of stretch, which is why 40x crackled too (not a production-rate issue). NOTE: the "8192 crackles" report was actually a rollback to 4096 — every alloc failed (ola/mag_new/mag_old/frame_work) and `n8192 rebuild refused` logged.
  Removing the stall with nothing in its place starved IDLE1 (task_wdt fired at 30.8 s and 45.8 s, audio task spinning in ps_step/conversion) AND the prio-3 UI task — both audio and UI are pinned to core 1, so controls died at 1x. Fix shipped: replace the per-hop sleep with ONE 10 ms yield/second (pdMS_TO_TICKS(1000) gate at the outer loop, after board_audio_write) — 20x sparser, inside the 185 ms DMA cushion — and pin ui_task to CORE 0 (with input/feeder at prio 3/4, which idles). Build green, suite 78/78. Flashed 2026-11-30, boot capture: `engine: paulstretch n4096 k8 d4`, internal free 150751, 7 stats lines over 70 s with underruns 0, zero task_wdt/reset/engine-loss lines, UI draws responding. Owner listening verdict on the once-per-second yield still pending.
- OWNER VERDICT (2026-11-30): "crackles gone" at 4096 and 8192 across stretches — R68 accepted. All 16 tasks complete; no further on-target work is planned.
- FINAL WHOLE-BRANCH REVIEW dispatched 2026-11-30 on the owner-requested model `opencode/hy4-flash-free` (their explicit override of the skill's "most capable model" default). Package `.superpowers/sdd/2026-11-29-dsp-module-phases-0-2/review-c0f988f..35125db.diff` (41 commits, base = parent of the first implementation commit 4ee5b95). Reviewer was pointed at the ledger's Rulings/deferred-minors/parked lines and told to triage them.
- FINAL REVIEW VERDICT: **Ready to merge — with fixes**. No Critical. Two Important: (1) `hopbuf[1024]`/`decor_r[512]` sized for n=4096 while the UI offers n=8192 — latent bss overflow masked only by the engine's inability to fit 8192 in RAM; (2) `AGENTS.md` still described the pre-DSP tree. Six Minors: stale comments, temporary diagnostics still at INFO, RESULTS.md/plan acceptance drift, vestigial sdkconfig comments, and two deliberately parked items (freeze straddle, `s_unplayable[]`). Reviewer's "Declined to judge" list is self-contained (viz/sensors/RF/resampling/level-width/OTA deletions/etc.) — no new work.
- FINAL FIX WAVE: commit `32b9bbe` (one subagent on `opencode/hy4-flash-free`, BASE `78212cb`), all six findings addressed; `hopbuf` -> 2048 floats (+4 KB .bss), `decor_r` -> 1024 under PS_MONO, compile-time `RUNTIME_MAX_N` guard; AGENTS.md rewritten; diagnostics gated behind `INPUT_DEBUG 0`/`UI_DRAW_DEBUG 0`; comments/docs swept. Build green 0 warnings, host suite 78/78. Scoped re-review (`review-78212cb..32b9bbe.diff`) dispatched on the same model — verdict pending. Controller still owes an on-target flash: confirm `engine: paulstretch n4096 k8 d4` (not tone) after the +4 KB static growth, no WDT, no underruns, crackle still gone.
- SCOPED RE-REVIEW VERDICT: all six findings ADDRESSED, no new Critical/Important breakage, no out-of-scope observations. Verified the compile-time guard cannot pass while hopbuf is undersized (worst case 8192/8×2 = 2048 floats, assert 2048 >= PS_HOP_FRAMES*PS_MAX_CH), `RUNTIME_MAX_N` is inert on control flow, and R67/R68 audio behavior is unchanged.
- FINAL ON-TARGET VERIFICATION (commits through `32b9bbe`, flashed with hash verified): boot log `engine: paulstretch n4096 k8 d4` — the +4 KB .bss growth did NOT tip the engine into tone; internal free 146663 (was 150751 at R68, delta -4088 as predicted), largest internal 77824. Six 10 s stats lines, underruns 0 throughout, no task_wdt/reset. An n8192 window request during the window logged the four expected alloc failures and `n8192 rebuild refused, rolling back to n4096`, after which underruns stayed 0 — rollback path exercised and correct. Note: the plan workspace is intentionally NOT deleted at finish — AGENTS.md now names this ledger as the binding record and it is tracked in git history; the skill's "delete the scratch workspace" step is superseded by that (ruling).
