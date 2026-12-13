#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace emu {

using FrameReadyCallback = void (*)(const uint8_t* frame_data, int pitch, void* user_ctx);
using PaletteCallback = void (*)(const uint8_t* rgb888, int count, void* user_ctx);

struct OsdHooks {
    FrameReadyCallback on_frame = nullptr;
    PaletteCallback on_palette = nullptr;
    void* user_ctx = nullptr;
};

void osdSetRomBuffer(const uint8_t* rom_data, size_t rom_size, const std::string& rom_path);
void osdSetHooks(const OsdHooks& hooks);
void osdSetPadMask(uint8_t pad_mask);

// Build deterministic save/state path under /sdcard/.p4x-nes/{saves,states}/
std::string osdBuildAuxPath(const std::string& rom_path, const char* ext);

} // namespace emu
