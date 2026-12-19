#include "nes_scaler.hpp"

#include <cstring>

namespace emu {

namespace {

// Expand one 256-pixel row to 480 pixels and write it to two rows at once.
// 256:480 is 8:15, so every 8 source pixels become 7 doubled pixels and 1 single one. This is
// exactly dst[x] = src[x * 256 / 480]. Two such groups fill 15 aligned 32-bit words.
// Pass the same pointer twice when the row is shown only once.
void expandRow(const uint8_t* s, const uint16_t* pal, uint32_t* d0, uint32_t* d1) {
    const auto put = [&d0, &d1](uint32_t left, uint32_t right) {
        const uint32_t v = left | (right << 16);
        *d0++ = v;
        *d1++ = v;
    };
    for (const uint8_t* end = s + kNesWidth; s != end; s += 16) {
        for (int i = 0; i < 7; ++i) {
            const uint32_t p = pal[s[i]];
            put(p, p);
        }
        uint32_t prev = pal[s[8]];
        put(pal[s[7]], prev);
        for (int i = 9; i < 16; ++i) {
            const uint32_t p = pal[s[i]];
            put(prev, p);
            prev = p;
        }
    }
}

// Same as expandRow(), mirrored left to right.
void expandRowMirrored(const uint8_t* s, const uint16_t* pal, uint32_t* d0, uint32_t* d1) {
    const auto put = [&d0, &d1](uint32_t left, uint32_t right) {
        const uint32_t v = left | (right << 16);
        *d0++ = v;
        *d1++ = v;
    };
    for (const uint8_t* g = s + kNesWidth - 16; g >= s; g -= 16) {
        uint32_t prev = pal[g[15]];
        for (int i = 14; i >= 8; --i) {
            const uint32_t p = pal[g[i]];
            put(prev, p);
            prev = p;
        }
        put(prev, pal[g[7]]);
        for (int i = 6; i >= 0; --i) {
            const uint32_t p = pal[g[i]];
            put(p, p);
        }
    }
}

} // namespace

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

    for (int y = 0; y < viewport_.dst_h; ++y) {
        y_lut_[y] = static_cast<uint16_t>((y * kNesHeight) / viewport_.dst_h);
    }
}

void NesScaler::scaleFrame(const uint8_t* src_indices, int src_pitch, uint16_t* dst_rgb565,
                           bool rotate180, bool clear_bars) const {
    scaleRows(src_indices, src_pitch, dst_rgb565, rotate180, clear_bars, 0, kOutHeight);
}

// Writes only the output rows row_begin to row_end - 1 (physical rows when rotate180 is set). Every
// written row is the same as with scaleFrame(). dst_rgb565 points to the start of row dst_row0.
void NesScaler::scaleRows(const uint8_t* src_indices, int src_pitch, uint16_t* dst_rgb565,
                          bool rotate180, bool clear_bars, int row_begin, int row_end, int dst_row0) const {
    if (!src_indices || !dst_rgb565) {
        return;
    }
    row_begin = row_begin < 0 ? 0 : row_begin;
    row_end = row_end > kOutHeight ? kOutHeight : row_end;
    if (row_begin >= row_end) {
        return;
    }

    const int dst_x = viewport_.dst_x;
    const int dst_y = viewport_.dst_y;
    const int dst_w = viewport_.dst_w;
    const int dst_h = viewport_.dst_h;
    const uint16_t* pal = palette_;
    // Output rows of the picture and the side bars, as in the frame before rotation
    const int pic_x = rotate180 ? kOutWidth - (dst_x + dst_w) : dst_x;
    const int pic_y = rotate180 ? kOutHeight - (dst_y + dst_h) : dst_y;
    const auto inside = [row_begin, row_end](int row) { return row >= row_begin && row < row_end; };
    const auto clearRows = [&](int from, int to) {
        from = from < row_begin ? row_begin : from;
        to = to > row_end ? row_end : to;
        if (from < to) {
            std::memset(dst_rgb565 + (from - dst_row0) * kOutWidth, 0,
                        static_cast<size_t>(to - from) * kOutWidth * sizeof(uint16_t));
        }
    };

    if (clear_bars) {
        clearRows(0, pic_y);
        clearRows(pic_y + dst_h, kOutHeight);
    }

    if (mode_ == ScaleMode::kPixel1x) {
        const int first = (row_begin - pic_y) > 0 ? row_begin - pic_y : 0;
        const int last = (row_end - pic_y) < dst_h ? row_end - pic_y : dst_h;
        for (int y = first; y < last; ++y) {
            const uint8_t* src_row = src_indices + (rotate180 ? (dst_h - 1) - y : y) * src_pitch;
            uint16_t* dst_row = dst_rgb565 + (pic_y + y - dst_row0) * kOutWidth;
            if (clear_bars && pic_x > 0) {
                std::memset(dst_row, 0, static_cast<size_t>(pic_x) * sizeof(uint16_t));
                std::memset(dst_row + pic_x + dst_w, 0,
                            static_cast<size_t>(kOutWidth - (pic_x + dst_w)) * sizeof(uint16_t));
            }
            auto* out32 = reinterpret_cast<uint32_t*>(dst_row + pic_x);
            if (!rotate180) {
                for (int x = 0; x < dst_w; x += 2) {
                    uint32_t p0 = pal[src_row[x]];
                    uint32_t p1 = pal[src_row[x + 1]];
                    out32[x >> 1] = p0 | (p1 << 16);
                }
            } else {
                for (int px = 0; px < dst_w; px += 2) {
                    int sx0 = (dst_w - 1) - px;
                    uint32_t p0 = pal[src_row[sx0]];
                    uint32_t p1 = pal[src_row[sx0 - 1]];
                    out32[px >> 1] = p0 | (p1 << 16);
                }
            }
        }
        return;
    }

    // Each source row is shown once or twice, never more: write both output rows at once.
    for (int y = 0; y < dst_h;) {
        const int log_y = rotate180 ? (dst_h - 1) - y : y;
        const int src_y = y_lut_[log_y];
        const bool twice = rotate180 ? (log_y > 0) && (y_lut_[log_y - 1] == src_y)
                                     : (y + 1 < dst_h) && (y_lut_[y + 1] == src_y);
        const int out0 = pic_y + y;
        const int out1 = twice ? out0 + 1 : out0;
        if (inside(out0) || inside(out1)) {
            const int a = inside(out0) ? out0 : out1;
            const int b = inside(out1) ? out1 : out0;
            auto* row0 = reinterpret_cast<uint32_t*>(dst_rgb565 + (a - dst_row0) * kOutWidth);
            auto* row1 = reinterpret_cast<uint32_t*>(dst_rgb565 + (b - dst_row0) * kOutWidth);
            if (rotate180) {
                expandRowMirrored(src_indices + src_y * src_pitch, pal, row0, row1);
            } else {
                expandRow(src_indices + src_y * src_pitch, pal, row0, row1);
            }
        } else if (out0 >= row_end) {
            break;
        }
        y += twice ? 2 : 1;
    }
}

} // namespace emu
