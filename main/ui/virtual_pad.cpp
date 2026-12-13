#include "virtual_pad.hpp"

#include "hw/faces_gb.hpp"

#include <cstdio>
#include <cstdlib>

namespace ui {
namespace {

// Blend RGB565 pixel with a solid color using alpha in [0..255]
inline uint16_t blend565(uint16_t bg, uint16_t fg, uint8_t alpha) {
    uint32_t inv = 255u - alpha;
    uint32_t r = (((bg >> 11) & 0x1Fu) * inv + ((fg >> 11) & 0x1Fu) * alpha) / 255u;
    uint32_t g = (((bg >> 5) & 0x3Fu) * inv + ((fg >> 5) & 0x3Fu) * alpha) / 255u;
    uint32_t b = ((bg & 0x1Fu) * inv + (fg & 0x1Fu) * alpha) / 255u;
    return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

inline uint16_t& fbPixel(uint16_t* fb, int w, int h, int x, int y, bool rot180) {
    if (rot180) {
        return fb[(h - 1 - y) * w + (w - 1 - x)];
    }
    return fb[y * w + x];
}

void fillRectAlpha(uint16_t* fb, int w, int h, int x0, int y0, int rw, int rh,
                   uint16_t color, uint8_t alpha, bool rot180) {
    int x1 = x0 + rw;
    int y1 = y0 + rh;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            uint16_t& px = fbPixel(fb, w, h, x, y, rot180);
            px = blend565(px, color, alpha);
        }
    }
}

void drawRectBorder(uint16_t* fb, int w, int h, int x0, int y0, int rw, int rh,
                    uint16_t color, uint8_t alpha, bool rot180) {
    fillRectAlpha(fb, w, h, x0, y0, rw, 2, color, alpha, rot180);
    fillRectAlpha(fb, w, h, x0, y0 + rh - 2, rw, 2, color, alpha, rot180);
    fillRectAlpha(fb, w, h, x0, y0 + 2, 2, rh - 4, color, alpha, rot180);
    fillRectAlpha(fb, w, h, x0 + rw - 2, y0 + 2, 2, rh - 4, color, alpha, rot180);
}

void fillCircleAlpha(uint16_t* fb, int w, int h, int cx, int cy, int r,
                     uint16_t color, uint8_t alpha, bool rot180) {
    int r2 = r * r;
    int y0 = cy - r < 0 ? 0 : cy - r;
    int y1 = cy + r >= h ? h - 1 : cy + r;
    int x0 = cx - r < 0 ? 0 : cx - r;
    int x1 = cx + r >= w ? w - 1 : cx + r;
    for (int y = y0; y <= y1; ++y) {
        int dy = y - cy;
        int dy2 = dy * dy;
        for (int x = x0; x <= x1; ++x) {
            int dx = x - cx;
            if (dx * dx + dy2 <= r2) {
                uint16_t& px = fbPixel(fb, w, h, x, y, rot180);
                px = blend565(px, color, alpha);
            }
        }
    }
}

// Minimal 5x7 bitmap glyphs for digits, dot, and uppercase letters used in HUD
const uint8_t* glyph5x7(char c) {
    static const uint8_t kSpace[7] = {0, 0, 0, 0, 0, 0, 0};
    static const uint8_t kDot[7]   = {0, 0, 0, 0, 0, 0x04, 0x04};
    static const uint8_t kDigits[10][7] = {
        {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, // 0
        {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, // 1
        {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, // 2
        {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}, // 3
        {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, // 4
        {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, // 5
        {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, // 6
        {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, // 7
        {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, // 8
        {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}, // 9
    };
    static const uint8_t kA[7] = {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
    static const uint8_t kB[7] = {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E};
    static const uint8_t kD[7] = {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C};
    static const uint8_t kE[7] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F};
    static const uint8_t kF[7] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10};
    static const uint8_t kL[7] = {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F};
    static const uint8_t kM[7] = {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11};
    static const uint8_t kN[7] = {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11};
    static const uint8_t kP[7] = {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10};
    static const uint8_t kR[7] = {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11};
    static const uint8_t kS[7] = {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E};
    static const uint8_t kT[7] = {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04};
    static const uint8_t kU[7] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
    static const uint8_t kV[7] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04};

    if (c >= '0' && c <= '9') return kDigits[c - '0'];
    switch (c) {
        case '.': return kDot;
        case 'A': return kA;
        case 'B': return kB;
        case 'D': return kD;
        case 'E': return kE;
        case 'F': return kF;
        case 'L': return kL;
        case 'M': return kM;
        case 'N': return kN;
        case 'P': return kP;
        case 'R': return kR;
        case 'S': return kS;
        case 'T': return kT;
        case 'U': return kU;
        case 'V': return kV;
        default:  return kSpace;
    }
}

void drawText5x7(uint16_t* fb, int w, int h, int x, int y, const char* text,
                 uint16_t color, int scale, bool rot180) {
    int cx = x;
    while (*text) {
        const uint8_t* g = glyph5x7(*text++);
        for (int row = 0; row < 7; ++row) {
            uint8_t bits = g[row];
            for (int col = 0; col < 5; ++col) {
                if (bits & (0x10u >> col)) {
                    for (int sy = 0; sy < scale; ++sy) {
                        int py = y + row * scale + sy;
                        if (py < 0 || py >= h) continue;
                        for (int sx = 0; sx < scale; ++sx) {
                            int px = cx + col * scale + sx;
                            if (px < 0 || px >= w) continue;
                            fbPixel(fb, w, h, px, py, rot180) = color;
                        }
                    }
                }
            }
        }
        cx += 6 * scale;
    }
}

// Layout geometry on 480x480 screen (1.5x enlarged ergonomic touch pad)
constexpr int kMenuX = 150, kMenuY = 4, kMenuW = 180, kMenuH = 42;
constexpr int kDpadCx = 110, kDpadCy = 366, kDpadR = 108;
constexpr int kBtnBx = 322, kBtnBy = 378, kBtnBr = 54;
constexpr int kBtnAx = 418, kBtnAy = 306, kBtnAr = 54;
constexpr int kSelX = 222, kSelY = 438, kSelW = 80, kSelH = 36;
constexpr int kStX  = 314, kStY  = 438, kStW  = 80, kStH  = 36;

bool inRect(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

bool inCircle(int x, int y, int cx, int cy, int r) {
    int dx = x - cx;
    int dy = y - cy;
    return (dx * dx + dy * dy) <= (r * r);
}

} // namespace

VirtualPadResult VirtualPad::update(const TouchPoint* points, int count, bool enabled) {
    VirtualPadResult res;

    bool any_touch = false;
    for (int i = 0; i < count; ++i) {
        if (points[i].pressed) {
            any_touch = true;
            break;
        }
    }

    if (!enabled) {
        // When virtual pad is hidden, a fresh tap anywhere opens the emulator menu
        if (any_touch && !prev_any_touch_) {
            res.open_menu_requested = true;
        }
        prev_any_touch_ = any_touch;
        return res;
    }

    for (int i = 0; i < count; ++i) {
        if (!points[i].pressed) {
            continue;
        }
        const int x = points[i].x;
        const int y = points[i].y;

        if (inRect(x, y, kMenuX - 10, 0, kMenuW + 20, kMenuH + 14)) {
            if (points[i].just_pressed || !prev_any_touch_) {
                res.open_menu_requested = true;
            }
            continue;
        }

        // D-pad (supports diagonals)
        if (inCircle(x, y, kDpadCx, kDpadCy, kDpadR + 18)) {
            int dx = x - kDpadCx;
            int dy = y - kDpadCy;
            if (dx < -24) res.pad_mask |= hw::kBtnLeft;
            if (dx >  24) res.pad_mask |= hw::kBtnRight;
            if (dy < -24) res.pad_mask |= hw::kBtnUp;
            if (dy >  24) res.pad_mask |= hw::kBtnDown;
        }

        // A / B buttons
        if (inCircle(x, y, kBtnAx, kBtnAy, kBtnAr + 12)) {
            res.pad_mask |= hw::kBtnA;
        }
        if (inCircle(x, y, kBtnBx, kBtnBy, kBtnBr + 12)) {
            res.pad_mask |= hw::kBtnB;
        }

        // SELECT / START
        if (inRect(x, y, kSelX - 6, kSelY - 8, kSelW + 12, kSelH + 16)) {
            res.pad_mask |= hw::kBtnSelect;
        }
        if (inRect(x, y, kStX - 6, kStY - 8, kStW + 12, kStH + 16)) {
            res.pad_mask |= hw::kBtnStart;
        }
    }

    prev_any_touch_ = any_touch;
    return res;
}

void VirtualPad::drawOverlay(uint16_t* fb_rgb565, int width, int height,
                             bool draw_pad, uint8_t active_mask,
                             bool draw_fps, float fps,
                             bool rotate180,
                             int screenshot_badge) {
    if (!fb_rgb565 || (!draw_pad && !draw_fps && screenshot_badge == 0)) {
        return;
    }

    constexpr uint16_t kColorDark   = 0x2104; // dark slate
    constexpr uint16_t kColorBorder = 0xCE79; // light gray
    constexpr uint16_t kColorActive = 0x3DDF; // bright cyan
    constexpr uint16_t kColorRed    = 0xD166; // NES red
    constexpr uint16_t kColorWhite  = 0xFFFF;
    constexpr uint16_t kColorGreen  = 0x07E0;

    if (draw_pad) {
        // Top-center MENU pill (1.5x)
        fillRectAlpha(fb_rgb565, width, height, kMenuX, kMenuY, kMenuW, kMenuH, kColorDark, 170, rotate180);
        drawRectBorder(fb_rgb565, width, height, kMenuX, kMenuY, kMenuW, kMenuH, kColorBorder, 200, rotate180);
        drawText5x7(fb_rgb565, width, height, kMenuX + 54, kMenuY + 11, "MENU", kColorWhite, 3, rotate180);

        // D-pad cross arms (1.5x)
        const int arm_w = 62;
        const int arm_l = 204;
        fillRectAlpha(fb_rgb565, width, height, kDpadCx - arm_w / 2, kDpadCy - arm_l / 2,
                      arm_w, arm_l, kColorDark, 145, rotate180);
        fillRectAlpha(fb_rgb565, width, height, kDpadCx - arm_l / 2, kDpadCy - arm_w / 2,
                      arm_l, arm_w, kColorDark, 145, rotate180);

        if (active_mask & hw::kBtnUp) {
            fillRectAlpha(fb_rgb565, width, height, kDpadCx - 27, kDpadCy - arm_l / 2 + 3, 54, 66, kColorActive, 190, rotate180);
        }
        if (active_mask & hw::kBtnDown) {
            fillRectAlpha(fb_rgb565, width, height, kDpadCx - 27, kDpadCy + arm_l / 2 - 69, 54, 66, kColorActive, 190, rotate180);
        }
        if (active_mask & hw::kBtnLeft) {
            fillRectAlpha(fb_rgb565, width, height, kDpadCx - arm_l / 2 + 3, kDpadCy - 27, 66, 54, kColorActive, 190, rotate180);
        }
        if (active_mask & hw::kBtnRight) {
            fillRectAlpha(fb_rgb565, width, height, kDpadCx + arm_l / 2 - 69, kDpadCy - 27, 66, 54, kColorActive, 190, rotate180);
        }

        // B & A buttons (1.5x)
        fillCircleAlpha(fb_rgb565, width, height, kBtnBx, kBtnBy, kBtnBr,
                        (active_mask & hw::kBtnB) ? kColorActive : kColorRed, 155, rotate180);
        drawText5x7(fb_rgb565, width, height, kBtnBx - 8, kBtnBy - 11, "B", kColorWhite, 3, rotate180);

        fillCircleAlpha(fb_rgb565, width, height, kBtnAx, kBtnAy, kBtnAr,
                        (active_mask & hw::kBtnA) ? kColorActive : kColorRed, 155, rotate180);
        drawText5x7(fb_rgb565, width, height, kBtnAx - 8, kBtnAy - 11, "A", kColorWhite, 3, rotate180);

        // SELECT / START pills (1.5x)
        fillRectAlpha(fb_rgb565, width, height, kSelX, kSelY, kSelW, kSelH,
                      (active_mask & hw::kBtnSelect) ? kColorActive : kColorDark, 165, rotate180);
        drawRectBorder(fb_rgb565, width, height, kSelX, kSelY, kSelW, kSelH, kColorBorder, 180, rotate180);
        drawText5x7(fb_rgb565, width, height, kSelX + 22, kSelY + 11, "SEL", kColorWhite, 2, rotate180);

        fillRectAlpha(fb_rgb565, width, height, kStX, kStY, kStW, kStH,
                      (active_mask & hw::kBtnStart) ? kColorActive : kColorDark, 165, rotate180);
        drawRectBorder(fb_rgb565, width, height, kStX, kStY, kStW, kStH, kColorBorder, 180, rotate180);
        drawText5x7(fb_rgb565, width, height, kStX + 10, kStY + 11, "START", kColorWhite, 2, rotate180);
    }

    if (draw_fps) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.1f FPS", static_cast<double>(fps));
        const int bx = width - 114;
        const int by = 6;
        fillRectAlpha(fb_rgb565, width, height, bx, by, 108, 22, 0x0000, 175, rotate180);
        drawText5x7(fb_rgb565, width, height, bx + 6, by + 4, buf, kColorGreen, 2, rotate180);
    }

    if (screenshot_badge != 0) {
        char buf[16];
        uint16_t col = 0xFFE0; // yellow countdown
        if (screenshot_badge > 0) {
            int sec = (screenshot_badge > 9) ? 9 : screenshot_badge;
            std::snprintf(buf, sizeof(buf), "SS %d", sec);
        } else if (screenshot_badge == -1) {
            std::snprintf(buf, sizeof(buf), "SAVED");
            col = kColorGreen;
        } else {
            std::snprintf(buf, sizeof(buf), "SS ERR");
            col = kColorRed;
        }
        fillRectAlpha(fb_rgb565, width, height, 6, 6, 86, 24, 0x0000, 185, rotate180);
        drawText5x7(fb_rgb565, width, height, 12, 11, buf, col, 2, rotate180);
    }
}

} // namespace ui
