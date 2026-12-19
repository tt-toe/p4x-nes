/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* Runs whole tiles, sprite fetches and idle lines at once. Every function here must leave the same
 * state as the same number of dots in ppu.c, which stays the reference and handles the rest:
 * the delayed effects of register writes, partial tiles and the last dot of each line. */

#include <string.h>
#include "ppu_lazy.h"
#include "mapper_events.h"
#include "punes_sched.h"
#include "info.h"
#include "clock.h"
#include "mappers.h"
#include "ppu_inline.h"

#define P nes[0].p
#define X P.ppu.frame_x
#define A12 nes[0].irqA12

enum { NEVER = SCHED_NEVER };

static const BYTE nidx = 0;
static BYTE a12_mapper;
/* mappers that watch the PPU in another way */
static enum { HOOKS_NONE, HOOKS_MMC5, HOOKS_RAMBO1, HOOKS_FFE } hooks;
/* MMC5: split screen or extended attributes; its read functions must be used */
static BYTE read_hooks;
/* MMC5 extended attributes (ExRAM mode 1) without split: the background takes its palette and its
 * 4 KB CHR bank from ExRAM. Read here directly instead of through the mapper for every fetch. */
static BYTE ex1;
static BYTE ex1_high = 0xFF;
static const BYTE *ex1_bank[64];
/* pattern tables and nametables ($2000-$2FFF), 1 KB each; NULL = not plain memory */
static const BYTE *pages[12];
/* dots of the current CPU cycle that are done */
static int phase;

/* the 8 pixels of a pattern byte, 2 bits each, leftmost pixel lowest */
static uint16_t spread[256];
static BYTE reversed[256];
/* 4 background pixels (one byte of 2-bit values) -> their 4 colors, for each palette */
static uint32_t quads[4][256];
static uint32_t quad_keys[4] = { 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU };
/* sprites on each visible line, one bit per OAM entry; valid while sched.sprite_lines */
static uint32_t line_sprites[SCR_ROWS][2];

static BYTE mapper_is_supported(void) {
	if ((machine.type != NTSC) || (machine.cpu_divide != (machine.ppu_divide * 3)) || (info.number_of_nes != 1)) {
		return (FALSE);
	}
	if (extcl_rd_ppu_mem || extcl_wr_ppu_reg || extcl_wr_apu || extcl_rd_apu) {
		return (FALSE);
	}
	if (extcl_cpu_every_cycle && (extcl_cpu_every_cycle != extcl_cpu_every_cycle_MMC3) &&
		!mapper_events_find(extcl_cpu_every_cycle)) {
		return (FALSE);
	}
	/* only functions that neither read PPU state nor switch PPU banks */
	if ((extcl_cpu_rd_mem && (extcl_cpu_rd_mem != extcl_cpu_rd_mem_VRC2and4) &&
		(extcl_cpu_rd_mem != extcl_cpu_rd_mem_LZ93D50) && (extcl_cpu_rd_mem != extcl_cpu_rd_mem_019) &&
		(extcl_cpu_rd_mem != extcl_cpu_rd_mem_005) && (extcl_cpu_rd_mem != extcl_cpu_rd_mem_006)) ||
		(extcl_cpu_rd_ram && (extcl_cpu_rd_ram != extcl_cpu_rd_ram_001))) {
		return (FALSE);
	}
	if (extcl_cpu_every_cycle == extcl_cpu_every_cycle_005) {
		hooks = HOOKS_MMC5;
		return ((extcl_rd_nmt == extcl_rd_nmt_005) && (extcl_rd_chr == extcl_rd_chr_005) &&
			(extcl_rd_r2007 == extcl_rd_r2007_005) && (extcl_after_rd_chr == extcl_after_rd_chr_005) &&
			(extcl_ppu_256_to_319 == extcl_ppu_256_to_319_005) && (extcl_ppu_320_to_34x == extcl_ppu_320_to_34x_005) &&
			!extcl_ppu_000_to_34x && !extcl_ppu_000_to_255 && !extcl_irq_A12_clock);
	}
	if (extcl_cpu_every_cycle == extcl_cpu_every_cycle_006) {
		hooks = HOOKS_FFE;
		return ((extcl_ppu_000_to_255 == extcl_ppu_000_to_255_006) && (extcl_ppu_256_to_319 == extcl_ppu_256_to_319_006) &&
			(extcl_ppu_320_to_34x == extcl_ppu_320_to_34x_006) && (extcl_rd_chr == extcl_rd_chr_006) &&
			!extcl_rd_nmt && !extcl_rd_r2007 && !extcl_ppu_000_to_34x && !extcl_after_rd_chr);
	}
	if (extcl_rd_nmt || extcl_rd_chr || extcl_rd_r2007) {
		return (FALSE);
	}
	if (extcl_cpu_every_cycle == extcl_cpu_every_cycle_064) {
		hooks = HOOKS_RAMBO1;
		return ((extcl_ppu_000_to_255 == extcl_ppu_000_to_255_064) && (extcl_ppu_256_to_319 == extcl_ppu_256_to_319_064) &&
			(extcl_ppu_320_to_34x == extcl_ppu_320_to_34x_064) && !extcl_ppu_000_to_34x && !extcl_after_rd_chr);
	}
	if (extcl_after_rd_chr && (extcl_after_rd_chr != extcl_after_rd_chr_MMC2) && (extcl_after_rd_chr != extcl_after_rd_chr_MMC4)) {
		return (FALSE);
	}
	if (extcl_ppu_000_to_34x == extcl_ppu_000_to_34x_MMC3) {
		a12_mapper = TRUE;
		return ((extcl_ppu_000_to_255 == extcl_ppu_000_to_255_MMC3) &&
			(extcl_ppu_256_to_319 == extcl_ppu_256_to_319_MMC3) &&
			(extcl_ppu_320_to_34x == extcl_ppu_320_to_34x_MMC3) &&
			(extcl_update_r2006 == extcl_update_r2006_MMC3) &&
			(extcl_cpu_every_cycle == extcl_cpu_every_cycle_MMC3) &&
			(!extcl_irq_A12_clock || (extcl_irq_A12_clock == extcl_irq_A12_clock_MMC3_NEC)));
	}
	return (!extcl_ppu_000_to_34x && !extcl_ppu_000_to_255 && !extcl_ppu_256_to_319 && !extcl_ppu_320_to_34x && !extcl_irq_A12_clock);
}
BYTE ppu_lazy_init(void) {
	for (int i = 0; i < 256; i++) {
		int mirror = 0, pairs = 0;

		for (int bit = 0; bit < 8; bit++) {
			if (i & (0x80 >> bit)) {
				mirror |= 1 << bit;
				pairs |= 1 << (bit * 2);
			}
		}
		reversed[i] = (BYTE)mirror;
		spread[i] = (uint16_t)pairs;
	}
	a12_mapper = read_hooks = ex1 = FALSE;
	ex1_high = 0xFF;
	sched.ppu_map_changed = TRUE;
	hooks = HOOKS_NONE;
	phase = 0;
	return (mapper_is_supported());
}

/* ------------------------------------------- helpers ------------------------------------------- */

INLINE static BYTE rd_chunk(_memmap_region *region, WORD address) {
	const _memmap_chunk *chunk = &region->chunks[(address >> region->info.shift) & (region->info.chunk.items - 1)];

	return (chunk->permit.rd ? chunk->pnt[address & chunk->mask] : nes[0].c.cpu.openbus);
}
static BYTE rd_chr_slow(WORD address) __attribute__((noinline));
static BYTE rd_chr_slow(WORD address) {
	return (read_hooks ? extcl_rd_chr(0, address) : rd_chunk(&nes[0].m.memmap.chr, address));
}
static BYTE rd_nmt_slow(WORD address) __attribute__((noinline));
static BYTE rd_nmt_slow(WORD address) {
	return (read_hooks ? extcl_rd_nmt(0, address) : rd_chunk(&nes[0].m.memmap.nmt, address));
}
static void find_pages(void) {
	sched.ppu_map_changed = FALSE;
	for (int i = 0; i < 12; i++) {
		const _memmap_region *region = i < 8 ? &nes[0].m.memmap.chr : &nes[0].m.memmap.nmt;
		const WORD address = i << 10;
		const _memmap_chunk *chunk = &region->chunks[(address >> region->info.shift) & (region->info.chunk.items - 1)];

		pages[i] = (!read_hooks && chunk->permit.rd && ((chunk->mask & 0x3FF) == 0x3FF))
			? chunk->pnt + (address & chunk->mask) : NULL;
	}
}
/* extcl_rd_chr_005() in mode 1, for a fetch of the background */
static BYTE ex1_chr(WORD address) __attribute__((noinline));
static BYTE ex1_chr(WORD address) {
	const BYTE bank = m005.ext_ram[P.r2006.value & 0x03FF] & 0x3F;

	if (m005.chr_high != ex1_high) {
		const BYTE usable = chrrom.data.pnt && ((chrrom.data.mask & 0x0FFF) == 0x0FFF);

		ex1_high = m005.chr_high;
		for (int i = 0; i < 64; i++) {
			ex1_bank[i] = usable ? chrrom.data.pnt + (((size_t)chrrom_control_bank(S4K, ex1_high | i) << 12) & chrrom.data.mask) : NULL;
		}
	}
	if (!ex1_bank[bank]) {
		return (memmap_rom_byte(&chrrom.data, ((size_t)chrrom_control_bank(S4K, m005.chr_high | bank) << 12) |
			(address & 0x0FFF)));
	}
	return (ex1_bank[bank][address & 0x0FFF]);
}
INLINE static BYTE rd_chr(WORD address) {
	const BYTE *page = pages[address >> 10];

	if (ex1 && ((address & 0xFFF7) == P.ppu.bck_adr)) {
		return (ex1_chr(address));
	}
	return (page ? page[address & 0x3FF] : rd_chr_slow(address));
}
INLINE static BYTE rd_nmt(WORD address) {
	const BYTE *page = pages[address >> 10];

	if (ex1 && ((address & 0x03FF) >= 0x03C0)) {
		/* extcl_rd_nmt_005() in mode 1: the attribute comes from ExRAM, at the place v points to */
		const WORD v = P.r2006.value;

		return (((m005.ext_ram[v & 0x03FF] & 0xC0) >> 6) << (((v & 0x40) >> 4) | (v & 0x02)));
	}
	return (page ? page[address & 0x3FF] : rd_nmt_slow(address));
}
INLINE static void after_rd_chr(WORD address) {
	if (extcl_after_rd_chr) {
		/* MMC5 only clears this flag, which is set only while its read functions are used */
		if ((hooks == HOOKS_MMC5) && !m005.split_in_reg) {
			return;
		}
		extcl_after_rd_chr(0, address);
		if (sched.ppu_map_changed) {
			find_pages();
		}
	}
}
/* The A12 filter counts CPU cycles. */
INLINE static void advance_cycles(int dots) {
	if (A12.present) {
		phase += dots;
		A12.cycles += phase / 3;
		phase %= 3;
	}
}
INLINE static void advance(int dots) {
	X += dots;
	nes[0].c.nmi.cpu_cycles_from_last_nmi += dots;
	P.r2002.race.sprite_overflow = FALSE;
	advance_cycles(dots);
}
static void slow(int dots) {
	if (!A12.present) {
		ppu_dots(0, dots);
		if (sched.ppu_map_changed) {
			find_pages();
		}
		return;
	}
	while (dots > 0) {
		const int n = dots < (3 - phase) ? dots : 3 - phase;

		ppu_dots(0, n);
		advance_cycles(n);
		dots -= n;
	}
}
INLINE static int min_int(int a, int b) {
	return (a < b ? a : b);
}

/* --------------------------------------- sprite evaluation -------------------------------------- */

static void find_line_sprites(void) {
	const int size = P.r2000.size_spr;

	memset(line_sprites, 0, sizeof(line_sprites));
	for (int i = 0; i < 64; i++) {
		const int y = P.oam.data[i * 4];

		if (y <= 0xEF) {
			for (int line = y; (line < (y + size)) && (line < SCR_ROWS); line++) {
				line_sprites[line][i >> 5] |= 1U << (i & 31);
			}
		}
	}
	sched.sprite_lines = TRUE;
}
/* the first sprite from first on that is on the line, or stop */
static int next_sprite(int line, int first, int stop) {
	if (!sched.sprite_lines) {
		find_line_sprites();
	}
	for (int w = first >> 5; w < 2; w++) {
		uint32_t m = line_sprites[line][w];

		if (w == (first >> 5)) {
			m &= 0xFFFFFFFFU << (first & 31);
		}
		if (m) {
			const int i = (w << 5) + __builtin_ctz(m);

			return (i < stop ? i : stop);
		}
	}
	return (stop);
}

/* ppu_oam_evaluation() for the dots from x to end (at most 256) */
static void evaluate_sprites(int x, const int end) {
	_spr_evaluate *const ev = &P.spr_ev;

	P.r2002.race.sprite_overflow = FALSE;
	if (x < 64) {
		P.r2004.value = 0xFF;
		if (end < 64) {
			return;
		}
		ev->timing = 0;
		ev->real = 0;
		ev->index = 0xFF;
		ev->phase = 2;
		x = 64;
	}
	while (x < end) {
		int left = end - x;

		if ((ev->phase == 2) && (ev->timing == 0)) {
			/* the sprites that are not on this line */
			const int first = (BYTE)(ev->index + 1), line = P.ppu.screen_y, size = P.r2000.size_spr;
			int index = first, stop = first + (left >> 1);

			if (stop > 64) {
				stop = 64;
			}
			if ((line < SCR_ROWS) && (index < stop)) {
				index = next_sprite(line, first, stop);
			}
			while (index < stop) {
				const int y = P.oam.data[index * 4];

				if ((y <= 0xEF) && ((unsigned int)(line - y) < (unsigned int)size)) {
					break;
				}
				index++;
			}
			if (index > first) {
				const BYTE y = P.oam.data[(index - 1) * 4];

				ev->index = ev->real = index - 1;
				ev->range = P.ppu.screen_y - y;
				ev->evaluate = FALSE;
				P.r2004.value = y;
				x += (index - first) * 2;
				continue;
			}
		}
		if ((ev->phase == 2) && (ev->timing == 0) && (ev->index != 63) && (left >= 2)) {
			const int index = (BYTE)(ev->index + 1);
			const BYTE *sprite = &P.oam.data[index * 4];
			const BYTE y = sprite[YC];
			const WORD range = P.ppu.screen_y - y;

			if ((left >= 8) && (ev->count_plus < 7)) {
				BYTE *plus = &P.oam.plus[ev->count_plus * 4];

				plus[YC] = y;
				plus[TL] = sprite[TL];
				plus[AT] = sprite[AT];
				plus[XC] = P.r2004.value = sprite[XC];
				P.sprite_plus[ev->count_plus].number = index;
				P.sprite_plus[ev->count_plus].flip_v = range;
				ev->index = ev->real = index;
				ev->range = range;
				ev->evaluate = TRUE;
				ev->index_plus = ++ev->count_plus;
				x += 8;
				continue;
			}
		} else if ((ev->phase == 4) && (ev->timing == 0) && (left >= 2)) {
			ev->index = (ev->index + (left >> 1)) & 63;
			P.r2004.value = P.oam.plus[(ev->index_plus * 4) + YC];
			P.r2002.race.sprite_overflow = FALSE;
			x += left & ~1;
			continue;
		}
		X = x++;
		P.r2002.race.sprite_overflow = FALSE;
		ppu_oam_dot(0);
	}
}

/* ------------------------------------------ visible line ---------------------------------------- */

static void update_quads(const BYTE *pal) {
	for (int p = 0; p < 4; p++) {
		const BYTE *c = &pal[p * 4];
		const uint32_t key = c[0] | (c[1] << 8) | (c[2] << 16) | ((uint32_t)c[3] << 24);

		if (key != quad_keys[p]) {
			uint16_t pairs[16];

			for (int k = 0; k < 16; k++) {
				pairs[k] = c[k & 3] | (c[k >> 2] << 8);
			}
			for (int b = 0; b < 256; b++) {
				quads[p][b] = pairs[b & 0x0F] | ((uint32_t)pairs[b >> 4] << 16);
			}
			quad_keys[p] = key;
		}
	}
}

static void draw_tiles(const int count) {
	const int x0 = X;
	const BYTE mode = P.r2001.color_mode;
	const BYTE *color = nes[0].m.memmap_palette.color;
	const int fine_x = P.ppu.fine_x;
	const WORD bpt = P.r2000.bpt_adr;
	BYTE *dst = P.ppu_screen.data + ((size_t)P.ppu.screen_y * SCR_COLUMNS) + x0;
	BYTE pal[16];
	uint32_t sprite_tiles = 0, backdrop = 0, mask0, mask1;
	unsigned int v = P.r2006.value, attrib = P.tile_fetch.attrib;
	BYTE l0 = reversed[P.tile_fetch.l_byte & 0xFF], l1 = reversed[P.tile_fetch.l_byte >> 8];
	BYTE h0 = reversed[P.tile_fetch.h_byte & 0xFF], h1 = reversed[(P.tile_fetch.h_byte >> 8) & 0xFF];
	BYTE last_l = 0, last_h = 0, shifted = FALSE;
	/* 2 bits per pixel, leftmost lowest: the tile being drawn and the next one */
	uint32_t tile0 = spread[l0] | ((uint32_t)spread[h0] << 1), tile1 = spread[l1] | ((uint32_t)spread[h1] << 1);
	unsigned int last_attrib = 0;
	WORD bck = 0;

	for (int i = 0; i < 16; i++) {
		pal[i] = color[(i & 3) ? i : 0] & mode;
	}
	backdrop = pal[0] * 0x01010101U;
	update_quads(pal);
	{
		const int own = 8 - fine_x;

		mask0 = own >= 4 ? 0xFFFFFFFFU : (1U << (own * 8)) - 1;
		mask1 = own >= 8 ? 0xFFFFFFFFU : own <= 4 ? 0 : (1U << ((own - 4) * 8)) - 1;
	}

	if (P.r2001.spr_visible) {
		for (int a = 0; a < P.spr_ev.count; a++) {
			sprite_tiles |= 3U << (P.sprite[a].x_C >> 3);
		}
	}

	for (int x = x0; x < (x0 + (count * 8)); x += 8, dst += 8) {
		uint32_t pixels = (tile0 | (tile1 << 16)) >> (fine_x * 2);
		const uint32_t *q0 = quads[attrib & 3], *q1 = quads[(attrib >> 8) & 3];

		/* fetch the tile after the next one */
		{
			const int shift = ((v & 0x40) >> 4) | (v & 0x02);
			BYTE at;

			P.r2006.value = v;
			at = rd_nmt(0x23C0 | (v & 0x0C00) | ((v & 0x0380) >> 4) | ((v & 0x001C) >> 2));
			last_attrib = attrib;
			last_l = l0;
			last_h = h0;
			attrib = (attrib >> 8) | (((at >> shift) & 0x03) << 8);
			bck = bpt | (rd_nmt(0x2000 | (v & 0x0FFF)) << 4) | ((v & 0x7000) >> 12);
			l0 = l1;
			h0 = h1;
			P.ppu.bck_adr = bck;
			l1 = rd_chr(bck);
			h1 = rd_chr(bck | 8);
			tile0 = tile1;
			tile1 = spread[l1] | ((uint32_t)spread[h1] << 1);
			((v & 0x1F) == 0x1F) ? (v ^= 0x041F) : (v++);
			after_rd_chr(bck);
		}

		shifted = P.r2001.bck_visible && (x || P.r2001.bck_clipping);
		if (!shifted) {
			pixels = 0;
		}
		if (!(pixels & 0xFFFF)) {
			((uint32_t *)dst)[0] = ((uint32_t *)dst)[1] = backdrop;
		} else {
			/* the first 8 - fine_x pixels belong to this tile, the others to the next one */
			uint32_t w0 = q0[pixels & 0xFF], w1 = q0[(pixels >> 8) & 0xFF];

			if (q0 != q1) {
				w0 = (w0 & mask0) | (q1[pixels & 0xFF] & ~mask0);
				w1 = (w1 & mask1) | (q1[(pixels >> 8) & 0xFF] & ~mask1);
			}
			((uint32_t *)dst)[0] = w0;
			((uint32_t *)dst)[1] = w1;
		}

		if ((sprite_tiles >> (x >> 3)) & 1) {
			BYTE taken = 0; /* pixels that already belong to a sprite */

			for (int a = 0; a < P.spr_ev.count; a++) {
				_spr *sprite = &P.sprite[a];
				const int from = x > sprite->x_C ? x : sprite->x_C;
				const int to = min_int(x, sprite->x_C) + 8;
				const int n = to - from;
				unsigned int l = sprite->l_byte, h = sprite->h_byte;

				if (n <= 0) {
					continue;
				}
				sprite->l_byte = l >> n;
				sprite->h_byte = h >> n;
				if ((x == 0) && !P.r2001.spr_clipping) {
					continue;
				}
				for (int i = from - x; i < (to - x); i++, l >>= 1, h >>= 1) {
					const int pixel = (l & 1) | (h & 2);

					if (!pixel || ((taken >> i) & 1)) {
						continue;
					}
					taken |= 1 << i;
					if ((pixels >> (i * 2)) & 3) {
						if (!sprite->number && ((x + i) != 255)) {
							P.r2002.sprite0_hit = 0x40;
						}
						if (sprite->attrib & 0x20) {
							continue;
						}
					}
					dst[i] = color[0x10 | ((sprite->attrib & 0x03) << 2) | pixel] & mode;
				}
			}
		}
	}

	P.r2006.value = v;
	P.ppu.bck_adr = bck;
	P.ppu.rnd_adr = bck | 8;
	P.tile_fetch.attrib = attrib;
	P.tile_fetch.l_byte = reversed[l0] | (reversed[l1] << 8);
	P.tile_fetch.h_byte = reversed[h0] | (reversed[h1] << 8);
	/* what is left of the last tile: seen if rendering is switched off and on in mid-tile */
	P.tile_render.attrib = last_attrib;
	P.tile_render.l_byte = (reversed[last_l] | (reversed[l0] << 8)) >> (fine_x + (shifted ? 8 : 0));
	P.tile_render.h_byte = ((DBWORD)((reversed[last_h] | (reversed[h0] << 8)) >> fine_x) << 1) >> (shifted ? 8 : 0);
	if (a12_mapper && !A12.a12SB) {
		A12.b_adr_old = bck;
	}
	evaluate_sprites(x0, x0 + (count * 8));
	X = x0;
	if ((x0 + (count * 8)) == SCR_COLUMNS) {
		r2006_inc()
		r2006_end_scanline();
	}
}

/* dots 256 to 319 */
static void fetch_sprites(void) {
	_spr_evaluate *const ev = &P.spr_ev;
	const int count = ev->count_plus;

	if (a12_mapper) {
		A12.a12BS = FALSE;
	} else if (hooks == HOOKS_MMC5) {
		extcl_ppu_256_to_319(0);
		find_pages();
	}
	for (int n = 0; n < 8; n++) {
		if (n < count) {
			_spr *sprite = &P.sprite_plus[n];
			BYTE l, h;

			P.ppu.rnd_adr = 0x2000 | (P.r2006.value & 0xFFF);
			ppu_spr_adr(n)
			l = rd_chr(P.ppu.spr_adr);
			h = rd_chr(P.ppu.spr_adr | 8);
			if (!(P.oam.plus[(n * 4) + AT] & 0x40)) {
				l = reversed[l];
				h = reversed[h];
			}
			sprite->l_byte = l;
			sprite->h_byte = h << 1;
			after_rd_chr(P.ppu.spr_adr);
		}
		if (a12_mapper) {
			advance(3);
			irqA12_BS(0);
			advance(5);
		} else if (hooks >= HOOKS_RAMBO1) {
			ev->tmp_spr_plus = min_int(n, count);
			advance(3);
			extcl_ppu_256_to_319(0);
			advance(5);
		} else {
			advance(8);
		}
		if (n < count) {
			P.ppu.rnd_adr = P.ppu.spr_adr | 8;
		}
	}
	ev->timing = 0;
	ev->tmp_spr_plus = count;
	P.r2004.value = (count == 8) ? P.oam.plus[(7 * 4) + XC] : 0xFF;
	if (P.ppu.screen_y == 238) {
		P.r2003.value = 0;
	}
}

/* A part of dots 256 to 319, dot by dot as ppu_dots() does it. RAMBO-1 with 8x16 sprites stops the
 * PPU at every sprite fetch, where its A12 may change; ppu_dots() took a third of the frame then. */
static void fetch_sprites_part(int dots) {
	_spr_evaluate *const ev = &P.spr_ev;
	const int count = ev->count_plus;

	for (; dots > 0; dots--) {
		const int x = X, n = (x - 256) >> 3, p = (x - 256) & 7;

		if (p == 3) {
			ev->tmp_spr_plus = min_int(n, count);
			extcl_ppu_256_to_319(0);
		}
		if (x == 256) {
			ev->timing = ev->tmp_spr_plus = 0;
		}
		if (n < count) {
			if (p == 0) {
				_spr *sprite = &P.sprite_plus[n];
				BYTE l, h;

				P.ppu.rnd_adr = 0x2000 | (P.r2006.value & 0xFFF);
				ppu_spr_adr(n)
				l = rd_chr(P.ppu.spr_adr);
				h = rd_chr(P.ppu.spr_adr | 8);
				if (!(P.oam.plus[(n * 4) + AT] & 0x40)) {
					l = reversed[l];
					h = reversed[h];
				}
				sprite->l_byte = l;
				sprite->h_byte = h << 1;
				after_rd_chr(P.ppu.spr_adr);
			} else if (p == 2) {
				P.ppu.rnd_adr = 0x2000 | (P.r2006.value & 0xFFF);
			} else if (p == 4) {
				P.ppu.rnd_adr = P.ppu.spr_adr;
			} else if (p == 6) {
				P.ppu.rnd_adr = P.ppu.spr_adr | 8;
			}
			P.r2004.value = P.oam.plus[(n * 4) + (p < 4 ? p : XC)];
			if (p == 7) {
				ev->tmp_spr_plus = n + 1;
			}
		} else {
			P.r2004.value = p ? 0xFF : P.oam.data[(63 * 4) + YC];
		}
		ev->timing = (p + 1) & 7;
		if ((x == 319) && (P.ppu.screen_y == 238)) {
			P.r2003.value = 0;
		}
		advance(1);
	}
}

INLINE static BYTE idle_oam_byte(void) {
	return (P.spr_ev.count_plus ? P.oam.plus[YC] : P.oam.data[(63 * 4) + YC]);
}

/* dots 320 to 339: the first two tiles of the next line */
static void fetch_first_tiles(void) {
	if (hooks == HOOKS_MMC5) {
		extcl_ppu_320_to_34x(0);
		find_pages();
	}
	for (int i = 0; i < 2; i++) {
		unsigned int v = P.r2006.value;
		BYTE at;
		int shift;

		advance(3);
		if (a12_mapper) {
			if (!i) {
				A12.a12SB = FALSE;
			}
			irqA12_SB(0);
		} else if (hooks >= HOOKS_RAMBO1) {
			extcl_ppu_320_to_34x(0);
		}
		at = rd_nmt(0x23C0 | (v & 0x0C00) | ((v & 0x0380) >> 4) | ((v & 0x001C) >> 2));
		shift = ((v & 0x40) >> 4) | (v & 0x02);
		P.tile_fetch.attrib = (P.tile_fetch.attrib >> 8) | (((at >> shift) & 0x03) << 8);
		P.ppu.bck_adr = P.r2000.bpt_adr | (rd_nmt(0x2000 | (v & 0x0FFF)) << 4) | ((v & 0x7000) >> 12);
		P.tile_fetch.l_byte = (P.tile_fetch.l_byte >> 8) | (reversed[rd_chr(P.ppu.bck_adr)] << 8);
		P.tile_fetch.h_byte = (P.tile_fetch.h_byte >> 8) | (reversed[rd_chr(P.ppu.bck_adr | 8)] << 8);
		((v & 0x1F) == 0x1F) ? (v ^= 0x041F) : (v++);
		P.r2006.value = v;
		after_rd_chr(P.ppu.bck_adr);
		advance(5);
	}
	P.ppu.rnd_adr = 0x2000 | (P.r2006.value & 0x0FFF);
	advance(3);
	if (a12_mapper) {
		irqA12_SB(0);
	} else if (hooks) {
		extcl_ppu_320_to_34x(0);
	}
	advance(1);
	P.r2004.value = idle_oam_byte();
}

/* A part of dots 320 to 339 of a visible line, dot by dot as ppu_dots() does it; for RAMBO-1, as
 * fetch_sprites_part(). */
static void fetch_first_tiles_part(int dots) {
	for (; dots > 0; dots--) {
		const int x = X;
		unsigned int v = P.r2006.value;

		if ((x & 7) == 3) {
			extcl_ppu_320_to_34x(0);
		}
		switch (x) {
			case 323:
			case 331: {
				const int shift = ((v & 0x40) >> 4) | (v & 0x02);
				BYTE at;

				P.ppu.rnd_adr = 0x23C0 | (v & 0x0C00) | ((v & 0x0380) >> 4) | ((v & 0x001C) >> 2);
				at = rd_nmt(P.ppu.rnd_adr);
				P.tile_fetch.attrib = (P.tile_fetch.attrib >> 8) | (((at >> shift) & 0x03) << 8);
				break;
			}
			case 325:
			case 333:
				P.ppu.rnd_adr = 0x2000 | (v & 0x0FFF);
				P.ppu.bck_adr = P.r2000.bpt_adr | (rd_nmt(0x2000 | (v & 0x0FFF)) << 4) | ((v & 0x7000) >> 12);
				P.tile_fetch.l_byte = (P.tile_fetch.l_byte >> 8) | (reversed[rd_chr(P.ppu.bck_adr)] << 8);
				break;
			case 327:
			case 335:
				P.ppu.rnd_adr = P.ppu.bck_adr | 0x0008;
				P.tile_fetch.h_byte = (P.tile_fetch.h_byte >> 8) | (reversed[rd_chr(P.ppu.rnd_adr)] << 8);
				((v & 0x1F) == 0x1F) ? (v ^= 0x041F) : (v++);
				P.r2006.value = v;
				after_rd_chr(P.ppu.bck_adr);
				break;
			case 337:
			case 339:
				P.ppu.rnd_adr = 0x2000 | (v & 0x0FFF);
				break;
			default:
				break;
		}
		P.r2004.value = idle_oam_byte();
		advance(1);
	}
}

/* --------------------------------------------- run --------------------------------------------- */

/* Nothing happens in these dots, up to the next-to-last dot of the line. */
static void skip(int dots) {
	if (a12_mapper) {
		if ((X <= 256) && ((X + dots) > 256)) {
			A12.a12BS = FALSE;
		}
		if ((X <= 323) && ((X + dots) > 323)) {
			A12.a12SB = FALSE;
		}
	}
	P.r2004.value = idle_oam_byte();
	advance(dots);
}
static void run(int dots) {
	phase = 0;
	if (hooks == HOOKS_MMC5) {
		/* nametable mode 2 is the extended RAM, which reads as 0 in these modes */
		const BYTE hooked = m005.split || ((m005.ext_mode > 1) && (m005.nmt & ~(m005.nmt << 1) & 0xAA));

		ex1 = !m005.split && (m005.ext_mode == 1);
		if (hooked != read_hooks) {
			read_hooks = hooked;
			sched.ppu_map_changed = TRUE;
		}
	}
	if (sched.ppu_map_changed) {
		find_pages();
	}
	while (dots > 0) {
		const int x = X, last = P.ppu.sline_cycles - 1;
		int n = 1;

		if (P.ppu.vblank || (P.ppu.screen_y >= SCR_ROWS)) {
			const int end = ((P.ppu.frame_y == P.ppu_sclines.vint) && !x) ? 0 : last;

			if (x < end) {
				n = min_int(dots, end - x);
				skip(n);
			} else {
				slow(n);
			}
		} else if (P.ppu.frame_y == P.ppu_sclines.vint) {
			/* the dummy line; its first dot and its end have special cases */
			if (!P.r2001.visible && (x > 0) && (x < (SHORT_SLINE_CYCLES - 1))) {
				if (x < SCR_COLUMNS) {
					n = min_int(dots, SCR_COLUMNS - x);
					advance(n);
					P.ppu.pixel_tile = X & 7;
				} else {
					n = min_int(dots, SHORT_SLINE_CYCLES - 1 - x);
					skip(n);
				}
			} else if (P.r2001.visible && (x > 0) && (x < SCR_COLUMNS) && (!(a12_mapper || hooks) || ((x & 7) != 3))) {
				n = min_int(dots, (a12_mapper || hooks) ? ((3 - x) & 7) : SCR_COLUMNS - x);
				n = min_int(n, SCR_COLUMNS - x);
				advance(n);
				P.ppu.pixel_tile = X & 7;
			} else if (P.r2001.visible && (x == 256) && (dots >= 64)) {
				n = 64;
				fetch_sprites();
			} else if (P.r2001.visible && (hooks == HOOKS_RAMBO1) && (x >= 256) && (x < 320)) {
				n = min_int(dots, 320 - x);
				fetch_sprites_part(n);
			} else {
				slow(n);
			}
		} else if (!P.r2001.visible) {
			if (x < SCR_COLUMNS) {
				const BYTE index = (P.r2006.value & 0xFF00) == 0x3F00 ? P.r2006.value & 0x1F : 0;

				n = min_int(dots, SCR_COLUMNS - x);
				memset(P.ppu_screen.data + ((size_t)P.ppu.screen_y * SCR_COLUMNS) + x,
					nes[0].m.memmap_palette.color[index] & P.r2001.color_mode, n);
				advance(n);
				P.ppu.pixel_tile = X & 7;
			} else if (x < last) {
				n = min_int(dots, last - x);
				skip(n);
			} else {
				slow(n);
			}
		} else if (x < SCR_COLUMNS) {
			if ((x & 7) || (dots < 8)) {
				n = min_int(dots, 8 - (x & 7));
				slow(n);
			} else if (a12_mapper && !A12.a12SB && !(A12.b_adr_old & 0x1000) && P.r2000.bpt_adr) {
				/* clocks the counter in this tile */
				n = 8;
				slow(n);
			} else {
				n = min_int(dots, SCR_COLUMNS - x) >> 3;
				draw_tiles(n);
				n <<= 3;
				{
					const BYTE overflow = P.r2002.race.sprite_overflow;

					advance(n);
					P.r2002.race.sprite_overflow = overflow;
				}
			}
		} else if ((x == 256) && (dots >= 64)) {
			n = 64;
			fetch_sprites();
		} else if ((hooks == HOOKS_RAMBO1) && (x >= 256) && (x < 320)) {
			n = min_int(dots, 320 - x);
			fetch_sprites_part(n);
		} else if ((x == 320) && (dots >= 20)) {
			n = 20;
			fetch_first_tiles();
		} else if ((hooks == HOOKS_RAMBO1) && (x >= 320) && (x < 340)) {
			n = min_int(dots, 340 - x);
			fetch_first_tiles_part(n);
		} else {
			slow(n);
		}
		dots -= n;
	}
}

/* ---------------------------------------- the next event ---------------------------------------- */

/* Dots until an A12 edge may raise the IRQ. May be too early, never too late. */
static int dots_to_irq(void) {
	const int vint = P.ppu_sclines.vint;
	const BYTE tall = P.r2000.size_spr == 16;
	const BYTE sprites = tall || P.r2000.spt_adr;              /* an edge in the sprite fetches */
	const BYTE tiles = P.r2000.bpt_adr && (tall || !P.r2000.spt_adr); /* an edge after them */
	int need = A12.counter ? A12.counter : A12.latch + 1;
	int x = X, distance = 0;

	if (!A12.enable || !P.r2001.visible || (!P.ppu.vblank && (P.ppu.screen_y >= SCR_ROWS))) {
		return (NEVER);
	}
	if (P.ppu.frame_y < vint) {
		distance = ((vint - P.ppu.frame_y) * SLINE_CYCLES) - x;
		x = 0;
	}
	/* the rest of this line */
	if (P.r2000.bpt_adr && !(A12.b_adr_old & 0x1000) && ((x < 256) || (x > 323)) && (!A12.a12SB || distance)) {
		if (need == 1) {
			return (distance + ((3 - x) & 7));
		}
		need--;
	}
	if (sprites && (x < 256)) {
		if (need == 1) {
			return (distance + 259 - x);
		}
		need--;
	} else if (sprites && (x <= 315) && !((x > 256) && A12.a12BS)) {
		if (need == 1) {
			return (distance + ((3 - x) & 7));
		}
		need--;
	}
	if (tiles && (x <= 323)) {
		if (need == 1) {
			return (distance + 323 - x);
		}
		need--;
	}
	/* the following lines */
	if (!sprites && !tiles) {
		return (NEVER);
	}
	/* the dummy line may be one dot short */
	distance += SHORT_SLINE_CYCLES - x;
	if (sprites && tiles) {
		distance += ((need - 1) >> 1) * SLINE_CYCLES;
		return (distance + ((need & 1) ? 259 : 323));
	}
	return (distance + ((need - 1) * SLINE_CYCLES) + (sprites ? 259 : 323));
}
/* Dots until the MMC5 sets or clears the IRQ: it counts at one dot of each line. */
static int dots_to_irq_mmc5(void) {
	const int x = X, vint = P.ppu_sclines.vint, dot = nes[0].irql2f.frame_x;
	int first = 0, lines = 0;

	if (!P.r2001.visible || (!P.ppu.vblank && (P.ppu.screen_y >= SCR_ROWS))) {
		return (NEVER);
	}
	if (P.ppu.frame_y < vint) {
		first = ((vint - P.ppu.frame_y) * SLINE_CYCLES) - x + dot;
	} else {
		first = x <= dot ? dot - x : SHORT_SLINE_CYCLES - x + dot;
	}
	if (!nes[0].irql2f.in_frame) {
		if (nes[0].c.irq.high & EXT_IRQ) {
			return (first);
		}
		lines = 1 + (BYTE)(nes[0].irql2f.scanline - 1);
	} else {
		lines = (BYTE)(nes[0].irql2f.scanline - nes[0].irql2f.counter - 1);
	}
	if (!nes[0].irql2f.enable) {
		return (NEVER);
	}
	/* the dummy line may be one dot short */
	return (first + (lines * SLINE_CYCLES) - (lines ? 1 : 0));
}
/* Dots until A12 may change: the RAMBO-1 looks at it in every CPU cycle. */
static int dots_to_a12(void) {
	const int x = X, vint = P.ppu_sclines.vint, next = x + ((3 - x) & 7);
	const BYTE tall = P.r2000.size_spr == 16, tiles = !!P.r2000.bpt_adr, sprites = !!P.r2000.spt_adr;
	BYTE a12 = rambo1_a12();

	if (!P.r2001.visible || (!P.ppu.vblank && (P.ppu.screen_y >= SCR_ROWS))) {
		return (NEVER);
	}
	if (P.ppu.frame_y < vint) {
		return (((vint - P.ppu.frame_y) * SLINE_CYCLES) - x + 3);
	}
	if (next < SCR_COLUMNS) {
		if (a12 != tiles) {
			return (next - x);
		}
	}
	if (next < 320) {
		const int start = next < 259 ? 259 : next;

		if (tall || (a12 != sprites)) {
			return (start - x);
		}
	}
	if (next < SHORT_SLINE_CYCLES) {
		if (a12 != tiles) {
			return ((next < 323 ? 323 : next) - x);
		}
	}
	/* Dots 0 to 255 of the next line fetch tiles only, so A12 stays as it is up to its sprites. A CPU
	 * write that changes A12 catches the PPU up anyway. The dummy line may be one dot shorter. */
	if ((a12 == tiles) && (P.ppu.frame_y > vint)) {
		return (P.ppu.sline_cycles - x + 259);
	}
	return (SHORT_SLINE_CYCLES - x + 3);
}
static int dots_to_end_of_frame(void) {
	return (((P.ppu_sclines.total - P.ppu.frame_y) * SLINE_CYCLES) - X - 1 - (P.ppu.frame_y <= P.ppu_sclines.vint));
}
INLINE static BYTE delayed_effects(void) {
	return (P.r2000.race.ctrl || P.r2001.race.ctrl || P.r2006.race.ctrl || P.r2006.second_write.delay ||
		P.r2001.grayscale_bit.delay || A12.race.C001);
}
void ppu_lazy_irq_delay(void) {
	if (a12_mapper && A12.delay && !(--A12.delay)) {
		nes[0].c.irq.high |= EXT_IRQ;
	}
}
void ppu_lazy_run(int cycles) {
	while (cycles && delayed_effects()) {
		ppu_dots(0, 3);
		P.r2000.race.ctrl = P.r2001.race.ctrl = P.r2006.race.ctrl = FALSE;
		if (A12.present) {
			A12.cycles++;
			A12.race.C001 = FALSE;
		}
		cycles--;
	}
	if (cycles) {
		run(cycles * 3);
	}
}
/* lines on which the sprite evaluation finds 8 sprites; only there can it set the overflow flag */
static int crowded_first, crowded_last;
static BYTE classify_sprites(void) {
	BYTE top[SCR_ROWS + 16] = { 0 };
	int count = 0;

	crowded_first = SCR_ROWS;
	crowded_last = -1;
	for (int i = 0; i < 64; i++) {
		const int y = P.oam.data[i * 4];

		if (y < SCR_ROWS) {
			top[y]++;
		}
	}
	for (int y = 0; y < SCR_ROWS; y++) {
		count += top[y] - (y >= P.r2000.size_spr ? top[y - P.r2000.size_spr] : 0);
		if (count >= 8) {
			if (crowded_first == SCR_ROWS) {
				crowded_first = y;
			}
			crowded_last = y;
		}
	}
	return (crowded_last < 0 ? SPRITES_FEW : SPRITES_CROWDED);
}
BYTE ppu_lazy_quiet_write(void) {
	const WORD v = P.r2006.value, next = v + P.r2000.r2006_inc;

	if (!sched.limit || P.r2001.visible || delayed_effects() || A12.present || extcl_update_r2006 ||
		((hooks != HOOKS_NONE) && (hooks != HOOKS_MMC5))) {
		return (0);
	}
	/* with rendering off the PPU shows the palette entry that v points to, if any; see run() */
	if (sched.wram_in_ppu || ((v & 0x3F00) == 0x3F00) || ((next & 0x3F00) == 0x3F00)) {
		return (1);
	}
	return (2);
}
BYTE ppu_lazy_status_is_current(void) {
	const int vint = P.ppu_sclines.vint, line = P.ppu.frame_y;
	int dots = sched.pending + sched.ppu_behind, lines = 0;

	if (!sched.limit || !dots || !line || (line == vint) || P.r2002.race.sprite_overflow || delayed_effects()) {
		return (FALSE);
	}
	for (dots = X + (dots * 3); dots >= SLINE_CYCLES; dots -= SLINE_CYCLES) {
		lines++;
	}
	if (line < vint) {
		return ((line + lines) < vint);
	}
	if (!P.r2001.visible || (P.ppu.screen_y >= SCR_ROWS)) {
		return (TRUE);
	}
	if (!P.r2002.sprite_overflow) {
		if (sched.sprites == SPRITES_UNKNOWN) {
			sched.sprites = classify_sprites();
		}
		if ((sched.sprites == SPRITES_MANY) || (P.r2003.value >= 8)) {
			return (FALSE);
		}
		/* one line of margin on both sides, as for sprite 0 */
		if ((sched.sprites == SPRITES_CROWDED) && ((P.ppu.screen_y + lines + 1) >= crowded_first) &&
			(P.ppu.screen_y <= (crowded_last + 1))) {
			return (FALSE);
		}
	}
	if (!P.r2002.sprite0_hit) {
		const int y = P.oam.data[YC];

		if ((sched.sprites == SPRITES_MANY) || ((y < SCR_ROWS) && ((P.ppu.screen_y + lines) >= y) &&
			(P.ppu.screen_y <= (y + P.r2000.size_spr + 1)))) {
			return (FALSE);
		}
	}
	return (TRUE);
}
static BYTE has_open_bus(void) {
	const _memmap_region *chr = &nes[0].m.memmap.chr, *nmt = &nes[0].m.memmap.nmt;

	for (unsigned int i = 0; i < chr->info.chunk.items; i++) {
		if (!chr->chunks[i].permit.rd) {
			return (TRUE);
		}
	}
	for (unsigned int i = 0; i < nmt->info.chunk.items; i++) {
		if (!nmt->chunks[i].permit.rd) {
			return (TRUE);
		}
	}
	return (FALSE);
}
int ppu_lazy_next(void) {
	int frame, irq;

	if (sched.ppu_open_bus) {
		sched.ppu_open_bus = has_open_bus();
	}
	if (delayed_effects() || (a12_mapper && A12.delay)) {
		return (1);
	}
	if ((hooks == HOOKS_FFE) && ffe_watches_ppu()) {
		return (1);
	}
	if (sched.ppu_open_bus && P.r2001.visible) {
		/* from the dummy line on, every read takes what is on the bus in that cycle */
		return (P.ppu.frame_y < P.ppu_sclines.vint ? ((((P.ppu_sclines.vint - P.ppu.frame_y) * SLINE_CYCLES) - X) / 3) + 1 : 1);
	}
	frame = dots_to_end_of_frame();
	irq = a12_mapper ? dots_to_irq() : hooks == HOOKS_MMC5 ? dots_to_irq_mmc5() :
		hooks == HOOKS_RAMBO1 ? dots_to_a12() : NEVER;
	if (irq < frame) {
		frame = irq;
	}
	/* the dot must fall into the CPU cycle that catches up */
	return (frame > 0 ? (frame / 3) + 1 : 1);
}
