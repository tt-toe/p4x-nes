/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PUNES_INTERNAL_H_
#define PUNES_INTERNAL_H_

#include "common.h"
#include "punes_core.h"
#include "punes_mem.h"

#if defined (__cplusplus)
extern "C" {
#endif

extern uint32_t punes_rand_state;

// For tests: the next punes_load() runs every mapper cycle by cycle. tests/test_lazy.c
extern BYTE punes_exact;
// true if the loaded game runs on the fast path
BYTE punes_is_lazy(void);

// true if the zapper sees this color as white
BYTE punes_is_bright(BYTE color);
void punes_set_bright_table(BYTE vs_ppu);

// reads punes_host_t.battery while a ROM is loaded
void punes_battery_read(void);

BYTE punes_ines_load(const uint8_t *data, size_t size, const char **error);

void punes_input_apply(const punes_input_t *in);
void punes_input_reset(void);

#if defined (__cplusplus)
}
#endif

#endif /* PUNES_INTERNAL_H_ */
