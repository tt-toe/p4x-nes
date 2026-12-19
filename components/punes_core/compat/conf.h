/* p4x-nes: replacement for the puNES desktop header of the same name.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef CONF_H_
#define CONF_H_

#include "common.h"
#include "input.h"

typedef struct _overclocking {
	BYTE enabled;
	BYTE dmc_control_disabled;
	struct {
		DBWORD vblank;
		DBWORD postrender;
	} extra_slines;
} _overclocking;
typedef struct _config {
	const _overclocking *oclock;
	BYTE hide_sprites;
	BYTE hide_background;
	BYTE unlimited_sprites;
	BYTE unlimited_sprites_auto;
	BYTE ppu_alignment;
	BYTE swap_duty;
	BYTE reverse_bits_dpcm;
	struct {
		BYTE permit_updown_leftright;
		BYTE hide_zapper_cursor;
		BYTE vk_subor_extended_mode;
	} input;
} _config;

/* Everything here is a compile-time constant, so the compiler removes the unused branches. */
static const _overclocking punes_oclock __attribute__((unused)) = { PERGAME_OFF, TRUE, { 0, 0 } };
static const _config punes_cfg __attribute__((unused)) = {
	.oclock = &punes_oclock,
	.ppu_alignment = 0 /* PPU_ALIGMENT_DEFAULT */,
	.input = { .permit_updown_leftright = TRUE, .hide_zapper_cursor = TRUE, .vk_subor_extended_mode = FALSE },
};
#define cfg (&punes_cfg)

/* The connected devices can change at run time (punes_input_t). */
typedef struct _punes_input_cfg {
	BYTE controller_mode;
	BYTE expansion;
} _punes_input_cfg;
extern _punes_input_cfg punes_input_cfg;

#endif /* CONF_H_ */
