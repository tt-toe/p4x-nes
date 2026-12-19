#include "rom_browser.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

#ifndef HOST_UNIT_TEST
#include "emu/builtin_roms.hpp"
#include "hw/board_p4x.hpp"
#include "hw/faces_gb.hpp"
#include <M5Unified.h>
#include <dirent.h>
#include <sys/stat.h>
#endif

namespace ui {

namespace {

std::string toLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string trimTrailingSlash(const std::string& p) {
    std::string out = p;
    while (out.size() > 1 && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

} // namespace

bool isHiddenName(const std::string& name) {
    if (name.empty()) return true;
    if (name == "." || name == "..") return true;
    if (name[0] == '.') return true;
    if (name == "System Volume Information") return true;
    return false;
}

bool isNesFilename(const std::string& name) {
    if (name.size() < 5) return false;
    std::string ext = toLowerAscii(name.substr(name.size() - 4));
    // Also compressed ROMs, which NesRunner::loadRom() unpacks (emu/rom_archive.cpp)
    return ext == ".nes" || ext == ".zip" || ext.substr(1) == ".7z" || ext.substr(1) == ".gz";
}

std::string parentDirectory(const std::string& dir, const std::string& root) {
    std::string d = trimTrailingSlash(dir);
    std::string r = trimTrailingSlash(root);
    if (d == r || d.size() <= r.size()) {
        return r;
    }
    size_t slash = d.find_last_of('/');
    if (slash == std::string::npos || slash < r.size()) {
        return r;
    }
    return d.substr(0, slash);
}

std::string joinPath(const std::string& dir, const std::string& child) {
    if (dir.empty()) return child;
    if (dir.back() == '/') return dir + child;
    return dir + "/" + child;
}

void sortRomEntries(std::vector<RomEntry>& entries) {
    std::sort(entries.begin(), entries.end(), [](const RomEntry& a, const RomEntry& b) {
        if (a.is_parent != b.is_parent) return a.is_parent;
        if (a.is_builtin != b.is_builtin) return a.is_builtin;
        if (a.is_dir != b.is_dir) return a.is_dir;
        return toLowerAscii(a.name) < toLowerAscii(b.name);
    });
}

#ifndef HOST_UNIT_TEST

namespace {
constexpr int kHeaderH = 52;
constexpr int kFooterH = 44;
constexpr int kRowH = 38;
constexpr int kVisibleRows = (hw::kScreenHeight - kHeaderH - kFooterH) / kRowH; // 10 rows
constexpr int kListY = kHeaderH;

constexpr uint16_t kColBg        = 0x0841; // deep navy-charcoal
constexpr uint16_t kColHeader    = 0x10A4;
constexpr uint16_t kColFooter    = 0x10A4;
constexpr uint16_t kColRowAlt    = 0x1082;
constexpr uint16_t kColSelect    = 0x2295; // vivid blue highlight
constexpr uint16_t kColFolder    = 0xFD20; // amber
constexpr uint16_t kColRom       = 0xFFFF; // white
constexpr uint16_t kColMuted     = 0x9CF3;
constexpr uint16_t kColAccent    = 0x07E0; // green
constexpr uint16_t kColError     = 0xF800;

M5Canvas* s_canvas = nullptr;

bool dirExists(const std::string& path) {
    struct stat st {};
    return (stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode));
}
} // namespace

RomBrowser::RomBrowser() = default;

RomBrowser::~RomBrowser() {
    if (s_canvas) {
        s_canvas->deleteSprite();
        delete s_canvas;
        s_canvas = nullptr;
    }
}

void RomBrowser::init(const std::string& root_dir, const std::string& initial_dir) {
    root_dir_ = trimTrailingSlash(root_dir);
    if (!s_canvas) {
        s_canvas = new M5Canvas(&M5.Display);
        s_canvas->setPsram(true);
        s_canvas->setColorDepth(16);
        s_canvas->createSprite(hw::kScreenWidth, hw::kScreenHeight);
    }

    std::string start = root_dir_;
    if (!initial_dir.empty() && dirExists(initial_dir)) {
        start = trimTrailingSlash(initial_dir);
    } else if (dirExists(joinPath(root_dir_, "nes"))) {
        start = joinPath(root_dir_, "nes");
    } else if (dirExists(joinPath(root_dir_, "NES"))) {
        start = joinPath(root_dir_, "NES");
    }

    home_dir_ = start;
    enterDirectory(start);
}

void RomBrowser::enterDirectory(const std::string& dir) {
    current_dir_ = trimTrailingSlash(dir);
    selected_ = 0;
    scroll_top_ = 0;
    refresh();
}

void RomBrowser::refresh() {
    entries_.clear();
    sd_error_ = false;
    dirty_ = true;

    // Always include built-in demo ROM(s) at root or when SD is absent
    auto appendBuiltins = [&]() {
        for (size_t i = 0; i < emu::getBuiltinRomCount(); ++i) {
            emu::BuiltinRomInfo info = emu::getBuiltinRom(i);
            RomEntry e;
            e.name = info.display_name;
            e.is_dir = false;
            e.is_builtin = true;
            e.size_bytes = static_cast<uint32_t>(info.size);
            e.builtin_uri = info.uri;
            entries_.push_back(std::move(e));
        }
    };

    if (!hw::BoardP4X::isSdMounted()) {
        if (!hw::BoardP4X::mountSdCard()) {
            sd_error_ = true;
            appendBuiltins();
            selected_ = 0;
            scroll_top_ = 0;
            return;
        }
        hw::BoardP4X::ensureAppDirs();
    }

    if (current_dir_ != root_dir_) {
        RomEntry parent;
        parent.name = "..";
        parent.is_dir = true;
        parent.is_parent = true;
        entries_.push_back(parent);
    }
    if (current_dir_ == root_dir_ || current_dir_ == home_dir_) {
        appendBuiltins();
    }

    DIR* dp = opendir(current_dir_.c_str());
    if (!dp) {
        if (current_dir_ != root_dir_) {
            current_dir_ = root_dir_;
            dp = opendir(current_dir_.c_str());
        }
        if (!dp) {
            sd_error_ = true;
            if (entries_.empty()) {
                appendBuiltins();
            }
            selected_ = 0;
            scroll_top_ = 0;
            return;
        }
    }

    struct dirent* ent = nullptr;
    while ((ent = readdir(dp)) != nullptr) {
        std::string name(ent->d_name);
        if (isHiddenName(name)) {
            continue;
        }
        std::string full = joinPath(current_dir_, name);
        struct stat st {};
        if (stat(full.c_str(), &st) != 0) {
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            RomEntry e;
            e.name = name;
            e.is_dir = true;
            entries_.push_back(std::move(e));
        } else if (S_ISREG(st.st_mode) && isNesFilename(name)) {
            RomEntry e;
            e.name = name;
            e.is_dir = false;
            e.size_bytes = static_cast<uint32_t>(st.st_size);
            entries_.push_back(std::move(e));
        }
    }
    closedir(dp);

    sortRomEntries(entries_);
    if (selected_ >= static_cast<int>(entries_.size())) {
        selected_ = entries_.empty() ? 0 : static_cast<int>(entries_.size()) - 1;
    }
    ensureSelectionVisible();
}

void RomBrowser::ensureSelectionVisible() {
    if (selected_ < scroll_top_) {
        scroll_top_ = selected_;
    } else if (selected_ >= scroll_top_ + kVisibleRows) {
        scroll_top_ = selected_ - kVisibleRows + 1;
    }
    int max_top = static_cast<int>(entries_.size()) - kVisibleRows;
    if (max_top < 0) max_top = 0;
    if (scroll_top_ > max_top) scroll_top_ = max_top;
    if (scroll_top_ < 0) scroll_top_ = 0;
}

BrowserAction RomBrowser::update(const hw::PadInput& pad) {
    BrowserAction act;

    auto activateSelected = [&]() {
        if (entries_.empty() || selected_ < 0 || selected_ >= static_cast<int>(entries_.size())) {
            return;
        }
        const RomEntry& e = entries_[selected_];
        if (e.is_parent) {
            enterDirectory(parentDirectory(current_dir_, root_dir_));
        } else if (e.is_dir) {
            enterDirectory(joinPath(current_dir_, e.name));
        } else {
            act.launch_rom = true;
            act.rom_path = e.is_builtin ? e.builtin_uri : joinPath(current_dir_, e.name);
        }
    };

    // Faces Gameboy / USB-A Gamepad navigation
    const uint8_t rep = pad.repeated;
    const uint8_t jp = pad.just_pressed;

    if (!entries_.empty()) {
        if (rep & hw::kBtnUp) {
            selected_ = (selected_ > 0) ? (selected_ - 1) : (static_cast<int>(entries_.size()) - 1);
            ensureSelectionVisible();
            dirty_ = true;
        } else if (rep & hw::kBtnDown) {
            selected_ = (selected_ + 1 < static_cast<int>(entries_.size())) ? (selected_ + 1) : 0;
            ensureSelectionVisible();
            dirty_ = true;
        } else if (rep & hw::kBtnLeft) {
            selected_ = std::max(0, selected_ - kVisibleRows);
            ensureSelectionVisible();
            dirty_ = true;
        } else if (rep & hw::kBtnRight) {
            selected_ = std::min(static_cast<int>(entries_.size()) - 1, selected_ + kVisibleRows);
            ensureSelectionVisible();
            dirty_ = true;
        }

        if (jp & (hw::kBtnA | hw::kBtnStart)) {
            activateSelected();
            return act;
        }
        if ((jp & hw::kBtnB) && current_dir_ != root_dir_) {
            enterDirectory(parentDirectory(current_dir_, root_dir_));
            return act;
        }
        if (jp & hw::kBtnSelect) {
            act.cycle_faces_bottom = true;
            dirty_ = true;
            return act;
        }
    }

    // Touch navigation (tap & drag scroll)
    auto t = M5.Touch.getDetail(0);
    if (t.isPressed()) {
        if (!touch_active_) {
            touch_active_ = true;
            touch_dragged_ = false;
            touch_start_x_ = t.x;
            touch_start_y_ = t.y;
            touch_last_x_ = t.x;
            touch_last_y_ = t.y;
            drag_accum_y_ = 0;
        } else {
            int dy = t.y - touch_last_y_;
            touch_last_x_ = t.x;
            touch_last_y_ = t.y;
            if (std::abs(t.y - touch_start_y_) > 14 || std::abs(t.x - touch_start_x_) > 24) {
                touch_dragged_ = true;
            }
            if (touch_dragged_ && !entries_.empty()) {
                drag_accum_y_ += dy;
                while (drag_accum_y_ >= kRowH) {
                    if (scroll_top_ > 0) {
                        --scroll_top_;
                        dirty_ = true;
                    }
                    drag_accum_y_ -= kRowH;
                }
                while (drag_accum_y_ <= -kRowH) {
                    int max_top = std::max(0, static_cast<int>(entries_.size()) - kVisibleRows);
                    if (scroll_top_ < max_top) {
                        ++scroll_top_;
                        dirty_ = true;
                    }
                    drag_accum_y_ += kRowH;
                }
            }
        }
    } else if (touch_active_) {
        touch_active_ = false;
        if (!touch_dragged_) {
            const int x = touch_last_x_;
            const int y = touch_last_y_;

            if (y < kHeaderH) {
                // Header [< UP] button on left, [FACES1/2/3] selector on right
                if (x < 96 && current_dir_ != root_dir_) {
                    enterDirectory(parentDirectory(current_dir_, root_dir_));
                } else if (x >= 350) {
                    act.cycle_faces_bottom = true;
                    dirty_ = true;
                }
            } else if (y >= kListY && y < kListY + kVisibleRows * kRowH) {
                int row = (y - kListY) / kRowH;
                int idx = scroll_top_ + row;
                if (idx >= 0 && idx < static_cast<int>(entries_.size())) {
                    selected_ = idx;
                    dirty_ = true;
                    activateSelected();
                }
            } else if (sd_error_ && y >= hw::kScreenHeight - kFooterH) {
                refresh();
            }
        }
    }

    return act;
}

void RomBrowser::render(bool faces_connected, const char* faces_label, bool usb_connected, const std::string& error_banner) {
    if (!dirty_ && error_banner.empty()) {
        return;
    }
    dirty_ = false;

    auto& c = *s_canvas;
    c.fillScreen(kColBg);
    c.setTextDatum(textdatum_t::middle_left);

    // Header
    c.fillRect(0, 0, hw::kScreenWidth, kHeaderH, kColHeader);
    c.drawFastHLine(0, kHeaderH - 1, hw::kScreenWidth, 0x39E7);

    if (current_dir_ != root_dir_) {
        c.fillRoundRect(8, 8, 76, 36, 6, 0x2965);
        c.setTextColor(TFT_WHITE);
        c.setTextSize(2);
        c.drawString("< UP", 18, 26);
    } else {
        c.setTextColor(0xFD20);
        c.setTextSize(2);
        c.drawString("P4X NES", 12, 26);
    }

    // Current directory path (trimmed to fit)
    std::string disp_path = current_dir_;
    if (disp_path.rfind(root_dir_, 0) == 0) {
        disp_path = disp_path.substr(root_dir_.size());
        if (disp_path.empty()) disp_path = "/";
    }
    if (disp_path.size() > 20) {
        disp_path = "..." + disp_path.substr(disp_path.size() - 17);
    }
    c.setTextColor(TFT_WHITE);
    c.setTextSize(2);
    c.drawString(disp_path.c_str(), 102, 26);

    // USB-A gamepad badge (shown when connected)
    if (usb_connected) {
        c.fillRoundRect(310, 8, 52, 36, 6, 0x04D3);
        c.setTextColor(TFT_WHITE);
        c.setTextSize(2);
        c.setTextDatum(textdatum_t::middle_center);
        c.drawString("USB", 336, 26);
        c.setTextDatum(textdatum_t::middle_left);
    }

    // Faces1/2/3 Bottom selector button (top-right)
    c.fillRoundRect(368, 8, 104, 36, 6, faces_connected ? 0x03A0 : 0x2965);
    c.drawRoundRect(368, 8, 104, 36, 6, faces_connected ? kColAccent : 0x7BEF);
    c.setTextColor(faces_connected ? kColAccent : TFT_WHITE);
    c.setTextSize(2);
    c.setTextDatum(textdatum_t::middle_center);
    c.drawString(faces_label ? faces_label : "FACES1", 420, 26);
    c.setTextDatum(textdatum_t::middle_left);

    if (entries_.empty()) {
        c.setTextDatum(textdatum_t::middle_center);
        c.setTextColor(kColMuted);
        c.setTextSize(2);
        c.drawString("No .nes files or folders here", 240, 220);
    } else {
        for (int row = 0; row < kVisibleRows; ++row) {
            int idx = scroll_top_ + row;
            if (idx >= static_cast<int>(entries_.size())) break;

            const RomEntry& e = entries_[idx];
            const int y = kListY + row * kRowH;
            const bool is_sel = (idx == selected_);

            uint16_t bg = is_sel ? kColSelect : ((row & 1) ? kColRowAlt : kColBg);
            c.fillRect(0, y, hw::kScreenWidth, kRowH, bg);

            if (is_sel) {
                c.fillRect(0, y, 6, kRowH, kColAccent);
            }

            // Icon tag
            c.setTextSize(2);
            if (e.is_parent) {
                c.setTextColor(kColFolder);
                c.drawString("[..]", 16, y + kRowH / 2);
            } else if (e.is_builtin) {
                c.setTextColor(0xF81F); // neon magenta for built-in demo ROM
                c.drawString("[DEMO]", 10, y + kRowH / 2);
            } else if (e.is_dir) {
                c.setTextColor(kColFolder);
                c.drawString("[DIR]", 14, y + kRowH / 2);
            } else {
                c.setTextColor(0x07FF);
                c.drawString("[NES]", 14, y + kRowH / 2);
            }

            // Entry name (truncated cleanly)
            std::string label = e.name;
            if (label.size() > 26) {
                label = label.substr(0, 23) + "...";
            }
            c.setTextColor(e.is_dir ? kColFolder : (e.is_builtin ? 0xFFE0 : kColRom));
            c.drawString(label.c_str(), 88, y + kRowH / 2);

            // File size on right for ROMs
            if (!e.is_dir && e.size_bytes > 0) {
                char sz[16];
                std::snprintf(sz, sizeof(sz), "%luK", static_cast<unsigned long>((e.size_bytes + 1023) / 1024));
                c.setTextDatum(textdatum_t::middle_right);
                c.setTextColor(kColMuted);
                c.setTextSize(1);
                c.drawString(sz, hw::kScreenWidth - 14, y + kRowH / 2);
                c.setTextDatum(textdatum_t::middle_left);
            }
        }

        // Scrollbar on right edge when needed
        if (static_cast<int>(entries_.size()) > kVisibleRows) {
            const int bar_area_h = kVisibleRows * kRowH;
            int thumb_h = std::max(24, (bar_area_h * kVisibleRows) / static_cast<int>(entries_.size()));
            int max_top = static_cast<int>(entries_.size()) - kVisibleRows;
            int thumb_y = kListY + ((bar_area_h - thumb_h) * scroll_top_) / max_top;
            c.fillRect(hw::kScreenWidth - 5, kListY, 4, bar_area_h, 0x2104);
            c.fillRect(hw::kScreenWidth - 5, thumb_y, 4, thumb_h, 0x7BEF);
        }
    }

    // Error banner toast if any
    if (!error_banner.empty()) {
        c.fillRoundRect(30, 386, 420, 40, 8, 0x8000);
        c.drawRoundRect(30, 386, 420, 40, 8, kColError);
        c.setTextDatum(textdatum_t::middle_center);
        c.setTextColor(TFT_WHITE);
        c.setTextSize(2);
        c.drawString(error_banner.c_str(), 240, 406);
        c.setTextDatum(textdatum_t::middle_left);
    }

    // Footer
    c.fillRect(0, hw::kScreenHeight - kFooterH, hw::kScreenWidth, kFooterH, kColFooter);
    c.drawFastHLine(0, hw::kScreenHeight - kFooterH, hw::kScreenWidth, 0x39E7);
    c.setTextColor(sd_error_ ? 0xFD20 : kColMuted);
    c.setTextSize(1);
    c.drawString(sd_error_ ? "No microSD (Built-in Demo) - Tap footer to retry"
                           : "Tap/A:Play B:Back SEL/TopRight:Faces1-3",
                 14, hw::kScreenHeight - kFooterH / 2);

    if (!entries_.empty()) {
        char pg[24];
        std::snprintf(pg, sizeof(pg), "%d / %d", selected_ + 1, static_cast<int>(entries_.size()));
        c.setTextDatum(textdatum_t::middle_right);
        c.setTextColor(TFT_WHITE);
        c.setTextSize(2);
        c.drawString(pg, hw::kScreenWidth - 14, hw::kScreenHeight - kFooterH / 2);
    }

    c.pushSprite(0, 0);
}

#endif // !HOST_UNIT_TEST

} // namespace ui
