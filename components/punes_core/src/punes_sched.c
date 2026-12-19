/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <string.h>
#include "punes_sched.h"
#include "mapper_events.h"
#include "ppu_lazy.h"
#include "punes_internal.h"
#include "punes_mixer.h"
#include "nes.h"
#include "apu.h"
#include "gui.h"
#include "info.h"
#include "mappers.h"
#include "vs_system.h"

/* longest wait: cpu.cycles has 16 bits */
enum { LIMIT_MAX = 8000 };

_sched sched;
BYTE punes_exact;

static BYTE apu_every_cycle;
static const _mapper_events *events; /* NULL = the mapper has no counter */

BYTE punes_is_lazy(void) {
	return (sched.limit != 0);
}
static void set_limit(void) {
	const int ppu = sched.ppu_limit - sched.ppu_behind, apu = sched.apu_limit - sched.apu_behind;
	int limit = ppu < apu ? ppu : apu;

	if (events) {
		const int map = sched.map_limit - sched.map_behind;

		limit = map < limit ? map : limit;
	}
	/* irq.before and nmi.before follow one cycle later */
	if ((nes[0].c.irq.high != nes[0].c.irq.before) || (nes[0].c.nmi.high != nes[0].c.nmi.before)) {
		limit = 1;
	}
	if (limit > LIMIT_MAX) {
		limit = LIMIT_MAX;
	}
	sched.limit = limit > 0 ? limit : 1;
	sched.fast_limit = sched.extra ? 0 : sched.limit;
}
/* coins, service button, watchdog and the coin counters at $4020 */
void sched_run_vs(int n) {
	const DBWORD timer = vs_system.watchdog.timer;

	vs_system.coins.left -= vs_system.coins.left < (DBWORD)n ? vs_system.coins.left : (DBWORD)n;
	vs_system.coins.right -= vs_system.coins.right < (DBWORD)n ? vs_system.coins.right : (DBWORD)n;
	vs_system.coins.service -= vs_system.coins.service < (DBWORD)n ? vs_system.coins.service : (DBWORD)n;
	vs_system.watchdog.timer += n;
	if ((timer < vs_system.watchdog.next) && (vs_system.watchdog.timer >= vs_system.watchdog.next)) {
		vs_system.watchdog.reset = TRUE;
	}
	vs_system.r4020.rd.actual.timer += n - 1;
	vs_system_r4020_timer(rd)
	vs_system.r4020.wr.actual.timer += n - 1;
	vs_system_r4020_timer(wr)
}
/* Takes over the counted cycles. tick_hw() of puNES updates these variables in every cycle. */
static void account(void) {
	const int n = sched.pending;

	if (vs_system.enabled && n) {
		sched_run_vs(n);
	}
	sched.pending = 0;
	sched.done += n;
	sched.ppu_behind += n;
	sched.apu_behind += n;
	sched.map_behind += n;
	nes[0].c.cpu.cycles -= n;
	nes[0].c.cpu.odd_cycle ^= n & 1;
	nes[0].c.cpu.opcode_cycle = (WORD)(sched.done - sched.opcode_start);
}
static void ppu_run_now(void) {
	const int n = sched.ppu_behind;

	sched.ppu_behind = 0;
	ppu_lazy_run(n);
	sched.ppu_limit = ppu_lazy_next();
}
static void apu_run_now(BYTE *stall) {
	const int n = sched.apu_behind;

	sched.apu_behind = 0;
	apu_run(n, stall);
	sched.apu_limit = apu_every_cycle ? 1 : apu_next_event();
}
static void map_run_now(const int left) {
	const int n = sched.map_behind - left;

	sched.map_behind = left;
	if (n > 0) {
		mapper_events_run(events, n);
	}
	sched.map_limit = events->irq ? events->irq() : events->step();
}
void sched_run_ppu(void) {
	if (sched.limit) {
		account();
		if (sched.ppu_behind) {
			ppu_run_now();
		}
		set_limit();
	}
}
void sched_run_apu(void) {
	if (sched.limit) {
		account();
		if (sched.apu_behind) {
			apu_run_now(NULL);
		}
		set_limit();
	}
}
void sched_run_all(void) {
	if (sched.limit) {
		account();
		if (events) {
			map_run_now(0);
		}
		if (sched.ppu_behind) {
			ppu_run_now();
		}
		if (sched.apu_behind) {
			apu_run_now(NULL);
		}
		set_limit();
	}
}
void sched_run_map_ppu(void) {
	if (sched.limit) {
		account();
		if (events) {
			map_run_now(0);
		}
		if (sched.ppu_behind) {
			ppu_run_now();
		}
		set_limit();
	}
}
void sched_catch_up(void) {
	sched_run_all();
}
void sched_event(BYTE *stall) {
	const BYTE irq = nes[0].c.irq.high, nmi = nes[0].c.nmi.high;
	BYTE map_due = FALSE, ppu_due;

	account();
	nes[0].c.cpu.cycles++; /* this cycle is not over: the MMC3 IRQ looks at the rest of the opcode */
	nes[0].c.irq.before = irq;
	nes[0].c.nmi.before = nmi;
	ppu_due = sched.ppu_behind >= sched.ppu_limit;
	if (events) {
		map_due = sched.map_behind >= sched.map_limit;
		if (sched.ppu_drives_mapper && (ppu_due || map_due)) {
			/* The PPU changes its input in this cycle, or both change the same IRQ flag: keep the order. */
			map_run_now(1);
			map_due = ppu_due = TRUE;
		}
	}
	if (ppu_due) {
		ppu_run_now();
	}
	if (sched.apu_behind >= sched.apu_limit) {
		apu_run_now(stall);
	}
	if (map_due) {
		map_run_now(0);
	}
	ppu_lazy_irq_delay();
	nes[0].c.cpu.cycles--;
	if ((nes[0].c.irq.high != irq) || (nes[0].c.nmi.high != nmi)) {
		/* MMC5 and RAMBO-1 may clear the IRQ */
		sched.ppu_limit = sched.map_limit = 1;
	}
	set_limit();
}
void sched_frame_start(void) {
	sched.sprites = SPRITES_UNKNOWN;
	sched.sprite_lines = FALSE;
	sched.ppu_map_changed = TRUE;
	if (sched.limit) {
		sched.extra = mic.enable;
		sched_touch();
	}
}
void sched_init(void) {
	sched_unmap_pages();
	sched.pending = sched.ppu_behind = sched.apu_behind = sched.map_behind = 0;
	sched.ppu_limit = sched.apu_limit = sched.map_limit = 1;
	events = NULL;
	if (extcl_cpu_every_cycle && (extcl_cpu_every_cycle != extcl_cpu_every_cycle_MMC3)) {
		events = mapper_events_find(extcl_cpu_every_cycle);
	}
	sched.ppu_drives_mapper = (extcl_cpu_every_cycle == extcl_cpu_every_cycle_005) ||
		(extcl_cpu_every_cycle == extcl_cpu_every_cycle_064);
	sched.low_writes = (extcl_cpu_wr_mem == extcl_cpu_wr_mem_005) || (extcl_cpu_wr_mem == extcl_cpu_wr_mem_019) ||
		(extcl_cpu_wr_mem == extcl_cpu_wr_mem_006);
	sched.limit = sched.fast_limit = (ppu_lazy_init() && !punes_exact) ? 1 : 0;
	/* these make sound outside the APU registers, or their state is read by the CPU */
	apu_every_cycle = punes_mixer_every_cycle() ||
		(extcl_apu_tick && (extcl_apu_tick != extcl_apu_tick_VRC6) && (extcl_apu_tick != extcl_apu_tick_VRC7) &&
		(extcl_apu_tick != extcl_apu_tick_FME7) && (extcl_apu_tick != extcl_apu_tick_005) &&
		(extcl_apu_tick != extcl_apu_tick_019));
	sched_frame_start();
	sched.fast_limit = 0;
}

void sched_unmap_pages(void) {
	memset(sched.rd_page, 0x00, sizeof(sched.rd_page));
	memset(sched.wr_page, 0x00, sizeof(sched.wr_page));
}
void sched_map_page(WORD address) {
	_memmap_region *region = NULL;
	const _memmap_chunk *chunk = NULL;

	if (address >= 0x8000) {
		if (info.mapper.extend_rd) {
			return;
		}
		region = &nes[0].m.memmap.prg;
	} else if (address < 0x2000) {
		if (extcl_cpu_rd_ram) {
			return;
		}
		region = &nes[0].m.memmap.ram;
	} else {
		if ((address < 0x6000) || vs_system.enabled || (extcl_cpu_rd_mem &&
			(extcl_cpu_rd_mem != extcl_cpu_rd_mem_005) && (extcl_cpu_rd_mem != extcl_cpu_rd_mem_006) &&
			(extcl_cpu_rd_mem != extcl_cpu_rd_mem_019))) {
			return;
		}
		region = &nes[0].m.memmap.wram;
	}
	chunk = &region->chunks[(address >> region->info.shift) & (region->info.chunk.items - 1)];
	if ((region->info.chunk.size >= S2K) && chunk->permit.rd && ((chunk->mask & 0x7FF) == 0x7FF)) {
		BYTE *page = chunk->pnt + (address & chunk->mask & ~0x7FF);

		sched.rd_page[address >> 11] = page;
		if ((address < 0x2000) && chunk->permit.wr) {
			sched.wr_page[address >> 11] = page;
		}
	}
}
