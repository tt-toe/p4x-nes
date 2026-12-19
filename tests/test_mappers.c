// Smoke test for every mapper of the puNES core.
//
// Every 8 KB PRG bank holds the same small program, so it survives any bank switch. The program
// turns rendering, NMI and IRQ on and then writes to and reads from pseudo-random addresses.
// Per ROM: two runs must be identical, a state must restore the exact output, both resets and
// the battery file must work. Run it with ASan and UBSan.
//
// usage: test_mappers [first last [frames]]
#include "crc.h"
#include "punes_core.h"
#include <stdlib.h>
#include <string.h>

static void* hostAlloc(size_t size, int kind) {
    (void)kind;
    return malloc(size);
}

// org $E000
static const uint8_t kProgram[] = {
    0x78, 0xD8, 0xA2, 0xFF, 0x9A,              // sei, cld, ldx #$ff, txs
    0xA5, 0x00, 0x05, 0x01, 0xD0, 0x02,        // lda $00, ora $01, bne +2
    0xE6, 0x00,                                // inc $00
    0xA9, 0x90, 0x8D, 0x00, 0x20,              // lda #$90, sta $2000
    0xA9, 0x1E, 0x8D, 0x01, 0x20, 0x58,        // lda #$1e, sta $2001, cli
    // loop: $E018
    0x20, 0x50, 0xE0, 0x85, 0x10,              // jsr rnd, sta $10
    0x20, 0x50, 0xE0, 0x09, 0x40, 0x85, 0x11,  // jsr rnd, ora #$40, sta $11
    0x20, 0x50, 0xE0, 0xA0, 0x00,              // jsr rnd, ldy #0
    0x91, 0x10, 0xB1, 0x10,                    // sta ($10),y, lda ($10),y
    0x20, 0x50, 0xE0, 0x29, 0x1F, 0xD0, 0xE4,  // jsr rnd, and #$1f, bne loop
    0x20, 0x50, 0xE0, 0x8D, 0x06, 0x20,        // jsr rnd, sta $2006
    0x20, 0x50, 0xE0, 0x8D, 0x06, 0x20,        // jsr rnd, sta $2006
    0x20, 0x50, 0xE0, 0x8D, 0x07, 0x20,        // jsr rnd, sta $2007
    0xAD, 0x07, 0x20, 0x4C, 0x18, 0xE0,        // lda $2007, jmp loop
    // rnd: $E050
    0xEA, 0xEA, 0xEA, 0xEA,                    // nop
    0xA5, 0x00, 0x0A, 0x26, 0x01, 0x90, 0x02,  // lda $00, asl, rol $01, bcc +2
    0x49, 0x2D, 0x85, 0x00, 0x45, 0x01, 0x60,  // eor #$2d, sta $00, eor $01, rts
    // nmi and irq: $E05E
    0x48, 0xAD, 0x02, 0x20, 0xAD, 0x15, 0x40,  // pha, lda $2002, lda $4015
    0xA9, 0x1E, 0x8D, 0x01, 0x20, 0x68, 0x40,  // lda #$1e, sta $2001, pla, rti
};

typedef struct {
    int mapper, submapper, prg_16k, chr_8k, ram, misc, battery;
} Rom;

static uint32_t rng;
static uint32_t rnd(void) { return rng = rng * 1664525u + 1013904223u, rng >> 8; }

static uint8_t* makeRom(const Rom* r, size_t* size) {
    const size_t prg = (size_t)r->prg_16k * 16384, chr = (size_t)r->chr_8k * 8192;
    *size = 16 + prg + chr + (size_t)r->misc;
    uint8_t* rom = calloc(1, *size);
    memcpy(rom, "NES\x1A", 4);
    rom[4] = (uint8_t)r->prg_16k;
    rom[5] = (uint8_t)r->chr_8k;
    rom[6] = (uint8_t)((r->mapper & 0x0F) << 4 | (r->battery ? 2 : 0) | (r->submapper & 1));
    rom[7] = (uint8_t)((r->mapper & 0xF0) | 0x08);
    rom[8] = (uint8_t)((r->mapper >> 8) | r->submapper << 4);
    rom[9] = (uint8_t)((r->prg_16k >> 8) | (r->chr_8k >> 8) << 4);
    rom[10] = r->ram ? (r->battery ? 0x77 : 0x07) : 0;  // 8 KB RAM, 8 KB NVRAM
    rom[11] = r->chr_8k ? 0 : 0x07;
    rom[14] = r->misc ? 1 : 0;
    for (size_t i = 16; i < *size; ++i) rom[i] = (uint8_t)rnd();
    for (size_t bank = 0; bank < prg; bank += 8192) {
        uint8_t* p = rom + 16 + bank;
        memcpy(p, kProgram, sizeof(kProgram));
        static const uint8_t vectors[6] = {0x5E, 0xE0, 0x00, 0xE0, 0x5E, 0xE0};
        memcpy(p + 0x1FFA, vectors, 6);
    }
    return rom;
}

static uint8_t fb[PUNES_WIDTH * PUNES_HEIGHT];

static uint32_t run(int frames, uint32_t crc) {
    punes_input_t in;
    punes_input_defaults(&in);
    for (int i = 0; i < frames; ++i) {
        int16_t pcm[1024];
        in.pad[0] = (uint8_t)(i * 7);
        punes_run_frame(&in, fb);
        const size_t n = punes_audio_render(pcm, 1024);
        const uint32_t cycles = punes_cycles();
        crc = emu_crc32_continue(fb, sizeof(fb), crc);
        crc = emu_crc32_continue(pcm, n * 2, crc);
        crc = emu_crc32_continue(&cycles, 4, crc);
        for (size_t k = 0; k < sizeof(fb); ++k)
            if (fb[k] > 0x3F) return printf("  color %02X out of range\n", fb[k]), 0;
    }
    return crc;
}

static int testRom(const Rom* r, int frames) {
    size_t size = 0;
    int failures = 0;
    uint8_t* rom = makeRom(r, &size);
    punes_host_t host = {.alloc = hostAlloc, .release = free};
    const char* error = "";
    char name[96];
    snprintf(name, sizeof(name), "mapper %d.%d prg %d chr %d ram %d misc %d bat %d", r->mapper, r->submapper,
             r->prg_16k, r->chr_8k, r->ram, r->misc, r->battery);
    if (!punes_load(rom, size, &host, &error)) {
        free(rom);
        if (strcmp(error, "Unsupported mapper")) return printf("%s: rejected: %s\n", name, error), 1;
        return -1;
    }
    const uint32_t first = run(frames, 0);

    const size_t bytes = punes_state_size();
    uint8_t* state = malloc(bytes ? bytes : 1);
    if (!punes_state_save(state, bytes)) ++failures, printf("%s: cannot save\n", name);
    const uint32_t a = run(frames, 0);
    if (!punes_state_load(state, bytes)) ++failures, printf("%s: cannot load\n", name);
    const uint32_t b = run(frames, 0);
    if (a != b) ++failures, printf("%s: state differs\n", name);
    if (punes_state_load(state, bytes - 1)) ++failures, printf("%s: short state accepted\n", name);
    free(state);

    FILE* battery = tmpfile();
    if (punes_has_battery()) {
        if (!punes_battery_save(battery)) ++failures, printf("%s: cannot save the battery\n", name);
        rewind(battery);
    }
    punes_reset(false);
    run(2, 0);
    punes_reset(true);
    run(2, 0);

    if (!punes_load(rom, size, &host, &error)) ++failures, printf("%s: second load: %s\n", name, error);
    if (run(frames, 0) != first) ++failures, printf("%s: second run differs\n", name);

    host.battery = battery;
    if (!punes_load(rom, size, &host, &error)) ++failures, printf("%s: battery load: %s\n", name, error);
    run(2, 0);
    punes_unload();
    fclose(battery);
    free(rom);
    return failures;
}

int main(int argc, char** argv) {
    const int first = argc > 2 ? atoi(argv[1]) : 0, last = argc > 2 ? atoi(argv[2]) : 600;
    const int frames = argc > 3 ? atoi(argv[3]) : 8;
    static const Rom kShapes[] = {
        {.prg_16k = 2, .chr_8k = 1},
        {.prg_16k = 2, .chr_8k = 0, .ram = 1},
        {.prg_16k = 8, .chr_8k = 16, .ram = 1},
        {.prg_16k = 16, .chr_8k = 32, .ram = 1, .battery = 1},
        {.prg_16k = 32, .chr_8k = 0, .battery = 1},
        {.prg_16k = 64, .chr_8k = 64, .ram = 1, .misc = 32768},
    };
    int supported = 0, failed = 0;
    for (int mapper = first; mapper <= last; ++mapper) {
        int bad = 0;
        for (unsigned i = 0; i < sizeof(kShapes) / sizeof(kShapes[0]) && bad >= 0; ++i) {
            rng = (uint32_t)mapper * 1000 + i;
            for (int sub = 0; sub < 16 && bad >= 0; sub += i == 2 ? 2 : 16) {
                Rom r = kShapes[i];
                r.mapper = mapper;
                r.submapper = i == 2 ? sub : (int)i;
                const int result = testRom(&r, frames);
                bad = result < 0 ? -1 : bad + result;
            }
        }
        if (bad >= 0) ++supported;
        if (bad > 0) ++failed;
        fflush(stdout);
    }
    printf("%d..%d: %d mappers, %d with failures\n", first, last, supported, failed);
    return failed != 0;
}
