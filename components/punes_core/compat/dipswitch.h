/* p4x-nes: replacement for the puNES desktop header of the same name.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef DIPSWITCH_HPP_
#define DIPSWITCH_HPP_

#include "common.h"

typedef struct _dipswitch {
	BYTE used;
	int value;
} _dipswitch;

extern _dipswitch dipswitch;

void dipswitch_search(void);

#endif /* DIPSWITCH_HPP_ */
