#include "rom_archive.hpp"

#include <cstring>
#include <vector>

#include "7z.h"
#include "7zCrc.h"

namespace emu {
namespace {

constexpr size_t kMaxSolidBlock = 16u * 1024u * 1024u; // a 7z block is unpacked as a whole

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

char lowerAscii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool endsWithNoCase(const std::string& s, const char* suffix) {
    const size_t n = std::strlen(suffix);
    if (s.size() <= n) return false;
    for (size_t i = 0; i < n; i++) {
        if (lowerAscii(s[s.size() - n + i]) != suffix[i]) return false;
    }
    return true;
}

uint32_t crc32Of(const uint8_t* data, size_t size) {
    static bool table_ready = false;
    if (!table_ready) {
        CrcGenerateTable();
        table_ready = true;
    }
    return CrcCalc(data, size);
}

// ---------------------------------------------------------------------------------------------
// Inflate (RFC 1951). The whole output is in memory, so back references read the output itself.

struct Huffman {
    uint16_t count[16];  // number of codes of each length
    uint16_t symbol[288]; // symbols ordered by code
};

class Inflater {
public:
    Inflater(const uint8_t* in, size_t in_size, uint8_t* out, size_t out_size)
        : in_(in), in_size_(in_size), out_(out), out_size_(out_size) {}

    // True if the stream is complete and filled the output exactly.
    bool run() {
        int last = 0;
        do {
            last = bits(1);
            const int type = bits(2);
            bool ok = false;
            if (type == 0) {
                ok = stored();
            } else if (type == 1) {
                ok = fixed();
            } else if (type == 2) {
                ok = dynamic();
            }
            if (!ok || error_) return false;
        } while (!last);
        return out_pos_ == out_size_;
    }

private:
    int bits(int need) {
        uint32_t val = bitbuf_;
        while (bitcnt_ < need) {
            if (in_pos_ >= in_size_) {
                error_ = true;
                return 0;
            }
            val |= static_cast<uint32_t>(in_[in_pos_++]) << bitcnt_;
            bitcnt_ += 8;
        }
        bitbuf_ = val >> need;
        bitcnt_ -= need;
        return static_cast<int>(val & ((1u << need) - 1));
    }

    bool stored() {
        bitbuf_ = 0;
        bitcnt_ = 0;
        if (in_pos_ + 4 > in_size_) return false;
        const unsigned len = rd16(in_ + in_pos_);
        if ((len ^ 0xFFFFu) != rd16(in_ + in_pos_ + 2)) return false;
        in_pos_ += 4;
        if (in_pos_ + len > in_size_ || out_pos_ + len > out_size_) return false;
        std::memcpy(out_ + out_pos_, in_ + in_pos_, len);
        in_pos_ += len;
        out_pos_ += len;
        return true;
    }

    // Returns the number of unused codes: 0 for a complete code, < 0 if over-subscribed.
    static int build(Huffman* h, const uint8_t* length, int n) {
        std::memset(h->count, 0, sizeof(h->count));
        for (int s = 0; s < n; s++) h->count[length[s]]++;
        if (h->count[0] == n) return 0;
        int left = 1;
        for (int len = 1; len < 16; len++) {
            left <<= 1;
            left -= h->count[len];
            if (left < 0) return left;
        }
        uint16_t offs[16];
        offs[1] = 0;
        for (int len = 1; len < 15; len++) offs[len + 1] = static_cast<uint16_t>(offs[len] + h->count[len]);
        for (int s = 0; s < n; s++) {
            if (length[s] != 0) h->symbol[offs[length[s]]++] = static_cast<uint16_t>(s);
        }
        return left;
    }

    int decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; len++) {
            code |= bits(1);
            if (error_) return -1;
            const int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        error_ = true;
        return -1;
    }

    bool codes(const Huffman& lencode, const Huffman& distcode) {
        static const uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                              31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                              2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const uint16_t kDistBase[30] = {1,    2,    3,    4,    5,    7,     9,     13,    17,  25,
                                               33,   49,   65,   97,   129,  193,   257,   385,   513, 769,
                                               1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                               6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int sym = decode(lencode);
            if (sym < 0) return false;
            if (sym < 256) {
                if (out_pos_ >= out_size_) return false;
                out_[out_pos_++] = static_cast<uint8_t>(sym);
            } else if (sym == 256) {
                return true;
            } else {
                sym -= 257;
                if (sym >= 29) return false;
                const size_t len = kLenBase[sym] + static_cast<size_t>(bits(kLenExtra[sym]));
                const int dsym = decode(distcode);
                if (dsym < 0 || dsym >= 30) return false;
                const size_t dist = kDistBase[dsym] + static_cast<size_t>(bits(kDistExtra[dsym]));
                if (error_ || dist > out_pos_ || len > out_size_ - out_pos_) return false;
                const uint8_t* from = out_ + out_pos_ - dist;
                uint8_t* to = out_ + out_pos_;
                for (size_t i = 0; i < len; i++) to[i] = from[i]; // may overlap: byte by byte
                out_pos_ += len;
            }
        }
    }

    bool fixed() {
        static Huffman lencode, distcode;
        static bool built = false;
        if (!built) {
            uint8_t lengths[288];
            int s = 0;
            for (; s < 144; s++) lengths[s] = 8;
            for (; s < 256; s++) lengths[s] = 9;
            for (; s < 280; s++) lengths[s] = 7;
            for (; s < 288; s++) lengths[s] = 8;
            build(&lencode, lengths, 288);
            for (s = 0; s < 30; s++) lengths[s] = 5;
            build(&distcode, lengths, 30);
            built = true;
        }
        return codes(lencode, distcode);
    }

    bool dynamic() {
        static const uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int nlen = bits(5) + 257;
        const int ndist = bits(5) + 1;
        const int ncode = bits(4) + 4;
        if (error_ || nlen > 286 || ndist > 30) return false;

        uint8_t lengths[320] = {};
        for (int i = 0; i < ncode; i++) lengths[kOrder[i]] = static_cast<uint8_t>(bits(3));
        Huffman lencode, distcode;
        if (build(&lencode, lengths, 19) != 0) return false;

        int index = 0;
        while (index < nlen + ndist) {
            int sym = decode(lencode);
            if (sym < 0) return false;
            if (sym < 16) {
                lengths[index++] = static_cast<uint8_t>(sym);
                continue;
            }
            uint8_t len = 0;
            int repeat = 0;
            if (sym == 16) {
                if (index == 0) return false;
                len = lengths[index - 1];
                repeat = 3 + bits(2);
            } else if (sym == 17) {
                repeat = 3 + bits(3);
            } else {
                repeat = 11 + bits(7);
            }
            if (error_ || index + repeat > nlen + ndist) return false;
            while (repeat--) lengths[index++] = len;
        }
        if (lengths[256] == 0) return false; // no end-of-block code

        const int lerr = build(&lencode, lengths, nlen);
        if (lerr < 0 || (lerr > 0 && nlen - lencode.count[0] != 1)) return false;
        const int derr = build(&distcode, lengths + nlen, ndist);
        if (derr < 0 || (derr > 0 && ndist - distcode.count[0] != 1)) return false;
        return codes(lencode, distcode);
    }

    const uint8_t* in_;
    size_t in_size_;
    size_t in_pos_ = 0;
    uint8_t* out_;
    size_t out_size_;
    size_t out_pos_ = 0;
    uint32_t bitbuf_ = 0;
    int bitcnt_ = 0;
    bool error_ = false;
};

bool fail(std::string* err, const char* msg) {
    if (err) *err = msg;
    return false;
}

// Inflates `in` into a new buffer of exactly `out_size` bytes and checks its CRC32.
bool inflateTo(const uint8_t* in, size_t in_size, size_t out_size, uint32_t crc, const RomAllocator& a,
               uint8_t** rom, size_t* rom_size, std::string* err) {
    uint8_t* out = static_cast<uint8_t*>(a.alloc(out_size ? out_size : 1));
    if (!out) return fail(err, "Out of PSRAM for ROM");
    Inflater inf(in, in_size, out, out_size);
    if (!inf.run() || crc32Of(out, out_size) != crc) {
        a.release(out);
        return fail(err, "Archive is damaged");
    }
    *rom = out;
    *rom_size = out_size;
    return true;
}

// ---------------------------------------------------------------------------------------------

bool extractGzip(const uint8_t* d, size_t size, size_t max_rom, const RomAllocator& a, uint8_t** rom,
                 size_t* rom_size, std::string* err) {
    if (size < 18 || d[2] != 8) return fail(err, "Unsupported archive method");
    const uint8_t flags = d[3];
    size_t pos = 10;
    if (flags & 0x04) { // FEXTRA
        if (pos + 2 > size) return fail(err, "Archive is damaged");
        pos += 2 + rd16(d + pos);
    }
    for (uint8_t bit : {uint8_t(0x08), uint8_t(0x10)}) { // FNAME, FCOMMENT: zero-terminated
        if (flags & bit) {
            while (pos < size && d[pos] != 0) pos++;
            pos++;
        }
    }
    if (flags & 0x02) pos += 2; // FHCRC
    if (pos + 8 > size) return fail(err, "Archive is damaged");
    const uint32_t crc = rd32(d + size - 8);
    const uint32_t isize = rd32(d + size - 4); // size modulo 2^32; ROMs are far smaller
    if (isize > max_rom) return fail(err, "ROM in archive too large");
    return inflateTo(d + pos, size - 8 - pos, isize, crc, a, rom, rom_size, err);
}

bool extractZip(const uint8_t* d, size_t size, size_t max_rom, const RomAllocator& a, uint8_t** rom,
                size_t* rom_size, std::string* err) {
    // End of central directory: 22 bytes plus a comment of up to 65535 bytes
    if (size < 22) return fail(err, "Archive is damaged");
    size_t eocd = size - 22;
    const size_t lowest = size > 22 + 0xFFFF ? size - 22 - 0xFFFF : 0;
    while (rd32(d + eocd) != 0x06054b50u) {
        if (eocd == lowest) return fail(err, "Archive is damaged");
        eocd--;
    }
    const unsigned entries = rd16(d + eocd + 10);
    size_t pos = rd32(d + eocd + 16);
    for (unsigned i = 0; i < entries; i++) {
        if (pos + 46 > size || rd32(d + pos) != 0x02014b50u) return fail(err, "Archive is damaged");
        const uint16_t flags = rd16(d + pos + 8);
        const uint16_t method = rd16(d + pos + 10);
        const uint32_t crc = rd32(d + pos + 16);
        const uint32_t csize = rd32(d + pos + 20);
        const uint32_t usize = rd32(d + pos + 24);
        const size_t nlen = rd16(d + pos + 28);
        const size_t next = pos + 46 + nlen + rd16(d + pos + 30) + rd16(d + pos + 32);
        const size_t local = rd32(d + pos + 42);
        if (pos + 46 + nlen > size) return fail(err, "Archive is damaged");
        const std::string name(reinterpret_cast<const char*>(d + pos + 46), nlen);
        pos = next;
        if (!endsWithNoCase(name, ".nes")) continue;

        if (flags & 0x0001) return fail(err, "Encrypted archive");
        if (usize > max_rom) return fail(err, "ROM in archive too large");
        if (local + 30 > size || rd32(d + local) != 0x04034b50u) return fail(err, "Archive is damaged");
        const size_t data = local + 30 + rd16(d + local + 26) + rd16(d + local + 28);
        if (data > size || csize > size - data) return fail(err, "Archive is damaged");
        if (method == 8) return inflateTo(d + data, csize, usize, crc, a, rom, rom_size, err);
        if (method != 0) return fail(err, "Unsupported archive method");
        if (csize != usize) return fail(err, "Archive is damaged");
        uint8_t* out = static_cast<uint8_t*>(a.alloc(usize ? usize : 1));
        if (!out) return fail(err, "Out of PSRAM for ROM");
        std::memcpy(out, d + data, usize);
        if (crc32Of(out, usize) != crc) {
            a.release(out);
            return fail(err, "Archive is damaged");
        }
        *rom = out;
        *rom_size = usize;
        return true;
    }
    return fail(err, "No .nes file in archive");
}

// 7z: the archive is already in memory, so the stream hands out pointers into it.
struct MemLook {
    ILookInStream vt;
    const uint8_t* data;
    size_t size;
    size_t pos;
};

MemLook* memLook(ILookInStreamPtr p) {
    return const_cast<MemLook*>(reinterpret_cast<const MemLook*>(p));
}

SRes memLookLook(ILookInStreamPtr p, const void** buf, size_t* size) {
    MemLook* m = memLook(p);
    const size_t avail = m->size - m->pos;
    if (*size > avail) *size = avail;
    *buf = m->data + m->pos;
    return SZ_OK;
}

SRes memLookSkip(ILookInStreamPtr p, size_t offset) {
    MemLook* m = memLook(p);
    if (offset > m->size - m->pos) return SZ_ERROR_INPUT_EOF;
    m->pos += offset;
    return SZ_OK;
}

SRes memLookRead(ILookInStreamPtr p, void* buf, size_t* size) {
    MemLook* m = memLook(p);
    const size_t avail = m->size - m->pos;
    if (*size > avail) *size = avail;
    std::memcpy(buf, m->data + m->pos, *size);
    m->pos += *size;
    return SZ_OK;
}

SRes memLookSeek(ILookInStreamPtr p, Int64* pos, ESzSeek origin) {
    MemLook* m = memLook(p);
    Int64 base = 0;
    if (origin == SZ_SEEK_CUR) base = static_cast<Int64>(m->pos);
    if (origin == SZ_SEEK_END) base = static_cast<Int64>(m->size);
    const Int64 to = base + *pos;
    if (to < 0 || to > static_cast<Int64>(m->size)) return SZ_ERROR_PARAM;
    m->pos = static_cast<size_t>(to);
    *pos = to;
    return SZ_OK;
}

struct SzAllocImp {
    ISzAlloc vt;
    const RomAllocator* a;
};

void* szAlloc(ISzAllocPtr p, size_t size) {
    return size ? reinterpret_cast<const SzAllocImp*>(p)->a->alloc(size) : nullptr;
}

void szFree(ISzAllocPtr p, void* address) {
    if (address) reinterpret_cast<const SzAllocImp*>(p)->a->release(address);
}

bool isNesUtf16(const std::vector<UInt16>& name) {
    // name ends with a 0; compare the 4 characters before it
    if (name.size() < 6) return false;
    const char* ext = ".nes";
    for (size_t i = 0; i < 4; i++) {
        const UInt16 c = name[name.size() - 5 + i];
        if (c > 0x7F || lowerAscii(static_cast<char>(c)) != ext[i]) return false;
    }
    return true;
}

bool extract7z(const uint8_t* d, size_t size, size_t max_rom, const RomAllocator& a, uint8_t** rom,
               size_t* rom_size, std::string* err) {
    crc32Of(nullptr, 0); // the 7z code needs the CRC table
    MemLook look = {};
    look.vt.Look = memLookLook;
    look.vt.Skip = memLookSkip;
    look.vt.Read = memLookRead;
    look.vt.Seek = memLookSeek;
    look.data = d;
    look.size = size;
    SzAllocImp alloc = {{szAlloc, szFree}, &a};

    CSzArEx db;
    SzArEx_Init(&db);
    if (SzArEx_Open(&db, &look.vt, &alloc.vt, &alloc.vt) != SZ_OK) {
        SzArEx_Free(&db, &alloc.vt);
        return fail(err, "Archive is damaged");
    }

    bool ok = fail(err, "No .nes file in archive");
    std::vector<UInt16> name;
    for (UInt32 i = 0; i < db.NumFiles; i++) {
        if (SzArEx_IsDir(&db, i)) continue;
        name.resize(SzArEx_GetFileNameUtf16(&db, i, nullptr));
        SzArEx_GetFileNameUtf16(&db, i, name.data());
        if (!isNesUtf16(name)) continue;

        const UInt64 file_size = SzArEx_GetFileSize(&db, i);
        const UInt32 folder = db.FileToFolder[i];
        if (file_size > max_rom ||
            (folder != static_cast<UInt32>(-1) && SzAr_GetFolderUnpackSize(&db.db, folder) > kMaxSolidBlock)) {
            ok = fail(err, "ROM in archive too large");
            break;
        }
        UInt32 block = 0xFFFFFFFF;
        Byte* out = nullptr;
        size_t out_size = 0, offset = 0, processed = 0;
        const SRes res = SzArEx_Extract(&db, &look.vt, i, &block, &out, &out_size, &offset, &processed,
                                        &alloc.vt, &alloc.vt);
        if (res != SZ_OK) {
            szFree(&alloc.vt, out);
            ok = fail(err, res == SZ_ERROR_MEM ? "Out of PSRAM for ROM"
                         : res == SZ_ERROR_UNSUPPORTED ? "Unsupported archive method"
                                                       : "Archive is damaged");
            break;
        }
        if (offset == 0 && processed == out_size && out) {
            *rom = out; // the block holds only this file: keep its buffer
        } else {
            *rom = static_cast<uint8_t*>(a.alloc(processed ? processed : 1));
            if (*rom) std::memcpy(*rom, out + offset, processed);
            szFree(&alloc.vt, out);
            if (!*rom) {
                ok = fail(err, "Out of PSRAM for ROM");
                break;
            }
        }
        *rom_size = processed;
        if (err) err->clear();
        ok = true;
        break;
    }
    SzArEx_Free(&db, &alloc.vt);
    return ok;
}

} // namespace

bool isRomArchiveName(const std::string& name) {
    return endsWithNoCase(name, ".zip") || endsWithNoCase(name, ".7z") || endsWithNoCase(name, ".gz");
}

bool isRomArchive(const uint8_t* data, size_t size) {
    static const uint8_t k7z[6] = {'7', 'z', 0xBC, 0xAF, 0x27, 0x1C};
    if (size >= 2 && data[0] == 0x1F && data[1] == 0x8B) return true;
    if (size >= 4 && data[0] == 'P' && data[1] == 'K' && (rd32(data) == 0x04034b50u || rd32(data) == 0x06054b50u)) {
        return true;
    }
    return size >= 6 && std::memcmp(data, k7z, 6) == 0;
}

bool extractRomArchive(const uint8_t* data, size_t size, size_t max_rom, const RomAllocator& a,
                       uint8_t** rom, size_t* rom_size, std::string* err) {
    *rom = nullptr;
    *rom_size = 0;
    if (size >= 2 && data[0] == 0x1F && data[1] == 0x8B) {
        return extractGzip(data, size, max_rom, a, rom, rom_size, err);
    }
    if (size >= 4 && data[0] == 'P' && data[1] == 'K') {
        return extractZip(data, size, max_rom, a, rom, rom_size, err);
    }
    if (isRomArchive(data, size)) {
        return extract7z(data, size, max_rom, a, rom, rom_size, err);
    }
    return fail(err, "Not an archive");
}

} // namespace emu
