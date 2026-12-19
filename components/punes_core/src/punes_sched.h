/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* Keeps the PPU and the APU behind the CPU until the difference could be seen.
 *
 * tick_hw() only counts CPU cycles. The PPU, the APU and the IRQ counter of the mapper each say when their next event is due (NMI, IRQ,
 * DMC fetch, end of frame). It may be announced too early, never too late: the event must happen in
 * the same CPU cycle as with cycle-by-cycle execution. CPU accesses to their state catch up first. */
#ifndef SCHED_H_
#define SCHED_H_

#include "common.h"

enum { SCHED_NEVER = 1 << 24 };

/* SPRITES_CROWDED: 8 or more only on the lines the PPU runner knows; MANY: OAM changed in this frame */
enum { SPRITES_UNKNOWN, SPRITES_FEW /* never 8 on a line */, SPRITES_CROWDED, SPRITES_MANY };

typedef struct _sched {
	int pending;    /* CPU cycles since the last catch-up */
	int fast_limit; /* tick_hw() does nothing but count below this */
	int limit;      /* catch up at this many; 0 = off, every cycle runs at once as in puNES */
	BYTE extra;     /* work in every cycle: microphone */
	BYTE low_writes; /* the mapper does not care about writes to $6000-$7FFF */
	BYTE wram_in_ppu; /* PRG RAM is (or was) mapped into the PPU bus: writes must be in order */
	BYTE ppu_drives_mapper; /* the IRQ counter of the mapper watches the PPU */
	BYTE sprites;         /* what is known about the sprites of this frame */
	BYTE sprite_lines;    /* the PPU runner's list of sprites per line is up to date */
	BYTE ppu_map_changed; /* the PPU runner has to look up its pages again */
	BYTE ppu_open_bus; /* the PPU may read nothing, which is what the CPU left on the bus */
	int ppu_behind, ppu_limit;
	int apu_behind, apu_limit;
	int map_behind, map_limit; /* IRQ counter of the mapper */
	uint32_t done;  /* cycles before "pending" */
	uint32_t opcode_start;
	/* CPU memory without side effects, 2 KB pages; NULL = ask memmap.c */
	const BYTE *rd_page[32];
	BYTE *wr_page[4];
} _sched;

extern _sched sched;

/* After map_init(): decides whether the mapper allows it. */
void sched_init(void);
void sched_frame_start(void);
/* Everything up to the current cycle. Only between two ticks. */
void sched_catch_up(void);
/* The current cycle has an event. Adds the cycles that a DMC fetch steals. */
void sched_event(BYTE *stall);
void sched_run_ppu(void);
void sched_run_apu(void);
void sched_run_all(void);
void sched_run_map_ppu(void);
void sched_run_vs(int n);
/* Fills the page of this address, if it can be read (and written) directly. */
void sched_map_page(WORD address);
void sched_unmap_pages(void);

/* The next cycle must run at once: something changed that an event or the interrupt logic uses. */
INLINE static void sched_touch(void) {
	if (sched.limit) {
		sched.limit = sched.fast_limit = sched.pending + 1;
	}
}
/* Before the CPU reads state of the PPU. */
INLINE static void ppu_before_read(void) {
	if (sched.pending | sched.ppu_behind) {
		sched_run_ppu();
	}
}
/* TRUE if $2002 cannot have changed since the last catch-up; then it is answered without the PPU. */
BYTE ppu_lazy_status_is_current(void);
/* A write to $2007 while rendering is off and nothing watches the PPU: 1 = it cannot move the next
 * event of the PPU; 2 = the PPU does not even have to catch up, because it reads nothing the write changes. */
BYTE ppu_lazy_quiet_write(void);
/* After a write that changes which sprites are on a line. */
INLINE static void ppu_sprites_changed(BYTE vblank) {
	sched.sprites = vblank ? SPRITES_UNKNOWN : SPRITES_MANY;
	sched.sprite_lines = FALSE;
}
/* Before the CPU changes anything the PPU reads, or that moves its next event. */
INLINE static void ppu_before_write(void) {
	ppu_before_read();
	sched.ppu_limit = 1;
	sched_touch();
}
/* Before the CPU accesses registers of the mapper. */
INLINE static void mapper_before_access(void) {
	sched_run_all();
	sched.ppu_limit = sched.apu_limit = sched.map_limit = 1;
	sched_touch();
}
INLINE static void apu_before_read(void) {
	if (sched.pending | sched.apu_behind) {
		sched_run_apu();
	}
}
INLINE static void apu_before_write(void) {
	apu_before_read();
	sched.apu_limit = 1;
	sched_touch();
}

#endif /* SCHED_H_ */
