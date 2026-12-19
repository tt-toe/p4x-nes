#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>

namespace emu {

// Save files on the SD card. No ESP-IDF includes, so that it can be tested on the host.

uint32_t crc32(const void* data, size_t size, uint32_t crc = 0);

// Writes <path>.tmp and then replaces `path`. At every moment either the old or the new file is
// complete, as `path` or as <path>.bak. FATFS cannot rename over an existing file.
bool replaceFile(const std::string& path, const std::function<bool(FILE*)>& write);

// Finishes a replaceFile() that was cut off by a power loss. Call it before reading `path`.
void recoverFile(const std::string& path);

// Save state: "P4XS", version, ROM CRC32, payload size, payload CRC32 (all little endian), payload.
bool writeStateFile(const std::string& path, uint32_t rom_crc32, const void* payload, size_t size);

// Returns false unless every header field, the size and the CRC are right.
bool readStateFile(const std::string& path, uint32_t rom_crc32, uint8_t* payload, size_t size);

// Deletes `path` if it exists and is not a P4XS file, for example a state of the old core.
bool removeForeignState(const std::string& path);

} // namespace emu
