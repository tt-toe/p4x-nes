#include "app_config.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ui {

bool AppConfig::load(const std::string& path) {
    FILE* fp = std::fopen(path.c_str(), "r");
    if (!fp) {
        return false;
    }

    char line[320];
    while (std::fgets(line, sizeof(line), fp)) {
        char* nl = std::strpbrk(line, "\r\n");
        if (nl) *nl = '\0';

        char* eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char* key = line;
        const char* val = eq + 1;

        if (std::strcmp(key, "volume") == 0) {
            int v = std::atoi(val);
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            volume = static_cast<uint8_t>(v);
        } else if (std::strcmp(key, "brightness") == 0) {
            int v = std::atoi(val);
            if (v < 10) v = 10;
            if (v > 100) v = 100;
            brightness = static_cast<uint8_t>(v);
        } else if (std::strcmp(key, "scale_mode") == 0) {
            int v = std::atoi(val);
            if (v >= 0 && v <= 2) {
                scale_mode = static_cast<emu::ScaleMode>(v);
            }
        } else if (std::strcmp(key, "faces_bottom") == 0) {
            int v = std::atoi(val);
            if (v >= 0 && v <= 2) {
                faces_bottom = static_cast<hw::FacesBottomType>(v);
            }
        } else if (std::strcmp(key, "show_fps") == 0) {
            show_fps = (std::atoi(val) != 0);
        } else if (std::strcmp(key, "virtual_pad") == 0) {
            virtual_pad = (std::atoi(val) != 0);
        } else if (std::strcmp(key, "last_dir") == 0) {
            last_dir = val;
        }
    }

    std::fclose(fp);
    return true;
}

bool AppConfig::save(const std::string& path) const {
    FILE* fp = std::fopen(path.c_str(), "w");
    if (!fp) {
        return false;
    }

    std::fprintf(fp, "volume=%u\n", static_cast<unsigned>(volume));
    std::fprintf(fp, "brightness=%u\n", static_cast<unsigned>(brightness));
    std::fprintf(fp, "scale_mode=%u\n", static_cast<unsigned>(scale_mode));
    std::fprintf(fp, "faces_bottom=%u\n", static_cast<unsigned>(faces_bottom));
    std::fprintf(fp, "show_fps=%d\n", show_fps ? 1 : 0);
    std::fprintf(fp, "virtual_pad=%d\n", virtual_pad ? 1 : 0);
    if (!last_dir.empty()) {
        std::fprintf(fp, "last_dir=%s\n", last_dir.c_str());
    }

    std::fclose(fp);
    return true;
}

} // namespace ui
