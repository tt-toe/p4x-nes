# AGENTS.md

NES emulator for the M5Stack CoreP4X (ESP32-P4 rev v3.2), built on the puNES core.
This file holds the design and the rules for working on it. Read sections 1 and 2 before any task.
If something is not covered here, stop and ask the user.

---

## 1. Rules

### Frozen areas

| Area | Rule |
|---|---|
| `main/ui/`, `main/main.cpp` | Do not edit. Exceptions: the DIP switch screen in `pause_menu.cpp` / `.hpp`; `isNesFilename()` in `rom_browser.cpp`. |
| `main/emu/nes_scaler.*` | May be optimized, but the output must stay pixel-identical. `testNesScaler` checks this. |
| `main/emu/builtin_roms.hpp` | Do not edit. |
| `main/hw/` | Do not edit, except task cores and priorities (2.1). |
| `main/emu/nes_runner.hpp` | Public methods keep their signature and meaning. Private members may change. |

### Requirements

- R1. **SMP split.** Core 0 runs only the emulation (CPU, PPU, APU timing, mappers). Display, audio output, UI, files and USB run on Core 1. Anything else that can move to Core 1 moves there.
- R2. **Internal SRAM.** Hot code, VRAM, WRAM and the frame buffers live in internal SRAM.
- R3. **No desktop features.** No Qt layer, video filters, rewind, recording, debugger, cheats or similar.
- R4. **All mappers.** All 417 puNES mapper numbers stay. The common mappers (2.6) must reach 60 fps; the others must be correct, speed is best effort.
- R5. **NTSC timing** for all games, also PAL and Dendy ones.
- R6. **Special input devices** (light gun, paddle, mouse, keyboards, VS coins, microphone, barcode) are emulated, but get no menu, setting, touch area or button mapping.
- R7. **DIP switches** are changed from the pause menu and saved on the SD card (2.7).

### Work rules

- While a frame runs on Core 0: no allocation, file I/O, logging or mutex. The only allowed wait is `ring_wait`.
- If a `PUNES_MEM_FAST` allocation fails, log a warning. Never fall back to PSRAM silently.
- One optimization per commit, with before and after numbers in the commit message. Commit only when the user asks.
- puNES is GPLv2 or later. Keep all copyright headers, mark changed upstream files with "p4x-nes", and keep `COPYING` and `AUTHORS`. Keep the separate notices of `blip_buf` (LGPL), `emu2413` (MIT) and the BSD-3-Clause files.
- **Never claim a device result you did not measure.** Without a device, finish the host work, list the exact device steps and expected log lines, and ask the user to run them.
- Device benchmarks must not write to the SD card. Build bench copies of the project in `.bench/` (ignored by git), not in `/tmp`.

---

## 2. Design

### 2.1 Tasks

| Task | Core | Priority | Work |
|---|---|---|---|
| `nes_emu` | 0 | 5 | CPU, PPU, mappers, APU. Nothing else. |
| Speaker (M5Unified) | 1 | 8 | I2S output |
| `nes_apu` | 1 | 7 | Sample FIFO, rate control, VRC7 synthesis, `submitSamples()` |
| main (`app_main`) | 1 | 6 | UI, touch, pads, SD, ROM loading, save files |
| `nes_render` | 1 | 5 | Scaling, overlay, DSI |
| `usb_lib`, `usb_pad` | 1 | 3 | USB gamepad |

- `sdkconfig.defaults` sets `CONFIG_ESP_MAIN_TASK_AFFINITY_CPU1=y`, so driver interrupts land on Core 1. Core 0 has only `nes_emu`, `IDLE0`, `ipc0`, the FreeRTOS tick and the cross-core interrupt.
- `stepFrame(pad)` wakes `nes_emu`, waits for the frame, and paces to `kFramePeriodUs` (16,667 µs).
- Between frames `nes_emu` is idle. Load, reset, save and unload run in the caller's context then, after `syncRender()` and after the VRC7 ring is drained (`coreAudioDrain()`).
- `NesRunner` is split: `nes_runner.cpp` holds tasks, display and audio; `nes_core_punes.cpp` connects the core.

### 2.2 Audio

- 22,050 Hz, 16-bit mono. The blip input clock is 1,786,830 Hz (29,780.5 × 60).
- `nes_emu` puts one frame of samples into a FIFO of 4 frames and never waits. `nes_apu` hands one frame to the speaker whenever `M5.Speaker.isPlaying(0) < 2`, starts with two frames after an underrun, and adjusts the output rate by at most ±1000 ppm (`punes_audio_set_rate_ppm()`) to keep about 2.5 frames buffered.
- The APU and most expansion chips run on Core 0 (`apu_lazy.c` jumps from one output change to the next).
- **VRC7 (mapper 85) runs on Core 1.** With `punes_host_t.ring_wait` set, `opll_write_reg()` logs each write with its tick in the frame into a ring of 1,024 entries (`mixer.c`); frame ends and rate changes go there too. `punes_audio_work()` replays the ring on Core 1 into a second blip buffer, and `punes_audio_mix()` adds that frame to the samples of `punes_audio_render()` and applies the output gain. The output is bit-identical to synthesis on Core 0.
- Speech of mappers 3, 18 and 72 needs WAV files that are never loaded; without them the channel is dropped, so these mappers do not run the APU cycle by cycle.

### 2.3 Event scheduler on Core 0

`tick_hw()` only counts CPU cycles. The PPU, the APU and the mapper's IRQ counter run behind, each with its own distance to the next event. Read `src/punes_sched.h` before changing anything here.

- **An announced event may be too early, but never too late.** An event is an NMI, an IRQ, a DMC fetch, the end of a frame, or anything else the CPU can notice.
- Before the CPU reads or writes a unit, that unit catches up: `ppu_before_read/write()`, `apu_before_read/write()`, `mapper_before_access()`.
- If the PPU and the mapper counter change the same IRQ flag, or the counter watches the PPU, set `ppu_drives_mapper`.
- `ppu_lazy.c` draws whole tiles and falls back to `ppu_dots()` for unusual dots. `$2002` is answered without running the PPU when no flag can have changed. MMC5 ExRAM mode 1 and the RAMBO-1 A12 pattern have dedicated paths.
- `mapper_events.c` has a step and a skip function for every supported IRQ counter.
- `ppu_lazy_init()` decides from the registered callbacks whether a mapper can use the fast path: 272 of the 417 numbers can, including all common mappers. The others run one cycle at a time (`sched.limit == 0`).
- To move a mapper to the fast path, add its counter to `mapper_events.c` and allow its callbacks in `ppu_lazy_init()`. Then run `test_lazy` with at least 50 seeds for that mapper.
- `punes_exact = TRUE` forces the original path. `tests/test_lazy.c` uses it to compare both paths with random programs.

### 2.4 Video and memory

- The PPU writes one byte per pixel (the 6-bit color; emphasis is not shown). Two 256×240 buffers in SRAM are swapped by pointer; if Core 1 is still drawing, the swap is skipped and only the display misses that frame.
- `renderLoop()` scales most rows into two 16-row strips in internal RAM and copies them to the panel buffer by DMA. Rows under an overlay are composed in `out_fb_` (PSRAM) and copied too; they must match `virtual_pad.cpp`.
- The palette (`nes_palette.hpp`) is puNES's default "ntsc" palette, generated with `nes_ntsc`.
- L2 cache 128 KB. Limits in SRAM (`compat/punes_mem.h`): WRAM 32 KiB, CHR pool 64 KiB, hot code 130 KiB (`linker.lf`; about 124 KB used, `cpu.c` built with `-O3`). Larger WRAM or CHR-RAM goes to PSRAM with a warning; CHR-ROM above the pool is read from PSRAM (no bank cache).
- Do not use SPM for data: measured 20 % slower than cached SRAM.
- Place code with `linker.lf`, not scattered `IRAM_ATTR`. Mapper code in SRAM: `MMC1`, `MMC2`, `MMC3`, `MMC4`, `VRC2and4`, `irqA12`, `irql2f`. Add others only with a measurement.

### 2.5 Component layout

```text
components/punes_core/
├── CMakeLists.txt, linker.lf, COPYING, AUTHORS
├── include/punes_core.h     public API; no FreeRTOS, no UI
├── upstream/                files from puNES, same relative paths; changes marked "p4x-nes"
├── compat/                  headers that replace the desktop ones (gui, conf, dipswitch, save_slot, ...)
└── src/
    ├── punes_core.c         load, reset, run one frame, battery data
    ├── ines_mem.c, crc.c    iNES / NES 2.0 parsing from memory
    ├── state.c              save states
    ├── mixer.c              integer mixer, blip output, VRC7 ring
    ├── input_host.c         punes_input_t -> puNES devices
    ├── punes_sched.c, .h    event scheduler, page table for CPU reads
    ├── ppu_lazy.c, apu_lazy.c   fast PPU and APU
    └── mapper_events.c      mapper IRQ counters
```

Do not edit hundreds of mapper files: `compat/` comes first in the include path and provides what they expect. `conf.h` is a constant configuration; `cfg->dipswitch` is the same variable as `dipswitch.value`.

Fixed options: one console (`NES_CHIPS_MAX` 1), no special device connected by default; cheats, overclock, unlimited sprites, duty swap and fast forward off; initial RAM `0x00`, fixed PPU alignment, a PRNG with a constant seed. Not ported: FDS, NSF, UNIF, Game Genie, VS DualSystem (rejected with an error), tape recorder, NES 2.0 XML database.

### 2.6 Public API and input

See `include/punes_core.h`. Points that are easy to get wrong:

- The battery file is read during `punes_load()` (`punes_host_t.battery`), before the mapper starts, because flash carts copy it.
- `punes_audio_render()` must be called after every `punes_run_frame()`.
- `NesRunner` calls `punes_input_defaults()` at load and then changes only `pad[0]`. With the defaults, a game sees exactly one standard pad. Never connect a device from the ROM header or database; the exception is VS System, as in puNES.
- Pad bits (`main/hw/faces_gb.hpp`): Up 0, Down 1, Left 2, Right 3, A 4, B 5, Select 6, Start 7.

Common mappers (must reach 60 fps): 0, 1, 2, 3, 4, 5, 7, 8, 9, 11, 15, 16, 18, 19, 21, 22, 23, 24, 25, 32, 33, 34, 40, 64, 65, 66, 70, 75, 78, 79, 85, 94, 99, 231.

### 2.7 DIP switches

- `main/data/dip.cfg` (from puNES, embedded) is parsed by `main/emu/nes_dip.cpp`, which has no ESP-IDF includes and is tested on the host. Games are matched by PRG-ROM CRC32; the default value is the sum of each setting's default.
- Storage: `/sdcard/.p4x-nes/dip/<PRG CRC32>.ini` with one line `value=0x...`. Invalid bits of a setting fall back to its default; a missing or broken file means defaults. Written with a temporary file and rename when the user leaves the DIP screen.
- The pause menu shows the `DIP Switches` row only if `dipSettingCount() > 0`; otherwise the menu is unchanged (11 rows of 36 px; with 12 rows, 33 px).
- A change applies at once and shows `Reset NES to apply`. The next `softReset()` after a change is a hard reset; battery RAM is kept.

---

## 3. Save data

**Save states** (`.ss0`–`.ss3`): magic `P4XS`, version, ROM CRC32, payload size, payload CRC32, payload.

- In `loadRom()`, state files of that ROM whose magic is not `P4XS` are deleted. Files of other ROMs are never touched.
- Drain the VRC7 ring before saving or loading (`coreAudioDrain()`). The state of a VRC7 game also holds the second blip buffer.
- Load: read the whole file into PSRAM, verify every header field and the CRC, then apply. A failed check leaves the running game unchanged.
- Write to a temporary file and rename it. FATFS rename does not overwrite, so remove the old file first.

**Battery saves** (`.sav`): **must stay compatible; never delete them.**

- Raw format: PRG-NVRAM, CHR-NVRAM, then mapper data from `extcl_battery_io`. A shorter file loads what exists.
- Written when the ROM is unloaded, only if the data changed. No autosave.

**Compressed ROMs:** `NesRunner::loadRom()` unpacks `.gz`, `.zip` and `.7z` (recognized by signature) with `main/emu/rom_archive.cpp`; zip and 7z take the first `.nes` file. 7z uses `components/lzma_sdk/`. Save files are named after the archive's path.

---

## 4. Build and test

```sh
. "$IDF_PATH/export.sh"     # ESP-IDF 5.5.x
idf.py build
```

- Put settings in `sdkconfig.defaults`. `sdkconfig` is not tracked, and an existing one does **not** pick up changed defaults; to test defaults, build in a new directory: `idf.py -B build_test -D SDKCONFIG=build_test/sdkconfig build`.
- `CONFIG_P4X_PERF_LOG=y` prints a `PERF` line every 600 frames: `emu` and `apu` are Core 0 averages without waiting, `p99` and `max` per frame; `submit` is time in the speaker call, `synth` the VRC7 replay on Core 1; `busy` Core 1 render time, `dma` the wait for display copies; `skipped` frames not displayed; `audio level` samples buffered, `ppm` the rate correction, `under` speaker underruns (one at each ROM start is normal), `drop` sound frames that did not fit, `ring waits` Core 0 waits for the VRC7 ring. Ignore the first line after loading a ROM.

Host tests, after every change:

- Front end: `tests/run_host_tests.sh`.
- Core: `tests/run_core_tests.sh`; `tests/run_core_tests.sh full` (about 5 minutes) after touching anything that mappers share. It checks the mixer, input devices, save states, the demo ROM against `tests/reference/`, all mappers, and random programs on the fast and the original path, with ASan and UBSan. After a scheduler or fast-path change, also run `tests/build/core/fast/test_lazy 0 600 60 30`. Rewrite the reference only for an intended change of output.
- `tests/build/core/fast/test_core <rom> <frames> [--state] [--split | --thread] [--pcm file]` prints per-frame checksums; `--thread` replays the VRC7 ring in a second thread.

---

## 5. Targets and open items

| Item | Target |
|---|---|
| Core 0 time, common mappers | average ≤ 13.3 ms, p99 ≤ 16.0 ms (60 fps) |
| Core 1 total load | ≤ 85 % |
| Skipped display frames | < 1 % |
| Audio dropouts in 30 minutes | 0 |
| Ring-full waits | 0 |
| Minimum free internal RAM | ≥ 48 KiB |

Open items:

- Mapper 64: the RAMBO-1 counter sees two A12 edges per line, so the PPU still catches up often.
- Mapper 32 and CPU-heavy programs in general: the CPU interpreter is the limit.
- Not done, by decision: moving the APU and the other expansion chips to Core 1, and PPU pixel output on Core 1.
- VS games with an RP2C04 PPU show wrong colors (not translated). Color emphasis is not shown.
