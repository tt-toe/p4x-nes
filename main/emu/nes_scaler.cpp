#include "nes_scaler.hpp"

#include <cstring>

namespace emu {

NesScaler::NesScaler() {
    setScaleMode(ScaleMode::kAspectFit, false);
}

void NesScaler::setScaleMode(ScaleMode mode, bool virtual_pad_active) {
    mode_ = mode;
    virtual_pad_active_ = virtual_pad_active;
    rebuildLut();
}

void NesScaler::setPaletteRgb888(const uint8_t* rgb888, int count) {
    if (!rgb888 || count <= 0) {
        return;
    }
    const int base_count = (count < 64) ? count : 64;
    for (int i = 0; i < base_count; ++i) {
        uint16_t c = rgb888ToRgb565(rgb888[i * 3 + 0], rgb888[i * 3 + 1], rgb888[i * 3 + 2]);
        // Mirror across all 4 flag quadrants (0x00, 0x40 SP_PIXEL, 0x80 BG_TRANS, 0xC0 both)
        palette_[i] = c;
        palette_[i + 64] = c;
        palette_[i + 128] = c;
        palette_[i + 192] = c;
    }
}

void NesScaler::rebuildLut() {
    switch (mode_) {
        case ScaleMode::kPixel1x:
            viewport_.dst_w = kNesWidth;
            viewport_.dst_h = kNesHeight;
            viewport_.dst_x = (kOutWidth - kNesWidth) / 2; // 112 (even)
            viewport_.dst_y = virtual_pad_active_ ? 36 : (kOutHeight - kNesHeight) / 2;
            break;
        case ScaleMode::kAspectFit:
            viewport_.dst_w = kOutWidth; // 480 (even)
            viewport_.dst_h = 450;       // 240 * (480 / 256) = 450
            viewport_.dst_x = 0;
            viewport_.dst_y = (kOutHeight - viewport_.dst_h) / 2; // 15
            break;
        case ScaleMode::kFullScreen:
        default:
            viewport_.dst_w = kOutWidth;
            viewport_.dst_h = kOutHeight;
            viewport_.dst_x = 0;
            viewport_.dst_y = 0;
            break;
    }

    for (int x = 0; x < viewport_.dst_w; ++x) {
        x_lut_[x] = static_cast<uint16_t>((x * kNesWidth) / viewport_.dst_w);
    }
    for (int y = 0; y < viewport_.dst_h; ++y) {
        y_lut_[y] = static_cast<uint16_t>((y * kNesHeight) / viewport_.dst_h);
    }
}

void NesScaler::scaleFrame(const uint8_t* src_indices, int src_pitch, uint16_t* dst_rgb565,
                           bool rotate180, bool clear_bars) const {
    if (!src_indices || !dst_rgb565) {
        return;
    }

    const int dst_x = viewport_.dst_x;
    const int dst_y = viewport_.dst_y;
    const int dst_w = viewport_.dst_w;
    const int dst_h = viewport_.dst_h;
    const uint16_t* pal = palette_;

    if (!rotate180) {
        if (clear_bars) {
            if (dst_y > 0) {
                std::memset(dst_rgb565, 0, static_cast<size_t>(dst_y) * kOutWidth * sizeof(uint16_t));
            }
            const int bottom_y = dst_y + dst_h;
            if (bottom_y < kOutHeight) {
                std::memset(dst_rgb565 + bottom_y * kOutWidth, 0,
                            static_cast<size_t>(kOutHeight - bottom_y) * kOutWidth * sizeof(uint16_t));
            }
        }

        if (mode_ == ScaleMode::kPixel1x) {
            for (int y = 0; y < dst_h; ++y) {
                const uint8_t* src_row = src_indices + y * src_pitch;
                uint16_t* dst_row = dst_rgb565 + (dst_y + y) * kOutWidth;
                if (clear_bars && dst_x > 0) {
                    std::memset(dst_row, 0, static_cast<size_t>(dst_x) * sizeof(uint16_t));
                    std::memset(dst_row + dst_x + dst_w, 0,
                                static_cast<size_t>(kOutWidth - (dst_x + dst_w)) * sizeof(uint16_t));
                }
                auto* out32 = reinterpret_cast<uint32_t*>(dst_row + dst_x);
                for (int x = 0; x < dst_w; x += 2) {
                    uint32_t p0 = pal[src_row[x]];
                    uint32_t p1 = pal[src_row[x + 1]];
                    out32[x >> 1] = p0 | (p1 << 16);
                }
            }
            return;
        }

        int prev_src_y = -1;
        for (int y = 0; y < dst_h; ++y) {
            const int src_y = y_lut_[y];
            uint16_t* dst_row = dst_rgb565 + (dst_y + y) * kOutWidth + dst_x;
            if (src_y == prev_src_y && y > 0) {
                std::memcpy(dst_row, dst_rgb565 + (dst_y + y - 1) * kOutWidth + dst_x,
                            static_cast<size_t>(dst_w) * sizeof(uint16_t));
                continue;
            }
            prev_src_y = src_y;

            const uint8_t* src_row = src_indices + src_y * src_pitch;
            auto* out32 = reinterpret_cast<uint32_t*>(dst_row);
            for (int x = 0; x < dst_w; x += 2) {
                uint32_t p0 = pal[src_row[x_lut_[x]]];
                uint32_t p1 = pal[src_row[x_lut_[x + 1]]];
                out32[x >> 1] = p0 | (p1 << 16);
            }
        }
        return;
    }

    // --- Fast 180-degree pre-rotated path (direct to ST7102 MIPI-DSI framebuffer) ---
    // Physical pixel (px, py) corresponds to logical pixel (479 - px, 479 - py).
    const int phys_x0 = kOutWidth - (dst_x + dst_w);
    const int phys_y0 = kOutHeight - (dst_y + dst_h);

    if (clear_bars) {
        if (phys_y0 > 0) {
            std::memset(dst_rgb565, 0, static_cast<size_t>(phys_y0) * kOutWidth * sizeof(uint16_t));
        }
        const int phys_y1 = phys_y0 + dst_h;
        if (phys_y1 < kOutHeight) {
            std::memset(dst_rgb565 + phys_y1 * kOutWidth, 0,
                        static_cast<size_t>(kOutHeight - phys_y1) * kOutWidth * sizeof(uint16_t));
        }
    }

    if (mode_ == ScaleMode::kPixel1x) {
        for (int py = 0; py < dst_h; ++py) {
            const int src_y = (dst_h - 1) - py;
            const uint8_t* src_row = src_indices + src_y * src_pitch;
            uint16_t* dst_row = dst_rgb565 + (phys_y0 + py) * kOutWidth;
            if (clear_bars && phys_x0 > 0) {
                std::memset(dst_row, 0, static_cast<size_t>(phys_x0) * sizeof(uint16_t));
                std::memset(dst_row + phys_x0 + dst_w, 0,
                            static_cast<size_t>(kOutWidth - (phys_x0 + dst_w)) * sizeof(uint16_t));
            }
            auto* out32 = reinterpret_cast<uint32_t*>(dst_row + phys_x0);
            for (int px = 0; px < dst_w; px += 2) {
                int sx0 = (dst_w - 1) - px;
                uint32_t p0 = pal[src_row[sx0]];
                uint32_t p1 = pal[src_row[sx0 - 1]];
                out32[px >> 1] = p0 | (p1 << 16);
            }
        }
        return;
    }

    int prev_src_y = -1;
    for (int py = 0; py < dst_h; ++py) {
        const int log_y = (dst_h - 1) - py;
        const int src_y = y_lut_[log_y];
        uint16_t* dst_row = dst_rgb565 + (phys_y0 + py) * kOutWidth + phys_x0;

        if (src_y == prev_src_y && py > 0) {
            std::memcpy(dst_row, dst_rgb565 + (phys_y0 + py - 1) * kOutWidth + phys_x0,
                        static_cast<size_t>(dst_w) * sizeof(uint16_t));
            continue;
        }
        prev_src_y = src_y;

        const uint8_t* src_row = src_indices + src_y * src_pitch;
        auto* out32 = reinterpret_cast<uint32_t*>(dst_row);
        for (int px = 0; px < dst_w; px += 2) {
            int lx = (dst_w - 1) - px;
            uint32_t p0 = pal[src_row[x_lut_[lx]]];
            uint32_t p1 = pal[src_row[x_lut_[lx - 1]]];
            out32[px >> 1] = p0 | (p1 << 16);
        }
    }
}

} // namespace emu
