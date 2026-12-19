# P4X NES Emulator

[日本語 (README.ja.md)](./README.ja.md)

A native **60 fps NES emulator** for **M5Stack CoreP4X** (ESP32-P4NRW32X rev v3.2) paired with **Faces1 / Faces2 / Faces3 Bottom** and the **Faces Gameboy** controller, built on **ESP-IDF v5.5**, **M5Unified / M5GFX**, and the **puNES** emulation core.

## Features

- **Full-Speed Dual-Core Emulation (60 fps)**:
  - **Core 0**: the puNES CPU, PPU, APU and mapper emulation, alone on its core. An event scheduler lets the PPU and APU run behind the CPU and catch up only when the CPU can notice them; the output is identical to the cycle-by-cycle original.
  - **Core 1**: display output into the ST7102 480×480 MIPI-DSI RGB565 framebuffer (strip-wise scaling in internal RAM plus DMA copies), 22,050 Hz ES8311 I2S audio with rate control, VRC7 FM synthesis, UI, microSD and USB.
- **puNES Core**:
  - All 417 iNES / NES 2.0 mapper numbers of puNES; the common mappers run at 60 fps.
  - Expansion audio (VRC6, VRC7, FME7, MMC5, N163 and others) and bad-header correction from the puNES database.
  - PAL and Dendy games run with NTSC timing.
  - Light gun, paddle, mouse, keyboards, VS System coins and similar devices are emulated, but have no controls on this device.
- **Faces1 / Faces2 / Faces3 Bottom + Faces Gameboy Support**:
  - Switchable directly from the top-right `[FACES1]` / `[FACES2]` / `[FACES3]` button on the main menu (or `SELECT`), persisted to microSD.
  - **FACES1**: INT-driven (`GPIO39` = M5-Bus pin 21) reads on `I2C0 0x08` + gentle 100 ms fallback sync.
  - **FACES2**: INT-driven (`GPIO39`) + 100 ms sync poll.
  - **FACES3**: INT-independent 25 ms (40 Hz) polling.
  - Automatically unifies the shared internal I2C bus (CST3530 touch, M5PM1, M5IOE1, ES8311, Faces Gameboy) at 100 kHz and powers `3V3_L3B` (`M5IOE1 PYG12`) via `M5.getIOExpander(0)`.
- **Directory-Aware microSD ROM Browser**:
  - Reflects the exact folder hierarchy on a FAT32 microSD card (supports long filenames & UTF-8).
  - Operates seamlessly with both **Faces Gameboy** and **touch** (tap to open/launch, drag to scroll).
- **In-Game Touch Overlay Menu**:
  - Tap the screen during gameplay (or top-center `MENU` pill when Virtual Pad is enabled, or hold `SELECT + START` for 0.7 s) to pause and open the overlay menu:
    - **Resume Game** / **Reset NES** / **Exit to ROM Menu**
    - **Save State / Load State** (4 slots per ROM, stored on microSD) + automatic battery-backed SRAM `.sav` persistence
    - **DIP Switches** (only for games that have them, from the puNES DIP switch list; saved per game on microSD, applied on the next `Reset NES`)
    - **Display Scaling**: `1x Pixel` (256×240), `Aspect Fit` (480×450), `Full 480x480`
    - **Volume** (0–100%) & **Brightness** (10–100%)
    - **FPS Overlay** (`ON` / `OFF`)
    - **Multi-Touch Virtual Pad** (`ON` / `OFF`, up to 5-point CST3530 multi-touch)
- **USB-A Gamepad Support (Hot-Plug)**:
  - Plug a USB gamepad directly into CoreP4X's **USB-A** host port (`M5IOE1 PYG2` 5V VBUS enabled automatically).
  - Supports generic **USB HID gamepads** (DragonRise, Buffalo, 8BitDo D-Input, DualShock 4, Switch Pro), **XInput** (Xbox 360 / 8BitDo X-Input), and **USB HID Boot Keyboards** (`Arrows`, `X`=A, `Z`=B, `Enter`=START, `Tab/RShift`=SELECT).
  - Displays a `[USB]` badge in the ROM browser header when connected; inputs are seamlessly combined with Faces Gameboy and Touch.
- **Built-In Playable NES Demo (`POKER SHOOTEM`)**:
  - `roms/poker_shootem.nes` (Mapper 4 / MMC3) is embedded directly into the firmware and listed as `[DEMO] POKER SHOOTEM.nes` even without a microSD card inserted.

---

## Hardware Requirements

- **M5Stack CoreP4X** (`ESP32-P4NRW32X` rev v3.2, 16 MiB Flash, 32 MiB PSRAM, 480×480 ST7102 MIPI-DSI touch LCD, ES8311 audio)
- **Faces1 Bottom**, **Faces2 Bottom**, or **Faces3 Bottom** + **Faces Gameboy** panel (optional; playable via touch virtual pad without Faces attached)
- **FAT32 microSD card** (optional for built-in demo, required for external `.nes` ROMs and saves)

### CoreP4X Pin Summary

| Subsystem | Interface / Pins |
|---|---|
| Internal I2C (`I2C0`) | `SDA = GPIO11`, `SCL = GPIO9` (100 kHz, shared with M5-Bus pins 17/18) |
| Faces Gameboy | `I2C0 0x08` (active-low 1-byte bitmask), `INT = GPIO39` (M5-Bus pin 21) |
| microSD (SPI2) | `CS = GPIO50`, `MOSI = GPIO7`, `MISO = GPIO8`, `CLK = GPIO10` |
| `3V3_L3B` & USB-A VBUS | `M5IOE1 (0x4F) PYG12` (`3V3_L3B`: microSD & M5-Bus pin 12), `PYG2` (USB-A Host 5V VBUS) |
| USB-A Host | ESP32-P4 High-Speed USB Host (`usb/usb_host.h`, HID Gamepad / XInput / Keyboard) |
| Audio (`I2S0`) | ES8311 DAC (`0x18`) + AW8737A Amp via `M5.Speaker` |

---

## Build & Flash

### Prerequisites

- **ESP-IDF `v5.5.3` or later** (`release/v5.5` recommended for ESP32-P4 rev v3.2 and `esptool >= 4.12`)
- `M5Unified` and `M5GFX` are fetched automatically via `main/idf_component.yml`

### Commands

```sh
source /path/to/esp-idf/export.sh
idf.py set-target esp32p4
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

---

## Controls

### ROM Browser
- **Faces Gameboy**: `Up / Down` move cursor, `Left / Right` page jump, `A / START` open folder or launch ROM, `B` parent folder, `SELECT` cycle `FACES1 / FACES2 / FACES3`
- **Touch**: Tap item to open/launch, vertical drag to scroll, `< UP` for parent folder, top-right `[FACES1/2/3]` badge to switch Bottom protocol

### In-Game
- **Faces Gameboy**: Standard NES mapping (`D-Pad`, `A`, `B`, `SELECT`, `START`); hold `SELECT + START` (0.7 s) to open the emulator menu
- **Touch**:
  - When **Touch Pad = OFF**: Tap anywhere on screen to open the emulator menu
  - When **Touch Pad = ON**: Multi-touch virtual D-Pad / `A` / `B` / `SEL` / `START`; tap top-center `MENU` pill to open the emulator menu

---

## microSD Layout

Place `.nes` ROM files anywhere on a FAT32 microSD card (if `/nes` or `/NES` exists, the browser opens there by default). Compressed ROMs (`.zip`, `.7z`, `.gz`) are opened directly: the first file in the archive whose name ends in `.nes` is loaded. Emulator data is stored separately without cluttering your ROM folders:

```text
/sdcard/
├── nes/                        # Your .nes ROMs (arbitrary nested subdirectories supported)
└── .p4x-nes/
    ├── config.ini              # Persisted settings (volume, brightness, scaling, Faces1-3, last dir)
    ├── saves/<rom>_<hash>.sav  # Battery-backed SRAM saves
    ├── states/<rom>_<hash>.ss0 # Save state slots 0..3 (P4XS format, with checksum)
    └── dip/<PRG CRC32>.ini     # DIP switch settings, one file per game
```

---

## Development & Testing

### Host Unit Tests

Run the host-side unit tests for `FacesGameboyState`, `NesScaler` (including 180° rotation and palette mirroring), `RomBrowser` helpers, `VirtualPad`, the DIP switch definitions, save files and compressed ROMs:

```sh
tests/run_host_tests.sh
```

Tests of the puNES core (mixer, input devices, save states, demo ROM reference, mappers, and random programs that compare the fast path with the cycle-by-cycle path):

```sh
tests/run_core_tests.sh        # common mappers only
tests/run_core_tests.sh full   # all mapper numbers, with ASan and UBSan
```

`CONFIG_P4X_PERF_LOG` (menuconfig, `P4X NES`) prints a performance line every 600 frames.

---

## Project Structure

```text
p4x-nes/
├── CMakeLists.txt
├── sdkconfig.defaults          # ESP32-P4 rev v3.2, 32MB PSRAM, 16MB Flash, FATFS UTF-8
├── partitions.csv              # 8MB factory app partition
├── main/
│   ├── main.cpp                # Top-level state machine (Browser / Playing / PauseMenu)
│   ├── hw/                     # BoardP4X, FacesGameboy (Faces1/2/3), UsbGamepad (USB-A), AudioOut
│   ├── emu/                    # NesRunner (dual-core), NesScaler, DIP switches, save files, archives
│   ├── data/dip.cfg            # DIP switch definitions from puNES
│   └── ui/                     # RomBrowser, PauseMenu, VirtualPad, AppConfig
├── components/punes_core/      # puNES NES core, ported to ESP32-P4 / ESP-IDF v5.5
├── components/lzma_sdk/        # 7z decoder from the LZMA SDK (public domain)
├── roms/poker_shootem.nes      # Embedded playable demo NES ROM (Mapper 4 / MMC3)
├── tests/                      # Host unit tests and core tests
└── LICENSE                     # GPLv2 license
```

---

## Credits & License

- **P4X NES Emulator** (`main/`, `tests/`): Copyright (c) 2026 TTT, licensed under **GPLv2** (see [LICENSE](./LICENSE)).
- **puNES** (`components/punes_core/`, `main/data/dip.cfg`): Copyright (c) 2010–2026 Fabio Cavallo (aka FHorse), licensed under **GPLv2 or later** (see `components/punes_core/COPYING` and `AUTHORS`). `components/punes_core/upstream/` and `main/data/dip.cfg` are quoted from puNES, with its original comments and names. Included third-party parts keep their own licenses: `blip_buf` (LGPLv2.1), `emu2413` (MIT), and the BSD-3-Clause files `hc55516` and `pic16c5x`.
- **Palette**: generated with `nes_ntsc` 0.2.2 by Shay Green (LGPLv2.1), as puNES does by default.
- **LZMA SDK** (`components/lzma_sdk/`, 7z decoder): Igor Pavlov, **public domain**.
- **M5Unified / M5GFX**: Provided by M5Stack.
- **ESP-IDF**: Provided by Espressif Systems.
