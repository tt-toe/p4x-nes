#pragma once

#include "emu/nes_scaler.hpp"
#include "hw/faces_gb.hpp"

#include <cstdint>
#include <string>

namespace ui {

struct AppConfig {
    uint8_t volume = 65;          // 0..100
    uint8_t brightness = 80;      // 10..100
    emu::ScaleMode scale_mode = emu::ScaleMode::kAspectFit;
    hw::FacesBottomType faces_bottom = hw::FacesBottomType::kFaces1;
    bool show_fps = false;
    bool virtual_pad = false;
    std::string last_dir;

    bool load(const std::string& path);
    bool save(const std::string& path) const;
};

} // namespace ui
