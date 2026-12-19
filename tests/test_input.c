// Host test of the emulated input devices (AGENTS.md 5.5). The ROM only fills the screen with one
// color; the test reads $4016/$4017 through the CPU bus itself, so it needs the core's headers.
#include "cpu.h"
#include "detach_barcode.h"
#include "nes.h"
#include "punes_core.h"
#include "punes_mixer.h"
#include "vs_system.h"
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(condition)                                                  \
    do {                                                                  \
        if (!(condition)) {                                               \
            ++failures;                                                   \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);        \
        }                                                                 \
    } while (0)

static punes_input_t in;
static uint8_t fb[PUNES_WIDTH * PUNES_HEIGHT];

static void* hostAlloc(size_t size, int kind) {
    (void)kind;
    return malloc(size);
}
static void frame(void) {
    int16_t pcm[2048];
    punes_run_frame(&in, fb);
    punes_audio_render(pcm, 2048);
}
static int battery; // header flag for load()
static void load(int mapper, int vs, uint8_t color) {
    static const uint8_t program[] = {
        0x78, 0x2C, 0x02, 0x20, 0x2C, 0x02, 0x20, 0x10, 0xFB, 0x2C, 0x02, 0x20, 0x10, 0xFB, // wait for two vblanks
        0xA9, 0x3F, 0x8D, 0x06, 0x20, 0xA9, 0x00, 0x8D, 0x06, 0x20,                         // $2006 = $3F00
        0xA9, 0x00, 0x8D, 0x07, 0x20,                                                       // $2007 = color
        0xA9, 0x00, 0x8D, 0x06, 0x20, 0x8D, 0x06, 0x20, 0xA9, 0x0A, 0x8D, 0x01, 0x20,       // $2001 = $0A
        0xCE, 0x00, 0x01, 0x8D, 0x20, 0x40, 0x4C, 0x2A, 0x80,                               // loop, feed the VS watchdog
    };
    static uint8_t rom[16 + 32768 + 8192];
    memset(rom, 0, sizeof(rom));
    memcpy(rom, "NES\x1A\x02\x01", 6);
    rom[6] = (uint8_t)(mapper << 4 | battery << 1);
    rom[7] = (uint8_t)((mapper & 0xF0) | (vs ? 1 : 0));
    memcpy(rom + 16, program, sizeof(program));
    rom[16 + 25] = color;
    rom[16 + 0x7FFC] = 0x00;
    rom[16 + 0x7FFD] = 0x80;
    const punes_host_t host = {.alloc = hostAlloc, .release = free};
    const char* error = "";
    if (!punes_load(rom, sizeof(rom), &host, &error)) {
        printf("load: %s\n", error);
        exit(1);
    }
    punes_input_defaults(&in);
    for (int i = 0; i < 5; ++i) frame();
}
static uint8_t rd(int port) { return cpu_rd_mem(0, (uint16_t)(0x4016 + port), TRUE); }
static void wr(uint8_t value) { cpu_wr_mem(0, 0x4016, value); }
static void strobe(void) { wr(1), wr(0); }
// The next `count` reads of one data bit, first read in the highest bit.
static uint32_t serial(int port, int bit, int count) {
    uint32_t value = 0;
    while (count-- > 0) value = value << 1 | ((rd(port) >> bit) & 1);
    return value;
}

static void testDefaults(void) {
    load(0, 0, 0x0D);
    // Every firmware button must arrive at its place: A, B, Select, Start, Up, Down, Left, Right
    static const uint8_t expected[8] = {0x08, 0x04, 0x02, 0x01, 0x80, 0x40, 0x20, 0x10};
    for (int button = 0; button < 8; ++button) {
        in.pad[0] = (uint8_t)(1 << button);
        frame();
        strobe();
        CHECK(serial(0, 0, 8) == expected[button]);
        CHECK(serial(0, 0, 8) == 0xFF); // an original pad returns 1 after the eighth button
        CHECK(serial(1, 0, 8) == 0);    // nothing in port 2
    }
    in.pad[0] = 0x10; // A
    frame();
    wr(1);
    CHECK(serial(0, 0, 4) == 0xF); // held strobe: always A
    in.pad[1] = in.pad[2] = in.pad[3] = 0xFF;
    in.pointer_x = in.pointer_y = 100;
    in.pointer_buttons = 3;
    in.mic = in.vs_coin = 0xFF;
    memset(in.key_matrix, 0xFF, sizeof(in.key_matrix));
    frame();
    strobe();
    for (int i = 0; i < 32; ++i) { // unconnected devices are invisible; the upper bits are open bus
        CHECK((rd(0) & 0x1E) == 0);
        CHECK((rd(1) & 0x1F) == 0);
    }
}

static void testPads(void) {
    load(0, 0, 0x0D);
    in.port_device[1] = PUNES_DEV_PAD;
    in.pad[0] = 0x10, in.pad[1] = 0x80;
    frame();
    strobe();
    CHECK(serial(0, 0, 8) == 0x80 && serial(1, 0, 8) == 0x10);

    in.console_mode = PUNES_MODE_FOUR_SCORE;
    in.pad[2] = 0x20, in.pad[3] = 0x40;
    frame();
    strobe();
    CHECK(serial(0, 0, 24) == 0x804010);
    CHECK(serial(1, 0, 24) == 0x102020);

    in.console_mode = PUNES_MODE_FAMICOM;
    in.expansion_device = PUNES_EXP_PADS;
    frame();
    strobe();
    CHECK(serial(0, 1, 8) == 0x40);
    strobe();
    CHECK(serial(1, 1, 8) == 0x20);
}

static int countLight(int port) {
    int count = 0;
    for (int i = 0; i < 29781; ++i) count += (rd(port) & 0x08) == 0;
    return count;
}
static void testZapper(void) {
    for (int white = 0; white < 2; ++white) {
        load(0, 0, white ? 0x30 : 0x0D);
        in.port_device[1] = PUNES_DEV_ZAPPER;
        in.pointer_x = 128, in.pointer_y = 100;
        frame();
        frame();
        CHECK(fb[100 * 256 + 128] == (white ? 0x30 : 0x0D));
        const int light = countLight(1);
        CHECK(white ? light > 113 * 5 && light < 113 * 40 : light == 0); // some scanlines only
        CHECK((rd(1) & 0x10) == 0);
        in.pointer_buttons = 1;
        frame();
        CHECK((rd(1) & 0x10) != 0);
        in.pointer_x = -1; // off screen
        frame();
        CHECK(countLight(1) == 0);
        in.port_device[1] = PUNES_DEV_NONE;
        in.console_mode = PUNES_MODE_FAMICOM;
        in.expansion_device = PUNES_EXP_ZAPPER;
        in.pointer_x = 128;
        frame();
        CHECK(white ? countLight(1) > 113 * 5 : countLight(1) == 0);
    }
}

static void testPaddle(void) {
    load(0, 0, 0x0D);
    in.port_device[1] = PUNES_DEV_PADDLE;
    uint32_t last = 256;
    for (int x = 0; x < 256; x += 51) {
        in.pointer_x = (int16_t)x, in.pointer_y = 50;
        in.pointer_buttons = x > 100;
        frame();
        strobe();
        CHECK(((rd(1) >> 3) & 1) == (x > 100));
        strobe();
        const uint32_t value = serial(1, 4, 8);
        CHECK(value < last); // inverted position
        last = value;
    }
    in.port_device[1] = PUNES_DEV_NONE;
    in.console_mode = PUNES_MODE_FAMICOM;
    in.expansion_device = PUNES_EXP_PADDLE;
    frame();
    strobe();
    CHECK(serial(1, 1, 8) == last);
    CHECK((rd(0) & 0x02) != 0); // button
}

static void testMouse(void) {
    load(0, 0, 0x0D);
    in.port_device[0] = PUNES_DEV_SNES_MOUSE;
    in.pointer_x = 100, in.pointer_y = 100;
    frame();
    strobe();
    in.pointer_x = 110, in.pointer_y = 95;
    in.pointer_buttons = 1;
    frame();
    strobe();
    CHECK(serial(0, 0, 32) == 0x0041850A); // left button, signature 1, up 5, right 10
}

static void testTablet(void) {
    load(0, 0, 0x0D);
    in.console_mode = PUNES_MODE_FAMICOM;
    in.expansion_device = PUNES_EXP_TABLET;
    in.pointer_x = 128, in.pointer_y = 120;
    in.pointer_buttons = 1;
    frame();
    wr(0);
    uint32_t value = 0;
    for (int i = 0; i < 18; ++i) {
        wr(1);
        CHECK((rd(1) & 0x0C) == 0x04);
        wr(3);
        value = value << 1 | ((rd(1) & 0x08) == 0);
    }
    CHECK(value == (uint32_t)((128 * 240 / 256 + 8) << 10 | (120 * 256 / 240 - 14) << 2 | 1));
}

static void testKeyboards(void) {
    for (int subor = 0; subor < 2; ++subor) {
        load(0, 0, 0x0D);
        const int rows = subor ? 13 : 9;
        in.console_mode = PUNES_MODE_FAMICOM;
        in.expansion_device = subor ? PUNES_EXP_SUBOR_KEYBOARD : PUNES_EXP_FAMILY_KEYBOARD;
        for (int key = 0; key < rows * 8; ++key) {
            memset(in.key_matrix, 0, sizeof(in.key_matrix));
            in.key_matrix[key / 8] = (uint8_t)(1 << (key % 8));
            frame();
            wr(5);
            for (int row = 0; row < rows; ++row) {
                for (int column = 0; column < 2; ++column) {
                    wr(column ? 6 : 4);
                    const int keys = ~(rd(1) >> 1) & 0x0F; // active low
                    CHECK(keys == (key / 4 == row * 2 + column ? 1 << (key % 4) : 0));
                }
            }
        }
        wr(0);
        CHECK((rd(1) & 0x1E) == 0); // disabled
    }
}

static void testMic(void) {
    load(0, 0, 0x0D);
    in.console_mode = PUNES_MODE_FAMICOM;
    int set[2] = {0, 0};
    for (int on = 0; on < 2; ++on) {
        in.mic = (uint8_t)on;
        for (int i = 0; i < 20; ++i) {
            frame();
            set[on] += (rd(0) >> 2) & 1;
        }
    }
    CHECK(set[0] == 0 && set[1] > 0);
}

static void testVs(void) {
    static const uint8_t bits[3] = {0x20, 0x20, 0x04};
    load(99, 1, 0x0D);
    CHECK(vs_system.enabled);
    for (int coin = 0; coin < 3; ++coin) {
        CHECK((rd(0) & 0x24) == 0);
        in.vs_coin = (uint8_t)(1 << coin);
        frame();
        CHECK((rd(0) & 0x24) == bits[coin]);
        int frames = 1; // the pulse must end although the button is still held
        for (; frames < 60 && (rd(0) & 0x24); ++frames) frame();
        CHECK(frames > 1 && frames < 20);
        in.vs_coin = 0;
        frame();
    }
    punes_dip_set(0xA6);
    CHECK((rd(0) & 0x18) == 0x10 && (rd(1) & 0xFC) == 0xA4);
}

static void testBarcode(void) {
    load(157, 0, 0x0D);
    CHECK(detach_barcode.enabled);
    int set = 0;
    for (int i = 0; i < 20; ++i) set += (cpu_rd_mem(0, 0x6000, TRUE) >> 3) & 1, frame();
    CHECK(set == 0);
    in.barcode = "4902776809794";
    frame();
    int level = 1, bars = 0;
    for (int i = 0; i < 29781 * 8; ++i) {
        int16_t pcm[2048];
        if (i % 29781 == 0) punes_mixer_end_frame(), punes_audio_render(pcm, 2048);
        const int now = (cpu_rd_mem(0, 0x6000, TRUE) >> 3) & 1;
        bars += now != level;
        level = now;
    }
    CHECK(bars == 61); // EAN-13: 30 bars with two edges, then the signal drops
    CHECK(level == 0);
}

// "Reset NES" is a hard reset after a DIP change (5.6): RAM starts over, battery RAM and the DIP value stay.
static void testReset(void) {
    battery = 1;
    load(0, 0, 0x0D);
    battery = 0;
    CHECK(punes_has_battery());
    punes_dip_set(0x5A);
    for (int hard = 0; hard < 2; ++hard) {
        cpu_wr_mem(0, 0x0050, 0x77);
        cpu_wr_mem(0, 0x6000, 0xA5);
        punes_reset(hard);
        for (int i = 0; i < 5; ++i) frame();
        CHECK(cpu_rd_mem(0, 0x0050, TRUE) == (hard ? 0x00 : 0x77));
        CHECK(cpu_rd_mem(0, 0x6000, TRUE) == 0xA5);
        CHECK(punes_dip_get() == 0x5A);
    }
}

int main(void) {
    testReset();
    testDefaults();
    testPads();
    testZapper();
    testPaddle();
    testMouse();
    testTablet();
    testKeyboards();
    testMic();
    testVs();
    testBarcode();
    punes_unload();
    printf("input devices: %d failures\n", failures);
    return failures != 0;
}
