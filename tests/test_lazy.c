// Compares the fast path of the puNES core with its cycle-by-cycle path (AGENTS.md 4.2 to 4.5).
//
// Every 8 KB PRG bank holds the same program and the same table of pseudo-random accesses to the
// registers of the PPU, the APU and the mapper, with pseudo-random delays between them. What the
// program reads and the number of interrupts change the delays, so that a wrong cycle spreads.
//
// The fast path also runs with the split audio (ring_wait set: the VRC7 replayed from the ring).
//
// usage: test_lazy [first last [frames [seeds]]]
#include "crc.h"
#include "punes_core.h"
#include "punes_internal.h"
#include <stdlib.h>
#include <string.h>

static void* hostAlloc(size_t size, int kind) {
    (void)kind;
    return malloc(size);
}

// org $E000. For each entry {address, value, delay}: wait, then write, or read if bit 7 of the delay
// is set. $03 = mix of everything read and the number of interrupts.
//   reset: sei, cld, txs; $04 = $E100; $2000 = $90; $2001 = $1E; cli
//   loop:  $06 = address; push value; X = delay & $3F; wait; write or read ($06)
//   next:  $04 += 4, wraps from $FE00 to $E100
//   nmi:   inc $03       irq: $03 ^= $4015, inc $03
static const uint8_t kProgram[] = {
    0x78, 0xD8, 0xA2, 0xFF, 0x9A, 0xA9, 0x00, 0x85, 0x04, 0xA9, 0xE1, 0x85, 0x05, 0xA9, 0x90, 0x8D,
    0x00, 0x20, 0xA9, 0x1E, 0x8D, 0x01, 0x20, 0x58, 0xA0, 0x00, 0xB1, 0x04, 0x85, 0x06, 0xC8, 0xB1,
    0x04, 0x85, 0x07, 0xC8, 0xB1, 0x04, 0x48, 0xC8, 0xB1, 0x04, 0x48, 0x29, 0x3F, 0xAA, 0xCA, 0x10,
    0xFD, 0x68, 0x30, 0x08, 0x68, 0xA0, 0x00, 0x91, 0x06, 0x4C, 0x4B, 0xE0, 0x68, 0xA0, 0x00, 0xB1,
    0x06, 0x45, 0x03, 0x85, 0x03, 0x29, 0x07, 0xAA, 0xCA, 0x10, 0xFD, 0xA5, 0x04, 0x18, 0x69, 0x04,
    0x85, 0x04, 0x90, 0xC4, 0xE6, 0x05, 0xA5, 0x05, 0xC9, 0xFE, 0xD0, 0x04, 0xA9, 0xE1, 0x85, 0x05,
    0x4C, 0x18, 0xE0, 0xE6, 0x03, 0x40, 0x48, 0xAD, 0x15, 0x40, 0x45, 0x03, 0x85, 0x03, 0xE6, 0x03,
    0x68, 0x40,
};
enum { kNmi = 0x63, kIrq = 0x66 };

static uint32_t rng;
static uint32_t rnd(void) { return rng = rng * 1664525u + 1013904223u, rng >> 8; }
static int chance(int percent) { return (int)(rnd() % 100) < percent; }

static void makeEntry(int mapper, uint8_t* e) {
    static const uint8_t kPpu[] = {0, 1, 1, 3, 4, 5, 5, 6, 6, 7};
    static const uint16_t kReads[] = {0x2002, 0x2002, 0x2004, 0x2007, 0x4015, 0x4016, 0x6000};
    unsigned address, value = rnd() & 0xFF, delay = chance(30) ? rnd() & 0x3F : rnd() & 3;
    const int kind = (int)(rnd() % 100);
    if (kind < 18) {
        address = 0x2000 | kPpu[rnd() % sizeof(kPpu)];
        if (address == 0x2000) value = chance(80) ? value | 0x80 : value;
        if (address == 0x2001) value = chance(80) ? 0x1E : value;
    } else if (kind < 36) {
        address = 0x4000 | (rnd() % 0x18);
        if (address == 0x4014) value = chance(50) ? 0x02 : 0xE1, address = chance(30) ? address : 0x4011;
        if (address == 0x4015) value = chance(70) ? 0x1F : value;
        if (address == 0x4017) value = chance(70) ? 0x00 : value;
    } else if (kind < 56) {
        address = kReads[rnd() % (sizeof(kReads) / 2)];
        if (mapper == 5 && chance(50)) address = chance(50) ? 0x5204 : 0x5C00 | (rnd() & 0x3FF);
        if (mapper == 19 && chance(50)) address = 0x4800 | (rnd() % 3) << 11;
        delay |= 0x80;
    } else if (kind < 62) {
        address = chance(50) ? 0x6000 | (rnd() & 0x1FFF) : 0x0200 | (rnd() & 0x1FF);
    } else if (mapper == 5 && chance(90)) {
        static const uint16_t kBase[] = {0x5000, 0x5100, 0x5120, 0x5200, 0x5200, 0x5C00};
        static const uint16_t kCount[] = {0x16, 0x08, 0x11, 0x0B, 0x05, 0x400};
        const int i = (int)(rnd() % 6);
        address = kBase[i] + rnd() % kCount[i];
        if (address == 0x5203) value = chance(70) ? value % 240 : value;
        if (address == 0x5204) value = chance(80) ? 0x80 : 0;
    } else if (mapper == 19 && chance(40)) {
        address = 0x4800 | (rnd() % 3) << 11;
        if (address == 0x5800) value |= 0xF0;
    } else if ((mapper == 6 || mapper == 8 || mapper == 17) && chance(60)) {
        static const uint16_t kRegs[] = {0x42FC, 0x42FF, 0x43FC, 0x4500, 0x4501, 0x4502, 0x4503, 0x4503, 0x4504, 0x4510};
        address = kRegs[rnd() % 10] + (chance(50) ? 0 : rnd() & 3);
        if (address == 0x4500) value = 0x40 | (value & (chance(60) ? 0x32 : 0x3F));
        if (address == 0x4503) value |= 0xF0;
    } else if (mapper == 99 && chance(60)) {
        address = chance(50) ? 0x4016 : 0x4020;
    } else {
        address = 0x8000 | (rnd() & 0x7000) | (chance(80) ? (rnd() & 0x0F) : (rnd() & 0xFFF));
        if (chance(30)) value &= 0x0F;
    }
    e[0] = (uint8_t)address;
    e[1] = (uint8_t)(address >> 8);
    e[2] = (uint8_t)value;
    e[3] = (uint8_t)delay;
}
static uint8_t* makeRom(int mapper, int chr_8k, size_t* size) {
    const size_t prg = 8 * 16384, chr = (size_t)chr_8k * 8192;
    *size = 16 + prg + chr;
    uint8_t* rom = calloc(1, *size);
    memcpy(rom, "NES\x1A", 4);
    rom[4] = 8;
    rom[5] = (uint8_t)chr_8k;
    rom[6] = (uint8_t)((mapper & 0x0F) << 4);
    rom[7] = (uint8_t)((mapper & 0xF0) | 0x08);
    rom[8] = (uint8_t)(mapper >> 8);
    rom[10] = 0x07;
    rom[11] = chr_8k ? 0 : 0x07;
    for (size_t i = 16 + prg; i < *size; ++i) rom[i] = (uint8_t)(rnd() & rnd());
    uint8_t* bank = rom + 16;
    memcpy(bank, kProgram, sizeof(kProgram));
    for (int i = 0x100; i < 0x1E00; i += 4) makeEntry(mapper, bank + i);
    const uint8_t vectors[6] = {kNmi, 0xE0, 0x00, 0xE0, kIrq, 0xE0};
    memcpy(bank + 0x1FFA, vectors, 6);
    for (size_t i = 8192; i < prg; i += 8192) memcpy(bank + i, bank, 8192);
    return rom;
}

typedef struct {
    uint32_t video, audio, cycles;
} Frame;

static void ringWait(void) { punes_audio_work(); }

static bool run(const uint8_t* rom, size_t size, bool exact, int frames, Frame* out) {
    static uint8_t fb[PUNES_WIDTH * PUNES_HEIGHT];
    const punes_host_t host = {.alloc = hostAlloc, .release = free, .ring_wait = exact ? NULL : ringWait};
    const char* error = "";
    punes_exact = exact;
    memset(fb, 0, sizeof(fb));
    if (!punes_load(rom, size, &host, &error)) return false;
    const bool compare = exact || punes_is_lazy();  // the others still run, for the sanitizers
    punes_input_t in;
    punes_input_defaults(&in);
    for (int i = 0; i < frames; ++i) {
        int16_t pcm[1024];
        punes_run_frame(&in, fb);
        const size_t n = punes_audio_render(pcm, 1024);
        punes_audio_mix(pcm, n, punes_audio_frame());
        out[i].video = emu_crc32(fb, sizeof(fb));
        out[i].audio = emu_crc32(pcm, n * 2);
        out[i].cycles = punes_cycles();
    }
    return compare;
}

int main(int argc, char** argv) {
    const int first = argc > 2 ? atoi(argv[1]) : 0, last = argc > 2 ? atoi(argv[2]) : 600;
    const int frames = argc > 3 ? atoi(argv[3]) : 60, seeds = argc > 4 ? atoi(argv[4]) : 4;
    Frame *a = calloc((size_t)frames, sizeof(Frame)), *b = calloc((size_t)frames, sizeof(Frame));
    int mappers = 0, failed = 0;
    for (int mapper = first; mapper <= last; ++mapper) {
        int bad = 0, ran = 0;
        for (int seed = 0; seed < seeds; ++seed) {
            size_t size = 0;
            rng = (uint32_t)(mapper * 1000 + seed);
            uint8_t* rom = makeRom(mapper, seed & 1 ? 0 : 32, &size);
            if (run(rom, size, false, frames, a) && run(rom, size, true, frames, b)) {
                ran = 1;
                for (int i = 0; i < frames; ++i) {
                    if (memcmp(&a[i], &b[i], sizeof(Frame))) {
                        printf("mapper %d seed %d frame %d:%s%s%s differ\n", mapper, seed, i,
                               a[i].video != b[i].video ? " video" : "", a[i].audio != b[i].audio ? " audio" : "",
                               a[i].cycles != b[i].cycles ? " cycles" : "");
                        ++bad;
                        break;
                    }
                }
            }
            punes_unload();
            free(rom);
        }
        mappers += ran;
        failed += bad != 0;
    }
    printf("%d..%d: %d on the fast path, %d with failures\n", first, last, mappers, failed);
    free(a);
    free(b);
    return failed != 0;
}
