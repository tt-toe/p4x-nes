/*
 *  Copyright (C) 2010-2026 Fabio Cavallo (aka FHorse)
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */
/* Modified for p4x-nes in 2026: see AGENTS.md and the version control history. */

#ifndef EMU_H_
#define EMU_H_

#include "common.h"

// p4x-nes: integer PRNG with a fixed seed, so that runs are reproducible.
#define emu_irand(x) ((unsigned int)(((uint64_t)emu_rand32() * (uint32_t)(x)) >> 32))

#if defined (__cplusplus)
#define EXTERNC extern "C"
#else
#define EXTERNC
#endif

EXTERNC uint32_t emu_rand32(void);
EXTERNC unsigned int emu_power_of_two(unsigned int base);
EXTERNC void emu_initial_ram(BYTE *ram, unsigned int length);
EXTERNC void emu_save_header_info(void);

#undef EXTERNC

#endif /* EMU_H_ */

