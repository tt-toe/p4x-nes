#include "pause_menu.hpp"

#include "emu/nes_runner.hpp"
#include "hw/audio_out.hpp"
#include "hw/board_p4x.hpp"
#include "hw/faces_gb.hpp"

#include <M5Unified.h>
#include <cstdio>
#include <esp_timer.h>

namespace ui {

namespace {
constexpr int kPanelX = 32;
constexpr int kPanelY = 12;
constexpr int kPanelW = 416;
constexpr int kPanelH = 456;
constexpr int kTitleH = 40;
constexpr int kRowH = 36;
constexpr int kRowsFull = 11; // rows of kRowH that fit in the panel
constexpr int kRowHTight = 33;
constexpr int kListY = kPanelY + kTitleH + 6;

constexpr uint16_t kColPanelBg   = 0x10A4;
constexpr uint16_t kColPanelEdge = 0x5ACB;
constexpr uint16_t kColRowSel    = 0x2295;
constexpr uint16_t kColBtn       = 0x2965;
constexpr uint16_t kColAccent    = 0x07E0;
constexpr uint16_t kColWarn      = 0xF800;
constexpr uint16_t kColMuted     = 0x9CF3;

M5Canvas* s_menu_canvas = nullptr;

uint32_t nowMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

const char* scaleModeName(emu::ScaleMode m) {
    switch (m) {
        case emu::ScaleMode::kPixel1x:    return "1x Pixel";
        case emu::ScaleMode::kAspectFit:  return "Aspect Fit";
        case emu::ScaleMode::kFullScreen: return "Full 480x480";
        default: return "Aspect Fit";
    }
}

inline uint16_t dim565(uint16_t c) {
    // 50% brightness dim via bit shift
    return static_cast<uint16_t>((c >> 1) & 0x7BEF);
}
} // namespace

PauseMenu::PauseMenu() = default;

PauseMenu::~PauseMenu() {
    if (s_menu_canvas) {
        s_menu_canvas->deleteSprite();
        delete s_menu_canvas;
        s_menu_canvas = nullptr;
    }
}

void PauseMenu::open(const uint16_t* game_fb_rgb565) {
    if (!s_menu_canvas) {
        s_menu_canvas = new M5Canvas(&M5.Display);
        s_menu_canvas->setPsram(true);
        s_menu_canvas->setColorDepth(16);
        s_menu_canvas->createSprite(hw::kScreenWidth, hw::kScreenHeight);
    }
    bg_fb_ = game_fb_rgb565;
    selected_ = kItemResume;
    dip_open_ = false;
    dirty_ = true;
    prev_touch_ = true; // Require finger lift after opening tap
    toast_msg_.clear();
}

void PauseMenu::setToast(const std::string& msg) {
    toast_msg_ = msg;
    toast_until_ms_ = nowMs() + 1800;
    dirty_ = true;
}

PauseMenu::Rows PauseMenu::visibleRows(const emu::NesRunner& runner) {
    const bool has_dip = runner.dipSettingCount() > 0;
    Rows rows = {};
    for (int item = 0; item < kItemCount; ++item) {
        if (item != kItemDip || has_dip) {
            rows.items[rows.count++] = item;
        }
    }
    rows.height = rows.count > kRowsFull ? kRowHTight : kRowH;
    return rows;
}

PauseMenuResult PauseMenu::activateItem(int item, int dir,
                                        emu::NesRunner& runner,
                                        hw::AudioOut& audio,
                                        AppConfig& cfg) {
    switch (item) {
        case kItemResume:
            return PauseMenuResult::kResume;

        case kItemSaveSlot:
            if (dir != 0) {
                active_slot_ = (active_slot_ + dir + emu::NesRunner::kStateSlots) % emu::NesRunner::kStateSlots;
                dirty_ = true;
            } else {
                bool ok = runner.saveState(active_slot_);
                char buf[32];
                std::snprintf(buf, sizeof(buf), ok ? "Saved to Slot %d" : "Save Slot %d Failed", active_slot_ + 1);
                setToast(buf);
            }
            break;

        case kItemLoadSlot:
            if (dir != 0) {
                active_slot_ = (active_slot_ + dir + emu::NesRunner::kStateSlots) % emu::NesRunner::kStateSlots;
                dirty_ = true;
            } else {
                bool ok = runner.loadState(active_slot_);
                if (ok) {
                    return PauseMenuResult::kResume;
                }
                char buf[32];
                std::snprintf(buf, sizeof(buf), "Slot %d Empty / Error", active_slot_ + 1);
                setToast(buf);
            }
            break;

        case kItemReset:
            runner.softReset();
            return PauseMenuResult::kResume;

        case kItemDip:
            if (dir == 0) {
                dip_open_ = true;
                dip_selected_ = 0;
                dirty_ = true;
            }
            break;

        case kItemScale: {
            int next = (static_cast<int>(cfg.scale_mode) + (dir < 0 ? 2 : 1)) % 3;
            cfg.scale_mode = static_cast<emu::ScaleMode>(next);
            runner.setScaleMode(cfg.scale_mode, cfg.virtual_pad);
            dirty_ = true;
            break;
        }

        case kItemVolume: {
            int step = (dir == 0) ? 10 : (dir * 10);
            int v = static_cast<int>(cfg.volume) + step;
            if (dir == 0 && v > 100) v = 0;
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            cfg.volume = static_cast<uint8_t>(v);
            audio.setVolume(cfg.volume);
            dirty_ = true;
            break;
        }

        case kItemBrightness: {
            int step = (dir == 0) ? 10 : (dir * 10);
            int b = static_cast<int>(cfg.brightness) + step;
            if (dir == 0 && b > 100) b = 20;
            if (b < 10) b = 10;
            if (b > 100) b = 100;
            cfg.brightness = static_cast<uint8_t>(b);
            hw::BoardP4X::setBrightness(cfg.brightness);
            dirty_ = true;
            break;
        }

        case kItemFps:
            cfg.show_fps = !cfg.show_fps;
            runner.setShowFps(cfg.show_fps);
            dirty_ = true;
            break;

        case kItemVirtualPad:
            cfg.virtual_pad = !cfg.virtual_pad;
            runner.setScaleMode(cfg.scale_mode, cfg.virtual_pad);
            dirty_ = true;
            break;

        case kItemScreenshot:
            if (!hw::BoardP4X::isSdMounted()) {
                setToast("No microSD card");
                break;
            }
            return PauseMenuResult::kScheduleScreenshot;

        case kItemExit:
            return PauseMenuResult::kExitToBrowser;

        default:
            break;
    }

    return PauseMenuResult::kStayOpen;
}

PauseMenuResult PauseMenu::update(const hw::PadInput& pad,
                                  emu::NesRunner& runner,
                                  hw::AudioOut& audio,
                                  AppConfig& cfg) {
    if (!toast_msg_.empty() && static_cast<int32_t>(nowMs() - toast_until_ms_) >= 0) {
        toast_msg_.clear();
        dirty_ = true;
    }

    if (dip_open_) {
        updateDip(pad, runner);
        return PauseMenuResult::kStayOpen;
    }

    const Rows rows = visibleRows(runner);
    int row = 0;
    while (row < rows.count - 1 && rows.items[row] != selected_) {
        ++row;
    }

    // Faces Gameboy / USB-A Gamepad control
    const uint8_t rep = pad.repeated;
    const uint8_t jp = pad.just_pressed;

    if (rep & hw::kBtnUp) {
        selected_ = rows.items[(row > 0) ? (row - 1) : (rows.count - 1)];
        dirty_ = true;
    } else if (rep & hw::kBtnDown) {
        selected_ = rows.items[(row + 1) % rows.count];
        dirty_ = true;
    } else if (rep & hw::kBtnLeft) {
        return activateItem(selected_, -1, runner, audio, cfg);
    } else if (rep & hw::kBtnRight) {
        return activateItem(selected_, +1, runner, audio, cfg);
    }

    if (jp & hw::kBtnB) {
        return PauseMenuResult::kResume;
    }
    if (jp & (hw::kBtnA | hw::kBtnStart)) {
        return activateItem(selected_, 0, runner, audio, cfg);
    }

    // Touch control
    auto t = M5.Touch.getDetail(0);
    if (t.isPressed()) {
        if (!prev_touch_) {
            prev_touch_ = true;
            const int x = t.x;
            const int y = t.y;

            // Tap outside panel -> resume
            if (x < kPanelX || x >= kPanelX + kPanelW || y < kPanelY || y >= kPanelY + kPanelH) {
                return PauseMenuResult::kResume;
            }

            if (y >= kListY && y < kListY + rows.count * rows.height) {
                int item = rows.items[(y - kListY) / rows.height];
                selected_ = item;
                dirty_ = true;

                // Slot selector buttons [1][2][3][4] on Save/Load rows (x: 230..434)
                if ((item == kItemSaveSlot || item == kItemLoadSlot) && x >= 230 && x <= 434) {
                    int slot = (x - 230) / 51;
                    if (slot >= 0 && slot < emu::NesRunner::kStateSlots) {
                        active_slot_ = slot;
                        return activateItem(item, 0, runner, audio, cfg);
                    }
                }

                // Minus / Plus controls on Volume / Brightness rows
                if (item == kItemVolume || item == kItemBrightness) {
                    if (x >= 230 && x < 310) {
                        return activateItem(item, -1, runner, audio, cfg);
                    }
                    if (x >= 360 && x <= 440) {
                        return activateItem(item, +1, runner, audio, cfg);
                    }
                }

                return activateItem(item, 0, runner, audio, cfg);
            }
        }
    } else {
        prev_touch_ = false;
    }

    return PauseMenuResult::kStayOpen;
}

void PauseMenu::closeDip(emu::NesRunner& runner) {
    dip_open_ = false;
    dirty_ = true;
    if (!runner.saveDip()) {
        setToast(hw::BoardP4X::isSdMounted() ? "DIP Save Failed" : "No microSD card");
    }
}

void PauseMenu::updateDip(const hw::PadInput& pad, emu::NesRunner& runner) {
    const int count = runner.dipSettingCount();
    const auto step = [&](int dir) {
        runner.stepDip(dip_selected_, dir);
        setToast("Reset NES to apply");
    };

    const uint8_t rep = pad.repeated;
    const uint8_t jp = pad.just_pressed;
    if (count == 0 || (jp & (hw::kBtnB | hw::kBtnStart))) {
        closeDip(runner);
        return;
    }
    if (rep & hw::kBtnUp) {
        dip_selected_ = (dip_selected_ + count - 1) % count;
        dirty_ = true;
    } else if (rep & hw::kBtnDown) {
        dip_selected_ = (dip_selected_ + 1) % count;
        dirty_ = true;
    } else if (rep & hw::kBtnLeft) {
        step(-1);
    } else if ((rep & hw::kBtnRight) || (jp & hw::kBtnA)) {
        step(+1);
    }

    auto t = M5.Touch.getDetail(0);
    if (!t.isPressed()) {
        prev_touch_ = false;
        return;
    }
    if (prev_touch_) {
        return;
    }
    prev_touch_ = true;
    const bool inside = t.x >= kPanelX && t.x < kPanelX + kPanelW && t.y >= kPanelY && t.y < kPanelY + kPanelH;
    if (!inside || t.y < kPanelY + kTitleH) {
        closeDip(runner);
    } else if (t.y >= kListY && t.y < kListY + count * kRowH) {
        dip_selected_ = (t.y - kListY) / kRowH;
        step(+1);
    }
}

void PauseMenu::renderDip(const emu::NesRunner& runner) {
    auto& c = *s_menu_canvas;
    const int count = runner.dipSettingCount();
    for (int i = 0; i < count; ++i) {
        const int y = kListY + i * kRowH;
        if (i == dip_selected_) {
            c.fillRoundRect(kPanelX + 10, y + 2, kPanelW - 20, kRowH - 4, 6, kColRowSel);
        }
        c.setTextDatum(textdatum_t::middle_left);
        c.setTextSize(1);
        c.setTextColor(kColMuted);
        c.drawString(runner.dipSettingName(i), kPanelX + 22, y + 9);
        c.setTextSize(2);
        c.setTextColor(TFT_WHITE);
        c.drawString(runner.dipChoiceName(i), kPanelX + 22, y + 24);
    }
}

void PauseMenu::drawToast() {
    if (toast_msg_.empty()) {
        return;
    }
    auto& c = *s_menu_canvas;
    c.fillRoundRect(80, kPanelY + kPanelH - 42, 320, 32, 8, 0x0320);
    c.drawRoundRect(80, kPanelY + kPanelH - 42, 320, 32, 8, kColAccent);
    c.setTextDatum(textdatum_t::middle_center);
    c.setTextColor(TFT_WHITE);
    c.setTextSize(2);
    c.drawString(toast_msg_.c_str(), 240, kPanelY + kPanelH - 26);
}

void PauseMenu::render(const emu::NesRunner& runner, const AppConfig& cfg) {
    if (!dirty_ || !s_menu_canvas) {
        return;
    }
    dirty_ = false;

    auto& c = *s_menu_canvas;

    // Darkened game frame background (M5Canvas 16-bit buffer uses big-endian swap565_t)
    if (bg_fb_) {
        auto* dst = reinterpret_cast<uint16_t*>(c.getBuffer());
        const size_t total = static_cast<size_t>(hw::kScreenWidth) * hw::kScreenHeight;
        for (size_t i = 0; i < total; ++i) {
            uint16_t d = dim565(bg_fb_[i]);
            dst[i] = static_cast<uint16_t>((d >> 8) | (d << 8));
        }
    } else {
        c.fillScreen(TFT_BLACK);
    }

    // Menu modal card
    c.fillRoundRect(kPanelX, kPanelY, kPanelW, kPanelH, 12, kColPanelBg);
    c.drawRoundRect(kPanelX, kPanelY, kPanelW, kPanelH, 12, kColPanelEdge);

    // Header
    c.setTextDatum(textdatum_t::middle_left);
    c.setTextColor(0xFD20);
    c.setTextSize(2);
    c.drawString(dip_open_ ? "< DIP SWITCHES" : "EMULATOR MENU", kPanelX + 18, kPanelY + 22);

    // Power / Battery indicator
    char hdr_info[24];
    if (hw::BoardP4X::isExternalPower()) {
        std::snprintf(hdr_info, sizeof(hdr_info), "EXT PWR");
    } else {
        int bat = hw::BoardP4X::getBatteryLevel();
        if (bat >= 0) {
            std::snprintf(hdr_info, sizeof(hdr_info), "BAT %d%%", bat);
        } else {
            std::snprintf(hdr_info, sizeof(hdr_info), "EXT PWR");
        }
    }
    c.setTextDatum(textdatum_t::middle_right);
    c.setTextColor(kColMuted);
    c.setTextSize(2);
    c.drawString(hdr_info, kPanelX + kPanelW - 18, kPanelY + 22);
    c.drawFastHLine(kPanelX + 10, kPanelY + kTitleH, kPanelW - 20, kColPanelEdge);

    if (dip_open_) {
        renderDip(runner);
        drawToast();
        c.pushSprite(0, 0);
        return;
    }

    static const char* kLabels[kItemCount] = {
        "Resume Game",
        "Save State",
        "Load State",
        "Reset NES",
        "DIP Switches",
        "Display",
        "Volume",
        "Brightness",
        "FPS Overlay",
        "Touch Pad",
        "Screenshot (5s)",
        "Exit to ROM Menu",
    };

    const Rows rows = visibleRows(runner);
    const int row_h = rows.height;
    for (int row = 0; row < rows.count; ++row) {
        const int i = rows.items[row];
        const int y = kListY + row * row_h;
        const bool sel = (i == selected_);

        if (sel) {
            c.fillRoundRect(kPanelX + 10, y + 2, kPanelW - 20, row_h - 4, 6, kColRowSel);
        }

        c.setTextDatum(textdatum_t::middle_left);
        c.setTextSize(2);
        c.setTextColor((i == kItemExit) ? 0xDD57 : TFT_WHITE); // subtle pale pink for Exit
        c.drawString(kLabels[i], kPanelX + 22, y + row_h / 2);

        // Right-side value / controls
        if (i == kItemSaveSlot || i == kItemLoadSlot) {
            for (int s = 0; s < emu::NesRunner::kStateSlots; ++s) {
                int bx = 232 + s * 51;
                int by = y + 5;
                bool exists = runner.hasState(s);
                bool cur = (s == active_slot_);
                uint16_t fill = cur ? 0x04D3 : kColBtn;
                c.fillRoundRect(bx, by, 45, row_h - 10, 5, fill);
                if (exists) {
                    c.fillCircle(bx + 37, by + 7, 3, kColAccent);
                }
                char sn[4];
                std::snprintf(sn, sizeof(sn), "%d", s + 1);
                c.setTextDatum(textdatum_t::middle_center);
                c.setTextColor(TFT_WHITE);
                c.drawString(sn, bx + 20, y + row_h / 2);
            }
        } else if (i == kItemScale) {
            c.setTextDatum(textdatum_t::middle_right);
            c.setTextColor(0x07FF);
            c.drawString(scaleModeName(cfg.scale_mode), kPanelX + kPanelW - 22, y + row_h / 2);
        } else if (i == kItemVolume || i == kItemBrightness) {
            uint8_t val = (i == kItemVolume) ? cfg.volume : cfg.brightness;
            c.fillRoundRect(244, y + 5, 40, row_h - 10, 5, kColBtn);
            c.fillRoundRect(392, y + 5, 40, row_h - 10, 5, kColBtn);
            c.setTextDatum(textdatum_t::middle_center);
            c.setTextColor(TFT_WHITE);
            c.drawString("-", 264, y + row_h / 2);
            c.drawString("+", 412, y + row_h / 2);

            char vb[12];
            std::snprintf(vb, sizeof(vb), "%u%%", static_cast<unsigned>(val));
            c.setTextColor(0x07FF);
            c.drawString(vb, 338, y + row_h / 2);
        } else if (i == kItemFps || i == kItemVirtualPad) {
            bool on = (i == kItemFps) ? cfg.show_fps : cfg.virtual_pad;
            c.fillRoundRect(356, y + 5, 76, row_h - 10, 5, on ? 0x03A0 : kColBtn);
            c.setTextDatum(textdatum_t::middle_center);
            c.setTextColor(on ? kColAccent : kColMuted);
            c.drawString(on ? "ON" : "OFF", 394, y + row_h / 2);
        } else if (i == kItemScreenshot) {
            c.fillRoundRect(356, y + 5, 76, row_h - 10, 5, kColBtn);
            c.setTextDatum(textdatum_t::middle_center);
            c.setTextColor(0xFFE0);
            c.drawString("5 SEC", 394, y + row_h / 2);
        }
    }

    drawToast();

    c.pushSprite(0, 0);
}

} // namespace ui
