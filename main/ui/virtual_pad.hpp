#pragma once

#include <cstdint>

namespace ui {

struct TouchPoint {
    int x = 0;
    int y = 0;
    bool pressed = false;
    bool just_pressed = false;
};

struct VirtualPadResult {
    uint8_t pad_mask = 0;
    bool open_menu_requested = false;
};

class VirtualPad {
public:
    // Evaluate multi-touch points for virtual controller + pause menu trigger.
    // When enabled == false: tapping anywhere on screen triggers pause menu.
    // When enabled == true: tapping top-center MENU pill triggers pause menu;
    // lower half acts as multi-touch D-pad + Select/Start + B/A.
    VirtualPadResult update(const TouchPoint* points, int count, bool enabled);

    // Draw semi-transparent virtual pad, FPS badge, and/or screenshot countdown badge
    // directly onto 480x480 RGB565 buffer.
    // screenshot_badge: 0=none, 1..5=countdown seconds ("SS 5".."SS 1"), -1="SAVED", -2="SS ERR"
    static void drawOverlay(uint16_t* fb_rgb565, int width, int height,
                            bool draw_pad, uint8_t active_mask,
                            bool draw_fps, float fps,
                            bool rotate180 = false,
                            int screenshot_badge = 0);

private:
    bool prev_any_touch_ = false;
};

} // namespace ui
