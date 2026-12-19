/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* Replaces emu.c: load, reset and run one frame. */

#include <string.h>
#include "punes_internal.h"
#include "punes_mixer.h"
#include "punes_sched.h"
#include "clock.h"
#include "info.h"
#include "emu.h"
#include "nes.h"
#include "apu.h"
#include "mappers.h"
#include "conf.h"
#include "gui.h"
#include "vs_system.h"
#include "detach_barcode.h"
#include "mappers/mapper_532.h"

_info info;
_machine machine;
_nes nes[NES_CHIPS_MAX];
_prgrom prgrom;
_chrrom chrrom;
_wram wram;
_miscrom miscrom;
_ppu_alignment ppu_alignment;
_vs_system vs_system;
_dipswitch dipswitch;

uint32_t punes_rand_state;

static punes_host_t host;
static BYTE loaded;
/* cpu_initial_cycles() already draws a few dots of the first line. They are kept here
 * until the next frame, because the caller's buffer may be in use by the display. */
static BYTE first_line[SCR_COLUMNS];
static BYTE first_line_ready;

/* ------------------------------------------- memory ------------------------------------------- */

void *punes_alloc(size_t size, int kind) {
	void *ptr = host.alloc ? host.alloc(size, kind) : NULL;

	if (ptr) {
		memset(ptr, 0x00, size);
	}
	return (ptr);
}
void punes_free(void *ptr) {
	if (ptr) {
		host.release(ptr);
	}
}
void *punes_grow(void *ptr, size_t old_size, size_t new_size, int kind) {
	void *grown = punes_alloc(new_size, kind);

	if (!grown) {
		return (NULL);
	}
	memcpy(grown, ptr, old_size < new_size ? old_size : new_size);
	punes_free(ptr);
	return (grown);
}

/* ----------------------------------------- emu.h helpers --------------------------------------- */

uint32_t emu_rand32(void) {
	/* xorshift32 */
	punes_rand_state ^= punes_rand_state << 13;
	punes_rand_state ^= punes_rand_state >> 17;
	punes_rand_state ^= punes_rand_state << 5;
	return (punes_rand_state);
}
unsigned int emu_power_of_two(unsigned int base) {
	unsigned int pot = 1;

	while (pot < base) {
		pot <<= 1;
	}
	return (pot == 1 ? 2 : pot);
}
void emu_initial_ram(BYTE *ram, unsigned int length) {
	if (ram && length) {
		memset(ram, 0x00, length);
	}
}
void emu_save_header_info(void) {
	info.header.format = info.format;
	info.header.prgrom_size = info.mapper.prgrom_size;
	info.header.prgrom = info.mapper.prgrom_banks_16k;
	info.header.chrrom_size = info.mapper.chrrom_size;
	info.header.chrrom = info.mapper.chrrom_banks_8k;
	info.header.prgram = wram_ram_size();
	info.header.prgnvram = wram_nvram_size();
	info.header.chrram = vram_ram_size(0);
	info.header.chrnvram = vram_nvram_size(0);
	info.header.battery = info.mapper.battery;
	info.header.mapper = info.mapper.id;
	info.header.submapper = info.mapper.submapper;
	info.header.mirroring = info.mapper.mirroring;
	info.header.cpu_timing = info.machine[HEADER];
	info.header.ext_console_type = info.mapper.ext_console_type;
	info.header.expansion = info.mapper.expansion;
	info.header.vs_ppu = vs_system.ppu;
	info.header.vs_hardware = vs_system.special_mode.type;
}
void dipswitch_search(void) {
	uint32_t value = 0;

	dipswitch.used = host.dip_lookup && host.dip_lookup(info.crc32.prg, &value);
	dipswitch.value = dipswitch.used ? (int)value : 0;
}

/* ------------------------------------------- battery ------------------------------------------- */

void punes_battery_read(void) {
	if (!host.battery || !punes_has_battery()) {
		return;
	}
	/* A short file fills what it has. The rest keeps its initial value. */
	if (wram_nvram_size() && wram_nvram_pnt()) {
		(void)!fread(wram_nvram_pnt(), 1, wram_nvram_size(), host.battery);
	}
	if (vram_nvram_size(0) && vram_nvram_pnt(0)) {
		(void)!fread(vram_nvram_pnt(0), 1, vram_nvram_size(0), host.battery);
	}
	if (extcl_battery_io) {
		extcl_battery_io(RD_BAT, host.battery);
	}
	/* Once only: a hard reset must keep the battery RAM of the running game. */
	host.battery = NULL;
}
bool punes_has_battery(void) {
	return (wram_nvram_size() || vram_nvram_size(0) || info.mapper.force_battery_io);
}
bool punes_battery_save(FILE *fp) {
	if (!loaded || !fp || !punes_has_battery()) {
		return (false);
	}
	if (wram_nvram_size() && wram_nvram_pnt() &&
		(fwrite(wram_nvram_pnt(), wram_nvram_size(), 1, fp) != 1)) {
		return (false);
	}
	if (vram_nvram_size(0) && vram_nvram_pnt(0) &&
		(fwrite(vram_nvram_pnt(0), vram_nvram_size(0), 1, fp) != 1)) {
		return (false);
	}
	if (extcl_battery_io) {
		extcl_battery_io(WR_BAT, fp);
	}
	return (!fflush(fp) && !ferror(fp));
}

/* ---------------------------------------- load and reset --------------------------------------- */

static BYTE start(void) {
	memset(first_line, 0x0D, sizeof(first_line));
	first_line_ready = TRUE;
	nes[0].p.ppu_screen.data = first_line;
	info.first_illegal_opcode = FALSE;
	info.lag_frame.next = TRUE;

	sched.pending = sched.limit = sched.fast_limit = 0;
	sched_unmap_pages();
	apu_turn_on();
	if (ppu_turn_on()) {
		return (EXIT_ERROR);
	}
	// l'inizializzazione della mapper deve necessariamente seguire quella della PPU.
	if (map_init()) {
		return (EXIT_ERROR);
	}
	if (!info.mapper.supported) {
		return (EXIT_ERROR);
	}
	punes_mixer_mapper_ready();
	sched_init();
	cpu_turn_on(0);
	// ritardo della CPU
	cpu_initial_cycles(0);
	if (extcl_cpu_init_pc) {
		extcl_cpu_init_pc(0);
	}
	sched_catch_up();
	miscrom_trainer_init();
	punes_input_reset();

	memset(&vs_system.watchdog, 0x00, sizeof(vs_system.watchdog));
	memset(&vs_system.r4020, 0x00, sizeof(vs_system.r4020));
	memset(&vs_system.coins, 0x00, sizeof(vs_system.coins));
	vs_system.watchdog.next = vs_system_wd_next()

	info.reset = FALSE;
	info.start_frame_0 = TRUE;
	return (EXIT_OK);
}

bool punes_load(const uint8_t *rom, size_t size, const punes_host_t *new_host, const char **error) {
	const char *text = "Failed to load the ROM";

	punes_unload();

	host = *new_host;
	memset(&info, 0x00, sizeof(info));
	memset(&nes, 0x00, sizeof(nes));
	memset(&vs_system, 0x00, sizeof(vs_system));
	memset(&ppu_alignment, 0x00, sizeof(ppu_alignment));
	machine = machinedb[NTSC - 1];
	punes_rand_state = 0x50344E45;
	memset(&sched, 0x00, sizeof(sched));
	punes_apu_ticks = 0;
	info.reset = POWER_UP;
	info.number_of_nes = 1;

	if (memmap_init() == EXIT_ERROR) {
		text = "Out of memory";
	} else if (punes_ines_load(rom, size, &text) == EXIT_OK) {
		prgrom_reset_chunks();
		punes_set_bright_table(vs_system.enabled ? vs_system.ppu : RP2C03B);
		if (punes_mixer_init(host.ring_wait) == EXIT_ERROR) {
			text = "Out of memory";
		} else if (start() == EXIT_OK) {
			loaded = TRUE;
			host.battery = NULL;
			return (true);
		} else if (!info.mapper.supported) {
			text = "Unsupported mapper";
		} else {
			text = "Out of memory";
		}
	}
	punes_unload();
	if (error) {
		(*error) = text;
	}
	return (false);
}
void punes_unload(void) {
	loaded = FALSE;
	if (!host.release) {
		return;
	}
	punes_mixer_quit();
	map_quit();
	chinaersan2_quit();
	memmap_quit();
	memset(&host, 0x00, sizeof(host));
}
void punes_reset(bool hard) {
	if (loaded) {
		info.reset = hard ? HARD : RESET;
		(void)start();
	}
}
uint32_t punes_dip_get(void) {
	return ((uint32_t)dipswitch.value);
}
void punes_dip_set(uint32_t value) {
	dipswitch.value = (int)value;
}

/* --------------------------------------------- run --------------------------------------------- */

void punes_run_frame(const punes_input_t *in, uint8_t *fb_256x240) {
	if (!loaded) {
		return;
	}
	nes[0].p.ppu_screen.data = fb_256x240;
	if (first_line_ready) {
		first_line_ready = FALSE;
		memcpy(fb_256x240, first_line, sizeof(first_line));
	}
	punes_input_apply(in);
	sched_frame_start();

	info.lag_frame.next = TRUE;
	info.frame_status = FRAME_STARTED;
	info.exec_cpu_op.b[0] = TRUE;
	cpu_run_frame();
	sched_catch_up();
	info.frame_status = FRAME_FINISHED;

	punes_mixer_end_frame();
	r4011.frames++;

	if (vs_system.enabled && vs_system.watchdog.reset) {
		vs_system.watchdog.reset = FALSE;
		punes_reset(false);
	}
}

uint32_t punes_rom_crc32(void) {
	return (info.crc32.total);
}
uint32_t punes_prg_crc32(void) {
	return (info.crc32.prg);
}
int punes_mapper(void) {
	return (info.mapper.id);
}
uint32_t punes_cycles(void) {
	return (punes_apu_ticks);
}
