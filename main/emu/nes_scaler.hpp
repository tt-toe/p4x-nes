#pragma once

#include <cstdint>

namespace emu {

constexpr int kNesWidth = 256;
constexpr int kNesHeight = 240;
constexpr int kOutWidth = 480;
constexpr int kOutHeight = 480;

enum class ScaleMode : uint8_t {
    kPixel1x = 0,    // 256x240 pixel-perfect centered (or top-shifted when virtual pad active)
    kAspectFit = 1,  // 480x450 aspect-preserved (16:15 NES pixel aspect)
    kFullScreen = 2, // 480x480 full screen
};

struct ScaleViewport {
    int dst_x = 0;
    int dst_y = 0;
    int dst_w = kOutWidth;
    int dst_h = kOutHeight;
};

class NesScaler {
public:
    NesScaler();

    void setScaleMode(ScaleMode mode, bool virtual_pad_active = false);
    ScaleMode scaleMode() const { return mode_; }
    ScaleViewport viewport() const { return viewport_; }

    // Set 64/256-entry RGB888 palette -> converted to native little-endian RGB565 LUT.
    // All 256 slots are populated via (i & 0x3F) mirroring so Nofrendo's BG_TRANS/SP_PIXEL
    // flag bits (0x40/0x80) never index invalid GUI palette colors.
    void setPaletteRgb888(const uint8_t* rgb888, int count);

    // Render 256x240 8-bit indexed NES frame into 480x480 RGB565 output buffer.
    // If rotate180 == true, writes pre-rotated 180 degrees directly for Panel_ST7102 zero-copy.
    void scaleFrame(const uint8_t* src_indices, int src_pitch, uint16_t* dst_rgb565,
                    bool rotate180 = false, bool clear_bars = true) const;

    static uint16_t rgb888ToRgb565(uint8_t r, uint8_t g, uint8_t b) {
        return static_cast<uint16_t>(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
    }

private:
    void rebuildLut();

    ScaleMode mode_ = ScaleMode::kAspectFit;
    bool virtual_pad_active_ = false;
    ScaleViewport viewport_ = {};
    uint16_t palette_[256] = {};
    uint16_t x_lut_[kOutWidth] = {};
    uint16_t y_lut_[kOutHeight] = {};
};

} // namespace emu
