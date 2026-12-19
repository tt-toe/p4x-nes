#pragma once

#include "app_config.hpp"

#include <cstdint>
#include <string>

namespace emu {
class NesRunner;
}

namespace hw {
class AudioOut;
struct PadInput;
}

namespace ui {

enum class PauseMenuResult : uint8_t {
    kStayOpen = 0,
    kResume,
    kScheduleScreenshot,
    kExitToBrowser,
};

class PauseMenu {
public:
    PauseMenu();
    ~PauseMenu();

    void open(const uint16_t* game_fb_rgb565);
    PauseMenuResult update(const hw::PadInput& pad,
                           emu::NesRunner& runner,
                           hw::AudioOut& audio,
                           AppConfig& cfg);
    void render(const emu::NesRunner& runner, const AppConfig& cfg);
    void showToast(const std::string& msg) { setToast(msg); }

private:
    enum ItemIndex : int {
        kItemResume = 0,
        kItemSaveSlot,
        kItemLoadSlot,
        kItemReset,
        kItemDip, // shown only if the game has DIP switches
        kItemScale,
        kItemVolume,
        kItemBrightness,
        kItemFps,
        kItemVirtualPad,
        kItemScreenshot,
        kItemExit,
        kItemCount
    };

    // The rows on screen, for drawing, touch and up/down alike.
    struct Rows {
        int items[kItemCount];
        int count;
        int height; // pixels per row
    };
    static Rows visibleRows(const emu::NesRunner& runner);

    void updateDip(const hw::PadInput& pad, emu::NesRunner& runner);
    void renderDip(const emu::NesRunner& runner);
    void closeDip(emu::NesRunner& runner);
    void drawToast();

    void setToast(const std::string& msg);
    PauseMenuResult activateItem(int item, int dir,
                                 emu::NesRunner& runner,
                                 hw::AudioOut& audio,
                                 AppConfig& cfg);

    int selected_ = 0; // an ItemIndex, not a row
    bool dip_open_ = false;
    int dip_selected_ = 0;
    int active_slot_ = 0; // 0..3
    bool dirty_ = true;
    bool prev_touch_ = false;
    std::string toast_msg_;
    uint32_t toast_until_ms_ = 0;
    const uint16_t* bg_fb_ = nullptr;
};

} // namespace ui
