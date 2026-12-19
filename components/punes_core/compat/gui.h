/* p4x-nes: replacement for the puNES desktop header of the same name.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GUI_H_
#define GUI_H_

#include "common.h"
#include "emu.h"

typedef struct _gmouse {
	int x, y;
	BYTE left, right;
} _gmouse;
extern _gmouse gmouse;

#define log_error(...) ((void)0)
#define log_warning(...) ((void)0)
#define log_info(...) ((void)0)

#define gui_update() ((void)0)
#define gui_dipswitch_dialog() ((void)0)
#define gui_overlay_update() ((void)0)
#define gui_nes_keyboard() ((void)0)
#define gui_nes_keyboard_paste_event() ((void)0)
#define gui_vs_system_update_dialog() ((void)0)
#define gui_detach_barcode_change_rom() ((void)0)
#define gui_overlay_info_append_msg_precompiled(a, b) ((void)0)
#define gui_overlay_info_append_subtitle(a) ((void)(a))

#endif /* GUI_H_ */
