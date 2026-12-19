/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PUNES_WIDTH 256
#define PUNES_HEIGHT 240
#define PUNES_AUDIO_RATE 22050

enum { PUNES_MEM_FAST, PUNES_MEM_LARGE };

typedef struct {
    void *(*alloc)(size_t size, int kind);   // kind: PUNES_MEM_FAST or PUNES_MEM_LARGE
    void  (*release)(void *ptr);
    // Not NULL: the VRC7 sound (mapper 85) is synthesized by punes_audio_work() on another core.
    // Called on Core 0 while the ring to it is full.
    void  (*ring_wait)(void);
    // Called by punes_load() once the PRG CRC32 is known, before mapper init.
    // Returns true and sets *value if the game has DIP settings. May be NULL.
    bool  (*dip_lookup)(uint32_t prg_crc32, uint32_t *value);
    // Battery save opened for reading, or NULL. Read during punes_load(), not closed.
    FILE  *battery;
} punes_host_t;

enum { PUNES_DEV_PAD, PUNES_DEV_NONE, PUNES_DEV_ZAPPER, PUNES_DEV_PADDLE, PUNES_DEV_SNES_MOUSE };
enum { PUNES_EXP_NONE, PUNES_EXP_PADS, PUNES_EXP_ZAPPER, PUNES_EXP_PADDLE, PUNES_EXP_TABLET,
       PUNES_EXP_FAMILY_KEYBOARD, PUNES_EXP_SUBOR_KEYBOARD };
enum { PUNES_MODE_NES, PUNES_MODE_FAMICOM, PUNES_MODE_FOUR_SCORE };

// Pad bits: Up 0, Down 1, Left 2, Right 3, A 4, B 5, Select 6, Start 7.
typedef struct {
    uint8_t  pad[4];            // pad[0] is the only one the firmware fills
    uint8_t  port_device[2];    // PUNES_DEV_*; port 1 defaults to PAD, port 2 to NONE
    uint8_t  expansion_device;  // PUNES_EXP_*; used in Famicom mode only
    uint8_t  console_mode;      // PUNES_MODE_*
    int16_t  pointer_x, pointer_y;  // NES pixels; -1 = off screen
    uint8_t  pointer_buttons;   // bit 0 left/trigger, bit 1 right
    uint8_t  key_matrix[14];    // one bit per key: bit (row * 8 + column)
    uint8_t  vs_coin;           // bit 0 left, bit 1 right, bit 2 service; a coin drops on 0 -> 1
    uint8_t  mic;               // Famicom mode only
    const char *barcode;        // mapper 157; a swipe starts when this changes from NULL
} punes_input_t;

void punes_input_defaults(punes_input_t *in);

bool   punes_load(const uint8_t *rom, size_t size, const punes_host_t *host, const char **error);
void   punes_unload(void);
void   punes_reset(bool hard);
uint32_t punes_dip_get(void);
void   punes_dip_set(uint32_t value);
void   punes_run_frame(const punes_input_t *in, uint8_t *fb_256x240);
size_t punes_audio_render(int16_t *pcm, size_t max_samples);
/* Split audio (see ring_wait). After punes_audio_render(), the frame number is not 0 and the
 * samples still lack the VRC7 and the output gain: pass them to punes_audio_mix() on the other
 * core, in any order of frames; frames that are never mixed can be left out.
 * punes_audio_work() replays what Core 0 logged; call it often, also while no frame is mixed.
 * punes_audio_idle() is true when everything was replayed: wait for it before unload, reset,
 * punes_state_save() and punes_state_load(). These three run on one thread only. */
uint32_t punes_audio_frame(void);
void   punes_audio_work(void);
size_t punes_audio_mix(int16_t *pcm, size_t count, uint32_t frame); // returns the VRC7 samples added
bool   punes_audio_idle(void);
uint32_t punes_audio_ring_waits(void);  // times Core 0 waited because the ring was full
/* Changes the output rate by ppm parts per million (at most +-1000), for rate control.
 * Call between frames, on the thread that runs them. */
void punes_audio_set_rate_ppm(int ppm);

size_t punes_state_size(void);
bool   punes_state_save(void *buf, size_t size);
bool   punes_state_load(const void *buf, size_t size);

bool   punes_has_battery(void);
bool   punes_battery_save(FILE *fp);

uint32_t punes_rom_crc32(void);     // whole ROM without the header
uint32_t punes_prg_crc32(void);
int      punes_mapper(void);
uint32_t punes_cycles(void);        // CPU cycles since load; wraps

#ifdef __cplusplus
}
#endif
