/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* Connects punes_input_t to the puNES input devices. */

#include <string.h>
#include "punes_internal.h"
#include "input.h"
#include "input/standard_controller.h"
#include "conf.h"
#include "gui.h"
#include "info.h"
#include "clock.h"
#include "vs_system.h"
#include "tape_data_recorder.h"
#include "detach_barcode.h"

_gmouse gmouse;
_punes_input_cfg punes_input_cfg;
_tape_data_recorder tape_data_recorder;

static punes_input_t last;

void punes_input_defaults(punes_input_t *in) {
	memset(in, 0x00, sizeof(*in));
	in->port_device[0] = PUNES_DEV_PAD;
	in->port_device[1] = PUNES_DEV_NONE;
	in->expansion_device = PUNES_EXP_NONE;
	in->console_mode = PUNES_MODE_NES;
	in->pointer_x = in->pointer_y = -1;
}

static void connect(const punes_input_t *in) {
	static const BYTE ports[] = {
		[PUNES_DEV_PAD] = CTRL_STANDARD, [PUNES_DEV_NONE] = CTRL_DISABLED, [PUNES_DEV_ZAPPER] = CTRL_ZAPPER,
		[PUNES_DEV_PADDLE] = CTRL_ARKANOID_PADDLE, [PUNES_DEV_SNES_MOUSE] = CTRL_SNES_MOUSE
	};
	static const BYTE expansions[] = {
		[PUNES_EXP_NONE] = CTRL_DISABLED, [PUNES_EXP_PADS] = CTRL_STANDARD, [PUNES_EXP_ZAPPER] = CTRL_ZAPPER,
		[PUNES_EXP_PADDLE] = CTRL_ARKANOID_PADDLE, [PUNES_EXP_TABLET] = CTRL_OEKA_KIDS_TABLET,
		[PUNES_EXP_FAMILY_KEYBOARD] = CTRL_FAMILY_BASIC_KEYBOARD, [PUNES_EXP_SUBOR_KEYBOARD] = CTRL_SUBOR_KEYBOARD
	};
	const BYTE mode = in->console_mode;
	const BYTE exp = in->expansion_device < LENGTH(expansions) ? expansions[in->expansion_device] : CTRL_DISABLED;
	const BYTE pads = (mode == PUNES_MODE_FOUR_SCORE) || ((mode == PUNES_MODE_FAMICOM) && (exp == CTRL_STANDARD));

	punes_input_cfg.controller_mode = mode == PUNES_MODE_FAMICOM ? CTRL_MODE_FAMICOM
		: mode == PUNES_MODE_FOUR_SCORE ? CTRL_MODE_FOUR_SCORE : CTRL_MODE_NES;
	punes_input_cfg.expansion = exp;

	for (int i = PORT1; i <= PORT2; i++) {
		const BYTE device = in->port_device[i];

		port[i].type = device < LENGTH(ports) ? ports[device] : CTRL_DISABLED;
	}
	port[PORT3].type = port[PORT4].type = pads ? CTRL_STANDARD : CTRL_DISABLED;
	for (int i = PORT1; i < PORT_MAX; i++) {
		port[i].type_pad = CTRL_PAD_ORIGINAL;
	}
	nes_keyboard.columns = 8;
	nes_keyboard.rows = exp == CTRL_SUBOR_KEYBOARD ? 13 : 9;

	memcpy(last.port_device, in->port_device, sizeof(last.port_device));
	last.expansion_device = in->expansion_device;
	last.console_mode = in->console_mode;
	input_init(NO_SET_CURSOR);
}

void punes_input_reset(void) {
	if (info.reset >= CHANGE_ROM) {
		punes_input_defaults(&last);
	}
	connect(&last);
}
static int coin(BYTE pressed, BYTE before) {
	if (pressed && !before) {
		const DBWORD cycles = vs_system_cn_next()

		return ((int)cycles);
	}
	return (0);
}
void punes_input_apply(const punes_input_t *in) {
	static const BYTE order[8] = { UP, DOWN, LEFT, RIGHT, BUT_A, BUT_B, SELECT, START };

	if (memcmp(in->port_device, last.port_device, sizeof(last.port_device)) ||
		(in->expansion_device != last.expansion_device) || (in->console_mode != last.console_mode)) {
		connect(in);
	}

	for (int i = PORT1; i < PORT_MAX; i++) {
		for (int b = 0; b < 8; b++) {
			input_data_set_standard_controller(order[b], (in->pad[i] >> b) & 0x01 ? PRESSED : RELEASED, &port[i]);
		}
	}

	gmouse.x = in->pointer_x;
	gmouse.y = in->pointer_y;
	gmouse.left = in->pointer_buttons & 0x01;
	gmouse.right = (in->pointer_buttons >> 1) & 0x01;

	if (nes_keyboard.enabled) {
		for (int i = 0; i < (nes_keyboard.rows * nes_keyboard.columns); i++) {
			nes_keyboard.matrix[i] = (in->key_matrix[i >> 3] >> (i & 0x07)) & 0x01 ? 0x80 : 0x00;
		}
		for (int i = PORT1; i < PORT_MAX; i++) {
			if (port_funct[i].input_add_event) {
				port_funct[i].input_add_event((BYTE)i);
			}
		}
	}

	if (vs_system.enabled) {
		const int left = coin(in->vs_coin & 0x01, last.vs_coin & 0x01);
		const int right = coin(in->vs_coin & 0x02, last.vs_coin & 0x02);
		const int service = coin(in->vs_coin & 0x04, last.vs_coin & 0x04);

		vs_system.coins.left = left ? left : vs_system.coins.left;
		vs_system.coins.right = right ? right : vs_system.coins.right;
		vs_system.coins.service = service ? service : vs_system.coins.service;
	}
	last.vs_coin = in->vs_coin;

	if (in->mic && (punes_input_cfg.controller_mode == CTRL_MODE_FAMICOM)) {
		mic.enable = TRUE;
		mic.mode = MIC_RESET;
	}

	if (in->barcode && !last.barcode && detach_barcode.enabled) {
		(void)detach_barcode_bcode(in->barcode);
	}
	last.barcode = in->barcode;
}

/* The light gun works on color indices. AGENTS.md 5.5 */
static uint64_t bright_table;

BYTE punes_is_bright(BYTE color) {
	return ((bright_table >> (color & 0x3F)) & 0x01);
}
void punes_set_bright_table(BYTE vs_ppu) {
	/* Colors whose luma (0.299 R + 0.587 G + 0.114 B) is above 0x80 in the palettes
	 * that puNES uses by default: "sony", and the RP2C04 ones for VS. System. */
	switch (vs_ppu) {
		case RP2C04:
			bright_table = 0xB0D4441E337BA50BULL;
			break;
		case RP2C04_0002:
			bright_table = 0x9A0DC24E18AA7CBAULL;
			break;
		case RP2C04_0003:
			bright_table = 0x6C6D25E9C041E46EULL;
			break;
		case RP2C04_0004:
			bright_table = 0x7EF36200C589B5A8ULL;
			break;
		default:
			bright_table = 0x3FFF1FFF00010000ULL;
			break;
	}
}
