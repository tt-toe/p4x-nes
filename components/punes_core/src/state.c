/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* Replaces save_slot.c. The state is a plain copy of the running core, for this build only:
 * NesRunner adds the header with version and checksum (AGENTS.md, section 6).
 * Nothing here contains a pointer that would be restored.
 */

#include <string.h>
#include "save_slot.h"
#include "punes_internal.h"
#include "punes_mixer.h"
#include "punes_sched.h"
#include "mappers.h"
#include "apu.h"
#include "nes.h"
#include "vs_system.h"
#include "detach_barcode.h"

const _save_slot save_slot = { 102 };

static struct _cursor {
	BYTE *data;
	size_t position;
	size_t size;
} cursor;

BYTE save_slot_element(BYTE mode, UNUSED(BYTE slot), void *src, size_t size, UNUSED(FILE *fp), UNUSED(BYTE preview)) {
	if (mode != SAVE_SLOT_COUNT) {
		if (size > (cursor.size - cursor.position)) {
			return (EXIT_ERROR);
		}
		if (size && (mode == SAVE_SLOT_SAVE)) {
			memcpy(cursor.data + cursor.position, src, size);
		} else if (size) {
			memcpy(src, cursor.data + cursor.position, size);
		}
	}
	cursor.position += size;
	return (EXIT_OK);
}
BYTE save_slot_position(BYTE mode, BYTE slot, void *start, void *end, FILE *fp) {
	/* upstream ignores the loaded offset as well: these pointers never move */
	uint32_t offset = (uint32_t)((BYTE *)end - (BYTE *)start);

	save_slot_ele(mode, slot, offset);
	return (EXIT_OK);
}
static BYTE memory(BYTE mode, BYTE slot, BYTE *mem, size_t mem_size) {
	FILE *fp = NULL;
	uint32_t size = (uint32_t)(mem ? mem_size : 0);

	save_slot_ele(mode, slot, size);
	if (size != (mem ? mem_size : 0)) {
		return (EXIT_ERROR);
	}
	save_slot_mem(mode, slot, mem, size, FALSE);
	return (EXIT_OK);
}
// The PRG memory of the Front Fareast and Bung copiers is RAM.
static BYTE prg_is_ram(void) {
	return ((info.mapper.id == 6) || (info.mapper.id == 8) || (info.mapper.id == 17) ||
		(info.mapper.id == 561) || (info.mapper.id == 562));
}
static BYTE operation(BYTE mode) {
	const BYTE slot = 0;
	FILE *fp = NULL;

	save_slot_ele(mode, slot, nes[0].c);
	save_slot_ele(mode, slot, nes[0].p.ppu);
	save_slot_ele(mode, slot, nes[0].p.ppu_openbus);
	save_slot_ele(mode, slot, nes[0].p.r2000);
	save_slot_ele(mode, slot, nes[0].p.r2001);
	save_slot_ele(mode, slot, nes[0].p.r2002);
	save_slot_ele(mode, slot, nes[0].p.r2006);
	save_slot_ele(mode, slot, nes[0].p.r2003);
	save_slot_ele(mode, slot, nes[0].p.r2004);
	save_slot_ele(mode, slot, nes[0].p.r2007);
	save_slot_ele(mode, slot, nes[0].p.spr_ev);
	save_slot_ele(mode, slot, nes[0].p.sprite);
	save_slot_ele(mode, slot, nes[0].p.sprite_plus);
	save_slot_ele(mode, slot, nes[0].p.tile_render);
	save_slot_ele(mode, slot, nes[0].p.tile_fetch);
	save_slot_ele(mode, slot, nes[0].p.oam.data);
	save_slot_ele(mode, slot, nes[0].p.oam.plus);
	save_slot_ele(mode, slot, nes[0].p.ppu_sclines);
	save_slot_ele(mode, slot, nes[0].p.overclock);
	save_slot_ele(mode, slot, nes[0].m.memmap_palette);
	save_slot_ele(mode, slot, nes[0].irqA12);
	save_slot_ele(mode, slot, irqA12_delay);
	save_slot_ele(mode, slot, nes[0].irql2f);

	save_slot_ele(mode, slot, apu);
	save_slot_ele(mode, slot, r4011);
	save_slot_ele(mode, slot, r4015);
	save_slot_ele(mode, slot, r4017);
	save_slot_ele(mode, slot, S1);
	save_slot_ele(mode, slot, S2);
	save_slot_ele(mode, slot, TR);
	save_slot_ele(mode, slot, NS);
	save_slot_ele(mode, slot, DMC);
	if (punes_mixer_save(mode, slot, fp) == EXIT_ERROR) {
		return (EXIT_ERROR);
	}

	if ((memory(mode, slot, ram_pnt(0), ram_size(0)) == EXIT_ERROR) ||
		(memory(mode, slot, wram_pnt(), wram_size()) == EXIT_ERROR) ||
		(memory(mode, slot, vram_pnt(0), vram_size(0)) == EXIT_ERROR) ||
		(memory(mode, slot, nmt_pnt(0), nmt_size(0)) == EXIT_ERROR)) {
		return (EXIT_ERROR);
	}

	save_slot_ele(mode, slot, mapper.mirroring);
	if (prg_is_ram() && (memory(mode, slot, prgrom_pnt(), prgrom_size()) == EXIT_ERROR)) {
		return (EXIT_ERROR);
	}
	if (extcl_save_mapper && (extcl_save_mapper(mode, slot, fp) == EXIT_ERROR)) {
		return (EXIT_ERROR);
	}

	save_slot_ele(mode, slot, dipswitch.value);
	save_slot_ele(mode, slot, vs_system.shared_mem);
	save_slot_ele(mode, slot, vs_system.special_mode.index);
	save_slot_ele(mode, slot, vs_system.r4020);
	save_slot_ele(mode, slot, vs_system.watchdog);
	save_slot_ele(mode, slot, vs_system.coins);
	save_slot_ele(mode, slot, mic);
	save_slot_ele(mode, slot, punes_rand_state);
	save_slot_ele(mode, slot, punes_apu_ticks);

	if (mode == SAVE_SLOT_READ) {
		sched_unmap_pages();
		mapper_before_access();
		prgrom_reset_chunks();
		chrrom_reset_chunks();
		ram_reset_chunks();
		wram_reset_chunks();
		nmt_reset_chunks();
		// ripristino i puntatori
		if (extcl_after_mapper_init) {
			extcl_after_mapper_init();
		}
	}
	return (EXIT_OK);
}

size_t punes_state_size(void) {
	memset(&cursor, 0x00, sizeof(cursor));
	return (operation(SAVE_SLOT_COUNT) == EXIT_OK ? cursor.position : 0);
}
bool punes_state_save(void *buf, size_t size) {
	if (!size || (size != punes_state_size())) {
		return (false);
	}
	cursor.data = (BYTE *)buf;
	cursor.position = 0;
	cursor.size = size;
	return ((operation(SAVE_SLOT_SAVE) == EXIT_OK) && (cursor.position == size));
}
bool punes_state_load(const void *buf, size_t size) {
	if (!size || (size != punes_state_size())) {
		return (false);
	}
	cursor.data = (BYTE *)(uintptr_t)buf;
	cursor.position = 0;
	cursor.size = size;
	return ((operation(SAVE_SLOT_READ) == EXIT_OK) && (cursor.position == size));
}
