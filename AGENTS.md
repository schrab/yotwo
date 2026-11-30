# AGENTS.md — yotwo

Operational notes for working in this repository. User-facing docs are in
`README.md` and `docs/`; this file is for agents and maintainers.

## What this project is

- `yotwo` is custom firmware for the **Yoto Player Gen 2** (full-size player,
  16×16 LED matrix, two knobs, pogo-pin dock). Installing means opening the
  player, soldering five wires and flashing once over serial.
- The shipped firmware is a **generative-audio DSP module** (beta): a
  paulstretch time-stretch engine reading WAVs from `/sdcard/dsp/`, with a soft
  tone fallback when no card file is present. The left knob sets stretch
  (press = freeze, hold = pause); the right knob cycles stretch / window /
  spread / tone / volume / track; the power button shows a transient battery
  overlay. Output is stereo through the ES8388 codec at 44.1 kHz.
- Not the Yoto Mini, not the Gen 3 — different pins and chips; do not apply this
  hardware map to them.
- The audiobook/Audiobookshelf firmware (Wi-Fi setup, web page, OTA updates,
  ABSpresso) is gone from the tree; it survives in git history. There is no OTA
  UI now: updates are a serial reflash of the app at `0x10000`.

## Current work (2026-11-30): DSP module shipped — read before touching firmware

- All 16 plan tasks shipped. The owner accepted R68's crackle fix ("crackles
  gone") at windows 4096 and 8192 across stretches. No further on-target work
  is planned; builds and host tests only unless the controller owns the device.
- Spec: `docs/superpowers/specs/2026-11-29-dsp-module-design.md`.
- Plan: `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md` — **history**,
  not a to-do list; its checkboxes are deliberately left as they were.
- Binding record: `.superpowers/sdd/2026-11-29-dsp-module-phases-0-2/progress.md`.
  Read the **Rulings** (R1-R68) before changing firmware: they explain every
  deviation from the dated plan and name the deferred and parked items.
- Commits go straight to `main` (the owner chose that explicitly); no worktree,
  no amend, no merge.
- Deferred to a later viz/sensors/RF plan: the generic param-table framework,
  `level`/`width` params, sensors, RF, resampling, extensible WAV. Parked here:
  the freeze xor-edge/mirror straddle (needs a monotonic press counter, a
  `runtime.h` API change) and `s_unplayable[]`'s retry-storm protection.

## Repository layout

```
firmware/main/
  main.c             start-up: fft selftest, task creation
  dsp/               DSP core: ps (paulstretch), fft/fft_esp, wav, ring, decor,
                     features, file_task, audio_pipeline, runtime, mem
  hardware/          board, iox, display/gfx, battery, power; pins.h is the
                     authoritative pin map
  ui/                two-knob UI and matrix draws (ui.c)
firmware/sdkconfig.defaults, partitions.csv, version.txt
firmware/releases/   RELEASES.md and boot/ (bootloader, partition table)
tools/               idf.sh, flash.sh, backup/restore, release, bench_fft,
                     serial_capture.py, tests/
docs/                README, getting-started, hardware, firmware, building, ...
```

`tools/ui_sim/` and `tools/sync_abspresso.sh` are vestigial (their sources were
deleted by Task 3); do not expect them to run.

Key invariants:

- Host-tested files under `firmware/main/dsp/` must stay free of ESP-IDF headers
  (`ps.c`'s log include is `#ifdef ESP_PLATFORM`) and compile with plain `cc`;
  DSP maths is float-only. The target-only files there are `audio_pipeline.c`,
  `fft_esp.c`, `file_task.c` and `mem.c`.
- `firmware/main/hardware/pins.h` plus `docs/hardware.md` are the hardware
  reference; update both when pin/bus behaviour changes.
- Bootloader, partition table and the backup/restore flow are untouched by DSP
  work. `tools/backup.sh` is user work: never edit or revert it.

## Build and test

- ESP-IDF **v5.5.6**. `tools/idf.sh` loads it from `$IDF_PATH` or
  `~/esp/v5.5.6/esp-idf` and passes arguments to `idf.py`; it refuses
  `flash`/`erase*` on purpose.
- On this Linux machine (`~/Projects/yotwo`): `tools/idf.sh build`,
  `tools/idf.sh size`, `tools/tests/run_all.sh` (78 host checks, no hardware
  or ESP-IDF needed).
- The device is on `/dev/ttyUSB0` here; the controller owns the physical steps.
  The app-only flash command (player in bootloader mode, tap RST afterwards):

  ```sh
  ~/.local/bin/esptool --chip esp32 --port /dev/ttyUSB0 --baud 115200 \
      --before no_reset --after no_reset write_flash 0x10000 firmware/build/yotwo.bin
  ```

- The old WSL/Windows flow (WSL build clone plus
  `C:\Users\schra\Developer\yotwo`, COM11) is obsolete here. If that clone is
  used: **COM11** is the FTDI USB-serial known-good port; **COM6** is an ST-Link
  VCP whose sync replies arrive corrupted ("Invalid head of packet", duplicated
  bytes) — never flash on COM6. COM3 is Intel AMT; COM20/21 are Bluetooth.
  `python3` is not on PATH in Git Bash (only `python`); use a temporary shim,
  do not edit repo scripts for it.
- `tools/release.sh` and `tools/publish_release.sh` are audiobook-era and
  unvalidated for the DSP build; the current flow is the direct app flash above.

## Hardware and serial rules (read before flashing)

From `docs/getting-started.md` and `docs/hardware.md`:

- The five soldered pins: **EN** = GPIO 0 boot strap (low at reset = bootloader),
  **RST** = chip reset / CHIP_PU, **TX** = GPIO 1 (U0TXD), **RX** = GPIO 3
  (U0RXD), **GND**. TX and RX cross over (player TX → adapter RX).
- **Never connect the adapter's 3.3 V or 5 V to the player.** Power from the
  dock/USB-C mod and keep it on charge while flashing: in bootloader mode no
  firmware runs to hold the power latch.
- **No auto-reset wiring.** To enter bootloader mode: hold EN to GND, tap RST to
  GND and release it, then release EN. Use `--before no_reset --after no_reset`
  (esptool spelling is `no-reset` on the Windows 5.2.0 install). Opening the port
  can boot the chip normally — re-enter bootloader mode before each new esptool
  process.
- Serial is **115200 baud** only; keep wires short, the link is noisy and long
  reads can drop bytes.
- GPIO 12 is the flash-voltage strapping pin and must stay low at reset; GPIO 0
  and 2 are also strapping pins.
- Partition table: `nvs 0x9000`, `phy_init 0xf000`, `ota_0 0x10000` (3.75 MB),
  `ota_1 0x3D0000`, `otadata 0x790000`, `coredump 0x792000`. Two app slots with
  rollback — DSP updates currently rewrite only `ota_0` at `0x10000`.
- **Back up before flashing.** Backups contain Wi-Fi credentials and device
  keys; `*backup*.bin` is gitignored, keep them private. Restore with
  `tools/restore.sh`. A full `--no-stub` 8 MB read takes about 59 minutes: run
  it in the background and never share the port with a capture.
- Device identity: ESP32-D0WD rev v1.0, MAC `4c:11:ae:68:b3:c8`; the original
  firmware is backed up as `yotwo-backup-4c11ae68b3c8.bin` (SHA-256
  `1758b18048c7e89d9afae46796e20b733cfee2708f75b052d8c8c9ad2eef7c5d`).
