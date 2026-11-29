# Task 1 Report: Phase 0 — on-target FFT benchmark (`tools/bench_fft/`)

Status: DONE (Steps 1-3 + artifact copy complete; Step 4 flash/capture and Step 5 RESULTS.md/commit left to the controller as instructed).

## What I implemented

- `tools/bench_fft/CMakeLists.txt` — verbatim from the brief.
- `tools/bench_fft/sdkconfig.defaults` — from the brief, with one fix (see below).
- `tools/bench_fft/main/CMakeLists.txt` — verbatim from the brief.
- `tools/bench_fft/main/idf_component.yml` — verbatim from the brief (`espressif/esp-dsp ==1.4.0`).
- `tools/bench_fft/main/main.c` — from the brief, adapted to the installed esp-dsp 1.4.0 API (see below).
- `tools/bench_fft/.gitignore` — added by me (not in the brief's file list; see Concerns).

## esp-dsp signature check result

Installed component: `managed_components/espressif__esp-dsp` version 1.4.0. The brief's note anticipated divergence and there was some:

Actual declarations in `modules/fft/include/dsps_fft2r.h`:

```c
extern float *dsps_fft_w_table_fc32;                       // line 32
esp_err_t dsps_fft2r_init_fc32(float *fft_table_buff, int table_size);   // line 61 — matches brief; NULL allocates internally
esp_err_t dsps_fft2r_fc32_ansi_(float *data, int N, float *w);           // line 94 — 3 args, trailing underscore
esp_err_t dsps_fft2r_fc32_ae32_(float *data, int N, float *w);           // line 95 — 3 args, trailing underscore
#define dsps_fft2r_fc32_ae32(data, N)  dsps_fft2r_fc32_ae32_(data, N, dsps_fft_w_table_fc32)   // line 103
#define dsps_fft2r_fc32_ansi(data, N)  dsps_fft2r_fc32_ansi_(data, N, dsps_fft_w_table_fc32)   // line 107
esp_err_t dsps_bit_rev_fc32_ansi(float *data, int N);                     // line 126 — 2 args, matches brief
```

The brief's `dsps_fft2r_fc32_ae32` / `dsps_fft2r_fc32_ansi` names exist only as **function-like macros**, so they cannot be used as function pointers. First build failed exactly there:

```
main.c:47:39: error: 'dsps_fft2r_fc32_ae32' undeclared (first use in this function); did you mean 'dsps_fft2r_fc32_ae32_'?
main.c:48:39: error: 'dsps_fft2r_fc32_ansi' undeclared (first use in this function); did you mean 'dsps_fft2r_fc32_ansi_'?
```

main.c adaptation (timings unchanged — the timed call is identical to the macro expansion `fn(data, N, dsps_fft_w_table_fc32)`):

- `typedef esp_err_t (*fft_fn)(float *, int, float *);` and a separate 2-arg `bitrev_fn` typedef.
- `time_fn` invokes `fn(data, nc, dsps_fft_w_table_fc32)` + `bitrev(data, nc)`.
- Call sites use the real functions `dsps_fft2r_fc32_ae32_` / `dsps_fft2r_fc32_ansi_`.

Also verified in the installed headers/IDF:
- `esp_cpu_get_cycle_count(void)` exists (esp_hw_support/include/esp_cpu.h line 181) — no change needed.
- `dsps_fft2r_fc32_ae32_enabled == 1` in `dsps_fft2r_platform.h`, so the ae32 kernel is compiled in on esp32.

## sdkconfig.defaults fix (deviation from verbatim brief text)

`CONFIG_DSP_MAX_FFT_SIZE=8192` is dead text: esp-dsp's Kconfig defines DSP_MAX_FFT_SIZE as a `choice` (options 512…32768). The first build's generated sdkconfig silently kept the default 4096 despite the defaults line. Fix: use the choice-member spelling:

```
# DSP_MAX_FFT_SIZE is a Kconfig choice: select the size option, not the value symbol.
CONFIG_DSP_MAX_FFT_SIZE_8192=y
```

After rebuilding with a regenerated sdkconfig: `CONFIG_DSP_MAX_FFT_SIZE_8192=y`, `CONFIG_DSP_MAX_FFT_SIZE=8192`, `CONFIG_DSP_OPTIMIZED=y`, `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y` (line 1090), `CONFIG_COMPILER_OPTIMIZATION_PERF=y` (line 439) all confirmed in `tools/bench_fft/sdkconfig`.

## Build command + result

```
tools/idf.sh -C ../tools/bench_fft build   # run from repo root
```

- First build: failed at main.c compile (macro-vs-function-pointer, above). Component manager fetched esp-dsp 1.4.0 successfully.
- Rebuild after the main.c + sdkconfig.defaults fixes (fresh sdkconfig): **`Project build complete.`** — log `/tmp/bench-build2.log`, tail:

```
[1120/1140] Performing build step for 'bootloader' bootloader project
...
Project build complete. To flash, run:
 idf.py flash
or
 python -m esptool --chip esp32 -b 460800 --before default_reset --after hard_reset write_flash --flash_mode dio --flash_size 2MB --flash_freq 40m 0x1000 ../tools/bench_fft/build/bootloader/bootloader.bin 0x8000 ../tools/bench_fft/build/partition_table/partition-table.bin 0x10000 ../tools/bench_fft/build/bench_fft.bin
```

No compiler warnings for main.c. Rebuild wall time roughly 80 s of compile after ~35 s configure (timestamps 18:34:00 sdkconfig → 18:35:19 bench_fft.bin, +0700).

Artifact: `/home/ubuntu/yotwo/tools/bench_fft/build/bench_fft.bin` (175408 bytes).

## Artifact copy verification

```
$ mkdir -p /mnt/c/Users/schra/Developer/yotwo/tools/bench_fft/build
$ cp tools/bench_fft/build/bench_fft.bin /mnt/c/Users/schra/Developer/yotwo/tools/bench_fft/build/
$ ls -la /mnt/c/Users/schra/Developer/yotwo/tools/bench_fft/build/
-rwxrwxrwx 1 ubuntu ubuntu 175408 Nov 29 18:35 bench_fft.bin
```

Size matches the WSL artifact exactly (175408 bytes). Ready for the Windows-side flash on COM11 (controller/human step).

## Files changed

- Created: `/home/ubuntu/yotwo/tools/bench_fft/CMakeLists.txt`
- Created: `/home/ubuntu/yotwo/tools/bench_fft/sdkconfig.defaults` (with the Kconfig-choice fix)
- Created: `/home/ubuntu/yotwo/tools/bench_fft/main/CMakeLists.txt`
- Created: `/home/ubuntu/yotwo/tools/bench_fft/main/idf_component.yml`
- Created: `/home/ubuntu/yotwo/tools/bench_fft/main/main.c` (with the esp-dsp 1.4.0 signature adaptation)
- Created: `/home/ubuntu/yotwo/tools/bench_fft/.gitignore` (extra, see Concerns)
- Generated, untracked and gitignored: `build/`, `managed_components/`, `sdkconfig`, `dependencies.lock`
- Not created: `RESULTS.md` (Step 5, after log capture). Nothing committed.

## Concerns

1. **`.gitignore` addition (not in the brief's file list).** The brief's Step 5 runs `git add tools/bench_fft`; without an ignore file that would commit `build/`, `managed_components/` (esp-dsp source, ~MBs), `sdkconfig`, and `dependencies.lock`. I mirrored `firmware/.gitignore` (which ignores exactly `build/ managed_components/ sdkconfig sdkconfig.old dependencies.lock build.log`) into `tools/bench_fft/.gitignore`. Now `git status` shows only the six intended source files. If the controller disagrees, delete that one file before Step 5 and add selectively instead.
2. **Two deviations from verbatim brief text**, both verified against the actual installed component and both required to build: (a) main.c function-pointer adaptation described above (anticipated by the brief's own note); (b) the sdkconfig.defaults choice spelling. Task 2 should expect the same 3-arg kernel API (`dsps_fft2r_fc32_ae32_`, w-table pointer) when it writes the paulstretch engine.
3. Minor: `dependencies.lock` is currently gitignored. If the project wants reproducible component versions pinned for the DSP module (not just this bench), the controller may want to track it — firmware/.gitignore's convention says no, so I followed it.

---

## Step 5 fix-report (after controller ran Step 4 flash + capture)

Raw capture `/mnt/c/Users/schra/bench.log` (CRLF, two boot+bench passes) verified against the controller's extraction before transcribing: pass 1 (lines 59-81 after stripping the `I (...) bench:` prefix) matches the extracted numbers line-for-line, including `free internal: 271584`, all three `n=...` lines, all 18 K/D rows, and `bench done`. Boot log confirms `chip revision: v1.0` on both passes. The bootloader banner's `v5.5.2-dirty` is the old bootloader image on flash and is not cited as the toolchain version; the app was built with ESP-IDF v5.5.6 (stated in the RESULTS.md header).

**RESULTS.md** (`/home/ubuntu/yotwo/tools/bench_fft/RESULTS.md`): one-line header (ESP32-D0WD rev v1.0 = slow case, ESP-IDF v5.5.6 + esp-dsp 1.4.0 at 240 MHz), then the verbatim pass-1 result block in a fenced code block (free-internal line, the three n/ae32/ansi lines each followed by its six K/D rows, bench done), then the takeaway line: the spec's gate (stereo < 50% of one core at N=4096 / K=8 / D=4) passes at 30.7%, so **n=4096 / K=8 / decimation D=4 becomes the default**.

**Commit:** `a00fda1` — `Phase 0: on-target FFT benchmark (esp-dsp ae32 vs ansi, stereo CPU estimates)` — 7 files changed, 118 insertions: the five brief project files + `.gitignore` + `RESULTS.md` (no build artifacts, the .gitignore held).

**Push:** `git push origin main` succeeded — `9a8bc4e..a00fda1  main -> main` (origin = https://github.com/schrab/yotwo); `origin/main` verified at `a00fda1`.

No concerns for Task 2: gate numbers (ae32 661/1424/3054 us at nc=1024/2048/4096) are in RESULTS.md and the brief's K/D tables.
