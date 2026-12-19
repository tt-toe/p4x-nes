/*
 *  Copyright (C) 2010-2026 Fabio Cavallo (aka FHorse)
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */
/* Modified for p4x-nes in 2026: see AGENTS.md and the version control history. */

#ifndef CPU_INLINE_H_
#define CPU_INLINE_H_

#include <stdlib.h>
#include <string.h>
#include "clock.h"
#include "mappers.h"
#include "ppu_inline.h"
#include "apu.h"
#include "info.h"
#include "conf.h"
#include "gui.h"
#include "vs_system.h"
#include "audio/snd.h"
#include "punes_sched.h"

#define mod_cycles_op(op, vl) nes[nidx].c.cpu.cycles op vl
#define r2006_during_rendering()\
	if (!nes[nidx].p.ppu.vblank && nes[nidx].p.r2001.visible && (nes[nidx].p.ppu.frame_y > nes[nidx].p.ppu_sclines.vint) && (nes[nidx].p.ppu.screen_y < SCR_ROWS)) {\
		_r2006_during_rendering()\
	} else {\
		nes[nidx].p.r2006.value += nes[nidx].p.r2000.r2006_inc;\
	}
#define _r2006_during_rendering()\
	r2006_inc()\
	if ((nes[nidx].p.r2006.value & 0x1F) == 0x1F) {\
		nes[nidx].p.r2006.value ^= 0x41F;\
	} else {\
		nes[nidx].p.r2006.value++;\
	}
#define ppu_openbus_wr(bit) nes[nidx].p.ppu_openbus.bit = nes[nidx].p.ppu.frames
#define ppu_openbus_wr_all()\
	ppu_openbus_wr(bit0);\
	ppu_openbus_wr(bit1);\
	ppu_openbus_wr(bit2);\
	ppu_openbus_wr(bit3);\
	ppu_openbus_wr(bit4);\
	ppu_openbus_wr(bit5);\
	ppu_openbus_wr(bit6);\
	ppu_openbus_wr(bit7)
#define ppu_openbus_rd(bit, mask)\
	if ((nes[nidx].p.ppu.frames - nes[nidx].p.ppu_openbus.bit) > machine.ppu_openbus_frames) {\
		nes[nidx].p.ppu.openbus &= (mask);\
	}
#define ppu_openbus_rd_all()\
	ppu_openbus_rd(bit0, 0x01);\
	ppu_openbus_rd(bit1, 0x02);\
	ppu_openbus_rd(bit2, 0x04);\
	ppu_openbus_rd(bit3, 0x08);\
	ppu_openbus_rd(bit4, 0x10);\
	ppu_openbus_rd(bit5, 0x20);\
	ppu_openbus_rd(bit6, 0x40);\
	ppu_openbus_rd(bit7, 0x80)
INLINE static BYTE ppu_rd_reg(BYTE nidx, WORD address);
INLINE static BYTE apu_rd_reg(BYTE nidx, WORD address);

INLINE static void ppu_wr_mem(BYTE nidx, WORD address, BYTE value);
INLINE static void ppu_wr_reg(BYTE nidx, WORD address, BYTE value);
INLINE static void apu_wr_reg(BYTE nidx, WORD address, BYTE value);

INLINE static WORD lend_word(BYTE nidx, WORD address, BYTE indirect, BYTE make_last_tick_hw);
static void tick_hw_slow(BYTE nidx, BYTE value) __attribute__((noinline));
INLINE static void tick_hw(BYTE nidx, BYTE value) {
	const int pending = sched.pending + value;

	if (pending < sched.fast_limit) {
		sched.pending = pending;
		return;
	}
	tick_hw_slow(nidx, value);
}

/* ------------------------------------ READ ROUTINE ------------------------------------------- */

BYTE cpu_rd_mem_dbg(BYTE nidx, WORD address) {
	BYTE cpu_openbus = nes[nidx].c.cpu.openbus;
	BYTE read = 0;

	info.disable_tick_hw = TRUE;
	read = cpu_rd_mem(nidx, address, FALSE);
	nes[nidx].c.cpu.openbus = cpu_openbus;
	info.disable_tick_hw = FALSE;
	return (read);
}
static BYTE cpu_rd_mem_slow(BYTE nidx, WORD address, BYTE made_tick) __attribute__((noinline));

/* p4x-nes: cpu_rd_mem(0, address, TRUE), short for plain memory while nothing else is due */
INLINE static BYTE cpu_rd_inline(WORD address) {
	_sched *const s = &sched;
	const BYTE *page = s->rd_page[address >> 11];
	const int pending = s->pending + 1;

	if (page && (pending < s->fast_limit)) {
		const BYTE value = page[address & 0x7FF];

		s->pending = pending;
		nes[0].c.cpu.openbus = value;
		return (value);
	}
	return (cpu_rd_mem(0, address, TRUE));
}
static BYTE cpu_rd(WORD address) __attribute__((noinline));
static BYTE cpu_rd(WORD address) {
	return (cpu_rd_inline(address));
}

BYTE cpu_rd_mem(BYTE nidx, WORD address, BYTE made_tick) {
	if (sched.rd_page[address >> 11]) {
		const BYTE *page;

		if (made_tick) {
			tick_hw(nidx, 1);
			made_tick = FALSE;
		}
		// the tick may have switched banks
		page = sched.rd_page[address >> 11];
		if (page) {
			nes[nidx].c.cpu.openbus = page[address & 0x7FF];
			return (nes[nidx].c.cpu.openbus);
		}
	}
	return (cpu_rd_mem_slow(nidx, address, made_tick));
}
static BYTE cpu_rd_mem_slow(BYTE nidx, WORD address, BYTE made_tick) {
	sched_map_page(address);
	if (address >= 0x8000) {
		/* eseguo un tick hardware */
		if (made_tick) {
			tick_hw(nidx, 1);
		}
		// nella mapper 413 extcl_cpu_rd_mem e' utilizzato anche dal DMC
		// (in apu.c : DMC.buffer = prgrom_rd(DMC.address) per leggere
		// i dati dal miscrom.
		nes[nidx].c.cpu.openbus = info.mapper.extend_rd
			? extcl_cpu_rd_mem(nidx, address, nes[nidx].c.cpu.openbus)
			: prgrom_rd(nidx, address);

		return (nes[nidx].c.cpu.openbus);
	}
	if (address <= 0x4017) {
		/* Ram */
		if (address < 0x2000) {
			/* eseguo un tick hardware */
			if (made_tick) {
				tick_hw(nidx, 1);
			}

			nes[nidx].c.cpu.openbus = extcl_cpu_rd_ram
				? extcl_cpu_rd_ram(nidx, address, nes[nidx].c.cpu.openbus)
				: ram_rd(nidx, address);

			return (nes[nidx].c.cpu.openbus);
		}
		/* PPU */
		if (address < 0x4000) {
			/* eseguo un tick hardware */
			tick_hw(nidx, 1);
			/* leggo */
			nes[nidx].c.cpu.openbus = ppu_rd_reg(nidx, address & 0x2007);
			return (nes[nidx].c.cpu.openbus);
		}
		/* APU */
		if (address <= 0x4015) {
			/* leggo */
			nes[nidx].c.cpu.openbus = apu_rd_reg(nidx, address);
			/* eseguo un tick hardware ed e' importante che sia fatto dopo */
			tick_hw(nidx, 1);
			return (nes[nidx].c.cpu.openbus);
		}
		/* Controller port 1 */
		if (address == 0x4016) {
			info.lag_frame.next = FALSE;
			/* eseguo un tick hardware */
			tick_hw(nidx, 1);
			if (info.zapper_is_present) {
				ppu_before_read();
			}
			/* leggo dal controller */
			if (vs_system.enabled) {
				mapper_before_access();
			}
			nes[nidx].c.cpu.openbus = input_rd_reg[PORT1](nidx, nes[nidx].c.cpu.openbus, PORT1);
			return (nes[nidx].c.cpu.openbus);
		}
		/* Controller port 2 */
		if (address == 0x4017) {
			info.lag_frame.next = FALSE;
			/* eseguo un tick hardware */
			tick_hw(nidx, 1);
			if (info.zapper_is_present) {
				ppu_before_read();
			}
			/* leggo dal controller */
			if (vs_system.enabled) {
				mapper_before_access();
			}
			nes[nidx].c.cpu.openbus = input_rd_reg[PORT2](nidx, nes[nidx].c.cpu.openbus, PORT2);
			return (nes[nidx].c.cpu.openbus);
		}
	}
	// WRam (normale ed extra (battery packed o meno)
	if (address < 0x8000) {
		// eseguo un tick hardware
		/*
		 * la mancanza del controllo del made_tick l'ho notata grazie alla rom
		 * "Tetris 2 + BomBliss (J) [!].nes". Questa utilizza la ram extra per eseguire
		 * codice tra cui l'accesso ai registri della PPU quindi, utilizzo il lend_word()
		 * e quindi devo controllare se mi trovo alla lettura del secondo BYTE e se si
		 * non devo eseguire il tick_hw() esattamente come faccio quando
		 * eseguo codice dal 0x8000 in su.
		 */
		if (made_tick) {
			tick_hw(nidx, 1);
		}

		if ((address < 0x6000) && (extcl_cpu_rd_mem || vs_system.enabled)) {
			mapper_before_access();
		}
		nes[nidx].c.cpu.openbus = extcl_cpu_rd_mem
			? extcl_cpu_rd_mem(nidx, address, nes[nidx].c.cpu.openbus)
			: wram_rd(nidx, address);

		return (nes[nidx].c.cpu.openbus);
	}

	/* eseguo un tick hardware */
	tick_hw(nidx, 1);
	/* qualsiasi altra cosa */
	return (nes[nidx].c.cpu.openbus);
}
INLINE static BYTE ppu_rd_reg(BYTE nidx, WORD address) {
	BYTE value = 0;

	if ((address != 0x2002) || !ppu_lazy_status_is_current()) {
		ppu_before_read();
	}
	if (address == 0x2007) {
		// it moves the address, which clocks counters of mappers
		if (sched.ppu_drives_mapper) {
			sched_run_map_ppu();
		}
		ppu_before_write();
	}

	ppu_openbus_rd_all()

	if (address == 0x2002) {
		/* Situazioni particolari --- */
		if (!info.r2002_race_condition_disabled && !(nes[nidx].p.ppu.frame_y | nes[nidx].c.nmi.before)) {
			sched_touch();
			/* situazione di contesa (race condition)
			 *
			 * se la lettura avviene esattamente all'inizio
			 * del vblank allora il bit 7 verra' restituito
			 * a 0.
			 */
			if (!nes[nidx].p.ppu.frame_x) {
				/*
				 * Nota: quando e' abilitato questo controllo
				 * la demo cuter.nes (Who's Cuter?) ha un problema
				 * di rallentamento e sfarfallio. Il problema e'
				 * della demo e non dell'emulatore (confermato
				 * dall'autore stesso della demo).
				 */
				nes[nidx].p.r2002.vblank = FALSE;
			}
			/*
			 * leggendo questo registro nei primi tre
			 * cicli PPU del vblank, se presente, viene
			 * disabilitato l'NMI pendente.
			 */
			nes[nidx].c.nmi.high = nes[nidx].c.nmi.delay = FALSE;
		}
		if ((nes[nidx].p.ppu.frame_y == nes[nidx].p.ppu_sclines.vint) && !nes[nidx].p.ppu.frame_x) {
			/* situazione di contesa (race condition)
			 *
			 * se la lettura avviene esattamente alla fine
			 * del vblank allora i bit 5 e 6 verranno restituiti
			 * a 0.
			 */
			nes[nidx].p.r2002.sprite_overflow = nes[nidx].p.r2002.sprite0_hit = FALSE;
		}
		/* -------------------------- */

		value = nes[nidx].p.r2002.vblank | nes[nidx].p.r2002.sprite0_hit | (nes[nidx].p.r2002.race.sprite_overflow
			? 0
			: nes[nidx].p.r2002.sprite_overflow);
		/* azzero il VBlank */
		nes[nidx].p.r2002.vblank = FALSE;
		/*
		 * azzero il bit toggle (1°/2° write flipflop
		 * usato da $2005 e $2006)
		 */
		nes[nidx].p.r2002.toggle = 0;
		/* open bus */
		value = nes[nidx].p.ppu.openbus = (value & 0xE0) | (nes[nidx].p.ppu.openbus & 0x1F);
		ppu_openbus_wr(bit5);
		ppu_openbus_wr(bit6);
		ppu_openbus_wr(bit7);

		// Vs. System
		if (vs_system.rc2c05.enabled) {
			value = (value & 0xE0) | vs_system.rc2c05.r2002;
		}

		return (value);
	}
	if (address == 0x2004) {
		value = nes[nidx].p.oam.data[nes[nidx].p.r2003.value];

		if (nes[nidx].p.ppu.vblank) {
			if ((machine.type == PAL) && (nes[nidx].p.ppu.frame_y > 23)) {
				value = nes[nidx].p.r2004.value;
			}
		} else {
			if (nes[nidx].p.r2001.visible && (nes[nidx].p.ppu.screen_y < SCR_ROWS)) {
				value = nes[nidx].p.r2004.value;
			}
		}

		/* ppu open bus */
		nes[nidx].p.ppu.openbus = value;
		ppu_openbus_wr_all();
		return (value);
	}
	if (address == 0x2007) {
		WORD old_r2006 = nes[nidx].p.r2006.value;
		BYTE repeat = 1;

		/*
		 * utilizzato dalle mappers :
		 * MMC5
		 */
		if (extcl_rd_r2007) {
			extcl_rd_r2007(nidx);
		}

		if (DMC.dma_cycle == 2) {
			repeat = 3;
		} else if (nes[nidx].c.cpu.double_rd) {
			WORD random = (WORD)emu_irand(10);

			value = ppu_rd_mem(nidx, nes[nidx].p.r2006.value - (nes[nidx].p.r2000.r2006_inc << 1));
			if (random > 5) {
				nes[nidx].p.r2007.value = ppu_rd_mem(nidx, nes[nidx].p.r2006.value);
				r2006_during_rendering()
			}
			/* ppu open bus */
			nes[nidx].p.ppu.openbus = value;
			ppu_openbus_wr_all();
			return (value);
		}

		while (repeat > 0) {
			/* Read da $2007
			 * When reading Address $0000 - $3EFF from $2007
			 * the value return is the *last* value read from the
			 * PPU. So if you were to set the Address to $2000 and
			 * start reading the nametable bytes, the first byte would
			 * be whatever you laset *read* and the next read will be
			 * the byte at $2000. However, if the Read if
			 * $3F00 - $3FFF (palette), you will get the palette
			 * byte right away, the value at $2xxx will replace the
			 * pipe value wich you will receive the next time
			 * you read from 0-3EFF.
			 * Sembra che il registro utilizzi un buffer interno
			 * che ha questo ritardo nel leggere da $0000 - $3EFF.
			 */
			if ((nes[nidx].p.r2006.value & 0x3FFF) < 0x3F00) {
				value = nes[nidx].p.r2007.value;
				nes[nidx].p.r2007.value = ppu_rd_mem(nidx, nes[nidx].p.r2006.value);
				/* ppu open bus */
				nes[nidx].p.ppu.openbus = value;
				ppu_openbus_wr_all();
			} else {
				value = ppu_rd_mem(nidx, nes[nidx].p.r2006.value);
				nes[nidx].p.r2007.value = ppu_rd_mem(nidx, nes[nidx].p.r2006.value & 0x2FFF);
				/* ppu open bus */
				value = nes[nidx].p.ppu.openbus = (value & 0x3F) | (nes[nidx].p.ppu.openbus & 0xC0);
				ppu_openbus_wr(bit0);
				ppu_openbus_wr(bit1);
				ppu_openbus_wr(bit2);
				ppu_openbus_wr(bit3);
				ppu_openbus_wr(bit4);
				ppu_openbus_wr(bit5);
			}
			r2006_during_rendering()
			repeat--;
			if (extcl_update_r2006) {
				/*
				 * utilizzato dalle mappers :
				 * MMC3
				 * Rex (DBZ)
				 * Taito (TC0690)
				 * Tengen (Rambo)
				 */
				if (!nes[nidx].p.ppu.vblank && nes[nidx].p.r2001.visible &&
					(nes[nidx].p.ppu.frame_y > nes[nidx].p.ppu_sclines.vint) && (nes[nidx].p.ppu.screen_y < SCR_ROWS)) {
					extcl_update_r2006(nidx, nes[nidx].p.r2006.value & 0x2FFF, old_r2006);
				} else {
					extcl_update_r2006(nidx, nes[nidx].p.r2006.value, old_r2006);
				}
			}
		}
		return (value);
	}

#if defined (DEBUG)
	//printf("Alert: Attempt to read PPU port %04X\n", address);
#endif

	/* ppu open bus */
	return (nes[nidx].p.ppu.openbus);
}
INLINE static BYTE apu_rd_reg(BYTE nidx, WORD address) {
	BYTE value = nes[nidx].c.cpu.openbus;

	if (address == 0x4015) {
		apu_before_read();
		sched_touch();
		/* azzero la varibile d'uscita */
		value = 0;
		/*
		 * per ogni canale controllo se il length counter
		 * non e' a 0 e se si setto a 1 il bit corrispondente
		 * nel byte di ritorno.
		 */
		if (S1.length.value) {
			value |= 0x01;
		}
		if (S2.length.value) {
			value |= 0x02;
		}
		if (TR.length.value) {
			value |= 0x04;
		}
		if (NS.length.value) {
			value |= 0x08;
		}
		/* indico se ci sono bytes da processare ancora */
		if (DMC.remain) {
			value |= 0x10;
		}
		/* APU status register */
		value |= (r4015.value & 0xC0);
		/* azzero il bit 6 (interrupt flag) */
		r4015.value &= 0xBF;
		/*
		 * disabilito l'IRQ del frame counter ma solo se
		 * l'irq non e' stato raggiunto nel tick precedente
		 * (che in questo caso corrisponde allo stesso della
		 * lettura.
		 * rom interessate :
		 * test_cpu_flag_concurrency.nes (by Bisqwit)
		 */
		if ((nes[nidx].c.irq.high & APU_IRQ) && nes[nidx].c.irq.before) {
			nes[nidx].c.irq.high &= ~APU_IRQ;
		}
#if defined (DEBUG)
	//} else {
	//	printf("Alert: Attempt to read APU port %04X\n", address);
#endif
	}

	if (extcl_rd_apu) {
		/*
		 * utilizzato dalle mappers :
		 * OneBus
		 */
		value = extcl_rd_apu(nidx, address, value);
	}

	return (value);
}

/* ------------------------------------ WRITE ROUTINE ------------------------------------------ */

void cpu_wr_mem(BYTE nidx, WORD address, BYTE value) {
	if (address <= 0x403F) {
		/* Ram */
		if (address < 0x2000) {
			/* eseguo un tick hardware */
			tick_hw(nidx, 1);
			/* scrivo */
			if (sched.wr_page[address >> 11]) {
				sched.wr_page[address >> 11][address & 0x7FF] = value;
				return;
			}
			ram_wr(nidx, address, value);
			return;
		}
		if (address < 0x4000) {
			if (extcl_wr_ppu_reg) {
				/*
				 * utilizzato dalle mappers :
				 * OneBus
				 */
				if (extcl_wr_ppu_reg(nidx, address, &value)) {
					/* eseguo un tick hardware */
					tick_hw(nidx, 1);
					return;
				}
			}

			address &= 0x2007;

			// Vs. System
			if (vs_system.rc2c05.enabled) {
				if (address == 0x2000) {
					address = 0x2001;
				} else if (address == 0x2001) {
					address = 0x2000;
				}
			}

			/*
			 * per riuscire a far funzionare contemporaneamente
			 * Battletoads e Fighting Road (J) senza trick, devo
			 * far prima eseguire la scrittura di questo registro
			 * e poi eseguire il tick hardware. Queste due rom vanno
			 * a scrivere in questo registro verso la fine della
			 * scanline e se il tick e' eseguito prima, posso ritrovarmi
			 * con la scanline gia' finita prima della scrittura.
			 * Inoltre cosi' ho risolto anche i problemi con
			 * Incredible Crash Dummies, The (U) [!] e Rad Racer 2 (U) [!].
			 */
			if (address == 0x2005) {
				/* scrivo */
				ppu_wr_reg(nidx, address, value);
				/* eseguo un tick hardware */
				tick_hw(nidx, 1);
				return;
			}

			/* eseguo un tick hardware */
			tick_hw(nidx, 1);
			/* scrivo */
			ppu_wr_reg(nidx, address, value);
			return;
		}

		if (extcl_wr_apu) {
			/*
			 * utilizzato dalle mappers :
			 * OneBus
			 */
			if (extcl_wr_apu(nidx, address, &value)) {
				/* eseguo un tick hardware */
				tick_hw(nidx, 1);
				return;
			}
		}

		/* Sprite memory */
		if (address == 0x4014) {
			DMC.tick_type = DMC_R4014;
			/* eseguo un tick hardware */
			tick_hw(nidx, 1);
			/* scrivo */
			ppu_wr_reg(nidx, address, value);
			return;
		}
		/* Controller */
		if (address == 0x4016) {
			/* eseguo un tick hardware */
			tick_hw(nidx, 1);
			if (extcl_cpu_wr_r4016) {
				mapper_before_access();
				/*
				 * utilizzato dalle mappers :
				 * Vs
				 */
				extcl_cpu_wr_r4016(nidx, value);
			}
			/* memorizzo il nuovo valore */
			if (vs_system.enabled) {
				mapper_before_access();
			}
			nes[nidx].c.input.r4016 = input_wr_reg(nidx, value);
			return;
		}
		/* APU */
		if (address == 0x4015) {
			/*
			 * per riuscire a far funzionare contemporaneamente
			 * sprdma_and_dmc_dma.nes, devo
			 * far prima eseguire la scrittura di questo registro
			 * e poi eseguire il tick hardware.
			 */
			/* scrivo */
			apu_wr_reg(nidx, address, value);
			/* eseguo un tick hardware */
			tick_hw(nidx, 1);
			return;
		}
		if (address <= 0x4017) {
			/* eseguo un tick hardware */
			tick_hw(nidx, 1);
			/* scrivo */
			apu_wr_reg(nidx, address, value);
			return;
		}
	}
	// WRam (normale ed extra) */
	if (address < 0x8000) {
		/* eseguo un tick hardware */
		tick_hw(nidx, 1);
		if (sched.wram_in_ppu || vs_system.enabled || (info.mapper.extend_wr && !(sched.low_writes && (address >= 0x6000)))) {
			mapper_before_access();
		}
		wram_wr(nidx, address, value);
		if (info.mapper.extend_wr) {
			extcl_cpu_wr_mem(nidx, address, value);
		}
		return;
	}

	mapper_before_access();
	prgrom_wr(nidx, address, value);

	extcl_cpu_wr_mem(nidx, address, value);

	/* su questo devo fare qualche altro esperimento */
	tick_hw(nidx, 1);
}
void apu_wr_mem_mapper(BYTE nidx, WORD address, BYTE value) {
	apu_wr_reg(nidx, address, value);
}
INLINE static void ppu_wr_mem(BYTE nidx, WORD address, BYTE value) {
	address &= 0x3FFF;
	if (address < 0x2000) {
		if (extcl_wr_chr) {
			extcl_wr_chr(nidx, address, value);
		} else {
			chr_wr(nidx, address, value);
		}
		return;
	}
	if (address < 0x3F00) {
		if (extcl_wr_nmt) {
			extcl_wr_nmt(nidx, address, value);
		} else  {
			nmt_wr(nidx, address, value);
		}
		return;
	}
	address &= 0x1F;
	nes[nidx].m.memmap_palette.color[address] = value & 0x3F;
	if (!(address & 0x03)) {
		nes[nidx].m.memmap_palette.color[(address + 0x10) & 0x1F] = nes[nidx].m.memmap_palette.color[address];
	}
}
INLINE static void ppu_wr_reg(BYTE nidx, WORD address, BYTE value) {
	const BYTE old_size_spr = nes[nidx].p.r2000.size_spr;

	/* p4x-nes: writes to $2007 while rendering is off need no PPU catch-up in most cases */
	const BYTE quiet = (address == 0x2007) ? ppu_lazy_quiet_write() : 0;

	if (quiet != 2) {
		if (sched.ppu_drives_mapper) {
			sched_run_map_ppu();
		}
		if (quiet) {
			ppu_before_read();
		} else {
			ppu_before_write();
		}
	}

	if (address == 0x2000) {
#if !defined (RELEASE)
		BYTE old_delay = FALSE;
#endif

		/*
		 * se l'nmi e' attivo quando scrivo nel registro r2000
		 * deve essere eseguito nell'istruzione successiva.
		 * L'ho notato con "baxter,zugzwang-adventuresoflolo.fm2"
		 * al tas.frame 53762. Se non c'e' questo vengono generati
		 * 2 nmi nello stesso frame, perche' il primo frame e' generato
		 * proprio nella scrittura di questo registro e la mancata
		 * esecuzione dell'istruzione successiva pone le condizioni
		 * per il secondo nmi che avverra' 25 scanline dopo.
		 */
		if (nes[nidx].c.nmi.high && (nes[nidx].c.nmi.cpu_cycles_from_last_nmi <= nes[nidx].c.cpu.base_opcode_cycles)) {
#if !defined (RELEASE)
			old_delay = TRUE;
#endif
			nes[nidx].c.nmi.delay = TRUE;
		}

		/* open bus */
		nes[nidx].p.ppu.openbus = value;
		ppu_openbus_wr_all();

		/*
		 * 76543210
		 * ||||||||
		 * ||||||++- Base nametable address
		 * ||||||    (0 = $2000; 1 = $2400; 2 = $2800; 3 = $2C00)
		 * |||||+--- VRAM address increment per CPU read/write of PPUDATA
		 * |||||     (0: increment by 1, going across; 1: increment by 32, going down)
		 * ||||+---- Sprite pattern table address for 8x8 sprites
		 * ||||      (0: $0000; 1: $1000; ignored in 8x16 mode)
		 * |||+----- Background pattern table address (0: $0000; 1: $1000)
		 * ||+------ Sprite size (0: 8x8; 1: 8x16)
		 * |+------- PPU master/slave select (has no effect on the NES)
		 * +-------- Generate an NMI at the start of the
		 *           vertical blanking interval (0: off; 1: on)
		 */
		/*
		 * se il bit 7 passa da 0 a 1 e il bit 7
		 * del $2002 e' a 1 devo generare un NMI
		 * ma dopo l'istruzione successiva.
		 */
		if (!nes[nidx].p.r2000.nmi_enable && (value & 0x80)) {
			if (nes[nidx].p.r2002.vblank) {
				nes[nidx].c.nmi.high = nes[nidx].c.nmi.delay = TRUE;
				nes[nidx].c.nmi.frame_x = nes[nidx].p.ppu.frame_x;
			}
			/*
			 * se viene disabilitato l'NMI (bit 7 da 1 a 0)
			 * all'inizio del vblank, l'NMI generato deve
			 * essere disabilitato.
			 */
		} else if (nes[nidx].p.r2000.nmi_enable && !(value & 0x80)) {
			if (!(nes[nidx].p.ppu.frame_y | nes[nidx].c.nmi.before)) {
				nes[nidx].c.nmi.high = nes[nidx].c.nmi.delay = FALSE;
			}
		}
		/* valorizzo $2000 */
		nes[nidx].p.r2000.value = value;
		/* NMI abilitato */
		nes[nidx].p.r2000.nmi_enable = value & 0x80;
		/* VRAM address increment */
		(value & 0x04) ? (nes[nidx].p.r2000.r2006_inc = 32) : (nes[nidx].p.r2000.r2006_inc = 1);
		/* memorizzo la dimensione degli sprites */
		(value & 0x20) ? (nes[nidx].p.r2000.size_spr = 16) : (nes[nidx].p.r2000.size_spr = 8);
		if (nes[nidx].p.r2000.size_spr != old_size_spr) {
			ppu_sprites_changed(nes[nidx].p.ppu.vblank);
		}
		/* Sprite pattern table address */
		nes[nidx].p.r2000.spt_adr = (value & 0x08) << 9;
		/* Background pattern table address */
		nes[nidx].p.r2000.bpt_adr = (value & 0x10) << 8;
		/*
		 * NN -> Name-table Bits. Vertical bit e Horizontal bit
		 *
		 * $2000      W %---- --NN
		 * bitsNT       %0000 00NN
		 * tmp_vram      %---- NN-- ---- ----
		 */
		if ((nes[nidx].p.ppu.frame_x == 257) && (!nes[nidx].p.ppu.vblank &&
			(!nes[nidx].p.r2001.spr_visible && nes[nidx].p.r2001.bck_visible) && (nes[nidx].p.ppu.screen_y < SCR_ROWS))) {
			/*
			 * gestione della condizione di race del $2000 al dot 257
			 * https://forums.nesdev.com/viewtopic.php?f=3&t=18113
			 * ppu_2000_glitch.nes e ppu_2100_glitch.nes
			 */
			nes[nidx].p.r2000.race.ctrl = TRUE;
			nes[nidx].p.r2000.race.value = value;
			nes[nidx].p.ppu.tmp_vram = (nes[nidx].p.ppu.tmp_vram & 0xF3FF) | ((nes[nidx].c.cpu.openbus & 0x03) << 10);
			r2006_end_scanline();
		} else {
			nes[nidx].p.ppu.tmp_vram = (nes[nidx].p.ppu.tmp_vram & 0xF3FF) | ((value & 0x03) << 10);
		}

		/*
		 * per questo registro il tick_hw e' gia' stato effettuato, quindi
		 * la PPU ha gia' fatto 3 cicli. Se sono nel range 253 - 255 del
		 * nes[nidx].p.ppu.frame_x, il registro $2006 e' gia' stato aggiornato dalla PPU
		 * (cosa che avviene nel ciclo 253). Questa variazione e' direttamente
		 * controllata anche dal valore di nes[nidx].p.ppu.tmp_vram, quindi una scrittura
		 * in questo registro nella PPU che ha gia' fatto il ciclo 253, non
		 * influenzerebbe il $2006 e questo e' sbagliato. Quindi lo ricalcolo io,
		 * ma solo so sono in fase di rendering.
		 * Rom interessate:
		 * Road Runner (Tengen) [!].nes
		 * (premuto il tasto start due volte ed avviato il gioco, una riga
		 * piu' scura sfarfalla nello schermo).
		 */
		if (((nes[nidx].p.ppu.frame_x >= 253) && (nes[nidx].p.ppu.frame_x <= 255)) &&
			(!nes[nidx].p.ppu.vblank && nes[nidx].p.r2001.visible && (nes[nidx].p.ppu.screen_y < SCR_ROWS))) {
			r2006_end_scanline();
		}

#if !defined (RELEASE)
		if (old_delay && nes[nidx].c.nmi.high) {
			log_warning(uL("cpu_inline;r2000 nmi high, set delay nes[nidx].c.nmi.before, %d %d %d - %d %d - 0x%02X %d"),
				nes[nidx].p.ppu.frames, nes[nidx].p.ppu.frame_y, nes[nidx].p.ppu.frame_x,
				nes[nidx].c.nmi.frame_x, nes[nidx].c.nmi.cpu_cycles_from_last_nmi,
				nes[nidx].c.cpu.opcode, nes[nidx].c.cpu.base_opcode_cycles);
		}
#endif
		return;
	}
	if (address == 0x2001) {
		/* open bus */
		nes[nidx].p.ppu.openbus = value;
		ppu_openbus_wr_all();

		/*
		 * se viene scritto esattamente nel nes[nidx].p.ppu.frame_x compreso tra (326 e 328)
		 * e tra (334 e 336) azzerando l'nes[nidx].p.r2001.visible, inibirebbe il
		 * "FETCH TILE 0 e 1 SCANLINE+1" non permettendo piu' l'incremento del
		 * nes[nidx].p.r2006.value (glitch grafici in "Micro Machines (Camerica) [!].nes").
		 */
		if (((nes[nidx].p.ppu.frame_x >= 326) && (nes[nidx].p.ppu.frame_x <= 328)) ||
			((nes[nidx].p.ppu.frame_x >= 334) && (nes[nidx].p.ppu.frame_x <= 336))) {
			if (nes[nidx].p.r2001.visible) {
				nes[nidx].p.r2001.race.ctrl = TRUE;
				nes[nidx].p.r2001.race.value = nes[nidx].p.r2001.visible;
			}
		} else if ((nes[nidx].p.ppu.frame_x >= 338) && (nes[nidx].p.ppu.frame_x <= 339)) {
			if (machine.type == NTSC) {
				nes[nidx].p.r2001.race.ctrl = TRUE;
				nes[nidx].p.r2001.race.value = nes[nidx].p.r2001.visible;
			}
		}

		/* valorizzo $2001 */
		nes[nidx].p.r2001.value = value;
		/*
		 * con il bit 0 settato viene indicata
		 * la modalita' scale di grigio per l'output.
		 * Sembra proprio che questo bit abbia effetto due pixel dopo essere stato settato
		 * quindi al terzo pixel.
		 * http://tasvideos.org/forum/viewtopic.php?p=440662&sid=6a9e6eadb7600425864d6c4e96170223#440662
		 * nmi_sync test ros (demo_ntsc.nes e demo_pal.nes).
		 */
		if (value & 0x01) {
			nes[nidx].p.r2001.grayscale_bit.delay = 2 + 1;
		} else {
			nes[nidx].p.r2001.grayscale_bit.delay = 0;
			nes[nidx].p.r2001.color_mode = PPU_CM_NORMAL;
		}
		/* visibilita' del background */
		nes[nidx].p.r2001.bck_visible = value & 0x08;
		/* visibilita' degli sprites */
		nes[nidx].p.r2001.spr_visible = value & 0x10;
		/* basta che uno dei due sia visibile */
		nes[nidx].p.r2001.visible = nes[nidx].p.r2001.bck_visible | nes[nidx].p.r2001.spr_visible;
		/* questo per ora mi serve solo per l'A12 */
		/* MMC3 and Taito*/
		if (nes[nidx].p.r2001.visible) {
			if (nes[nidx].irqA12.present) {
				nes[nidx].irqA12.s_adr_old = nes[nidx].irqA12.b_adr_old = 0;
			}
		} else {
			if (nes[nidx].irql2f.present) {
				nes[nidx].irql2f.in_frame = FALSE;
			}
		}
		/* clipping del background */
		nes[nidx].p.r2001.bck_clipping = value & 0x02;
		/* clipping degli sprites */
		nes[nidx].p.r2001.spr_clipping = value & 0x04;
		/* salvo la maschera di enfatizzazione del colore */
		nes[nidx].p.r2001.emphasis = (value << 1) & 0x1C0;
		return;
	}
	if (address == 0x2003) {
		/* open bus */
		nes[nidx].p.ppu.openbus = value;
		ppu_openbus_wr_all();
		nes[nidx].p.r2003.value = value;
		ppu_sprites_changed(nes[nidx].p.ppu.vblank);
		return;
	}
	if (address == 0x2004) {
		/* open bus */
		nes[nidx].p.ppu.openbus = value;
		ppu_openbus_wr_all();
		/*
		 * il 3° byte dei quattro che compongono un elemento
		 * dell'oam hai i bit 2,3 e 4 non sono implementati quindi
		 * non devo salvarli.
		 *
		 * 76543210
		 * ||||||||
		 * ||||||++- Palette (4 to 7) of sprite
		 * |||+++--- Unimplemented
		 * ||+------ Priority (0: in front of background; 1: behind background)
		 * |+------- Flip sprite horizontally
		 * +-------- Flip sprite vertically
		 */
		if ((nes[nidx].p.r2003.value & 0x03) == 0x02) {
			value &= 0xE3;
		}
		nes[nidx].p.oam.data[nes[nidx].p.r2003.value++] = value;
		ppu_sprites_changed(nes[nidx].p.ppu.vblank);
		return;
	}
	if (address == 0x2005) {
		/* open bus */
		nes[nidx].p.ppu.openbus = value;
		ppu_openbus_wr_all();

		/*
		 * Bit totali manipolati con $2005:
		 * tmpAdrVRAM %0yyy --YY YYYX XXXX
		 */
		if (!nes[nidx].p.r2002.toggle) {
			/*
			 * XXXXX -> Tile X
			 * xxx   -> Fine X
			 *
			 * $2005       W %XXXX Xxxx (toggle e' 0)
			 * fine_x        %0000 0xxx
			 * tmp_vram      %0--- ---- ---X XXXX
			 * toggle = 1
			 */
			nes[nidx].p.ppu.fine_x = (value & 0x07);
			nes[nidx].p.ppu.tmp_vram = (nes[nidx].p.ppu.tmp_vram & 0x7FE0) | (value >> 3);
		} else {
			/*
			 * YYYYY -> Tile Y
			 * yyy   -> Fine Y
			 *
			 * $2005       W %YYYY Yyyy (toggle e' 1)
			 * tmpAdrVRAM    %0yyy --YY YYY- ----
			 * toggle = 0
			 */
			nes[nidx].p.ppu.tmp_vram = (nes[nidx].p.ppu.tmp_vram & 0x0C1F) | ((value & 0xF8) << 2) | ((value & 0x07) << 12);
		}

		nes[nidx].p.r2002.toggle = !nes[nidx].p.r2002.toggle;
		return;
	}
	if (address == 0x2006) {
		/* open bus */
		nes[nidx].p.ppu.openbus = value;
		ppu_openbus_wr_all();

		/*
		 * Bit totali manipolati con $2006:
		 * tmpAdrVRAM  %00yy NNYY YYYX XXXX
		 */
		if (!nes[nidx].p.r2002.toggle) {
			/*
			 * YYYYY -> Tile Y
			 * yyy   -> Fine Y
			 * NN    -> Name-table Bits. Vertical bit e Horizontal bit
			 *
			 * $2006       W %--yy NNYY (toggle e' 0)
			 * tmpAdrVRAM    %00yy NNYY ---- ----
			 * toggle = 1
			 */
			nes[nidx].p.ppu.tmp_vram = (nes[nidx].p.ppu.tmp_vram & 0x00FF) | ((value & 0x3F) << 8);
		} else {
			/*
			 * YYYYY -> Tile Y
			 * XXXXX -> Tile X
			 *
			 * $2006        W %YYYX XXXX (toggle e' 1)
			 * tmpAdrVRAM     %0--- ---- YYYX XXXX
			 * toggle = 0
			 * addressVRAM = tmpAdrVRAM
			 */

			// http://forums.nesdev.com/viewtopic.php?p=189463#p189463
			// sembra che la seconda scrittura del $2006 avvenga con qualche
			// ciclo ppu di ritardo.
			nes[nidx].p.r2006.second_write.value = (nes[nidx].p.ppu.tmp_vram & 0x7F00) | value;
			nes[nidx].p.r2006.second_write.delay = 3;
		}

		nes[nidx].p.r2002.toggle = !nes[nidx].p.r2002.toggle;
		return;
	}
	if (address == 0x2007) {
		const WORD old_r2006 = nes[nidx].p.r2006.value;

		/* open bus */
		nes[nidx].p.ppu.openbus = value;
		ppu_openbus_wr_all();

		if (!nes[nidx].p.ppu.vblank && nes[nidx].p.r2001.visible &&
			(nes[nidx].p.ppu.frame_y > nes[nidx].p.ppu_sclines.vint) && (nes[nidx].p.ppu.screen_y < SCR_ROWS)) {
			ppu_wr_mem(nidx, nes[nidx].p.ppu.rnd_adr, nes[nidx].p.ppu.rnd_adr & 0x00FF);
			_r2006_during_rendering()
		} else {
			ppu_wr_mem(nidx, nes[nidx].p.r2006.value, value);
			nes[nidx].p.r2006.value += nes[nidx].p.r2000.r2006_inc;
		}

		if (extcl_update_r2006) {
			extcl_update_r2006(nidx, nes[nidx].p.r2006.value, old_r2006);
		}
		return;
	}
	if (address == 0x4014) {
		/*
		 * se durante l'ultimo ciclo dell'istruzione
		 * e' stato richiesto un IRQ, deve essere ritardato
		 * all'istruzione successiva.
		 */
		if (nes[nidx].c.irq.high && !nes[nidx].c.cpu.cycles && !nes[nidx].c.irq.before) {
			nes[nidx].c.irq.delay = TRUE;
		}
		/* DMA transfer source address */
		address = value << 8;
		{
			WORD index = 0;
			BYTE save_irq = nes[nidx].c.irq.high;
			BYTE save_cpu_cycles = nes[nidx].c.cpu.cycles;

			if (info.r4014_precise_timing_disabled) {
				mod_cycles_op(+=, 512);
			} else {
				/*
			 	 * su un 2A03 reale, questo ciclo viene
			 	 * lasciato per completare la scrittura nel registro.
			 	 */
				tick_hw(nidx, 1);
				/* sono 513 i cicli CPU che il trasferimento si prende */
				mod_cycles_op(+=, 513);
				/*
				 * se l'avvio del trasferimento avviene
				 * in un ciclo dispari allora c'e' un ritardo
				 * di un altro ciclo (quindi in totale diventano
				 * 514).
				 */
				ppu_before_read();
				if ((machine.type == NTSC) && nes[nidx].c.cpu.odd_cycle) {
					tick_hw(nidx, 1);
					mod_cycles_op(+=, 1);
				}
			}
			for (index = 0; index < 256; ++index) {
				/*
				 * ogni trasferimento prende due cicli, uno di
				 * lettura (contenuto nel cpu_rd_mem e l'altro di
				 * scrittura che faccio prima di valorizzare
				 * la nes[nidx].p.oam.
				 */
				if (index == 253) {
					cpu_rd_mem(nidx, address++, TRUE);
					DMC.tick_type = DMC_NNL_DMA;
				} else if (index == 254) {
					cpu_rd_mem(nidx, address++, TRUE);
					DMC.tick_type = DMC_R4014;
				} else if (index == 255) {
					DMC.tick_type = DMC_CPU_WRITE;
					cpu_rd_mem(nidx, address++, TRUE);
				} else {
					cpu_rd_mem(nidx, address++, TRUE);
				}
				tick_hw(nidx, 1);
				ppu_before_write();
				if ((nes[nidx].p.r2003.value & 0x03) == 0x02) {
					nes[nidx].c.cpu.openbus &= 0xE3;
				}
				nes[nidx].p.oam.data[nes[nidx].p.r2003.value++] = nes[nidx].c.cpu.openbus;
				ppu_sprites_changed(nes[nidx].p.ppu.vblank);
			}
			/*
			 * se sopraggiunge un IRQ durante i 513/514 cicli
			 * e non ci sono altri cicli dell'istruzione,
			 * l'IRQ deve essere ritardato di una istruzione.
			 */
			if (nes[nidx].c.irq.high && !(save_irq | save_cpu_cycles)) {
				nes[nidx].c.irq.delay = TRUE;
			}
		}
		return;
	}

#if defined (DEBUG)
	/* non si puo' scrivere nel registro $2002 */
	//printf("Alert: Attempt to write PPU port %04X\n", address);
#endif

	/* open bus */
	nes[nidx].p.ppu.openbus = value;
	ppu_openbus_wr_all();
}
INLINE static void apu_wr_reg(BYTE nidx, WORD address, BYTE value) {
	apu_before_write();

	if (!(address & 0x0010)) {
		/* -------------------- square 1 --------------------*/
		if (address <= 0x4003) {
			if (address == 0x4000) {
				square_reg0(S1);
				return;
			}
			if (address == 0x4001) {
				square_reg1(S1);
				sweep_silence(S1)
				return;
			}
			if (address == 0x4002) {
				square_reg2(S1);
				sweep_silence(S1)
				return;
			}
			if (address == 0x4003) {
				square_reg3(S1);
				sweep_silence(S1)
				return;
			}
			return;
		}
		/* -------------------- square 2 --------------------*/
		if (address <= 0x4007) {
			if (address == 0x4004) {
				square_reg0(S2);
				return;
			}
			if (address == 0x4005) {
				square_reg1(S2);
				sweep_silence(S2)
				return;
			}
			if (address == 0x4006) {
				square_reg2(S2);
				sweep_silence(S2)
				return;
			}
			if (address == 0x4007) {
				square_reg3(S2);
				sweep_silence(S2)
				return;
			}
			return;
		}
		/* -------------------- triangle --------------------*/
		if (address <= 0x400B) {
			if (address == 0x4008) {
				/* length counter */
				/*
				 * il triangle ha una posizione diversa per il
				 * flag LCHalt.
				 */
				TR.length.halt = value & 0x80;
				/* linear counter */
				TR.linear.reload = value & 0x7F;
				return;
			}
			if (address == 0x400A) {
				/* timer (low 8 bits) */
				TR.timer = (TR.timer & 0x0700) | value;
				return;
			}
			if (address == 0x400B) {
				/* length counter */
				/*
				 * se non disabilitato, una scrittura in
				 * questo registro, carica immediatamente il
				 * length counter del canale, tranne nel caso
				 * in cui la scrittura avvenga nello stesso
				 * momento del clock di un length counter e
				 * con il length diverso da zero.
				 */
				if (TR.length.enabled && !(apu.length_clocked && TR.length.value)) {
					TR.length.value = length_table[value >> 3];
				}
				/* timer (high 3 bits) */
				TR.timer = (TR.timer & 0x00FF) | ((value & 0x07) << 8);
				/*
				 * scrivendo in questo registro si setta
				 * automaticamente l'halt flag del triangle.
				 */
				TR.linear.halt = TRUE;
				return;
			}
			return;
		}
		/* --------------------- noise ----------------------*/
		if (address <= 0x400F) {
			if (address == 0x400C) {
				NS.length.halt = value & 0x20;
				/* envelope */
				NS.envelope.constant_volume = value & 0x10;
				NS.envelope.divider = value & 0x0F;
				return;
			}
			if (address == 0x400E) {
				NS.mode = value & 0x80;
				NS.timer = value & 0x0F;
				return;
			}
			if (address == 0x400F) {
				/*
				 * se non disabilitato, una scrittura in
				 * questo registro, carica immediatamente il
				 * length counter del canale, tranne nel caso
				 * in cui la scrittura avvenga nello stesso
				 * momento del clock di un length counter e
				 * con il length diverso da zero.
				 */
				if (NS.length.enabled && !(apu.length_clocked && NS.length.value)) {
					NS.length.value = length_table[value >> 3];
				}
				/* envelope */
				NS.envelope.enabled = TRUE;
				return;
			}
			return;
		}
		return;
	} else {
		/* ---------------------- DMC -----------------------*/
		if (address <= 0x4013) {
			if (address == 0x4010) {
				DMC.irq_enabled = value & 0x80;
				/* se l'irq viene disabilitato allora... */
				if (!DMC.irq_enabled) {
					/* ...azzero l'interrupt flag del DMC */
					r4015.value &= 0x7F;
					/* disabilito l'IRQ del DMC */
					nes[nidx].c.irq.high &= ~DMC_IRQ;
				}
				DMC.loop = value & 0x40;
				DMC.rate_index = value & 0x0F;
				return;
			}
			if (address == 0x4011) {
				BYTE save = DMC.counter;

				value &= 0x7F;

				/*
				 * questa lo faccio perche' in alcuni giochi come Batman,
				 * Ninja Gaiden 3, Castlevania II ed altri, producono
				 * un popping del suono fastidioso;
				 * from Fceu doc:
				 * Why do some games make a popping sound (Batman, Ninja Gaiden 3,
				 * Castlevania II etc.)? These games do a very crude drum imitation
				 * by causing a large jump in the output level for a short period of
				 * time via the register at $4011. The analog filters on a real
				 * Famicom make it sound decent(better). I have not completely
				 * emulated these filters.
				 * (Xodnizel)
				 */
				if (r4011.frames > 1) {
					r4011.output = (SWORD)((value - save) >> 3);
					DMC.counter = DMC.output = (SWORD)(save + r4011.output);
				} else {
					DMC.counter = DMC.output = value;
				}
				apu.clocked = TRUE;

				r4011.frames = 0;
				r4011.value = value;

				if ((cfg->oclock->enabled == PERGAME_ON) && !cfg->oclock->dmc_control_disabled && value) {
					nes[nidx].p.overclock.DMC_in_use = TRUE;
					nes[nidx].p.ppu_sclines.total = machine.total_lines;
					nes[nidx].p.ppu_sclines.vint = machine.vint_lines;
					ppu_overclock_control()
				}
				return;
			}
			if (address == 0x4012) {
				DMC.address_start = (value << 6) | 0xC000;

				if ((cfg->oclock->enabled == PERGAME_ON) && !cfg->oclock->dmc_control_disabled && value) {
					nes[nidx].p.overclock.DMC_in_use = FALSE;
					ppu_overclock_update()
					ppu_overclock_control()
				}
				return;
			}
			if (address == 0x4013) {
				/* sample length */
				DMC.length = (value << 4) | 0x01;

				if ((cfg->oclock->enabled == PERGAME_ON) && !cfg->oclock->dmc_control_disabled && value) {
					nes[nidx].p.overclock.DMC_in_use = FALSE;
					ppu_overclock_update()
					ppu_overclock_control()
				}
				return;
			}
			return;
		}
		/* --------------------------------------------------*/
		if (address == 0x4015) {
			/*
			 * 76543210
			 * || |||||
			 * || ||||+- Pulse channel 1's length counter enabled flag
			 * || |||+-- Pulse channel 2's length counter enabled flag
			 * || ||+--- Triangle channel's length counter enabled flag
			 * || |+---- Noise channel's length counter enabled flag
			 * || +----- If clear, the DMC's bytes remaining is set to 0,
			 * ||        otherwise the DMC sample is restarted only if the
			 * ||        DMC's bytes remaining is 0
			 * |+------- Frame interrupt flag
			 * +-------- DMC interrupt flag
			 */
			/*
			 * dopo la write il bit 7 (dmc flag) deve
			 * essere azzerato mentre lascio inalterati
			 * i bit 5 e 6.
			 */
			r4015.value = (r4015.value & 0x60) | (value & 0x1F);
			/* disabilito l'IRQ del DMC */
			nes[nidx].c.irq.high &= ~DMC_IRQ;
			/*
			 * quando il flag di abilitazione del length
			 * counter di ogni canale e' a 0, il counter
			 * dello stesso canale e' immediatamente azzerato.
			 */
			S1.length.enabled = r4015.value & 0x01;
			if (!S1.length.enabled) {
				S1.length.value = 0;
			}
			S2.length.enabled = r4015.value & 0x02;
			if (!S2.length.enabled) {
				S2.length.value = 0;
			}
			TR.length.enabled = r4015.value & 0x04;
			if (!TR.length.enabled) {
				TR.length.value = 0;
			}
			NS.length.enabled = r4015.value & 0x08;
			if (!NS.length.enabled) {
				NS.length.value = 0;
			}
			/*
			 * se il bit 4 e' 0 allora devo azzerare i bytes
			 * rimanenti del DMC, alrimenti devo riavviare
			 * la lettura dei sample DMC solo nel caso che
			 * in cui i bytes rimanenti siano a 0.
			 */
			if (!(r4015.value & 0x10)) {
				DMC.remain = 0;
				DMC.empty = TRUE;
			} else if (!DMC.remain) {
				DMC.remain = DMC.length;
				DMC.address = DMC.address_start;
			}
			return;
		}
		if (address == 0x4017) {
			/* APU frame counter */
			r4017.jitter.value = value;
			/*
			 * nell'2A03 se la scrittura del $4017 avviene
			 * in un ciclo pari, allora l'effettiva modifica
			 * avverra' nel ciclo successivo.
			 */
			if (nes[nidx].c.cpu.odd_cycle) {
				r4017.jitter.delay = TRUE;
			} else {
				r4017.jitter.delay = FALSE;
				r4017_jitter(1)
				r4017_reset_frame()
			}
			return;
		}
	}

#if defined (DEBUG)
	//printf("Alert: Attempt to write APU port %04X\n", address);
#endif
}

/* ------------------------------------ MISC ROUTINE ------------------------------------------- */

INLINE static WORD lend_word(BYTE nidx, WORD address, BYTE indirect, BYTE make_last_tick_hw) {
	WORD newAdr = cpu_rd_mem(nidx, address++, TRUE);

	/* 6502 Bugs :
	 * Indirect addressing modes are not able to fetch an address which
	 * crosses the page boundary
	 * LDA ($FF),Y
	 * LDX #$00
	 * LDA ($FF,X)
	 * LDX #$FF
	 * LDA ($00,X)
	 * will all fetch the low-byte from $00FF and the high-byte from $0000
	 * JMP ($12FF)
	 * will fetch the low-byte from $12FF and the high-byte from $1200
	 */
	if (indirect && !(address & 0x00FF)) {
		address -= 0x100;
	}
	newAdr |= (cpu_rd_mem(nidx, address, make_last_tick_hw) << 8);
	return (newAdr);
}
/* microphone, once per cycle */
static void tick_extra(void) {
	// microfono
	if (mic.enable) {
		if (mic.mode == MIC_STOP) {
			mic.enable = FALSE;
			mic.mode = MIC_NONE;
			mic.cycles = 0;
			mic.data = 0x00;
		} if (mic.mode == MIC_RESET) {
			mic.mode = MIC_NONE;
			if (!mic.cycles) {
				mic.cycles = 0x3FFFF;
				mic.data = 0x00;
			}
		}
		if (mic.cycles) {
			mic.cycles--;
			if (!mic.cycles) {
				mic.mode = MIC_STOP;
			} else if (!(mic.cycles & 0x000F)) {
				mic.data ^= 0x04;
			}
		}
	}
}
static void tick_hw_slow(BYTE nidx, BYTE value) {
	if (info.disable_tick_hw) {
		return;
	}

	if (sched.limit) {
		while (value > 0) {
			int n = 1;

			if (!sched.extra) {
				n = sched.limit - sched.pending;
				n = n > value ? value : n;
			}
			sched.pending += n;
			value -= n;
			if (sched.pending >= sched.limit) {
				sched_event(&value);
			}
			if (sched.extra) {
				tick_extra();
			}
		}
		return;
	}

	// cycle by cycle, for mappers that need it
	while (value > 0) {
		nes[nidx].c.cpu.opcode_cycle++;
		nes[nidx].c.nmi.before = nes[nidx].c.nmi.high;
		nes[nidx].c.irq.before = nes[nidx].c.irq.high;
		ppu_tick(nidx);
		apu_tick(&value);
		if (extcl_cpu_every_cycle) {
			extcl_cpu_every_cycle(nidx);
		}
		nes[nidx].c.cpu.odd_cycle = !nes[nidx].c.cpu.odd_cycle;
		value--;
		mod_cycles_op(-=, 1);

		nes[nidx].p.r2000.race.ctrl = FALSE;
		nes[nidx].p.r2001.race.ctrl = FALSE;
		nes[nidx].p.r2006.race.ctrl = FALSE;

		if (nes[nidx].irqA12.present) {
			nes[nidx].irqA12.cycles++;
			nes[nidx].irqA12.race.C001 = FALSE;
		}
		tick_extra();
		if (vs_system.enabled) {
			sched_run_vs(1);
		}
	}
}

/* --------------------------------------------------------------------------------------------- */

#endif /* CPU_INLINE_H_ */
