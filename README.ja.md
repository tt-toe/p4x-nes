# P4X NES Emulator

[English (README.md)](./README.md)

**M5Stack CoreP4X**（ESP32-P4NRW32X rev v3.2）と **Faces1 / Faces2 / Faces3 Bottom**、および **Faces Gameboy** コントローラーを組み合わせた環境で動作する、ネイティブ **60 fps NES エミュレータ** です。**ESP-IDF v5.5**、**M5Unified / M5GFX**、エミュレーションコア **puNES** で構築しています。

## 主な機能

- **デュアルコア 60 fps フルスピード動作**:
  - **Core 0**: puNES の CPU・PPU・APU・マッパーのエミュレーションだけを実行。イベントスケジューラにより PPU と APU は CPU の後から必要なときだけ追いつき、出力はサイクル単位で動く元の puNES と一致します。
  - **Core 1**: ST7102 480×480 MIPI-DSI RGB565 フレームバッファへの表示（内部 RAM での帯状スケーリング＋DMA 転送）、ES8311 I2S 音声出力（22,050 Hz、レート制御付き）、VRC7 FM 音源の合成、UI、microSD、USB。
- **puNES コア**:
  - puNES の全 417 iNES / NES 2.0 マッパー番号に対応。一般的なマッパーは 60 fps で動作。
  - 拡張音源（VRC6、VRC7、FME7、MMC5、N163 など）と、puNES のデータベースによるヘッダー補正。
  - PAL・Dendy 用のゲームも NTSC のタイミングで動作。
  - 光線銃、パドル、マウス、キーボード、VS System のコインなどはエミュレートしますが、この機器では操作手段はありません。
- **Faces1 / Faces2 / Faces3 Bottom + Faces Gameboy 対応**:
  - メインメニュー右上の `[FACES1]` / `[FACES2]` / `[FACES3]` ボタン（タッチまたは `SELECT`）からいつでも切替可能（設定は microSD に自動保存）。
  - **FACES1**: INT 駆動（`GPIO39` = M5-Bus pin 21）による `I2C0 0x08` 読み出し＋100 ms フォールバック同期。
  - **FACES2**: INT 駆動（`GPIO39`）＋100 ms 同期ポーリング。
  - **FACES3**: INT 非依存の 25 ms（40 Hz）ポーリング。
  - 共有内部 I2C バス（CST3530 タッチ・M5PM1・M5IOE1・ES8311・Faces Gameboy）を 100 kHz に統一し、`M5.getIOExpander(0)` 経由で `3V3_L3B`（`M5IOE1 PYG12`）電源レールを安定制御。
- **microSD ディレクトリ階層反映 ROM ブラウザ**:
  - FAT32 microSD カード上のフォルダ階層をそのまま表示（長いファイル名・UTF-8 対応）。
  - **Faces Gameboy** と **タッチ操作**（タップ選択・ドラッグスクロール）の両方に完全対応。
- **ゲーム中タッチオーバーレイメニュー**:
  - プレイ中に画面をタップ（仮想パッド ON 時は上部中央の `MENU` タブ、または `SELECT + START` 0.7 秒長押し）して一時停止メニューを表示：
    - **Resume Game**（再開） / **Reset NES**（リセット） / **Exit to ROM Menu**（ROM 選択へ戻る）
    - **Save State / Load State**（ROM ごとに 4 スロット、microSD 保存）＋電池バックアップ SRAM（`.sav`）自動保存
    - **DIP Switches**（DIP スイッチのあるゲームだけ。puNES の DIP スイッチ定義を使用。ゲームごとに microSD へ保存し、次の `Reset NES` で反映）
    - **Display**: `1x Pixel`（256×240 等倍）、`Aspect Fit`（480×450 比率維持）、`Full 480x480`（全画面）
    - **Volume**（音量 0〜100%）＆ **Brightness**（画面輝度 10〜100%）
    - **FPS Overlay**（FPS 表示 ON / OFF）
    - **Touch Pad**（CST3530 最大 5 点マルチタッチ対応の仮想コントローラー ON / OFF）
- **USB-A ゲームパッド対応（ホットプラグ）**:
  - CoreP4X 本体の **USB-A** ホストポートへ USB ゲームパッドを挿すだけで即座に操作可能（`M5IOE1 PYG2` 5V VBUS 自動給電）。
  - 汎用 **USB HID ゲームパッド**（DragonRise / Buffalo / 8BitDo D-Input / DualShock 4 / Switch Pro 等）、**XInput**（Xbox 360 / 8BitDo X-Input）、**USB HID キーボード**（矢印キー、`X`=A、`Z`=B、`Enter`=START、`Tab/右Shift`=SELECT）に対応。
  - 接続中は ROM ブラウザヘッダーに `[USB]` バッジが表示され、Faces Gameboy・タッチ入力と併用可能。
- **内蔵プレイアブル NES デモ（`POKER SHOOTEM`）**:
  - `roms/poker_shootem.nes`（Mapper 4 / MMC3）をファームウェアに内包しており、microSD カード未挿入時でも `[DEMO] POKER SHOOTEM.nes` としてすぐ遊べます。

---

## ハードウェア要件

- **M5Stack CoreP4X**（`ESP32-P4NRW32X` rev v3.2 / 16 MiB Flash / 32 MiB PSRAM / 480×480 ST7102 MIPI-DSI タッチ液晶 / ES8311 オーディオ）
- **Faces1 Bottom** / **Faces2 Bottom** / **Faces3 Bottom** ＋ **Faces Gameboy**（未接続でも画面上の仮想タッチパッドで操作可能）
- **FAT32 フォーマットの microSD カード**（内蔵デモのみ遊ぶ場合は不要、外部 `.nes` ROM やセーブデータ保存に使用）

### CoreP4X ピン構成概要

| サブシステム | インターフェース / ピン |
|---|---|
| 内部 I2C (`I2C0`) | `SDA = GPIO11`, `SCL = GPIO9`（100 kHz、M5-Bus pin 17/18 と共有） |
| Faces Gameboy | `I2C0 0x08`（Active-Low 1 バイトビットマスク）、`INT = GPIO39`（M5-Bus pin 21） |
| microSD (SPI2) | `CS = GPIO50`, `MOSI = GPIO7`, `MISO = GPIO8`, `CLK = GPIO10` |
| `3V3_L3B` / USB-A VBUS | `M5IOE1 (0x4F) PYG12`（microSD・M5-Bus pin 12 `3V3`）、`PYG2`（USB-A ホスト 5V VBUS 給電） |
| USB-A ホスト | ESP32-P4 High-Speed USB Host（`usb/usb_host.h`、HID ゲームパッド / XInput / キーボード） |
| オーディオ (`I2S0`) | ES8311 DAC (`0x18`) + AW8737A アンプ（`M5.Speaker` 経由） |

---

## ビルド・書き込み

### 必要環境

- **ESP-IDF `v5.5.3` 以降**（ESP32-P4 rev v3.2 および `esptool >= 4.12` 対応のため `release/v5.5` 最新を推奨）
- `M5Unified` と `M5GFX` は `main/idf_component.yml` により自動取得されます

### コマンド

```sh
source /path/to/esp-idf/export.sh
idf.py set-target esp32p4
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

---

## 操作方法

### ROM ブラウザ
- **Faces Gameboy**: `上下` カーソル移動、`左右` ページ送り、`A / START` フォルダ移動・ROM 起動、`B` 親フォルダへ戻る、`SELECT` `FACES1 / FACES2 / FACES3` 切替
- **タッチ**: 項目タップで移動・起動、上下ドラッグでスクロール、左上 `< UP` で親フォルダへ、右上 `[FACES1/2/3]` タップで Bottom プロトコル切替

### ゲーム実行中
- **Faces Gameboy**: 標準 NES ボタン配置（`十字キー`, `A`, `B`, `SELECT`, `START`）。`SELECT + START` の 0.7 秒長押しでメニュー表示
- **タッチ**:
  - **Touch Pad = OFF 時**: 画面の任意の場所をタップしてエミュレータメニュー表示
  - **Touch Pad = ON 時**: マルチタッチ仮想十字キー / `A` / `B` / `SEL` / `START` 操作。上部中央の `MENU` タブタップでメニュー表示

---

## microSD カード構成

FAT32 microSD カードの任意のフォルダに `.nes` ROM を配置してください（`/nes` または `/NES` がある場合は初期ディレクトリとして開きます）。圧縮した ROM（`.zip`、`.7z`、`.gz`）もそのまま読み込めます。アーカイブ内で名前が `.nes` で終わる最初のファイルを使います。セーブデータや設定は `.p4x-nes/` に分離保存されるため、ROM フォルダを汚しません。

```text
/sdcard/
├── nes/                        # .nes ROM ファイル（任意のサブディレクトリ階層に対応）
└── .p4x-nes/
    ├── config.ini              # 設定保存（音量・輝度・スケーリング・Faces1-3・最終ディレクトリ）
    ├── saves/<rom>_<hash>.sav  # 電池バックアップ SRAM セーブ
    ├── states/<rom>_<hash>.ss0 # ステートセーブスロット 0..3（P4XS 形式、チェックサム付き）
    └── dip/<PRG CRC32>.ini     # DIP スイッチ設定（ゲームごとに 1 ファイル）
```

---

## 開発・テスト

### ホスト単体テスト

`FacesGameboyState`、`NesScaler`（180° 回転・パレットミラー含む）、`RomBrowser` ヘルパ、`VirtualPad`、DIP スイッチ定義、セーブファイル、圧縮 ROM の単体テストをホスト PC 上で実行できます：

```sh
tests/run_host_tests.sh
```

puNES コアのテスト（ミキサー、入力デバイス、ステートセーブ、デモ ROM の基準出力、マッパー、高速経路とサイクル単位の経路をランダムなプログラムで比較）は次で実行できます：

```sh
tests/run_core_tests.sh        # 一般的なマッパーのみ
tests/run_core_tests.sh full   # 全マッパー番号、ASan・UBSan 付き
```

`CONFIG_P4X_PERF_LOG`（menuconfig の `P4X NES`）を有効にすると、600 フレームごとに性能の記録を出力します。

---

## ディレクトリ構成

```text
p4x-nes/
├── CMakeLists.txt
├── sdkconfig.defaults          # ESP32-P4 rev v3.2, 32MB PSRAM, 16MB Flash, FATFS UTF-8
├── partitions.csv              # 8MB factory アプリパーティション
├── main/
│   ├── main.cpp                # ステートマシン（ROMブラウザ / プレイ / ポーズメニュー）
│   ├── hw/                     # BoardP4X, FacesGameboy (Faces1/2/3), UsbGamepad (USB-A), AudioOut
│   ├── emu/                    # NesRunner (デュアルコア), NesScaler, DIP スイッチ, セーブファイル, 圧縮 ROM
│   ├── data/dip.cfg            # puNES の DIP スイッチ定義
│   └── ui/                     # RomBrowser, PauseMenu, VirtualPad, AppConfig
├── components/punes_core/      # puNES NES コア（ESP32-P4 / ESP-IDF v5.5 向けに移植）
├── components/lzma_sdk/        # LZMA SDK の 7z デコーダ（パブリックドメイン）
├── roms/poker_shootem.nes      # 内蔵プレイアブル デモ NES ROM（Mapper 4 / MMC3）
├── tests/                      # ホスト単体テストとコアのテスト
└── LICENSE                     # GPLv2 ライセンス
```

---

## ライセンス・謝辞

- **P4X NES Emulator**（`main/`, `tests/`）: Copyright (c) 2026 TTT（**GPLv2**、[LICENSE](./LICENSE) 参照）
- **puNES**（`components/punes_core/`、`main/data/dip.cfg`）: Copyright (c) 2010–2026 Fabio Cavallo (aka FHorse)（**GPLv2 以降**、`components/punes_core/COPYING` と `AUTHORS` を参照）。`components/punes_core/upstream/` と `main/data/dip.cfg` は puNES からの引用で、元のコメントや名称をそのまま含みます。同梱の他者のコードはそれぞれのライセンスに従います: `blip_buf`（LGPLv2.1）、`emu2413`（MIT）、BSD-3-Clause の `hc55516` と `pic16c5x`。
- **パレット**: puNES の既定と同じく Shay Green 氏の `nes_ntsc` 0.2.2（LGPLv2.1）で生成。
- **LZMA SDK**（`components/lzma_sdk/`、7z デコーダ）: Igor Pavlov（**パブリックドメイン**）
- **M5Unified / M5GFX**: M5Stack
- **ESP-IDF**: Espressif Systems
