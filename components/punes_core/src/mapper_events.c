/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mapper_events.h"
#include "punes_sched.h"
#include "nes.h"
#include "mappers.h"

/* ---- VRC: a prescaler of 341 PPU dots clocks an 8-bit counter ---- */

#define vrc_functions(name, irqs, delayed)\
	static int step_##name(void) {\
		if (delayed) {\
			return (1);\
		}\
		if (!(irqs).enabled) {\
			return (SCHED_NEVER);\
		}\
		if ((irqs).mode) {\
			return (256 - (irqs).count);\
		}\
		return ((irqs).prescaler < 338 ? ((340 - (irqs).prescaler) / 3) + 1 : 1);\
	}\
	static void skip_##name(int n) {\
		if ((irqs).enabled) {\
			if ((irqs).mode) {\
				(irqs).count += n;\
			} else {\
				(irqs).prescaler += n * 3;\
			}\
		}\
	}\
	static int irq_##name(void) {\
		const int step = step_##name();\
\
		if ((delayed) || !(irqs).enabled || (irqs).mode) {\
			return (step);\
		}\
		/* 113 or 114 cycles for each of the other counts */\
		return (step + ((255 - (irqs).count) * 113));\
	}
vrc_functions(vrc2and4, vrc2and4.irq, FALSE)
vrc_functions(vrc6, vrc6.irq, vrc6.irq.delay)
vrc_functions(vrc7, vrc7.irq, vrc7.irq.delay)

/* ---- 16-bit counters ---- */

static int step_fme7(void) {
	return (!(fme7.irq.control & 0x80) ? SCHED_NEVER : fme7.irq.count ? fme7.irq.count : 0x10000);
}
static void skip_fme7(int n) {
	if (fme7.irq.control & 0x80) {
		fme7.irq.count -= n;
	}
}
static int step_fcg(void) {
	return (fcg.irq.delay ? 1 : !fcg.irq.enabled ? SCHED_NEVER : fcg.irq.count ? fcg.irq.count : 0x10000);
}
static void skip_fcg(int n) {
	if (fcg.irq.enabled) {
		fcg.irq.count -= n;
	}
}
static int step_lz93d50(void) {
	return (lz93d50.irq.delay ? 1 : (lz93d50.irq.enabled && lz93d50.irq.count) ? lz93d50.irq.count : SCHED_NEVER);
}
static void skip_lz93d50(int n) {
	if (lz93d50.irq.enabled && lz93d50.irq.count) {
		lz93d50.irq.count -= n;
	}
}
/* speech of 003 and 018: a sample in every cycle */
static int step_003(void) {
	return ((m003.snd.playing || m003.snd.out) ? 1 : SCHED_NEVER);
}
static void skip_003(UNUSED(int n)) {}
static int mask_018(void) {
	return ((m018.irq.enabled & 0x08) ? 0x000F : (m018.irq.enabled & 0x04) ? 0x00FF :
		(m018.irq.enabled & 0x02) ? 0x0FFF : 0xFFFF);
}
static int step_018(void) {
	if (m018.snd.playing || m018.snd.out || m018.irq.delay) {
		return (1);
	}
	if (!(m018.irq.enabled & 0x01) || !(m018.irq.count & mask_018())) {
		return (SCHED_NEVER);
	}
	return (m018.irq.count & mask_018());
}
static void skip_018(int n) {
	if ((m018.irq.enabled & 0x01) && (m018.irq.count & mask_018())) {
		m018.irq.count -= n;
	}
}
static int step_019(void) {
	return (m019.irq.delay ? 1 : ((m019.irq.count - 0x8000) < 0x7FFF) ? (int)(0xFFFF - m019.irq.count) : SCHED_NEVER);
}
static void skip_019(int n) {
	if ((m019.irq.count - 0x8000) < 0x7FFF) {
		m019.irq.count += n;
	}
}
/* MMC5: the scanline counter itself is run by the PPU */
static int step_005(void) {
	return (nes[0].irql2f.delay ? 1 : !m005.timer_running ? SCHED_NEVER : m005.timer_count ? m005.timer_count : 0x10000);
}
static void skip_005(int n) {
	if (m005.timer_running) {
		m005.timer_count -= n;
	}
}

static const _mapper_events table[] = {
	{ extcl_cpu_every_cycle_VRC2and4, step_vrc2and4, skip_vrc2and4, irq_vrc2and4 },
	{ extcl_cpu_every_cycle_VRC6, step_vrc6, skip_vrc6, irq_vrc6 },
	{ extcl_cpu_every_cycle_VRC7, step_vrc7, skip_vrc7, irq_vrc7 },
	{ extcl_cpu_every_cycle_FME7, step_fme7, skip_fme7, NULL },
	{ extcl_cpu_every_cycle_FCG, step_fcg, skip_fcg, NULL },
	{ extcl_cpu_every_cycle_LZ93D50, step_lz93d50, skip_lz93d50, NULL },
	{ extcl_cpu_every_cycle_003, step_003, skip_003, NULL },
	{ extcl_cpu_every_cycle_005, step_005, skip_005, NULL },
	{ extcl_cpu_every_cycle_006, cycles_step_006, cycles_skip_006, NULL },
	{ extcl_cpu_every_cycle_018, step_018, skip_018, NULL },
	{ extcl_cpu_every_cycle_019, step_019, skip_019, NULL },
	{ extcl_cpu_every_cycle_040, cycles_step_040, cycles_skip_040, NULL },
	{ extcl_cpu_every_cycle_064, cycles_step_064, cycles_skip_064, cycles_irq_064 },
	{ extcl_cpu_every_cycle_065, cycles_step_065, cycles_skip_065, NULL },
	{ extcl_cpu_every_cycle_067, cycles_step_067, cycles_skip_067, NULL },
};

const _mapper_events *mapper_events_find(void (*every_cycle)(BYTE nidx)) {
	for (int i = 0; i < (int)LENGTH(table); i++) {
		if (table[i].every_cycle == every_cycle) {
			return (&table[i]);
		}
	}
	return (NULL);
}
void mapper_events_run(const _mapper_events *events, int cycles) {
	while (cycles > 0) {
		const int step = events->step();

		if (step > cycles) {
			events->skip(cycles);
			return;
		}
		if (step > 1) {
			events->skip(step - 1);
		}
		events->every_cycle(0);
		cycles -= step;
	}
}
