/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PUNES_MIXER_H_
#define PUNES_MIXER_H_

#include "common.h"
#include <stdio.h>
#include "audio/snd.h"

extern uint32_t punes_apu_ticks;

/* ring_wait != NULL: the VRC7 runs in punes_audio_work() (split) */
BYTE punes_mixer_init(void (*ring_wait)(void));
/* Core 0: TRUE if the write went to the ring */
BYTE punes_mixer_vrc7_write(uint32_t reg, uint8_t value);
extern uint32_t punes_ring_waits;
void punes_mixer_quit(void);
void punes_mixer_tick(void);
/* The APU channels changed in the n-th tick after the last change or punes_mixer_skip(). */
void punes_mixer_change(int n);
/* n ticks without a change, at the end of a run of "total" ticks */
void punes_mixer_skip(int n, int total);
/* the expansion audio for a run of n ticks */
void punes_mixer_extra_run(int n);
void punes_mixer_extra_change(int n);
void punes_mixer_extra_skip(int n);
/* The output of the extra chip changes without telling the mixer. */
BYTE punes_mixer_every_cycle(void);
void punes_mixer_mapper_ready(void);
void punes_mixer_end_frame(void);
BYTE punes_mixer_save(BYTE mode, BYTE slot, FILE *fp);

/* Integer versions of the puNES formulas. tests/test_mixer.c compares them with the originals. */

/* out * gain of one expansion channel; gain10 is the puNES gain times 10 */
INLINE static int punes_ext_gain(int out, int gain10) {
	return (out * (4369 * gain10));
}
/* sum of punes_ext_gain() values -> amplitude */
INLINE static int punes_ext_scale(int sum) {
	return (sum / 1000);
}
/* one N163 channel: out * 2.5 / (8 - start) */
INLINE static int punes_n163_channel(int out, int channels) {
	return ((out * 5) / (2 * channels));
}
/* sample * 1.4, saturated */
INLINE static SWORD punes_pre_amp(int sample) {
	const int v = (sample * 7) / 5;

	return ((SWORD)(v > 32767 ? 32767 : v < -32768 ? -32768 : v));
}

#endif /* PUNES_MIXER_H_ */
