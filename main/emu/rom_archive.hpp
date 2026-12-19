#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace emu {

// Compressed ROM files: .gz, .zip and .7z. No ESP-IDF includes, so that it can be tested on the host.

struct RomAllocator {
    void* (*alloc)(size_t size);
    void (*release)(void* ptr);
};

// True for the file names that the ROM browser shows as archives.
bool isRomArchiveName(const std::string& name);

// True if `data` starts like a gzip, zip or 7z file.
bool isRomArchive(const uint8_t* data, size_t size);

// Decompresses the ROM inside the archive into a new buffer from `a.alloc`. A gzip file holds one
// file; from a zip or 7z archive the first file whose name ends in ".nes" is taken. The checksum
// of the archive is verified. On failure *rom is nullptr and *err is a short message.
bool extractRomArchive(const uint8_t* data, size_t size, size_t max_rom, const RomAllocator& a,
                       uint8_t** rom, size_t* rom_size, std::string* err);

} // namespace emu
