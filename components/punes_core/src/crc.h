/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef CRC_H_
#define CRC_H_

#include <stddef.h>
#include <stdint.h>

uint32_t emu_crc32(const void *data, size_t length);
uint32_t emu_crc32_continue(const void *data, size_t length, uint32_t previous);

#endif /* CRC_H_ */
