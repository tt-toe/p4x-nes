/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* Runs many PPU dots at once. Called by punes_sched.c only. */
#ifndef PPU_LAZY_H_
#define PPU_LAZY_H_

#include "common.h"

/* TRUE if the callbacks of the mapper allow it. After map_init(). */
BYTE ppu_lazy_init(void);
void ppu_lazy_run(int cycles);
/* CPU cycles until the next event, at least 1 */
int ppu_lazy_next(void);
/* The MMC3 IRQ is raised a fixed number of cycles after the A12 edge. Once per cycle. */
void ppu_lazy_irq_delay(void);

#endif /* PPU_LAZY_H_ */
