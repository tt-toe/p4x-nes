#include "emu/nes_files.hpp"

#include <cstring>
#include <memory>
#include <sys/stat.h>

namespace emu {

namespace {

constexpr char kStateMagic[4] = {'P', '4', 'X', 'S'};
// Raise this whenever the payload of punes_state_save() changes.
constexpr uint32_t kStateVersion = 1;
constexpr size_t kStateHeaderBytes = 20;

bool exists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0;
}

void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<uint8_t>(v >> (8 * i));
    }
}

uint32_t get32(const uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

struct FileCloser {
    void operator()(FILE* fp) const { std::fclose(fp); }
};
using File = std::unique_ptr<FILE, FileCloser>;

} // namespace

uint32_t crc32(const void* data, size_t size, uint32_t crc) {
    static const uint32_t kNibble[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
    };
    const auto* p = static_cast<const uint8_t*>(data);
    crc = ~crc;
    while (size-- > 0) {
        crc ^= *p++;
        crc = (crc >> 4) ^ kNibble[crc & 15];
        crc = (crc >> 4) ^ kNibble[crc & 15];
    }
    return ~crc;
}

bool replaceFile(const std::string& path, const std::function<bool(FILE*)>& write) {
    const std::string tmp = path + ".tmp";
    const std::string bak = path + ".bak";
    FILE* fp = std::fopen(tmp.c_str(), "wb");
    if (!fp) {
        return false;
    }
    bool ok = write(fp) && std::fflush(fp) == 0 && std::ferror(fp) == 0;
    ok = (std::fclose(fp) == 0) && ok;
    if (!ok) {
        std::remove(tmp.c_str());
        return false;
    }
    if (exists(path)) {
        std::remove(bak.c_str());
        if (std::rename(path.c_str(), bak.c_str()) != 0) {
            std::remove(tmp.c_str());
            return false;
        }
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::rename(bak.c_str(), path.c_str());
        return false;
    }
    std::remove(bak.c_str());
    return true;
}

void recoverFile(const std::string& path) {
    // <path>.tmp may be incomplete, so it is never used.
    const std::string bak = path + ".bak";
    if (!exists(path) && exists(bak)) {
        std::rename(bak.c_str(), path.c_str());
    }
}

bool writeStateFile(const std::string& path, uint32_t rom_crc32, const void* payload, size_t size) {
    uint8_t header[kStateHeaderBytes];
    std::memcpy(header, kStateMagic, 4);
    put32(header + 4, kStateVersion);
    put32(header + 8, rom_crc32);
    put32(header + 12, static_cast<uint32_t>(size));
    put32(header + 16, crc32(payload, size));
    return replaceFile(path, [&](FILE* fp) {
        return std::fwrite(header, sizeof(header), 1, fp) == 1 && std::fwrite(payload, 1, size, fp) == size;
    });
}

bool readStateFile(const std::string& path, uint32_t rom_crc32, uint8_t* payload, size_t size) {
    recoverFile(path);
    File fp(std::fopen(path.c_str(), "rb"));
    uint8_t header[kStateHeaderBytes];
    if (!fp || std::fread(header, sizeof(header), 1, fp.get()) != 1) {
        return false;
    }
    return std::memcmp(header, kStateMagic, 4) == 0 && get32(header + 4) == kStateVersion &&
           get32(header + 8) == rom_crc32 && get32(header + 12) == size &&
           std::fread(payload, 1, size, fp.get()) == size && std::fgetc(fp.get()) == EOF &&
           crc32(payload, size) == get32(header + 16);
}

bool removeForeignState(const std::string& path) {
    recoverFile(path);
    {
        File fp(std::fopen(path.c_str(), "rb"));
        if (!fp) {
            return false;
        }
        char magic[4] = {};
        const size_t n = std::fread(magic, 1, sizeof(magic), fp.get());
        if (std::ferror(fp.get()) || (n == sizeof(magic) && std::memcmp(magic, kStateMagic, 4) == 0)) {
            return false;
        }
    }
    return std::remove(path.c_str()) == 0;
}

} // namespace emu
