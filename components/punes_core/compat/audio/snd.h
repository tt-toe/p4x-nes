/* p4x-nes: replacement for the puNES desktop header of the same name.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SND_H_
#define SND_H_

#include "common.h"

/* AGENTS.md 4.2: 22,050 Hz from 29,780.5 * 60 CPU cycles per second. */
#define PUNES_SAMPLE_RATE 22050
#define PUNES_APU_CLOCK 1786830

#define snd_reset_buffers() ((void)0)

#endif /* SND_H_ */
