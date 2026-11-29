# AGENTS.md — yotwo

Operational notes for working in this repository. The user-facing documentation
is in `README.md` and `docs/`; this file is for agents and maintainers.

## What this project is

- `yotwo` is custom firmware for the **Yoto Player Gen 2** (full-size player
  with 16×16 LED matrix, two knobs, pogo-pin dock). It turns the player into a
  local **Audiobookshelf** client. It is beta firmware.
- Not the Yoto Mini, not the Gen 3. The Mini has different pins and chips;
  do not apply this repo's hardware map to it.
- Installing means opening the player, soldering five wires, and flashing once
  over serial. After that, updates go over Wi-Fi from the player's web page.

## Current work (2026-11-29): DSP module — read before touching firmware

The firmware is being **replaced** with a generative-audio DSP module (the
audiobook firmware stays in git history). Approved design and a 16-task
implementation plan are committed; **no plan task has been executed yet**:

- Spec: `docs/superpowers/specs/2026-11-29-dsp-module-design.md`
- Plan: `docs/superpowers/plans/2026-11-29-dsp-module-phases-0-2.md`
  (phases 0–2: FFT benchmark gate → stripped skeleton → paulstretch stereo
  from SD; execute with the superpowers subagent-driven-development skill,
  one task per implementer subagent, review after each; commit straight to
  `main` — the owner chose that explicitly)
- Execution state lives in `.superpowers/sdd/progress.md` (git-ignored
  scratch; entries look like `Task N: complete (commits <base>..<head>)`).
  If it is missing, `git log` plus the plan's checkboxes are the truth.

**Environment split** (plan Task 0 sets up the WSL side):

- Builds, host tests, `python3`/numpy, simulator: **WSL Ubuntu clone at
  `~/yotwo`**, ESP-IDF **v5.5.6** per `docs/building.md` (owner moved the
  plan's v5.5.2 pin to the latest v5.5 patch — its toolchain was already on
  the machine).
- Git and the hardware side: the **Windows checkout** (`C:\Users\schra\Developer\yotwo`)
  — flashing and serial capture on **COM11** with manual bootloader mode
  (the physical EN/RST steps need a human). Build artifacts cross over via
  `cp build/yotwo.bin /mnt/c/Users/schra/Developer/yotwo/build/`; serial
  capture is `python -m serial.tools.miniterm COM11 115200` from Git Bash.

When plan Task 3 executes, `firmware/main/abspresso/` is deleted on purpose —
the "GENERATED, do not edit" invariant below dies with the audiobook
firmware. Until Task 3 runs, the invariant still applies to the untouched
tree.

## Repository layout

```
firmware/main/
  main.c             start-up and main loop
  hardware/          board layer; pins.h is the authoritative pin map
  ui/                two-knob UI; ui_core.c is hardware-free (used by simulator)
  web/               web page and OTA
  setup/             Wi-Fi setup portal, Audiobookshelf sign-in, settings
  abspresso/         copied from ABSpresso; GENERATED, do not edit directly
  cards.c, favourites.c, offline.c, cover16.c, names.c
firmware/sdkconfig.defaults, partitions.csv, version.txt
firmware/releases/   RELEASES.md (hashes) and boot/ (bootloader, partition table)
tools/               build, flash, backup, release, test scripts
docs/                README, getting-started, hardware, firmware, building, ...
```

Key invariants:

- `firmware/main/abspresso/` is synced from ABSpresso by
  `tools/sync_abspresso.sh`; local changes live in `local.patch`. To change
  that code, edit it and run `tools/sync_abspresso.sh --update-patch`.
- `firmware/main/hardware/pins.h` plus `docs/hardware.md` are the hardware
  reference. When changing pin/bus config, update both if behaviour changes.
- The UI simulator (`tools/ui_sim/`) runs `ui/ui_core.c` unchanged; keep that
  file free of ESP-IDF dependencies.

## Build and test

- ESP-IDF **v5.5.6**. `tools/idf.sh` loads it from `$IDF_PATH` or
  `~/esp/v5.5.6/esp-idf` and passes arguments to `idf.py`. It deliberately
  refuses `flash` and `erase*` — those go through `tools/flash.sh`.
- Common commands:

  ```sh
  tools/idf.sh build
  tools/idf.sh size
  tools/tests/run_all.sh     # all desktop tests, no hardware needed
  tools/ui_sim/run.sh        # terminal UI simulator
  tools/idf.sh monitor -p PORT --no-reset
  ```

- Tests need a C compiler and `python3`; the simulator may use `node` for one
  extra check. Flashing needs `uv` (provides `uvx`) or `pip install esptool`.

## Release flow

1. Bump `firmware/version.txt` (semver, currently with `-beta`).
2. `tools/idf.sh build`, then `tools/release.sh` (runs tests, archives build).
3. Add the printed row to `firmware/releases/RELEASES.md` and a section to
   `CHANGELOG.md`.
4. Commit, `git tag v<version>`, push branch and tag.
5. `tools/publish_release.sh <version>` creates the GitHub release with the
   OTA app image and the `-cable.zip` bundle.

OTA replaces only the app. Any change to the bootloader or partition table
requires a cable flash. The cable layout writes four regions: bootloader at
`0x1000`, partition table at `0x8000`, blank `ota_data_initial.bin` at
`0x790000`, and the app at `0x10000`. `--first` also erases the old NVS area
(`0x9000` for `0x7000` bytes).

## Hardware and serial rules (read before flashing)

From `docs/getting-started.md` and `docs/hardware.md`:

- The five soldered pins are:
  - **EN** = GPIO 0, boot strap (low at reset = bootloader)
  - **RST** = chip reset / CHIP_PU
  - **TX** = GPIO 1 (U0TXD), **RX** = GPIO 3 (U0RXD), **GND**
  - TX and RX cross over: player TX → adapter RX.
- **Never connect the adapter's 3.3 V or 5 V to the player.** Power the player
  from its dock/USB-C mod, and keep it on charge while flashing: in bootloader
  mode no firmware runs to hold the power latch.
- **No auto-reset wiring on the player.** To enter bootloader mode: hold EN to
  GND, tap RST to GND and release it, then release EN. Use
  `--before no-reset --after no-reset` with esptool unless the adapter itself
  provides a proper DTR/RTS transistor circuit.
- Serial is **115200 baud** only; keep wires short. The board's link is noisy
  and long reads can drop bytes.
- GPIO 12 is the flash-voltage strapping pin and must stay low at reset.
  GPIO 0 and 2 are also strapping pins.
- Partition table: `nvs 0x9000`, `phy_init 0xf000`, `ota_0 0x10000` (3.75 MB),
  `ota_1 0x3D0000`, `otadata 0x790000`, `coredump 0x792000`. Two app slots with
  rollback.
- **Back up before flashing.** Backups contain Wi-Fi credentials and device
  keys; `*backup*.bin` is gitignored. Keep them private. Restore with
  `tools/restore.sh`.

## Local workstation notes (Windows / Git Bash)

- Repo: `C:\Users\schra\Developer\yotwo`. `origin` is the fork
  `https://github.com/schrab/yotwo`; scripts fetch releases from
  `tomekent/yotwo`.
- `esptool` v5.2.0 is installed for `python` (Python 3.13); `uvx` is available
  at `C:\Users\schra\AppData\Local\hermes\bin\uvx`.
- **`python3` is not on PATH**, only `python`. Scripts that call `python3`
  need a temporary shim, e.g. a directory containing a `python3` script that
  execs `python`, prepended to `PATH`. Do not edit repo scripts just for this.
- **COM11** is the FTDI `USB Serial Port` and is the known-good flashing port.
  **COM6** is an ST-Link Virtual COM Port: esptool sync replies arrive
  corrupted (`Invalid head of packet`, duplicated bytes). Do not use it for
  flashing. COM3 is Intel AMT; COM20/21 are Bluetooth.
- The FTDI adapter here exposes DTR/CTS and an ISP (SPI) 2×3 header — **not**
  a UART auto-reset circuit. Manual EN/RST is required. Opening the port can
  reset the chip into normal boot, so re-enter bootloader mode before each new
  esptool process.
- `uvx --from esptool esptool.py` no longer works: the current package
  provides `esptool`/`esptool.exe`, not `esptool.py`. `tools/flash.sh` still
  uses the old name, so it needs a temporary `uvx` wrapper that rewrites the
  argument (or a script fix, if the user wants one).
- A full `--no-stub` 8 MB read took about **59 minutes** at ~19 kbit/s. Run it
  in the background with a long timeout; do not start a second port user.
- Known-good commands on this machine (chip in bootloader mode):

  ```sh
  esptool --chip esp32 --port COM11 --baud 115200 \
      --before no-reset --after no-reset chip-id

  esptool --chip esp32 --port COM11 --baud 115200 \
      --before no-reset --after no-reset --no-stub \
      read-flash 0 0x800000 <backup>.bin
  ```

- Current device state (as of 2026-11-28): chip ESP32-D0WD rev v1.0, MAC
  `4c:11:ae:68:b3:c8`; original firmware backed up to
  `yotwo-backup-4c11ae68b3c8.bin` (SHA-256
  `1758b18048c7e89d9afae46796e20b733cfee2708f75b052d8c8c9ad2eef7c5d`);
  `yotwo 0.5.6-beta` installed and booting, setup AP `Yotwo-B3C9`.

## Working-tree caveat

`tools/backup.sh` was modified locally (esptool flag spellings and
`--no-stub`) during the first flashing session. That is user work: do not
revert or overwrite it without asking. If a script fails with deprecated-flag
warnings or a missing executable, prefer a temporary wrapper over editing
scripts unless the user asks for a permanent fix.
