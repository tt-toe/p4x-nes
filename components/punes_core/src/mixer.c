/* p4x-nes: puNES core for the CoreP4X.
 * Based on puNES, Copyright (C) 2010-2024 Fabio Cavallo (aka FHorse).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* Replaces audio/blipbuf.c. */

#include <string.h>
#include "punes_mixer.h"
#include "punes_internal.h"
#include "mappers.h"
#include "mappers/VRC7_snd.h"
#include "apu.h"
#include "audio/blip_buf.h"
#include "info.h"
#include "save_slot.h"
#include "mappers/wave_file_interface.h"

enum mixer_misc {
	MIXER_BUFFER = PUNES_SAMPLE_RATE / 10,
	MIXER_FRAME_MAX = (PUNES_SAMPLE_RATE / 60) + 64,
	/* CPU cycles per output sample */
	MIXER_PERIOD = PUNES_APU_CLOCK / PUNES_SAMPLE_RATE
};

typedef struct _mixer_group {
	int time;   /* clock time of the next delta */
	int amp;    /* current amplitude in the delta buffer */
	int period;
} _mixer_group;

static struct _mixer {
	_mixer_group ptnd;
	_mixer_group extra;
	DBWORD counter;
} mixer;

static blip_buffer_t *wave;
static SWORD (*extra_output)(void);
/* set by the chip when its output changed; NULL = sampled every MIXER_PERIOD cycles */
static BYTE *extra_clocked;

uint32_t punes_apu_ticks;

/*
 * VRC7 on the other core (split). Core 0 only logs the register writes and the frame ends, with the
 * tick in the frame, to a ring. punes_audio_work() replays them on Core 1 with the same steps as
 * punes_mixer_extra_run(), into a blip buffer of its own; punes_audio_mix() adds that frame to the
 * output of the main buffer. Only the rounding of the two buffers differs from one buffer.
 */
enum { V7_WRITE0, V7_WRITE1, V7_RATE, V7_FRAME, V7_RING = 1024, V7_FRAMES = 8 };
typedef struct {
	uint16_t tick;
	uint8_t kind;
	uint8_t value;
	int32_t arg;
} _v7_event;
static _v7_event v7_ring[V7_RING];
static uint32_t v7_head, v7_tail;
static void (*v7_wait)(void);
static BYTE v7_split;
static uint32_t frame_seq; /* frames ended since boot; never reset, 0 means none */
uint32_t punes_ring_waits;
/* Core 1 only */
static struct {
	_mixer_group group;
	DBWORD counter;
	blip_buffer_t *wave;
} v7;
static struct {
	uint32_t seq;
	int count;
	SWORD pcm[MIXER_FRAME_MAX];
} v7_out[V7_FRAMES];

/* 95.52 / (8128 / i + 100) * 500 and 163.67 / (24329 / i + 100) * 500, truncated */
static SWORD pulse_table[32];
static SWORD tnd_table[203];

/* Core 0 */
static void v7_push(uint8_t kind, uint8_t value, uint16_t tick, int32_t arg) {
	const uint32_t head = v7_head;

	while ((head - __atomic_load_n(&v7_tail, __ATOMIC_ACQUIRE)) >= V7_RING) {
		punes_ring_waits++;
		if (v7_wait) {
			v7_wait();
		}
	}
	v7_ring[head % V7_RING].tick = tick;
	v7_ring[head % V7_RING].kind = kind;
	v7_ring[head % V7_RING].value = value;
	v7_ring[head % V7_RING].arg = arg;
	__atomic_store_n(&v7_head, head + 1, __ATOMIC_RELEASE);
}
static SWORD out_mmc5(void) {
	return ((SWORD)punes_ext_scale(
		punes_ext_gain(m005.snd.S3.output + m005.snd.S4.output, 100) +
		punes_ext_gain(m005.snd.pcm.output, 20)));
}
static SWORD out_n163(void) {
	int sum = 0;

	if (m019.snd.enabled) {
		for (int i = m019.snd.channel_start; i < 8; i++) {
			sum += punes_n163_channel(m019.snd.output[i], 8 - m019.snd.channel_start);
		}
	}
	return ((SWORD)punes_ext_scale(punes_ext_gain((SWORD)sum, 10)));
}
static SWORD out_fme7(void) {
	return ((SWORD)punes_ext_scale(punes_ext_gain(
		fme7.snd.square[0].output + fme7.snd.square[1].output + fme7.snd.square[2].output, 50)));
}
static SWORD out_vrc6(void) {
	return ((SWORD)punes_ext_scale(
		punes_ext_gain(vrc6.S3.output + vrc6.S4.output, 50) +
		punes_ext_gain(vrc6.saw.output, 7)));
}
static SWORD out_vrc7(void) {
	return ((SWORD)(opll_calc() * 4));
}
static SWORD out_dripgame(void) {
	return ((SWORD)punes_ext_scale(punes_ext_gain(m284.channel[0].out + m284.channel[1].out, 10)));
}
static SWORD out_003(void) {
	return ((SWORD)punes_ext_scale(punes_ext_gain(m003.snd.out, 10)));
}
static SWORD out_018(void) {
	return ((SWORD)punes_ext_scale(punes_ext_gain(m018.snd.out, 10)));
}
static SWORD out_072(void) {
	return ((SWORD)punes_ext_scale(punes_ext_gain(m072.snd.out, 10)));
}
static SWORD out_086(void) {
	return ((SWORD)punes_ext_scale(punes_ext_gain(m086.snd.out, 10)));
}
static SWORD out_266(void) {
	return ((SWORD)punes_ext_scale(punes_ext_gain(m266.snd.out, 10)));
}
static SWORD out_518(void) {
	return ((SWORD)punes_ext_scale(punes_ext_gain(m518.dac.out, 80)));
}

BYTE punes_mixer_init(void (*ring_wait)(void)) {
	punes_mixer_quit();
	memset(&mixer, 0x00, sizeof(mixer));

	/* double is used only here, once per ROM */
	for (int i = 1; i < (int)LENGTH(pulse_table); i++) {
		pulse_table[i] = (SWORD)((95.52 / (8128.0 / (double)i + 100.0)) * 500);
	}
	for (int i = 1; i < (int)LENGTH(tnd_table); i++) {
		tnd_table[i] = (SWORD)((163.67 / (24329.0 / (double)i + 100.0)) * 500);
	}

	wave = blip_new(MIXER_BUFFER);
	if (!wave) {
		return (EXIT_ERROR);
	}
	blip_set_rates(wave, PUNES_APU_CLOCK, PUNES_SAMPLE_RATE);

	extra_output = NULL;
	extra_clocked = NULL;

	switch (info.mapper.id) {
		case 3:
			extra_output = out_003;
			break;
		case 5:
			extra_output = out_mmc5;
			extra_clocked = &m005.snd.clocked;
			break;
		case 18:
			extra_output = out_018;
			break;
		case 19:
			extra_output = out_n163;
			break;
		case 24:
		case 26:
			extra_output = out_vrc6;
			extra_clocked = &vrc6.clocked;
			break;
		case 69:
			extra_output = out_fme7;
			extra_clocked = &fme7.clocked;
			break;
		case 72:
		case 92:
			extra_output = out_072;
			break;
		case 85:
			extra_output = out_vrc7;
			break;
		case 86:
			extra_output = out_086;
			break;
		case 266:
			extra_output = out_266;
			break;
		case 284:
			extra_output = out_dripgame;
			break;
		case 518:
			extra_output = out_518;
			break;
		default:
			break;
	}
	/* nes_apu is idle here: the caller drained the ring */
	v7_wait = ring_wait;
	v7_split = ring_wait && (extra_output == out_vrc7);
	if (v7_split) {
		extra_output = NULL;
		memset(&v7.group, 0x00, sizeof(v7.group));
		v7.counter = 0;
		v7.wave = blip_new(MIXER_BUFFER);
		if (!v7.wave) {
			return (EXIT_ERROR);
		}
		blip_set_rates(v7.wave, PUNES_APU_CLOCK, PUNES_SAMPLE_RATE);
	}
	return (EXIT_OK);
}
void punes_mixer_quit(void) {
	blip_delete(wave);
	wave = NULL;
	blip_delete(v7.wave);
	v7.wave = NULL;
	v7_split = FALSE;
	extra_output = NULL;
	extra_clocked = NULL;
}

INLINE static void mixer_update_in(blip_buffer_t *buffer, _mixer_group *group, SWORD output, int restart) {
	const int delta = output - group->amp;

	group->time += group->period;
	group->amp = output;
	if (delta) {
		blip_add_delta(buffer, (unsigned)group->time, delta);
	}
	group->period = restart;
}
#define mixer_update(group, output, restart) mixer_update_in(wave, group, output, restart)
INLINE static SWORD ptnd_output(void) {
	/* 43 = (65536 / 15) / 100 */
	return ((SWORD)((pulse_table[S1.output + S2.output] +
		tnd_table[(TR.output * 3) + (NS.output * 2) + DMC.output]) * 43));
}
INLINE static void extra_tick(void) {
	if (extra_clocked) {
		if (*extra_clocked) {
			(*extra_clocked) = FALSE;
			mixer_update(&mixer.extra, extra_output(), 1);
		} else {
			mixer.extra.period++;
		}
	} else if (++mixer.extra.period == MIXER_PERIOD) {
		mixer_update(&mixer.extra, extra_output(), 0);
	}
}
void punes_mixer_tick(void) {
	if (!wave) {
		return;
	}
	if (apu.clocked) {
		apu.clocked = FALSE;
		mixer_update(&mixer.ptnd, ptnd_output(), 1);
	} else {
		mixer.ptnd.period++;
	}
	if (extra_output) {
		extra_tick();
	}
	mixer.counter++;
}
void punes_mixer_change(int n) {
	if (wave) {
		mixer.ptnd.period += n - 1;
		mixer_update(&mixer.ptnd, ptnd_output(), 1);
	}
}
void punes_mixer_skip(int n, int total) {
	punes_apu_ticks += total;
	mixer.ptnd.period += n;
	mixer.counter += total;
}
/* Ticks in which the chip only counts down. */
static int extra_idle(const int n) {
	int idle = 0;

	if (!extra_clocked || *extra_clocked) {
		return (0);
	}
	if (extra_output == out_vrc6) {
		const int s3 = (WORD)(vrc6.S3.timer - 1), s4 = (WORD)(vrc6.S4.timer - 1), saw = (WORD)(vrc6.saw.timer - 1);

		idle = s3 < s4 ? s3 : s4;
		idle = saw < idle ? saw : idle;
		idle = n < idle ? n : idle;
		vrc6.S3.timer -= idle;
		vrc6.S4.timer -= idle;
		vrc6.saw.timer -= idle;
	} else if (extra_output == out_fme7) {
		idle = n;
		for (int i = 0; i < 3; i++) {
			const int timer = (WORD)(fme7.snd.square[i].timer - 1);

			idle = timer < idle ? timer : idle;
		}
		for (int i = 0; i < 3; i++) {
			fme7.snd.square[i].timer -= idle;
		}
	}
	return (idle);
}
void punes_mixer_extra_change(int n) {
	if (wave) {
		mixer.extra.period += n - 1;
		mixer_update(&mixer.extra, extra_output(), 1);
	}
}
void punes_mixer_extra_skip(int n) {
	mixer.extra.period += n;
}
void punes_mixer_extra_run(int n) {
	if (!extcl_apu_tick && !extra_output) {
		return;
	}
	if ((extcl_apu_tick == extcl_apu_tick_VRC7) && (extra_output == out_vrc7) && wave && !extra_clocked) {
		/* The VRC7 calculates a sample every 36 cycles and the mixer reads it every MIXER_PERIOD
		 * cycles. The cycles in between only count. */
		while (n > 0) {
			int idle = opll_quiet_cycles();
			const int sample = MIXER_PERIOD - 1 - (int)mixer.extra.period;

			idle = sample < idle ? sample : idle;
			idle = n < idle ? n : idle;
			if (idle > 0) {
				opll_pass(idle);
				mixer.extra.period += idle;
				n -= idle;
			} else {
				extcl_apu_tick_VRC7();
				extra_tick();
				n--;
			}
		}
		return;
	}
	if (extra_output && wave) {
		while (n > 0) {
			const int idle = extra_idle(n);

			if (idle) {
				mixer.extra.period += idle;
				n -= idle;
			} else {
				if (extcl_apu_tick) {
					extcl_apu_tick();
				}
				extra_tick();
				n--;
			}
		}
		return;
	}
	for (; n > 0; n--) {
		if (extcl_apu_tick) {
			extcl_apu_tick();
		}
		if (extra_output && wave) {
			extra_tick();
		}
	}
}
/* Called after the mapper has started. The speech of these boards plays sounds that were decoded
 * from the ROM, or WAV files, which this port does not load. Without any, the output is always 0:
 * leaving it out lets these mappers use the fast APU path instead of the cycle-by-cycle one. */
void punes_mixer_mapper_ready(void) {
	if (v7_split) {
		extcl_apu_tick = NULL; /* Core 1 runs the chip */
	}
	if (((extra_output == out_003) || (extra_output == out_018) || (extra_output == out_072)) && !wavefiles_count()) {
		extra_output = NULL;
	}
}
BYTE punes_mixer_every_cycle(void) {
	return ((extra_output != NULL) && (extra_clocked == NULL) && (extra_output != out_vrc7) &&
		(extra_output != out_n163));
}
void punes_mixer_end_frame(void) {
	if (!wave) {
		return;
	}
	mixer.ptnd.time -= (int)mixer.counter;
	if (extra_output) {
		mixer.extra.time -= (int)mixer.counter;
	}
	/* The caller did not fetch the previous frames: drop them. */
	if (blip_samples_avail(wave) > (MIXER_BUFFER - MIXER_FRAME_MAX)) {
		SWORD drop[64];

		while (blip_read_samples(wave, drop, LENGTH(drop), 0) == (int)LENGTH(drop)) {}
	}
	blip_end_frame(wave, mixer.counter);
	if (v7_split) {
		v7_push(V7_FRAME, 0, (uint16_t)mixer.counter, (int32_t)(frame_seq + 1));
	}
	frame_seq++;
	mixer.counter = 0;
}
void punes_audio_set_rate_ppm(int ppm) {
	ppm = ppm > 1000 ? 1000 : ppm < -1000 ? -1000 : ppm;
	if (wave) {
		blip_set_rates(wave, PUNES_APU_CLOCK, PUNES_SAMPLE_RATE * (1.0 + (ppm * 1e-6)));
		if (v7_split) {
			v7_push(V7_RATE, 0, 0, ppm);
		}
	}
}
size_t punes_audio_render(int16_t *pcm, size_t max_samples) {
	int count = 0;

	if (!wave) {
		return (0);
	}
	count = blip_read_samples(wave, pcm, (int)max_samples, 0);
	if (!v7_split) {
		for (int i = 0; i < count; i++) {
			pcm[i] = punes_pre_amp(pcm[i]);
		}
	}
	return ((size_t)count);
}
uint32_t punes_audio_frame(void) {
	return (v7_split ? frame_seq : 0);
}
/* the steps of punes_mixer_extra_run() for the VRC7, on Core 1 */
static void v7_run(int n) {
	v7.counter += n;
	while (n > 0) {
		int idle = opll_quiet_cycles();
		const int sample = MIXER_PERIOD - 1 - (int)v7.group.period;

		idle = sample < idle ? sample : idle;
		idle = n < idle ? n : idle;
		if (idle > 0) {
			opll_pass(idle);
			v7.group.period += idle;
			n -= idle;
		} else {
			opll_update();
			if (++v7.group.period == MIXER_PERIOD) {
				mixer_update_in(v7.wave, &v7.group, out_vrc7(), 0);
			}
			n--;
		}
	}
}
void punes_audio_work(void) {
	uint32_t tail = v7_tail;
	uint32_t head = __atomic_load_n(&v7_head, __ATOMIC_ACQUIRE);

	while (tail != head) {
		const _v7_event e = v7_ring[tail % V7_RING];

		switch (e.kind) {
			case V7_WRITE0:
			case V7_WRITE1:
				v7_run((int)e.tick - (int)v7.counter);
				opll_write_now(e.kind - V7_WRITE0, e.value);
				break;
			case V7_RATE:
				blip_set_rates(v7.wave, PUNES_APU_CLOCK, PUNES_SAMPLE_RATE * (1.0 + (e.arg * 1e-6)));
				break;
			default: {
				const uint32_t seq = (uint32_t)e.arg;

				v7_run((int)e.tick - (int)v7.counter);
				v7.group.time -= (int)v7.counter;
				blip_end_frame(v7.wave, v7.counter);
				v7.counter = 0;
				v7_out[seq % V7_FRAMES].count = blip_read_samples(v7.wave, v7_out[seq % V7_FRAMES].pcm, MIXER_FRAME_MAX, 0);
				v7_out[seq % V7_FRAMES].seq = seq;
				break;
			}
		}
		__atomic_store_n(&v7_tail, ++tail, __ATOMIC_RELEASE);
		if (tail == head) {
			head = __atomic_load_n(&v7_head, __ATOMIC_ACQUIRE);
		}
	}
}
size_t punes_audio_mix(int16_t *pcm, size_t count, uint32_t frame) {
	size_t extra = 0;

	if (!frame) {
		return (count);
	}
	punes_audio_work();
	if (v7_out[frame % V7_FRAMES].seq == frame) {
		extra = (size_t)v7_out[frame % V7_FRAMES].count;
	}
	for (size_t i = 0; i < count; i++) {
		int sample = pcm[i] + (i < extra ? v7_out[frame % V7_FRAMES].pcm[i] : 0);

		sample = sample > 32767 ? 32767 : sample < -32768 ? -32768 : sample;
		pcm[i] = punes_pre_amp(sample);
	}
	return (extra);
}
uint32_t punes_audio_ring_waits(void) {
	return (punes_ring_waits);
}
bool punes_audio_idle(void) {
	return (__atomic_load_n(&v7_tail, __ATOMIC_ACQUIRE) == v7_head);
}
BYTE punes_mixer_vrc7_write(uint32_t reg, uint8_t value) {
	if (!v7_split) {
		return (FALSE);
	}
	v7_push((uint8_t)(V7_WRITE0 + (reg & 1)), value, (uint16_t)mixer.counter, 0);
	return (TRUE);
}
BYTE punes_mixer_save(BYTE mode, BYTE slot, FILE *fp) {
	if (wave) {
		unsigned int size = 0;
		void *raw = blip_raw(wave, &size);

		save_slot_ele(mode, slot, mixer);
		save_slot_mem(mode, slot, raw, size, FALSE);
		/* the ring is empty here */
		if (v7_split) {
			raw = blip_raw(v7.wave, &size);
			save_slot_ele(mode, slot, v7.group);
			save_slot_ele(mode, slot, v7.counter);
			save_slot_mem(mode, slot, raw, size, FALSE);
		}
	}
	return (EXIT_OK);
}
