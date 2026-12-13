#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace emu {

struct BuiltinRomInfo {
    const char* uri;          // e.g. "builtin://poker_shootem.nes"
    const char* display_name; // Shown in ROM browser
    const uint8_t* data;
    size_t size;
};

#ifndef HOST_UNIT_TEST
extern "C" {
extern const uint8_t _binary_poker_shootem_nes_start[];
extern const uint8_t _binary_poker_shootem_nes_end[];
}

inline size_t getBuiltinRomCount() {
    return 1;
}

inline BuiltinRomInfo getBuiltinRom(size_t index) {
    (void)index;
    return BuiltinRomInfo{
        "builtin://poker_shootem.nes",
        "POKER SHOOTEM.nes",
        _binary_poker_shootem_nes_start,
        static_cast<size_t>(_binary_poker_shootem_nes_end - _binary_poker_shootem_nes_start),
    };
}

inline bool findBuiltinRom(const char* uri, BuiltinRomInfo* out) {
    if (!uri) return false;
    for (size_t i = 0; i < getBuiltinRomCount(); ++i) {
        BuiltinRomInfo info = getBuiltinRom(i);
        if (std::strcmp(uri, info.uri) == 0) {
            if (out) *out = info;
            return true;
        }
    }
    return false;
}
#endif

} // namespace emu
