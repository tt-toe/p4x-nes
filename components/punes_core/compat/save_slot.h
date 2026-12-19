/* p4x-nes: replacement for the puNES desktop header of the same name.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SAVE_SLOT_H_
#define SAVE_SLOT_H_

#include <stdio.h>
#include "common.h"
#include "info.h"

enum save_slot_mode { SAVE_SLOT_SAVE, SAVE_SLOT_READ, SAVE_SLOT_COUNT };

#define _save_slot_ele(mode, slot, src, size, preview)\
	if (save_slot_element((mode), (slot), (src), (size_t)(size), fp, (preview))) return (EXIT_ERROR)
#define save_slot_ele(mode, slot, src)\
	_save_slot_ele((mode), (slot), (void *)&(src), sizeof(src), FALSE)
#define save_slot_int(mode, slot, value)\
	_save_slot_ele((mode), (slot), (void *)&(value), sizeof(value), FALSE)
#define save_slot_mem(mode, slot, src, size, preview)\
	_save_slot_ele((mode), (slot), (void *)(src), (size_t)(size), (preview))
#define save_slot_pos(mode, slot, start, end)\
	if (save_slot_position((mode), (slot), (void *)(start), (void *)(end), fp)) return (EXIT_ERROR)
#define save_slot_square(square, slot)\
	save_slot_ele(mode, slot, square)

/* state.c always saves in this format. */
typedef struct _save_slot {
	uint32_t version;
} _save_slot;
extern const _save_slot save_slot;

#if defined (__cplusplus)
#define EXTERNC extern "C"
#else
#define EXTERNC
#endif

/* Copy to or from the memory cursor in state.c. "fp" is ignored. */
EXTERNC BYTE save_slot_element(BYTE mode, BYTE slot, void *src, size_t size, FILE *fp, BYTE preview);
EXTERNC BYTE save_slot_position(BYTE mode, BYTE slot, void *start, void *end, FILE *fp);

#undef EXTERNC

#endif /* SAVE_SLOT_H_ */
