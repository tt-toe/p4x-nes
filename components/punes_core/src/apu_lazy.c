/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* Runs many APU ticks at once. Between two steps of the frame sequencer the channels do not depend
 * on each other, so each one goes straight to its next change of output. The result must be the
 * same as with apu_tick(), which handles all other ticks. */

#include "punes_sched.h"
#include "punes_mixer.h"
#include "apu.h"
#include "clock.h"
#include "conf.h"
#include "info.h"
#include "mappers.h"

typedef struct _channel {
	int at;     /* tick of the next step, after the steps already taken */
	int period;
	int change; /* tick of the next change of output */
	int steps;  /* steps up to it */
	int volume;
	SWORD output;
} _channel;

/* Ticks until this 16-bit counter reaches zero, without the tick that does it. */
INLINE static int free_ticks(WORD counter) {
	return ((WORD)(counter - 1));
}
/* Ticks until the DMC needs a new byte: the output unit takes the buffered one. */
INLINE static int ticks_to_fetch(void) {
	return (free_ticks(DMC.frequency) + 1 + ((BYTE)(DMC.counter_out - 1) * dmc_rate[apu.type][DMC.rate_index]));
}
INLINE static int volume_of(const _envelope *envelope, const _length_counter *length) {
	return (!length->value ? 0 : envelope->constant_volume ? envelope->divider : envelope->counter);
}

static void plan_square(const _apuSquare *square, _channel *ch) {
	const BYTE *duty = square_duty[0][square->duty];
	const int volume = square->sweep.silence ? 0 : ch->volume;

	ch->change = SCHED_NEVER;
	for (int i = 0; i < 8; i++) {
		const int output = duty[(square->sequencer + i) & 7] * volume;

		if (output != square->output) {
			ch->output = (SWORD)output;
			ch->steps = i + 1;
			ch->change = ch->at + (i * ch->period);
			return;
		}
		if (!volume) {
			return;
		}
	}
}
INLINE static void start_square(const _apuSquare *square, _channel *ch) {
	ch->at = free_ticks(square->frequency) + 1;
	ch->period = (WORD)((square->timer + 1) << 1);
	ch->volume = volume_of(&square->envelope, &square->length);
	plan_square(square, ch);
}
static void change_square(_apuSquare *square, _channel *ch) {
	square->sequencer = (square->sequencer + ch->steps) & 7;
	square->output = ch->output;
	square->volume = ch->volume;
	ch->at = ch->change + ch->period;
	plan_square(square, ch);
}
static void finish_square(_apuSquare *square, _channel *ch, const int n) {
	if (ch->at <= n) {
		const int steps = ((n - ch->at) / ch->period) + 1;

		square->sequencer = (square->sequencer + steps) & 7;
		square->volume = ch->volume;
		ch->at += steps * ch->period;
	}
	square->frequency = ch->at - n;
}

static void plan_triangle(_channel *ch) {
	ch->change = SCHED_NEVER;
	if (!ch->volume) {
		return;
	}
	for (int i = 1; i <= 2; i++) {
		const BYTE output = triangle_duty[TR.timer < 2 ? 8 : (TR.sequencer + i) & 0x1F];

		if (output != TR.output) {
			ch->output = output;
			ch->steps = i;
			ch->change = ch->at + ((i - 1) * ch->period);
			return;
		}
	}
}
INLINE static void start_triangle(_channel *ch) {
	ch->at = free_ticks(TR.frequency) + 1;
	ch->period = (WORD)(TR.timer + 1);
	ch->volume = TR.length.value && TR.linear.value;
	plan_triangle(ch);
}
static void finish_triangle(_channel *ch, const int n) {
	if (ch->at <= n) {
		const int steps = ((n - ch->at) / ch->period) + 1;

		if (ch->volume) {
			TR.sequencer = (TR.sequencer + steps) & 0x1F;
		}
		ch->at += steps * ch->period;
	}
	TR.frequency = ch->at - n;
}

/* Takes the steps at once; only the output waits for its tick. */
static void plan_noise(_channel *ch, const int n) {
	const int tap = NS.mode ? 6 : 1;
	unsigned int shift = NS.shift;

	ch->change = SCHED_NEVER;
	while (ch->at <= n) {
		const int at = ch->at;
		int output;

		shift = ((shift >> 1) | (((shift ^ (shift >> tap)) & 1) << 14)) & 0x7FFF;
		output = (shift & 1) ? 0 : ch->volume;
		ch->at += ch->period;
		NS.volume = ch->volume;
		if (output != NS.output) {
			ch->output = (SWORD)output;
			ch->change = at;
			break;
		}
	}
	NS.shift = shift;
}
static void plan_dmc(_channel *ch, const int n) {
	ch->change = SCHED_NEVER;
	while (ch->at <= n) {
		const int at = ch->at;

		if (!DMC.silence) {
			if (!(DMC.shift & 0x01)) {
				if (DMC.counter > 1) {
					DMC.counter -= 2;
				}
			} else if (DMC.counter < 126) {
				DMC.counter += 2;
			}
		}
		DMC.shift >>= 1;
		if (!(--DMC.counter_out)) {
			DMC.counter_out = 8;
			if (!DMC.empty) {
				DMC.shift = DMC.buffer;
				DMC.empty = TRUE;
				DMC.silence = FALSE;
			} else {
				DMC.silence = TRUE;
			}
		}
		ch->at += ch->period;
		if ((DMC.counter & 0x7F) != DMC.output) {
			ch->output = DMC.counter & 0x7F;
			ch->change = at;
			return;
		}
	}
}

/* n ticks without a step of the frame sequencer and without a DMC fetch */
static void run_channels(const int n) {
	_channel s1, s2, tr, ns, dmc;
	int now = 0;

	start_square(&S1, &s1);
	start_square(&S2, &s2);
	start_triangle(&tr);
	ns.at = free_ticks(NS.frequency) + 1;
	ns.period = noise_timer[apu.type][NS.timer];
	ns.volume = volume_of(&NS.envelope, &NS.length);
	plan_noise(&ns, n);
	dmc.at = free_ticks(DMC.frequency) + 1;
	dmc.period = dmc_rate[apu.type][DMC.rate_index];
	plan_dmc(&dmc, n);

	while (TRUE) {
		int next = apu.clocked ? 1 : SCHED_NEVER;

		next = s1.change < next ? s1.change : next;
		next = s2.change < next ? s2.change : next;
		next = tr.change < next ? tr.change : next;
		next = ns.change < next ? ns.change : next;
		next = dmc.change < next ? dmc.change : next;
		if (next > n) {
			break;
		}
		if (s1.change == next) {
			change_square(&S1, &s1);
		}
		if (s2.change == next) {
			change_square(&S2, &s2);
		}
		if (tr.change == next) {
			TR.sequencer = (TR.sequencer + tr.steps) & 0x1F;
			TR.output = tr.output;
			tr.at = next + tr.period;
			plan_triangle(&tr);
		}
		if (ns.change == next) {
			NS.output = ns.output;
			plan_noise(&ns, n);
		}
		if (dmc.change == next) {
			DMC.output = dmc.output;
			plan_dmc(&dmc, n);
		}
		apu.clocked = FALSE;
		punes_mixer_change(next - now);
		now = next;
	}

	finish_square(&S1, &s1, n);
	finish_square(&S2, &s2, n);
	finish_triangle(&tr, n);
	NS.frequency = ns.at - n;
	DMC.frequency = dmc.at - n;
	apu.cycles -= n;
	apu.length_clocked = FALSE;
	punes_mixer_skip(n - now, n);
}
/* the two squares of the MMC5, as in run_channels() */
static void run_mmc5(const int n) {
	_channel s3, s4;
	int now = 0;

	start_square(&m005.snd.S3, &s3);
	start_square(&m005.snd.S4, &s4);
	while (TRUE) {
		int next = m005.snd.clocked ? 1 : SCHED_NEVER;

		next = s3.change < next ? s3.change : next;
		next = s4.change < next ? s4.change : next;
		if (next > n) {
			break;
		}
		if (s3.change == next) {
			change_square(&m005.snd.S3, &s3);
		}
		if (s4.change == next) {
			change_square(&m005.snd.S4, &s4);
		}
		m005.snd.clocked = FALSE;
		punes_mixer_extra_change(next - now);
		now = next;
	}
	finish_square(&m005.snd.S3, &s3, n);
	finish_square(&m005.snd.S4, &s4, n);
	punes_mixer_extra_skip(n - now);
}
void apu_run(int n, BYTE *hwtick) {
	while (n > 0) {
		int run = 0;

		if (!r4017.jitter.delay && !r4017.reset_frame_delay && !(DMC.empty && DMC.remain)) {
			run = free_ticks((WORD)apu.cycles);
			run = n < run ? n : run;
			if (DMC.remain) {
				const int fetch = ticks_to_fetch() - 1;

				run = fetch < run ? fetch : run;
			}
		}
		if (run) {
			run_channels(run);
			if (extcl_apu_tick == extcl_apu_tick_005) {
				run_mmc5(run);
			} else {
				punes_mixer_extra_run(run);
			}
			n -= run;
		} else {
			apu_tick(hwtick);
			n--;
		}
	}
}
int apu_next_event(void) {
	int next = SCHED_NEVER;

	if (r4017.jitter.delay || r4017.reset_frame_delay || (DMC.empty && DMC.remain)) {
		return (1);
	}
	if ((apu.mode == APU_60HZ) && !(r4017.value & 0x40)) {
		next = free_ticks((WORD)apu.cycles) + 1;
	}
	if (DMC.remain) {
		const int fetch = ticks_to_fetch();

		next = fetch < next ? fetch : next;
	}
	return (next);
}
