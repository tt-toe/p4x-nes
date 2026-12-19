#pragma once

#include <string>

namespace emu {

// Build deterministic save/state path under /sdcard/.p4x-nes/{saves,states}/
std::string buildAuxPath(const std::string& rom_path, const char* ext);

} // namespace emu
