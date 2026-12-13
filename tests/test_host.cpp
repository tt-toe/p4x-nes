#include "emu/nes_scaler.hpp"
#include "hw/faces_gb.hpp"
#include "hw/usb_gamepad.hpp"
#include "ui/rom_browser.hpp"
#include "ui/virtual_pad.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

void testFacesGameboyState() {
    hw::FacesGameboyState st;
    st.reset();
    assert(!st.isConnected());
    assert(st.shouldPoll(0));

    // Active-low decoding: UP (bit0=0) + A (bit4=0) -> 0xEE
    assert(hw::FacesGameboyState::decodeActiveLow(0xFF) == 0x00);
    assert(hw::FacesGameboyState::decodeActiveLow(0xEE) == (hw::kBtnUp | hw::kBtnA));

    // Connect and press UP
    st.updateFromRaw(true, static_cast<uint8_t>(~hw::kBtnUp), 100);
    assert(st.isConnected());
    assert(st.pressed() == hw::kBtnUp);
    assert(st.justPressed() == hw::kBtnUp);
    assert(st.repeated() == hw::kBtnUp);

    // Hold before repeat delay -> no repeat
    st.updateFromRaw(true, static_cast<uint8_t>(~hw::kBtnUp), 300);
    assert(st.justPressed() == 0);
    assert(st.repeated() == 0);

    // Hold past repeat delay (100 + 350 = 450) -> repeats
    st.updateFromRaw(true, static_cast<uint8_t>(~hw::kBtnUp), 460);
    assert(st.repeated() == hw::kBtnUp);

    // Release -> justReleased
    st.updateFromRaw(true, 0xFF, 500);
    assert(st.pressed() == 0);
    assert(st.justReleased() == hw::kBtnUp);

    // Consecutive I/O errors -> disconnect with backoff
    for (int i = 0; i < hw::FacesGameboyState::kDisconnectErrorThreshold; ++i) {
        st.updateFromRaw(false, 0xFF, 600 + i * 16);
    }
    assert(!st.isConnected());
    assert(!st.shouldPoll(700));
    assert(st.shouldPoll(1200));

    std::printf("[PASS] testFacesGameboyState\n");
}

void testNesScaler() {
    emu::NesScaler scaler;
    uint8_t pal[256 * 3] = {};
    // Index 1 = pure red, Index 2 = pure green, Index 3 = pure blue
    pal[1 * 3 + 0] = 255;
    pal[2 * 3 + 1] = 255;
    pal[3 * 3 + 2] = 255;
    scaler.setPaletteRgb888(pal, 256);

    std::vector<uint8_t> src(emu::kNesWidth * emu::kNesHeight, 0);
    // Top-left pixel = red, bottom-right pixel = blue, center = green
    src[0] = 1;
    src[120 * emu::kNesWidth + 128] = 2;
    src[(emu::kNesHeight - 1) * emu::kNesWidth + (emu::kNesWidth - 1)] = 3;

    std::vector<uint16_t> dst(emu::kOutWidth * emu::kOutHeight, 0x1234);

    // 1. Pixel 1x centered
    scaler.setScaleMode(emu::ScaleMode::kPixel1x, false);
    scaler.scaleFrame(src.data(), emu::kNesWidth, dst.data());
    assert(dst[0] == 0x0000); // letterbox top is black
    assert(dst[120 * emu::kOutWidth + 112] == emu::NesScaler::rgb888ToRgb565(255, 0, 0));
    assert(dst[(120 + 239) * emu::kOutWidth + (112 + 255)] == emu::NesScaler::rgb888ToRgb565(0, 0, 255));

    // 2. Aspect Fit (480x450, y offset 15)
    scaler.setScaleMode(emu::ScaleMode::kAspectFit, false);
    scaler.scaleFrame(src.data(), emu::kNesWidth, dst.data());
    assert(dst[0] == 0x0000);
    assert(dst[15 * emu::kOutWidth + 0] == emu::NesScaler::rgb888ToRgb565(255, 0, 0));
    assert(dst[(15 + 449) * emu::kOutWidth + 479] == emu::NesScaler::rgb888ToRgb565(0, 0, 255));

    // 3. Full Screen (480x480)
    scaler.setScaleMode(emu::ScaleMode::kFullScreen, false);
    scaler.scaleFrame(src.data(), emu::kNesWidth, dst.data());
    assert(dst[0] == emu::NesScaler::rgb888ToRgb565(255, 0, 0));
    assert(dst[479 * emu::kOutWidth + 479] == emu::NesScaler::rgb888ToRgb565(0, 0, 255));

    // 4. Nofrendo flag bits (0x40 SP_PIXEL | 0x80 BG_TRANS = 0xC0) mirror base 64-color palette
    src[0] = static_cast<uint8_t>(1 | 0xC0);
    scaler.scaleFrame(src.data(), emu::kNesWidth, dst.data(), false, true);
    assert(dst[0] == emu::NesScaler::rgb888ToRgb565(255, 0, 0));

    // 5. 180-degree rotated path maps logical (0,0) -> physical (479,479) and (479,479) -> (0,0)
    scaler.scaleFrame(src.data(), emu::kNesWidth, dst.data(), true, true);
    assert(dst[479 * emu::kOutWidth + 479] == emu::NesScaler::rgb888ToRgb565(255, 0, 0));
    assert(dst[0] == emu::NesScaler::rgb888ToRgb565(0, 0, 255));

    std::printf("[PASS] testNesScaler\n");
}

void testRomBrowserHelpers() {
    assert(ui::isHiddenName("."));
    assert(ui::isHiddenName(".."));
    assert(ui::isHiddenName(".DS_Store"));
    assert(ui::isHiddenName("._file.nes"));
    assert(!ui::isHiddenName("file.nes"));

    assert(ui::isNesFilename("File.nes"));
    assert(ui::isNesFilename("FILE.NES"));
    assert(!ui::isNesFilename("readme.txt"));
    assert(!ui::isNesFilename(".nes"));

    assert(ui::joinPath("/sdcard", "nes") == "/sdcard/nes");
    assert(ui::joinPath("/sdcard/", "nes") == "/sdcard/nes");
    assert(ui::parentDirectory("/sdcard/nes/rpg", "/sdcard") == "/sdcard/nes");
    assert(ui::parentDirectory("/sdcard", "/sdcard") == "/sdcard");

    std::vector<ui::RomEntry> entries = {
        {"zeta.nes", false, false, 128, false, ""},
        {"Action", true, false, 0, false, ""},
        {"..", true, true, 0, false, ""},
        {"POKER SHOOTEM.nes", false, false, 294928, true, "builtin://poker_shootem.nes"},
        {"alpha.nes", false, false, 40, false, ""},
        {"rpg", true, false, 0, false, ""},
    };
    ui::sortRomEntries(entries);
    assert(entries[0].name == "..");
    assert(entries[1].name == "POKER SHOOTEM.nes");
    assert(entries[2].name == "Action");
    assert(entries[3].name == "rpg");
    assert(entries[4].name == "alpha.nes");
    assert(entries[5].name == "zeta.nes");

    std::printf("[PASS] testRomBrowserHelpers\n");
}

void testVirtualPad() {
    ui::VirtualPad vp;
    ui::TouchPoint pt = {240, 240, true, true};

    // Hidden mode: tap anywhere opens menu
    auto r1 = vp.update(&pt, 1, false);
    assert(r1.open_menu_requested);
    assert(r1.pad_mask == 0);

    // Holding does not retrigger menu
    pt.just_pressed = false;
    auto r2 = vp.update(&pt, 1, false);
    assert(!r2.open_menu_requested);

    // Release
    auto r3 = vp.update(nullptr, 0, false);
    assert(!r3.open_menu_requested);

    // Enabled mode: multi-touch D-pad RIGHT + A button (1.5x layout)
    ui::TouchPoint multi[2] = {
        {170, 366, true, true}, // D-pad Right
        {418, 306, true, true}, // Button A
    };
    auto r4 = vp.update(multi, 2, true);
    assert(!r4.open_menu_requested);
    assert(r4.pad_mask == (hw::kBtnRight | hw::kBtnA));

    // Enabled mode: top-center MENU pill opens menu
    ui::TouchPoint menu_tap = {240, 16, true, true};
    auto r5 = vp.update(&menu_tap, 1, true);
    assert(r5.open_menu_requested);

    std::printf("[PASS] testVirtualPad\n");
}

void testUsbGamepadDecoder() {
    // 0. 4-byte compact USB NES/SNES HID gamepad (observed on hardware: idle 80 80 80 00)
    const uint8_t hid4_idle[4] = {0x80, 0x80, 0x80, 0x00};
    assert(hw::UsbGamepadDecoder::decodeHidGamepad(hid4_idle, sizeof(hid4_idle)) == 0);
    const uint8_t hid4_up_a[4] = {0x80, 0x00, 0x80, 0x01};
    assert(hw::UsbGamepadDecoder::decodeHidGamepad(hid4_up_a, sizeof(hid4_up_a)) == (hw::kBtnUp | hw::kBtnA));
    const uint8_t hid4_right_sel_start[4] = {0xFF, 0x80, 0x80, 0xC2};
    assert(hw::UsbGamepadDecoder::decodeHidGamepad(hid4_right_sel_start, sizeof(hid4_right_sel_start)) ==
           (hw::kBtnRight | hw::kBtnB | hw::kBtnSelect | hw::kBtnStart));

    // 1. 8-byte generic USB HID gamepad (DragonRise / SNES USB)
    // X=0x00 (LEFT), Y=0xFF (DOWN), byte5=0x2F (B=0x10? no 0x20=A, 0x40=B, hat=0x0F neutral), byte6=0x20 (START)
    const uint8_t hid8[8] = {0x00, 0xFF, 0x80, 0x80, 0x80, 0x2F, 0x20, 0x00};
    uint8_t m1 = hw::UsbGamepadDecoder::decodeHidGamepad(hid8, sizeof(hid8));
    assert((m1 & hw::kBtnLeft) != 0);
    assert((m1 & hw::kBtnDown) != 0);
    assert((m1 & hw::kBtnA) != 0);
    assert((m1 & hw::kBtnStart) != 0);
    assert((m1 & hw::kBtnRight) == 0);

    // 2. XInput (Xbox 360 / 8BitDo X-mode): 20-byte report starting with 0x00 0x14
    // byte2: UP(0x01) + START(0x10), byte3: South/A(0x10 -> NES B) + East/B(0x20 -> NES A)
    uint8_t xinput[20] = {};
    xinput[0] = 0x00;
    xinput[1] = 0x14;
    xinput[2] = 0x11;
    xinput[3] = 0x30;
    uint8_t m2 = hw::UsbGamepadDecoder::decodeXInput(xinput, sizeof(xinput));
    assert(m2 == (hw::kBtnUp | hw::kBtnStart | hw::kBtnA | hw::kBtnB));

    // 3. USB HID Boot Keyboard: Right Arrow (0x4F) + Z (0x1D -> B) + Enter (0x28 -> START)
    const uint8_t kbd[8] = {0x00, 0x00, 0x4F, 0x1D, 0x28, 0x00, 0x00, 0x00};
    uint8_t m3 = hw::UsbGamepadDecoder::decodeHidKeyboard(kbd, sizeof(kbd));
    assert(m3 == (hw::kBtnRight | hw::kBtnB | hw::kBtnStart));

    std::printf("[PASS] testUsbGamepadDecoder\n");
}

} // namespace

int main() {
    testFacesGameboyState();
    testNesScaler();
    testRomBrowserHelpers();
    testVirtualPad();
    testUsbGamepadDecoder();
    std::printf("All host unit tests passed!\n");
    return 0;
}
