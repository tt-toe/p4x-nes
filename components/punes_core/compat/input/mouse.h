/* p4x-nes: replacement for the puNES desktop header of the same name.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef INPUT_MOUSE_H_
#define INPUT_MOUSE_H_

#include "gui.h"
#include "conf.h"

/* The pointer already is in NES pixels. */
INLINE static void input_read_mouse_coords(int *x, int *y) {
	(*x) = gmouse.x;
	(*y) = gmouse.y;
}

#endif /* INPUT_MOUSE_H_ */
