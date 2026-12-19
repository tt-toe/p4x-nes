#include "emu/nes_dip.hpp"
#include "emu/nes_files.hpp"
#include "emu/nes_scaler.hpp"
#include "emu/perf_stats.hpp"
#include "emu/rom_archive.hpp"
#include "hw/faces_gb.hpp"
#include "hw/usb_gamepad.hpp"
#include "ui/rom_browser.hpp"
#include "ui/virtual_pad.hpp"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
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

    // 4. Bits 6 and 7 of an index (0xC0) mirror the base 64-color palette
    src[0] = static_cast<uint8_t>(1 | 0xC0);
    scaler.scaleFrame(src.data(), emu::kNesWidth, dst.data(), false, true);
    assert(dst[0] == emu::NesScaler::rgb888ToRgb565(255, 0, 0));

    // 5. 180-degree rotated path maps logical (0,0) -> physical (479,479) and (479,479) -> (0,0)
    scaler.scaleFrame(src.data(), emu::kNesWidth, dst.data(), true, true);
    assert(dst[479 * emu::kOutWidth + 479] == emu::NesScaler::rgb888ToRgb565(255, 0, 0));
    assert(dst[0] == emu::NesScaler::rgb888ToRgb565(0, 0, 255));

    // 6. Every mode and direction equals the nearest-neighbor formula, pixel by pixel
    for (int i = 0; i < 64 * 3; ++i) pal[i] = static_cast<uint8_t>(i * 37 + 11);
    scaler.setPaletteRgb888(pal, 64);
    const int pitch = emu::kNesWidth + 16;
    std::vector<uint8_t> noise(pitch * emu::kNesHeight);
    uint32_t seed = 1;
    for (auto& v : noise) {
        seed = seed * 1103515245u + 12345u;
        v = static_cast<uint8_t>(seed >> 16);
    }
    for (int mode = 0; mode < 3; ++mode) {
        for (int flags = 0; flags < 8; ++flags) {
            const bool vpad = flags & 1, rot = flags & 2, clear = flags & 4;
            scaler.setScaleMode(static_cast<emu::ScaleMode>(mode), vpad);
            const emu::ScaleViewport vp = scaler.viewport();
            constexpr int kTotal = emu::kOutWidth * emu::kOutHeight;
            std::vector<uint16_t> out(kTotal + 64, 0x1234);
            scaler.scaleFrame(noise.data(), pitch, out.data(), rot, clear);
            for (int y = 0; y < emu::kOutHeight; ++y) {
                for (int x = 0; x < emu::kOutWidth; ++x) {
                    const int vx = x - vp.dst_x, vy = y - vp.dst_y;
                    uint16_t want = clear ? 0x0000 : 0x1234;
                    if (vx >= 0 && vx < vp.dst_w && vy >= 0 && vy < vp.dst_h) {
                        const int c = noise[(vy * emu::kNesHeight / vp.dst_h) * pitch +
                                            vx * emu::kNesWidth / vp.dst_w] & 0x3F;
                        want = emu::NesScaler::rgb888ToRgb565(pal[c * 3], pal[c * 3 + 1], pal[c * 3 + 2]);
                    }
                    const int i = y * emu::kOutWidth + x;
                    assert(out[rot ? kTotal - 1 - i : i] == want);
                }
            }
            for (int i = 0; i < 64; ++i) assert(out[kTotal + i] == 0x1234); // no overrun

            // 7. scaleRows(): pieces give the same frame and leave other rows alone
            static const int kCuts[] = {0, 1, 2, 3, 36, 37, 52, 241, 244, 245, 463, 464, 479, 480};
            std::vector<uint16_t> parts(kTotal, 0x5678);
            for (size_t c = 0; c + 1 < sizeof(kCuts) / sizeof(kCuts[0]); ++c) {
                std::vector<uint16_t> one(kTotal, 0x5678);
                scaler.scaleRows(noise.data(), pitch, one.data(), rot, clear, kCuts[c], kCuts[c + 1]);
                for (int y = 0; y < emu::kOutHeight; ++y) {
                    const bool in = y >= kCuts[c] && y < kCuts[c + 1];
                    for (int x = 0; x < emu::kOutWidth; ++x) {
                        const int i = y * emu::kOutWidth + x;
                        if (in) {
                            parts[i] = one[i];
                        } else {
                            assert(one[i] == 0x5678);
                        }
                    }
                }
            }
            for (int i = 0; i < kTotal; ++i) {
                assert(parts[i] == (out[i] == 0x1234 ? 0x5678 : out[i]));
            }
        }
    }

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
    assert(ui::isNesFilename("File.zip") && ui::isNesFilename("FILE.7Z") && ui::isNesFilename("file.nes.gz"));
    assert(ui::isNesFilename("ab.7z") && ui::isNesFilename("ab.gz"));
    assert(!ui::isNesFilename(".7z") && !ui::isNesFilename("a.tgz") && !ui::isNesFilename("a.rar"));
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

void testFrameTimeStats() {
    emu::FrameTimeStats s;
    assert(s.count() == 0 && s.averageUs() == 0 && s.percentileUs(99) == 0);

    // 594 fast frames and 6 slow ones: exactly 99 % are fast.
    for (int i = 0; i < 594; ++i) s.add(5050);
    for (int i = 0; i < 6; ++i) s.add(20000);
    assert(s.count() == 600);
    assert(s.averageUs() == (594u * 5050u + 6u * 20000u) / 600u);
    assert(s.percentileUs(99) == 5100);
    assert(s.percentileUs(100) == 20000);
    assert(s.maxUs() == 20000);

    s.add(20000); // now fewer than 99 % are fast
    assert(s.percentileUs(99) == 20000);

    s.reset();
    s.add(1000000); // beyond the last bucket
    assert(s.percentileUs(50) == 1000000 && s.maxUs() == 1000000);
    std::printf("[PASS] testFrameTimeStats\n");
}

void testNesDip() {
    std::ifstream file("main/data/dip.cfg", std::ios::binary);
    const std::string cfg((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    assert(cfg.size() > 100000); // run the tests from the repository root

    // Every CRC of the file must find a game whose settings are complete and consistent.
    emu::NesDip dip;
    int games = 0, crcs = 0, menus = 0, non_zero = 0;
    size_t most_settings = 0, most_choices = 0;
    bool first = false;
    std::istringstream lines(cfg);
    for (std::string line, tag, word; std::getline(lines, line);) {
        std::istringstream words(line);
        words >> tag >> word;
        if (tag == "game") {
            ++games;
            first = true;
        }
        if (tag != "crc") continue;
        ++crcs;
        assert(dip.load(cfg.data(), cfg.size(), static_cast<uint32_t>(std::stoul(word, nullptr, 16))));
        const uint32_t value = dip.defaultValue();
        assert(dip.sanitize(value) == value);
        assert(dip.sanitize(0xFFFFFFFF) == dip.sanitize(dip.sanitize(0xFFFFFFFF)));
        for (const auto& s : dip.settings()) {
            assert(!s.choices.empty() && !s.name.empty());
            most_choices = std::max(most_choices, s.choices.size());
        }
        most_settings = std::max(most_settings, dip.settings().size());
        for (int i = 0; i < dip.menuCount(); ++i) {
            // Stepping once through all choices returns to the start, in both directions.
            const auto& setting = *dip.menuSetting(i);
            uint32_t v = value;
            for (size_t k = 0; k < setting.choices.size(); ++k) {
                v = dip.step(i, 1, v);
                assert(dip.currentChoice(i, v) != nullptr);
                assert((v & ~setting.mask) == (value & ~setting.mask));
            }
            assert(v == value && dip.step(i, -1, dip.step(i, 1, value)) == value);
        }
        if (first) {
            non_zero += value != 0 ? 1 : 0;
            menus += dip.menuCount() > 0 ? 1 : 0;
            first = false;
        }
    }
    std::printf("  dip.cfg: %d games, %d CRCs, %d with a menu, %d non-zero defaults, at most %zu settings, %zu choices\n",
                games, crcs, menus, non_zero, most_settings, most_choices);
    assert(games == 559 && crcs == 703);

    // A made-up definition: setting 0 defaults to 2, the others to 0; a second game follows.
    static const char kTest[] =
        "; test\n"
        "game\tname\t\"A\"\n"
        "\tcrc\t0x11111111\n"
        "\tsetting\tmask\t0x03\tdefault\t0x02\tname\t\"First\"\n"
        "\tchoice\tvalue\t0x00\t\tname\t\"Zero\"\n"
        "\tchoice\tvalue\t0x02\t\tname\t\"Two\"\n"
        "\tchoice\tvalue\t0x01\t\tname\t\"One\"\n"
        "\tchoice\tvalue\t0x03\t\tname\t\"Three\"\n"
        "\n"
        "\tsetting\tmask\t0x1C\tdefault\t0x00\tname\t\"Second\"\n"
        "\tchoice\tvalue\t0x00\tname\t\"0\"\n\tchoice\tvalue\t0x04\tname\t\"1\"\n"
        "\tchoice\tvalue\t0x08\tname\t\"2\"\n\tchoice\tvalue\t0x0C\tname\t\"3\"\n"
        "\tchoice\tvalue\t0x10\tname\t\"4\"\n\tchoice\tvalue\t0x14\tname\t\"5\"\n"
        "\tsetting\tmask\t0x20\tdefault\t0x00\tname\t\"Third\"\n"
        "\tchoice\tvalue\t0x00\tname\t\"Off\"\n\tchoice\tvalue\t0x20\tname\t\"On\"\n"
        "\tsetting\tmask\t0x40\tdefault\t0x00\tname\t\"Fourth\"\n"
        "\tchoice\tvalue\t0x00\tname\t\"Off\"\n\tchoice\tvalue\t0x40\tname\t\"On\"\n"
        "\tsetting\tmask\t0x80\tdefault\t0x00\tname\t\"Fifth\"\n"
        "\tchoice\tvalue\t0x00\tname\t\"Off\"\n\tchoice\tvalue\t0x80\tname\t\"On\"\n"
        "game\tname\t\"B\"\n"
        "\tcrc\t0x22222222\n"
        "\tsetting\tmask\t0x01\tdefault\t0x01\tname\t\"Other\"\n"
        "\tchoice\tvalue\t0x00\tname\t\"Off\"\n\tchoice\tvalue\t0x01\tname\t\"On\"\n";
    assert(dip.load(kTest, sizeof(kTest) - 1, 0x11111111));
    assert(dip.settings().size() == 5 && dip.menuCount() == 5);
    assert(dip.defaultValue() == 0x02);
    assert(dip.menuSetting(0)->name == "First");
    assert(dip.currentChoice(0, 0x02)->name == "Two");
    assert(dip.step(0, 1, 0x02) == 0x01 && dip.step(0, -1, 0x00) == 0x03);
    assert(dip.sanitize(0xFF) == 0xE3);       // 0x1C is not a choice of the second setting: default 0
    assert(dip.sanitize(0xFFFFFF00) == 0x00); // bits outside all masks are dropped
    assert(dip.menuSetting(5) == nullptr && dip.step(5, 1, 7) == 7);
    assert(dip.load(kTest, sizeof(kTest) - 1, 0x22222222) && dip.settings().size() == 1 && dip.defaultValue() == 1);

    assert(!dip.load(cfg.data(), cfg.size(), 0x12345678));
    assert(dip.settings().empty() && dip.defaultValue() == 0 && dip.menuCount() == 0);

    uint32_t value = 0;
    assert(emu::NesDip::formatIni(0x80) == "value=0x00000080\n");
    assert(emu::NesDip::parseIni("value=0x00000080\n", value) && value == 0x80);
    assert(emu::NesDip::parseIni("value=0xFFFFFFFF", value) && value == 0xFFFFFFFF);
    for (const char* bad : {"", "value=", "value=0x", "value=0x1ffffffff", "value=0x12zz", "xvalue=0x1", "\xFF\xFF"}) {
        assert(!emu::NesDip::parseIni(bad, value));
    }

    assert(emu::NesDip::displayText("1 Coin 1 Credit", 0, 20) == "1 Coin 1 Credit");
    assert(emu::NesDip::displayText("1 Coin 1 Credit", 0, 10) == "1 Coin ...");
    assert(emu::NesDip::displayText("On", 1, 10) == "On");
    assert(emu::NesDip::displayText("\xE4\xB8\xAD\xE6\x96\x87", 1, 10) == "0x01");
    assert(emu::NesDip::displayText("Super \xE8\xAC\x8E Xevious", 1, 20) == "Super Xevious");
    std::printf("[PASS] testNesDip\n");
}

void testStateFiles() {
    const std::string path = "tests/build/test_state.ss0";
    const auto exists = [](const std::string& p) { return std::ifstream(p).good(); };
    const auto put = [](const std::string& p, const std::string& data) { std::ofstream(p, std::ios::binary) << data; };
    const auto get = [](const std::string& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    for (const char* ext : {"", ".tmp", ".bak"}) std::remove((path + ext).c_str());

    assert(emu::crc32("123456789", 9) == 0xCBF43926);
    assert(emu::crc32("6789", 4, emu::crc32("12345", 5)) == 0xCBF43926);

    std::vector<uint8_t> a(5000), b(5000);
    for (size_t i = 0; i < a.size(); ++i) a[i] = static_cast<uint8_t>(i * 7);
    assert(!emu::readStateFile(path, 1, b.data(), b.size()));
    assert(emu::writeStateFile(path, 0x11223344, a.data(), a.size()));
    assert(!exists(path + ".tmp") && !exists(path + ".bak"));
    assert(emu::readStateFile(path, 0x11223344, b.data(), b.size()) && a == b);
    assert(emu::writeStateFile(path, 0x11223344, a.data(), a.size())); // over an existing file
    assert(!emu::readStateFile(path, 0x11223345, b.data(), b.size()));
    assert(!emu::readStateFile(path, 0x11223344, b.data(), b.size() - 1));
    assert(!emu::removeForeignState(path) && exists(path));

    // Any damage must be noticed: header, payload, length.
    const std::string good = get(path);
    for (const size_t at : {size_t{0}, size_t{4}, size_t{8}, size_t{12}, size_t{16}, size_t{20}, good.size() - 1}) {
        std::string bad = good;
        bad[at] = static_cast<char>(bad[at] ^ 1);
        put(path, bad);
        assert(!emu::readStateFile(path, 0x11223344, b.data(), b.size()));
    }
    put(path, good + "x");
    assert(!emu::readStateFile(path, 0x11223344, b.data(), b.size()));
    put(path, good.substr(0, 10));
    assert(!emu::readStateFile(path, 0x11223344, b.data(), b.size()));

    // Power loss between the two renames: the old file comes back.
    put(path + ".bak", good);
    put(path + ".tmp", "incomplete");
    std::remove(path.c_str());
    assert(emu::readStateFile(path, 0x11223344, b.data(), b.size()) && get(path) == good);

    // A failed write keeps the old file.
    assert(!emu::replaceFile(path, [](FILE*) { return false; }));
    assert(get(path) == good);

    put(path, "SNSS old state");
    assert(emu::removeForeignState(path) && !exists(path));
    assert(!emu::removeForeignState(path));
    std::printf("[PASS] testStateFiles\n");
}

int g_archive_blocks = 0; // allocations not yet released, to find leaks

void* archiveAlloc(size_t size) {
    ++g_archive_blocks;
    return std::malloc(size);
}

void archiveRelease(void* ptr) {
    --g_archive_blocks;
    std::free(ptr);
}

std::vector<uint8_t> readFixture(const std::string& name) {
    std::ifstream f("tests/data/archive/" + name, std::ios::binary);
    assert(f.good());
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

bool extractFixture(const std::vector<uint8_t>& data, std::vector<uint8_t>* rom, std::string* err,
                    size_t max_rom = 1u << 20) {
    const emu::RomAllocator a = {archiveAlloc, archiveRelease};
    uint8_t* out = nullptr;
    size_t size = 0;
    const bool ok = emu::extractRomArchive(data.data(), data.size(), max_rom, a, &out, &size, err);
    assert(ok == (out != nullptr));
    if (ok) {
        rom->assign(out, out + size);
        archiveRelease(out);
    }
    assert(g_archive_blocks == 0);
    return ok;
}

void testRomArchive() {
    assert(emu::isRomArchiveName("Game.zip") && emu::isRomArchiveName("GAME.7Z") &&
           emu::isRomArchiveName("game.nes.gz"));
    assert(!emu::isRomArchiveName("game.nes") && !emu::isRomArchiveName(".zip") &&
           !emu::isRomArchiveName("zip"));

    const std::vector<uint8_t> rom = readFixture("rom.nes");
    const std::vector<uint8_t> tiny = readFixture("tiny.nes");
    assert(!emu::isRomArchive(rom.data(), rom.size()));

    std::vector<uint8_t> out;
    std::string err;
    // gzip; zip stored, deflated with a readme first and the ROM in a folder as .NES;
    // 7z with LZMA, solid LZMA2 with a readme first, PPMd, and the BCJ filter
    for (const char* name : {"rom.nes.gz", "rom_store.zip", "rom_deflate.zip", "rom_lzma.7z", "rom_solid.7z",
                             "rom_ppmd.7z", "rom_bcj.7z"}) {
        const std::vector<uint8_t> data = readFixture(name);
        assert(emu::isRomArchive(data.data(), data.size()));
        out.clear();
        if (!extractFixture(data, &out, &err)) {
            std::printf("%s: %s\n", name, err.c_str());
            assert(false);
        }
        assert(out == rom);

        // Damage anywhere after the signature must be noticed, without a crash or a leak.
        for (size_t at = 6; at < data.size(); at += 1 + data.size() / 97) {
            std::vector<uint8_t> bad = data;
            bad[at] ^= 0x5A;
            out.clear();
            if (extractFixture(bad, &out, &err)) assert(out == rom); // e.g. a changed file date
        }
        std::vector<uint8_t> cut(data.begin(), data.begin() + static_cast<long>(data.size() / 2));
        assert(!extractFixture(cut, &out, &err));

        assert(!extractFixture(data, &out, &err, rom.size() - 1));
        assert(err == "ROM in archive too large");
    }
    assert(extractFixture(readFixture("tiny.nes.gz"), &out, &err) && out == tiny); // fixed Huffman codes

    assert(!extractFixture(readFixture("noroms.zip"), &out, &err));
    assert(err == "No .nes file in archive");
    std::printf("[PASS] testRomArchive\n");
}

int main() {
    testFacesGameboyState();
    testNesScaler();
    testRomBrowserHelpers();
    testVirtualPad();
    testUsbGamepadDecoder();
    testFrameTimeStats();
    testNesDip();
    testStateFiles();
    testRomArchive();
    std::printf("All host unit tests passed!\n");
    return 0;
}
