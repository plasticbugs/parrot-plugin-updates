// license:BSD-3-Clause
// copyright-holders:Nicola Salmoria, Aaron Giles
//
// wsg.c -- Namco's wavetable sound chips (wsg.h): MAME 0.288's
// sound/namco.cpp in C, from the Parrot Cart Mappy plugin's copy of the
// 15XX (src/mpsnd.c). Build it as its own file, or include it from one .c
// file. LICENSE has MAME's license.
#include "wsg.h"

#include <math.h>
#include <string.h>

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#define WSG_HOT __attribute__((section(".time_critical.wsg")))
#else
#define WSG_HOT
#endif

_Static_assert((WSG_QUEUE & (WSG_QUEUE - 1)) == 0, "WSG_QUEUE must be a power of 2");
#define QMASK ((uint32_t)WSG_QUEUE - 1)

#define INTERNAL_RATE 192000u           // namco.cpp's INTERNAL_RATE

enum { EV_REG, EV_WAVE, EV_ENABLE };

// ---- the waveforms -----------------------------------------------------------------------
// one byte of the PROM or wave RAM into the table the sums use: the
// 3-voice and the 15XX use a byte's low 4 bits as a step (8 waveforms of
// 32 bytes), the CUS30 both halves, high first (16 of 16 bytes)
static void wave_byte(wsg_t *w, int a) {
	uint8_t b = w->aram[a];
	if (w->type == WSG_CUS30) {
		w->wave[a >> 4][(a & 15) * 2] = (int8_t)((b >> 4) - 8);
		w->wave[a >> 4][(a & 15) * 2 + 1] = (int8_t)((b & 15) - 8);
	} else {
		w->wave[a >> 5][a & 31] = (int8_t)((b & 15) - 8);
	}
}

// ---- power on ----------------------------------------------------------------------------
void wsg_init(wsg_t *w, int type, uint32_t clock, const uint8_t *prom) {
	memset(w, 0, sizeof *w);
	w->type = (uint8_t)type;
	w->voices = type == WSG_3VOICE ? 3 : 8;
	w->mix_res = 128u * w->voices;
	// device_clock_changed: the clock doubled up to the internal rate
	uint32_t c = clock ? clock : 1;
	int mult = 0;
	while (c < INTERNAL_RATE) {
		c *= 2;
		mult++;
	}
	w->rate = c;
	w->fracbits = (uint8_t)(mult + 15);
	if (prom && type != WSG_CUS30) memcpy(w->ram, prom, sizeof w->ram);
	memcpy(w->aram, w->ram, sizeof w->aram);
	for (int a = 0; a < 256; a++) wave_byte(w, a);
	// device_start: sound on, every voice 0 (and the noise generators at 1)
	w->enable = w->enabled = true;
	for (int k = 0; k < 8; k++) w->v[k].noise_seed = 1;
}

void wsg_set_stereo(wsg_t *w, bool on) { w->stereo = on; }

// ---- the queue ---------------------------------------------------------------------------
// a write made into the state the sound is made from (MAME's handlers'
// "recompute the voice parameters")
static void apply(wsg_t *w, const wsg_ev_t *e) {
	if (e->kind == EV_ENABLE) {
		w->enabled = e->val != 0;
		return;
	}
	if (e->kind == EV_WAVE) {
		w->aram[e->reg] = e->val;
		wave_byte(w, e->reg);
		return;
	}
	const int r = e->reg;
	const uint8_t d = e->val;
	uint8_t *R = w->areg;
	R[r] = d;
	if (w->type == WSG_3VOICE) {               // pacman_sound_w (d is 4 bits already)
		int ch;
		if (r < 0x10) ch = (r - 5) / 5;
		else if (r == 0x10) ch = 0;
		else ch = (r - 0x11) / 5;
		if (ch < 0 || ch >= 3) return;
		wsg_voice_t *v = &w->v[ch];
		switch (r - ch * 5) {
		case 0x05:
			v->sel = d & 7;
			break;
		case 0x10: case 0x11: case 0x12: case 0x13: case 0x14:
			v->freq = (ch == 0) ? R[0x10] : 0;
			v->freq += (uint32_t)R[ch * 5 + 0x11] << 4;
			v->freq += (uint32_t)R[ch * 5 + 0x12] << 8;
			v->freq += (uint32_t)R[ch * 5 + 0x13] << 12;
			v->freq += (uint32_t)R[ch * 5 + 0x14] << 16;
			break;
		case 0x15:
			v->vol[0] = d;
			break;
		default:
			break;
		}
		return;
	}
	const int ch = r >> 3;
	wsg_voice_t *v = &w->v[ch];
	if (w->type == WSG_15XX) {                 // namco_15xx_w
		switch (r & 7) {
		case 2:
			v->counter &= (1u << w->fracbits) - 1;
			v->counter |= (uint32_t)(d & 0x1f) << w->fracbits;
			break;
		case 3:
			v->vol[0] = d & 0x0f;
			break;
		case 6:
			v->sel = (d >> 4) & 7;
			// fall through
		case 4:
		case 5:
			v->freq = R[ch * 8 + 4] + ((uint32_t)R[ch * 8 + 5] << 8) + ((uint32_t)(R[ch * 8 + 6] & 15) << 16);
			break;
		default:
			break;
		}
		return;
	}
	switch (r & 7) {                           // cus30_w
	case 0:
		v->vol[0] = d & 0x0f;
		break;
	case 1:
		v->sel = (d >> 4) & 15;
		// fall through
	case 2:
	case 3:
		v->freq = ((uint32_t)(R[ch * 8 + 1] & 15) << 16) + ((uint32_t)R[ch * 8 + 2] << 8) + R[ch * 8 + 3];
		break;
	case 4:
		v->vol[1] = d & 0x0f;
		w->v[(ch + 1) & 7].noise_sw = (uint8_t)(d >> 7);
		break;
	default:
		break;
	}
}

static void push(wsg_t *w, uint32_t from, int kind, int reg, uint8_t val) {
	if (w->qt - w->qh >= WSG_QUEUE) {          // full: the oldest made now
		apply(w, &w->q[w->qh & QMASK]);
		w->qh++;
		w->dropped++;
	}
	wsg_ev_t *e = &w->q[w->qt & QMASK];
	e->from = from;
	e->kind = (uint8_t)kind;
	e->reg = (uint8_t)reg;
	e->val = val;
	w->qt++;
	if (w->qt - w->qh > w->queue_max) w->queue_max = w->qt - w->qh;
}

// the writes due by `pos`, made
static WSG_HOT void apply_due(wsg_t *w) {
	while (w->qh != w->qt) {
		const wsg_ev_t *e = &w->q[w->qh & QMASK];
		int32_t d = (int32_t)(e->from - (uint32_t)w->pos);
		if (d > 0) break;
		if (d < 0) w->late++;
		apply(w, e);
		w->qh++;
	}
}

// ---- the board's side --------------------------------------------------------------------
// the CUS30's counters at `synced`, for register 5: how far each moves a
// tick, from the registers and the enable as written (cus30's
// sound_stream_update: a wave voice that sounds; noise moves no counter)
static void front_rate(wsg_t *w, int ch) {
	const uint8_t *R = &w->regs[ch * 8];
	const int lv = R[0] & 15, rv = R[4] & 15;
	const bool noise = (w->regs[((ch + 7) & 7) * 8 + 4] >> 7) != 0;
	uint32_t f = ((uint32_t)(R[1] & 15) << 16) + ((uint32_t)R[2] << 8) + R[3];
	w->front_rate[ch] = (w->enable && !noise && (lv || (rv && w->stereo))) ? f : 0;
}

// MAME's stream brought up to now (sound_stream::update): every tick up to
// now made, none at time zero; returns the first tick still to make
static uint32_t sync_to(wsg_t *w, uint64_t now) {
	if (now != WSG_TIME_ZERO && now + 1 > w->synced) {
		if (w->type == WSG_CUS30) {
			uint32_t dt = (uint32_t)(now + 1 - w->synced);
			for (int k = 0; k < 8; k++) w->front[k] += w->front_rate[k] * dt;
		}
		w->synced = now + 1;
	}
	return (uint32_t)w->synced;
}

// the registers whose writes change the sound (MAME stores the others,
// and updates the stream for them too)
static bool reg_used(const wsg_t *w, int r) {
	if (w->type == WSG_3VOICE) return r >= 0x10 || r == 0x05 || r == 0x0a || r == 0x0f;
	if (w->type == WSG_15XX) return (r & 7) >= 2 && (r & 7) <= 6;
	return (r & 7) <= 4;
}

void wsg_write(wsg_t *w, uint64_t now, int reg, uint8_t v) {
	if (reg < 0 || reg >= (w->type == WSG_3VOICE ? 0x20 : 0x40)) return;
	if (w->type == WSG_3VOICE) v &= 0x0f;
	if (w->regs[reg] == v) return;
	uint32_t from = sync_to(w, now);
	w->regs[reg] = v;
	if (w->type == WSG_CUS30) {
		front_rate(w, reg >> 3);
		if ((reg & 7) == 4) front_rate(w, ((reg >> 3) + 1) & 7);
	}
	if (reg_used(w, reg)) push(w, from, EV_REG, reg, v);
}

void wsg_wave_write(wsg_t *w, int offset, uint8_t v) {
	if (w->type != WSG_CUS30 || offset < 0 || offset > 255 || w->ram[offset] == v) return;
	w->ram[offset] = v;
	push(w, (uint32_t)w->synced, EV_WAVE, offset, v);
}

void wsg_enable(wsg_t *w, bool on) {
	if (w->enable == on) return;
	w->enable = on;
	if (w->type == WSG_CUS30)
		for (int k = 0; k < 8; k++) front_rate(w, k);
	push(w, (uint32_t)w->synced, EV_ENABLE, 0, on);
}

void wsg_update(wsg_t *w, uint64_t now) { sync_to(w, now); }

uint8_t wsg_read(wsg_t *w, uint64_t now, int reg) {
	if (reg < 0 || reg >= (w->type == WSG_3VOICE ? 0x20 : 0x40)) return 0;
	if (w->type == WSG_CUS30 && (reg & 7) == 5) {
		sync_to(w, now);
		return (uint8_t)((w->front[reg >> 3] >> w->fracbits) & 0x1f);
	}
	return w->regs[reg];
}

// ---- the sound ---------------------------------------------------------------------------
// The sum of a voice's steps over n ticks, its counter moved on n ticks
// (namco_update_one without the volume). A voice that stays 4 or more
// ticks in each step is summed a step at a time: the ticks left in the
// step it's in are ceil((2^F - (c mod 2^F)) / f), each the same value.
// A faster one is summed a tick at a time. Both are exact. The counter
// wraps at 2^32, a whole number of waveforms (2^(F+5)), as MAME's does.
static WSG_HOT int32_t wave_sum(const int8_t *wv, uint32_t *pc, uint32_t f, int n, int F) {
	uint32_t c = *pc;
	int32_t s = 0;
	const uint32_t step = 1u << F;
	if (f == 0) {
		s = wv[(c >> F) & 31] * n;
	} else if (f > step / 4) {
		for (int i = 0; i < n; i++) {
			s += wv[(c >> F) & 31];
			c += f;
		}
	} else {
		const uint32_t mask = step - 1;
		uint32_t left = (uint32_t)n;
		while (left) {
			uint32_t k = (step - (c & mask) + f - 1) / f;
			if (k > left) k = left;
			s += wv[(c >> F) & 31] * (int32_t)k;
			c += k * f;
			left -= k;
		}
	}
	*pc = c;
	return s;
}

// A noise voice over n ticks (cus30's noise loop): the ticks it gave +1
// less the ticks it gave -1. Each tick gives the state as it is; a tick
// with no hold left steps the generator after it and starts the hold
// again, so the state holds hold_time + 1 ticks at a time.
static WSG_HOT int32_t noise_sum(wsg_voice_t *v, int n, int hold_time) {
	int32_t d = 0;
	int hold = v->noise_hold;
	uint32_t c = v->noise_counter;
	const uint32_t delta = (v->freq & 0xff) << 4;
	while (n > 0) {
		int k = hold + 1;
		if (k > n) {
			d += v->noise_state ? n : -n;
			hold -= n;
			break;
		}
		d += v->noise_state ? k : -k;
		n -= k;
		hold = hold_time;
		c += delta;
		int cnt = (int)(c >> 12);
		c &= (1u << 12) - 1;
		for (; cnt > 0; cnt--) {
			if ((v->noise_seed + 1) & 2) v->noise_state ^= 1;
			if (v->noise_seed & 1) v->noise_seed ^= 0x28000;
			v->noise_seed >>= 1;
		}
	}
	v->noise_counter = c;
	v->noise_hold = hold;
	return d;
}

// n ticks with no write in them (sound_stream_update)
static WSG_HOT void render(wsg_t *w, int n, int32_t *s0, int32_t *s1) {
	if (!w->enabled) return;
	const int F = w->fracbits;
	if (w->type != WSG_CUS30) {
		for (int k = 0; k < w->voices; k++) {
			wsg_voice_t *v = &w->v[k];
			if (!v->vol[0]) continue;
			*s0 += wave_sum(w->wave[v->sel], &v->counter, v->freq, n, F) * v->vol[0];
		}
		return;
	}
	const int hold_time = F >= 16 ? 1 << (F - 16) : 0;
	for (int k = 0; k < 8; k++) {
		wsg_voice_t *v = &w->v[k];
		const int lv = v->vol[0], rv = v->vol[1];
		if (v->noise_sw) {
			if (lv || rv) {
				int32_t d = noise_sum(v, n, hold_time);
				*s0 += 7 * (lv >> 1) * d;
				if (w->stereo) *s1 += 7 * (rv >> 1) * d;
			}
		} else if (lv || (rv && w->stereo)) {
			int32_t s = wave_sum(w->wave[v->sel], &v->counter, v->freq, n, F);
			*s0 += s * lv;
			if (w->stereo) *s1 += s * rv;
		}
	}
}

WSG_HOT void wsg_run(wsg_t *w, int n, int32_t sums[2]) {
	int32_t s0 = 0, s1 = 0;
	while (n > 0) {
		apply_due(w);
		int k = n;
		if (w->qh != w->qt) {
			int32_t d = (int32_t)(w->q[w->qh & QMASK].from - (uint32_t)w->pos);
			if (d < k) k = d;
		}
		render(w, k, &s0, &s1);
		w->pos += (uint64_t)k;
		n -= k;
	}
	sums[0] = s0;
	sums[1] = s1;
}

// MAME's waveform_r, from the PROM or wave RAM's bytes
static int waveform_r(const wsg_t *w, unsigned pos) {
	if (w->type == WSG_CUS30) return ((w->aram[(pos >> 1) & 0xff] >> ((~pos & 1) << 2)) & 0x0f) - 8;
	return (w->aram[pos & 0xff] & 0x0f) - 8;
}

// One tick as MAME's sound_stream_update makes it, for the tests
void wsg_tick(wsg_t *w, int32_t sums[2]) {
	sums[0] = sums[1] = 0;
	apply_due(w);
	w->pos++;
	if (!w->enabled) return;
	const int F = w->fracbits;
	for (int k = 0; k < w->voices; k++) {
		wsg_voice_t *v = &w->v[k];
		const int lv = v->vol[0], rv = v->vol[1];
		const unsigned base = (unsigned)v->sel << 5;
		if (w->type != WSG_CUS30) {
			if (lv) {
				sums[0] += waveform_r(w, base + ((v->counter >> F) & 0x1f)) * lv;
				v->counter += v->freq;
			}
			continue;
		}
		if (v->noise_sw) {
			if (lv || rv) {
				const int hold_time = F >= 16 ? 1 << (F - 16) : 0;
				const int l = 7 * (lv >> 1), r = w->stereo ? 7 * (rv >> 1) : 0;
				sums[0] += v->noise_state ? l : -l;
				if (w->stereo) sums[1] += v->noise_state ? r : -r;
				if (v->noise_hold) {
					v->noise_hold--;
					continue;
				}
				v->noise_hold = hold_time;
				v->noise_counter += (v->freq & 0xff) << 4;
				int cnt = (int)(v->noise_counter >> 12);
				v->noise_counter &= (1u << 12) - 1;
				for (; cnt > 0; cnt--) {
					if ((v->noise_seed + 1) & 2) v->noise_state ^= 1;
					if (v->noise_seed & 1) v->noise_seed ^= 0x28000;
					v->noise_seed >>= 1;
				}
			}
		} else {
			uint32_t c = v->counter;
			const int s = waveform_r(w, base + ((v->counter >> F) & 0x1f));
			if (lv) {
				sums[0] += s * lv;
				c = v->counter + v->freq;
			}
			if (rv && w->stereo) {
				sums[1] += s * rv;
				c = v->counter + v->freq;
			}
			v->counter = c;
		}
	}
}

// ---- the cart's samples ------------------------------------------------------------------
void wsg_pcm_init(wsg_pcm_t *p, uint64_t ticks_num, uint64_t ticks_den, float fs, float hp_hz) {
	p->q = (uint32_t)(ticks_num / ticks_den);
	p->r = ticks_num % ticks_den;
	p->den = ticks_den;
	p->rem = 0;
	p->hp_x = p->hp_y = 0;
	p->hp_a = expf(-2.0f * 3.14159265f * hp_hz / fs);
}

WSG_HOT int wsg_pcm_ticks(wsg_pcm_t *p) {
	int n = (int)p->q;
	p->rem += p->r;
	if (p->rem >= p->den) {
		p->rem -= p->den;
		n++;
	}
	return n;
}

WSG_HOT int16_t wsg_pcm_out(wsg_pcm_t *p, float x, float gain) {
	p->hp_y = p->hp_a * (p->hp_y + x - p->hp_x);
	p->hp_x = x;
	float v = p->hp_y * gain;
	if (v > 32767.0f) v = 32767.0f;
	if (v < -32767.0f) v = -32767.0f;
	return (int16_t)lrintf(v);
}

WSG_HOT void wsg_pcm(wsg_t *w, wsg_pcm_t *p, float gain, int16_t *out, int n) {
	const float scale = 1.0f / (float)w->mix_res;
	for (int i = 0; i < n; i++) {
		int t = wsg_pcm_ticks(p);
		int32_t s[2];
		wsg_run(w, t, s);
		float x = t ? (float)(s[0] + s[1]) * scale / (float)t : 0.0f;
		out[i] = wsg_pcm_out(p, x, gain);
	}
}
