/* p4x-nes: replacement for the puNES desktop header of the same name.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PUNES_MEM_H_
#define PUNES_MEM_H_

#include <stddef.h>
#include "punes_core.h"

/* Blocks up to this size go to internal SRAM. AGENTS.md 4.4 */
#if defined (ESP_PLATFORM)
#include <sdkconfig.h>
#endif
#if defined (CONFIG_CACHE_L2_CACHE_256KB) || defined (CONFIG_CACHE_L2_CACHE_512KB)
/* Layout B */
#define PUNES_FAST_WRAM (8 * 1024)
#define PUNES_FAST_CHR (32 * 1024)
#else
/* Layout A */
#define PUNES_FAST_WRAM (32 * 1024)
#define PUNES_FAST_CHR (64 * 1024)
#endif

#if defined (__cplusplus)
extern "C" {
#endif

/* All of them go through punes_host_t. punes_alloc() returns zeroed memory. */
void *punes_alloc(size_t size, int kind);
void punes_free(void *ptr);
/* Grows a block. The new part is zeroed. The old block is released only on success. */
void *punes_grow(void *ptr, size_t old_size, size_t new_size, int kind);

#if defined (__cplusplus)
}
#endif

#endif /* PUNES_MEM_H_ */
