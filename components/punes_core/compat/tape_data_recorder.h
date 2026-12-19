/* p4x-nes: replacement for the puNES desktop header of the same name.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef TAPE_DATA_RECORDER_H_
#define TAPE_DATA_RECORDER_H_

#include "common.h"

/* Only the two data lines that the keyboards drive. No tape is ever attached. */
typedef struct _tape_data_recorder {
	BYTE in;
	BYTE out;
} _tape_data_recorder;
extern _tape_data_recorder tape_data_recorder;

#endif /* TAPE_DATA_RECORDER_H_ */
