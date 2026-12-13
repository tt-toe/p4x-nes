#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hw {
struct PadInput;
}

namespace ui {

struct RomEntry {
    std::string name;
    bool is_dir = false;
    bool is_parent = false;
    uint32_t size_bytes = 0;
    bool is_builtin = false;
    std::string builtin_uri;
};

// Pure path/filtering/sorting helpers (host-testable)
bool isHiddenName(const std::string& name);
bool isNesFilename(const std::string& name);
std::string parentDirectory(const std::string& dir, const std::string& root);
std::string joinPath(const std::string& dir, const std::string& child);
void sortRomEntries(std::vector<RomEntry>& entries);

struct BrowserAction {
    bool launch_rom = false;
    bool cycle_faces_bottom = false;
    std::string rom_path;
};

class RomBrowser {
public:
    RomBrowser();
    ~RomBrowser();

    void init(const std::string& root_dir, const std::string& initial_dir);
    void refresh();

    // Handle touch & combined gamepad input; returns launch_rom=true when user selects a .nes file.
    BrowserAction update(const hw::PadInput& pad);
    void render(bool faces_connected, const char* faces_label, bool usb_connected, const std::string& error_banner = "");
    void markDirty() { dirty_ = true; }

    const std::string& currentDir() const { return current_dir_; }

private:
    void enterDirectory(const std::string& dir);
    void ensureSelectionVisible();

    std::string root_dir_ = "/sdcard";
    std::string home_dir_ = "/sdcard";
    std::string current_dir_ = "/sdcard";
    std::vector<RomEntry> entries_;

    int selected_ = 0;
    int scroll_top_ = 0;
    bool dirty_ = true;
    bool sd_error_ = false;

    // Touch drag tracking
    bool touch_active_ = false;
    bool touch_dragged_ = false;
    int touch_start_x_ = 0;
    int touch_start_y_ = 0;
    int touch_last_x_ = 0;
    int touch_last_y_ = 0;
    int drag_accum_y_ = 0;
};

} // namespace ui
