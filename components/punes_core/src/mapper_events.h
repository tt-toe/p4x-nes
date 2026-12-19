/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* Runs extcl_cpu_every_cycle of common mappers for many CPU cycles at once. */
#ifndef MAPPER_EVENTS_H_
#define MAPPER_EVENTS_H_

#include "common.h"

typedef struct _mapper_events {
	void (*every_cycle)(BYTE nidx);
	/* The call that does more than count: the first is 1. */
	int (*step)(void);
	/* n cycles that only count */
	void (*skip)(int n);
	/* Cycles until an IRQ, at least 1. Never too late. NULL = step */
	int (*irq)(void);
} _mapper_events;

/* NULL if this callback is not known */
const _mapper_events *mapper_events_find(void (*every_cycle)(BYTE nidx));
void mapper_events_run(const _mapper_events *events, int cycles);

/* in the files of the mappers, whose state is private */
int cycles_step_006(void);
void cycles_skip_006(int n);
/* counts or switches banks by the addresses of the PPU */
BYTE ffe_watches_ppu(void);
int cycles_step_040(void);
void cycles_skip_040(int n);
int cycles_step_064(void);
void cycles_skip_064(int n);
int cycles_irq_064(void);
BYTE rambo1_a12(void);
int cycles_step_065(void);
void cycles_skip_065(int n);
int cycles_step_067(void);
void cycles_skip_067(int n);

#endif /* MAPPER_EVENTS_H_ */
