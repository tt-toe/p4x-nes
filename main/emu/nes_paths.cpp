#include "nes_paths.hpp"

#include "hw/board_p4x.hpp"

#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace emu {
namespace {

uint32_t fnv1a32(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

std::string extractStem(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        base = base.substr(0, dot);
    }
    // Truncate long stems to keep filenames clean on FATFS
    if (base.size() > 40) {
        base.resize(40);
    }
    return base;
}

} // namespace

std::string buildAuxPath(const std::string& rom_path, const char* ext) {
    const bool is_sav = (ext && std::strcmp(ext, ".sav") == 0);
    const char* base_dir = is_sav ? hw::kSaveDir : hw::kStateDir;
    std::string stem = extractStem(rom_path);
    uint32_t hash = fnv1a32(rom_path);

    char out[PATH_MAX + 1];
    std::snprintf(out, sizeof(out), "%s/%s_%08lx%s",
                  base_dir, stem.c_str(), static_cast<unsigned long>(hash), ext ? ext : "");
    return std::string(out);
}

} // namespace emu
