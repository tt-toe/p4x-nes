/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "crc.h"

uint32_t emu_crc32_continue(const void *data, size_t length, uint32_t previous) {
	static uint32_t table[256];
	const uint8_t *p = (const uint8_t *)data;
	uint32_t crc = ~previous;

	if (!table[1]) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t v = i;

			for (int bit = 0; bit < 8; bit++) {
				v = (v >> 1) ^ (v & 1 ? 0xEDB88320u : 0);
			}
			table[i] = v;
		}
	}
	while (length--) {
		crc = (crc >> 8) ^ table[(crc ^ *p++) & 0xFF];
	}
	return (~crc);
}
uint32_t emu_crc32(const void *data, size_t length) {
	return (emu_crc32_continue(data, length, 0));
}
