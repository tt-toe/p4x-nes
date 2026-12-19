/* p4x-nes: replaces ines.c. Parses an iNES / NES 2.0 image that is already in memory.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <string.h>
#include "ines.h"
#include "rom_mem.h"
#include "mappers.h"
#include "info.h"
#include "emu.h"
#include "vs_system.h"
#include "sha1.h"
#include "database.h"
#include "crc.h"
#include "punes_internal.h"

_ines ines;

#define fail(text) { (*error) = (text); return (EXIT_ERROR); }

static void calculate_checksums(_rom_mem *rom);
static BYTE ines10_search_in_database(void);

size_t nes20_prg_chr_size(DBWORD *reg, double divider) {
	const size_t unit = (size_t)divider;

	if (((*reg) & 0x0F00) == 0x0F00) {
		const unsigned int exponent = ((*reg) & 0x00FC) >> 2;
		size_t len = 0;

		/* 2^exponent * (1, 3, 5, 7). Larger than any file that fits in memory: let the caller reject it. */
		if (exponent > 27) {
			(*reg) = 0xFFFF;
			return ((size_t)(*reg) * unit);
		}
		len = ((size_t)1 << exponent) * ((((*reg) & 0x0003) * 2) + 1);
		(*reg) = (DBWORD)((len + unit - 1) / unit);
		return (len);
	}
	return ((size_t)(*reg) * unit);
}

BYTE punes_ines_load(const uint8_t *data, size_t size, const char **error) {
	BYTE cpu_timing = 0;
	_rom_mem rom;

	memset(&rom, 0x00, sizeof(rom));
	/* never written through this pointer */
	rom.data = (BYTE *)(uintptr_t)data;
	rom.size = size;

	if ((size <= 16) || memcmp(data, "NES\x1A", 4)) {
		fail("Not an iNES file")
	}

	rom.position = 4;
	info.number_of_nes = 1;
	info.mapper.prgrom_banks_16k = rom.data[rom.position++];
	info.mapper.chrrom_banks_8k = rom.data[rom.position++];

	wram_set_ram_size(0);
	wram_set_nvram_size(0);
	vram_set_ram_size(0, 0);
	vram_set_nvram_size(0, 0);

	rom_mem_memcpy(&ines.flags[0], &rom, TOTAL_FL);

	if ((ines.flags[FL7] & 0x0C) == 0x08) {
		// NES 2.0
		info.format = NES_2_0;

		// visto che con il NES_2_0 non eseguo la ricerca nel
		// database inizializzo queste variabili.
		info.mirroring_db = DEFAULT;
		info.mapper.expansion = 0;

		info.mapper.id = ((ines.flags[FL8] & 0x0F) << 8) | (ines.flags[FL7] & 0xF0) | (ines.flags[FL6] >> 4);
		info.mapper.submapper_nes20 = (ines.flags[FL8] & 0xF0) >> 4;
		info.mapper.submapper = info.mapper.submapper_nes20;

		// PRGROM
		info.mapper.prgrom_banks_16k |= ((ines.flags[FL9] & 0x0F) << 8);
		info.mapper.prgrom_size = nes20_prg_chr_size(&info.mapper.prgrom_banks_16k, S16K);

		// CHROM
		info.mapper.chrrom_banks_8k |= ((ines.flags[FL9] & 0xF0) << 4);
		info.mapper.chrrom_size = nes20_prg_chr_size(&info.mapper.chrrom_banks_8k, S8K);

		// WRAM
		if (ines.flags[FL10] & 0x0F) {
			wram_set_ram_size(64 << (ines.flags[FL10] & 0x0F));
		}
		if (ines.flags[FL10] & 0xF0) {
			wram_set_nvram_size(64 << ((ines.flags[FL10] & 0xF0) >> 4));
		}

		// VRAM
		if (ines.flags[FL11] & 0x0F) {
			vram_set_ram_size(0, 64 << (ines.flags[FL11] & 0x0F));
		}
		if (ines.flags[FL11] & 0xF0) {
			vram_set_nvram_size(0, 64 << ((ines.flags[FL11] & 0xF0) >> 4));
		}

		info.mapper.battery = (ines.flags[FL6] & 0x02) >> 1;

		cpu_timing = ines.flags[FL12] & 0x03;

		vs_system.ppu = 0;
		vs_system.special_mode.type = 0;
		info.decimal_mode = FALSE;

		if ((ines.flags[FL7] & 0x03) == 0x01) {
			info.mapper.ext_console_type = 1;
			vs_system.ppu = ines.flags[FL13] & 0x0F;
			vs_system.special_mode.type = ines.flags[FL13] >> 4;
		} else if ((ines.flags[FL7] & 0x03) == 0x03) {
			info.mapper.ext_console_type = ines.flags[FL13] & 0x0F;

			switch (info.mapper.ext_console_type) {
				case 0:
				case 1:
				case 2:
					vs_system.special_mode.type = info.mapper.ext_console_type;
					break;
				case 3:
					// decimal mode of the CPU
					info.decimal_mode = TRUE;
					break;
				default:
					break;
			}
		}

		miscrom.chips = ines.flags[FL14] & 0x03;
		info.mapper.expansion = ines.flags[FL15];
	} else {
		// iNES 1.0
		info.format = iNES_1_0;

		info.mapper.prgrom_size = (size_t)info.mapper.prgrom_banks_16k * S16K;
		info.mapper.chrrom_size = (size_t)info.mapper.chrrom_banks_8k * S8K;

		// Older versions of the iNES emulator ignored bytes 7-15, and several ROM management tools
		// wrote messages in there. Commonly, these will be filled with "DiskDude!", which results
		// in 64 being added to the mapper number. A general rule of thumb: if the last 4 bytes are
		// not all zero, and the header is not marked for NES 2.0 format, an emulator should either
		// mask off the upper 4 bits of the mapper number or simply refuse to load the ROM.
		if ((ines.flags[FL12] >= ' ') | (ines.flags[FL13] >= ' ') |
			(ines.flags[FL14] >= ' ') | (ines.flags[FL15] >= ' ')) {
			info.mapper.id = ines.flags[FL6] >> 4;
		} else {
			info.mapper.id = (ines.flags[FL7] & 0xF0) | (ines.flags[FL6] >> 4);
			cpu_timing = ines.flags[FL9] & 0x01;
		}

		info.mapper.submapper = 0;
		info.mapper.battery = (ines.flags[FL6] & 0x02) >> 1;

		wram_set_ram_size(S8K);
		vram_set_ram_size(0, S8K);

		vs_system.ppu = 0;
		vs_system.special_mode.type = 0;
		info.mapper.expansion = 0;
		info.decimal_mode = FALSE;
	}

	miscrom.trainer.in_use = ines.flags[FL6] & 0x04;
	if (miscrom.trainer.in_use && (size <= (16 + 512))) {
		fail("ROM file is truncated")
	}

	if (ines.flags[FL6] & 0x08) {
		info.mapper.mirroring = MIRRORING_FOURSCR;
	} else if (ines.flags[FL6] & 0x01) {
		info.mapper.mirroring = MIRRORING_VERTICAL;
	} else {
		info.mapper.mirroring = MIRRORING_HORIZONTAL;
	}

	// Informational only: every game runs with NTSC timing.
	info.machine[HEADER] = cpu_timing == 1 ? PAL : cpu_timing == 3 ? DENDY : NTSC;

	emu_save_header_info();
	calculate_checksums(&rom);

	// The sizes that the checksums depend on can only change for a game from the database.
	if ((info.format != NES_2_0) && ines10_search_in_database()) {
		calculate_checksums(&rom);
	}

	// gestione Vs. System
	if ((info.mapper.id != 99) && !vs_system.ppu && !vs_system.special_mode.type) {
		vs_system.enabled = FALSE;
		vs_system.special_mode.r5e0x = NULL;
		vs_system.special_mode.index = 0;
		vs_system.rc2c05.enabled = FALSE;
	} else {
		vs_system.enabled = TRUE;

		vs_system.rc2c05.enabled = (vs_system.ppu >= RC2C05_01) && (vs_system.ppu <= RC2C05_05);
		switch (vs_system.ppu) {
			default:
				vs_system.rc2c05.r2002 = 0x00;
				break;
			case RC2C05_01:
			case RC2C05_04:
				vs_system.rc2c05.r2002 = 0x1B;
				break;
			case RC2C05_02:
				vs_system.rc2c05.r2002 = 0x3D;
				break;
			case RC2C05_03:
				vs_system.rc2c05.r2002 = 0x1C;
				break;
		}

		vs_system.special_mode.r5e0x = NULL;
		switch (vs_system.special_mode.type) {
			default:
				vs_system.special_mode.type = VS_SM_Normal;
				break;
			case VS_SM_Normal:
			case VS_SM_Super_Xevious:
			case VS_SM_Ice_Climber:
				break;
			case VS_SM_RBI_Baseball:
				vs_system.special_mode.r5e0x = (BYTE *)&vs_protection_data[1][0];
				break;
			case VS_SM_TKO_Boxing:
				vs_system.special_mode.r5e0x = (BYTE *)&vs_protection_data[0][0];
				break;
			case VS_DS_Normal:
			case VS_DS_Bungeling:
				fail("VS DualSystem games are not supported")
		}

		vs_system.special_mode.index = 0;

		if (wram_size() < S2K) {
			wram_set_ram_size(S2K);
		}
		memmap_wram_region_init(0, S2K);
	}

	ram_set_size(0, S2K);
	nmt_set_size(0, S4K);
	if ((ram_init() == EXIT_ERROR) || (nmt_init() == EXIT_ERROR)) {
		fail("Out of memory")
	}

	if (miscrom.trainer.in_use) {
		miscrom.chips = 0;
		miscrom_set_size(512);
		if (miscrom_init() == EXIT_ERROR) {
			fail("Out of memory")
		}
		rom_mem_memcpy(miscrom_pnt(), &rom, 512);
	}

	info.mapper.prgrom_banks_16k = !info.mapper.prgrom_banks_16k ? 1 : info.mapper.prgrom_banks_16k;
	info.mapper.prgrom_size = !info.mapper.prgrom_size ||
		(info.mapper.prgrom_size > (size_t)info.mapper.prgrom_banks_16k * S16K)
		? (size_t)info.mapper.prgrom_banks_16k * S16K
		: info.mapper.prgrom_size;

	// alloco e carico la PRG Rom
	prgrom_set_size((size_t)info.mapper.prgrom_banks_16k * S16K);
	if (prgrom_init(0x00) == EXIT_ERROR) {
		fail("Out of memory")
	}
	if (rom_mem_ctrl_memcpy_truncated(
			// a PRG-ROM smaller than 16k is placed at the end of the first bank
			prgrom_pnt() + (info.mapper.prgrom_size < S16K ? prgrom_size() - info.mapper.prgrom_size : 0),
			&rom, info.mapper.prgrom_size) == EXIT_ERROR) {
		info.prg_truncated = TRUE;
	}

	// alloco e carico la CHR Rom
	chrrom_set_size((size_t)info.mapper.chrrom_banks_8k * S8K);
	if (chrrom_size()) {
		if (chrrom_init() == EXIT_ERROR) {
			fail("Out of memory")
		}
		if (rom_mem_ctrl_memcpy_truncated(chrrom_pnt(), &rom, info.mapper.chrrom_size) == EXIT_ERROR) {
			info.chr_truncated = TRUE;
		}
	}

	if (!miscrom.trainer.in_use && !miscrom.chips && (rom.size > rom.position)) {
		miscrom.chips = 1;
	}
	if (miscrom.chips && (rom.size > rom.position)) {
		miscrom_set_size(rom.size - rom.position);
		if (miscrom_init() == EXIT_ERROR) {
			fail("Out of memory")
		}
		rom_mem_memcpy(miscrom_pnt(), &rom, rom.size - rom.position);
	} else if (miscrom.chips) {
		miscrom.chips = 0;
		info.misc_truncated = TRUE;
	}

	if (!wram_size() && info.mapper.battery) {
		wram_set_nvram_size(S8K);
	}
	if (info.mapper.battery && !wram_nvram_size()) {
		wram_set_nvram_size(wram_ram_size());
		wram_set_ram_size(0);
	}
	if (!chrrom_size() && !vram_size(0)) {
		vram_set_ram_size(0, S8K);
	}
	return (EXIT_OK);
}

static uint32_t crc32_zeroes(size_t length, uint32_t crc) {
	static const BYTE zeroes[256] = { 0 };

	while (length) {
		const size_t n = length < sizeof(zeroes) ? length : sizeof(zeroes);

		crc = emu_crc32_continue(zeroes, n, crc);
		length -= n;
	}
	return (crc);
}
static void calculate_checksums(_rom_mem *rom) {
	size_t position = 0x10, len = 0, difference = 0;

	memset(&info.crc32, 0x00, sizeof(info.crc32));

	// punto oltre l'header
	if (miscrom.trainer.in_use) {
		len = 512;
		info.crc32.trainer = emu_crc32(rom->data + position, len);
		info.crc32.total = info.crc32.trainer;
		position += len;
	}

	// mapper 235
	// some multicarts have 256 banks of 16k: the byte in the iNES header
	// cannot hold 256 and is 0.
	if (!info.mapper.prgrom_banks_16k && (info.mapper.id == 235)) {
		info.mapper.prgrom_banks_16k = 256;
	}

	len = !info.mapper.prgrom_banks_16k ? S8K : (size_t)info.mapper.prgrom_banks_16k * S16K;
	difference = !info.mapper.prgrom_banks_16k ? S8K : 0;
	if (len > info.mapper.prgrom_size) {
		len = !info.mapper.prgrom_size ? S8K : info.mapper.prgrom_size;
		difference = !info.mapper.prgrom_size ? S8K : 0;
	}
	if ((position + len) > rom->size) {
		const DBWORD banks = (DBWORD)((rom->size - position + S16K - 1) / S16K);

		info.mapper.prgrom_banks_16k = banks <= 1 ? banks : emu_power_of_two(banks);
		len = rom->size - position;
		difference = len < S16K ? 0 : ((size_t)info.mapper.prgrom_banks_16k * S16K) - len;
	}
	// calcolo l'sha1 e il crc32 della PRG Rom
	sha1_csum(&rom->data[position], (int)len, info.sha1sum.prg.value, info.sha1sum.prg.string, LOWER);
	info.crc32.prg = crc32_zeroes(difference, emu_crc32(&rom->data[position], len));
	info.crc32.total = emu_crc32_continue(&rom->data[position], len, info.crc32.total);
	position += len;

	if (info.mapper.chrrom_banks_8k) {
		len = (size_t)info.mapper.chrrom_banks_8k * S8K;
		difference = 0;
		if ((position + len) > rom->size) {
			const DBWORD banks = (DBWORD)((rom->size - position + S8K - 1) / S8K);

			info.mapper.chrrom_banks_8k = banks <= 1 ? banks : emu_power_of_two(banks);
			len = rom->size - position;
			difference = len < S8K ? 0 : ((size_t)info.mapper.chrrom_banks_8k * S8K) - len;
		}
		// calcolo anche l'sha1 e il crc32 della CHR rom
		sha1_csum(&rom->data[position], (int)len, info.sha1sum.chr.value, info.sha1sum.chr.string, LOWER);
		info.crc32.chr = crc32_zeroes(difference, emu_crc32(&rom->data[position], len));
		info.crc32.total = emu_crc32_continue(&rom->data[position], len, info.crc32.total);
		position += len;
	}

	if (position < rom->size) {
		len = rom->size - position;
		info.crc32.misc = emu_crc32(&rom->data[position], len);
		info.crc32.total = emu_crc32_continue(&rom->data[position], len, info.crc32.total);
	}
}
static BYTE ines10_search_in_database(void) {
	// setto i default prima della ricerca
	info.machine[DATABASE] = info.mirroring_db = DEFAULT;
	info.mapper.submapper = 0;

	// Nesticle MMC3
	if ((info.mapper.id == 4) && miscrom.trainer.in_use) {
		info.mapper.id = 100;
	}

	for (unsigned int i = 0; i < LENGTH(dblist); i++) {
		if (!memcmp(dblist[i].sha1sum, info.sha1sum.prg.string, 40)) {
			info.mapper.id = dblist[i].mapper;
			info.mapper.submapper = dblist[i].submapper == DEFAULT ? 0 : dblist[i].submapper;
			info.machine[DATABASE] = dblist[i].machine;
			info.mirroring_db = dblist[i].mirroring;
			if ((dblist[i].vs_ppu != DEFAULT) || (dblist[i].vs_sm != DEFAULT)) {
				vs_system.ppu = dblist[i].vs_ppu;
				vs_system.special_mode.type = dblist[i].vs_sm;
			}
			info.mapper.expansion = dblist[i].extra;
			if ((info.mapper.id == 235) && !info.mapper.prgrom_banks_16k) {
				info.mapper.prgrom_banks_16k = 256;
			}
			if (info.mirroring_db == UNK_VERTICAL) {
				info.mapper.mirroring = MIRRORING_VERTICAL;
			}
			if (info.mirroring_db == UNK_HORIZONTAL) {
				info.mapper.mirroring = MIRRORING_HORIZONTAL;
			}
			return (TRUE);
		}
	}
	return (FALSE);
}
