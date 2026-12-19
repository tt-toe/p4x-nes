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

#include "input/standard_controller.h"
#include "info.h"
#include "conf.h"
#include "nes.h"
#include "vs_system.h"


_permit_updown_leftright_standard_controller permit;

// p4x-nes: upstream read past the end of treated[] after the eighth button
INLINE static BYTE read_button(BYTE nport, BYTE index) {
	return (!!(index < sizeof(port[nport].data.treated)
		? port[nport].data.treated[index] : port[nport].data.raw[index]));
}

void input_wr_standard_controller(BYTE nidx, const BYTE *value, BYTE nport) {
	if ((nes[nidx].c.input.r4016 & 0x01) || ((*value) & 0x01)) {
		nes[nidx].c.input.pindex[nport] = 0;
	}
}
void input_rd_standard_controller(BYTE nidx, BYTE *value, BYTE nport, BYTE shift) {
	input_updown_leftright_standard_controller(nes[nidx].c.input.pindex[nport], nport);
	(*value) = read_button(nport, nes[nidx].c.input.pindex[nport]) << shift;
	// Se $4016 e' a 1 leggo solo lo stato del primo pulsante
	// del controller. Quando verra' scritto 0 nel $4016
	// riprendero' a leggere lo stato di tutti i pulsanti.
	if (!(nes[nidx].c.input.r4016 & 0x01) && (++nes[nidx].c.input.pindex[nport] >= sizeof(port[nport].data.raw))) {
		nes[nidx].c.input.pindex[nport] = 0;
	}
}


void input_rd_standard_controller_vs(BYTE nidx, BYTE *value, BYTE nport, BYTE shift) {
	BYTE index = nes[nidx].c.input.pindex[nport];
	BYTE protection = FALSE;
	BYTE np = nport;

	if (index == START) {
		index = SELECT;
		protection = vs_system.special_mode.type == VS_SM_Ice_Climber;
	} else if (index == SELECT) {
		index = START;
	} else if (info.mapper.expansion == EXP_VS_1P_R4017) {
		np ^= 0x01;
	}
	input_updown_leftright_standard_controller(index, np);
	(*value) = (protection ? PRESSED : read_button(np, index)) << shift;
	// Se $4016 e' a 1 leggo solo lo stato del primo pulsante
	// del controller. Quando verra' scritto 0 nel $4016
	// riprendero' a leggere lo stato di tutti i pulsanti.
	if (!(nes[nidx].c.input.r4016 & 0x01) && (++nes[nidx].c.input.pindex[nport] >= sizeof(port[nport].data.raw))) {
		nes[nidx].c.input.pindex[nport] = 0;
	}
}

void input_data_set_standard_controller(BYTE index, BYTE value, _port *prt) {
	prt->data.raw[index] = value;
	if (index < 8) {
		prt->data.treated[index] = value;
	}
}
void input_updown_leftright_standard_controller(BYTE index, BYTE nport) {
	_permit_axes_standard_controller *pa = NULL;
	static BYTE delay = 5;
	BYTE value[2] = { 0 };
	BYTE axis[2] = { 0 };

	if (cfg->input.permit_updown_leftright) {
		return;
	}
	if ((index == LEFT) || (index == RIGHT)) {
		axis[0] = LEFT;
		axis[1] = RIGHT;
		pa = &permit.left_or_right[nport];
	} else if ((index == UP) || (index == DOWN)) {
		axis[0] = UP;
		axis[1] = DOWN;
		pa = &permit.up_or_down[nport];
	} else {
		return;
	}
	value[0] = port[nport].data.raw[axis[0]];
	value[1] = port[nport].data.raw[axis[1]];
	if (!pa->delay) {
		if (pa->axis != FALSE) {
			if (((pa->axis == axis[0]) && !port[nport].data.raw[axis[0]]) ||
				((pa->axis == axis[1]) && !port[nport].data.raw[axis[1]])) {
				pa->delay = delay;
			}
		} else {
			if (!(port[nport].data.raw[axis[0]] | port[nport].data.raw[axis[1]])) {
				pa->axis = FALSE;
			} else if (port[nport].data.raw[axis[0]] & port[nport].data.raw[axis[1]]) {
				if (pa->axis == FALSE) {
					pa->axis = axis[0];
				}
			} else if (port[nport].data.raw[axis[0]]) {
				pa->axis = axis[0];
			} else if (port[nport].data.raw[axis[1]]) {
				pa->axis = axis[1];
			} else {
				pa->axis = FALSE;
			}
		}
	} else {
		pa->delay--;
		if (!pa->delay) {
			pa->axis = FALSE;
		}
	}
	if (pa->axis == axis[0]) {
		value[1] = RELEASED;
	} else if (pa->axis == axis[1]) {
		value[0] = RELEASED;
	}
	if (index == axis[0]) {
		port[nport].data.treated[axis[0]] = value[0];
	} else {
		port[nport].data.treated[axis[1]] = value[1];
	}
}

