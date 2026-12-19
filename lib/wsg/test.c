// lib/wsg/test.c -- the smoke test of lib/wsg. A copy of MAME 0.288's
// namco.cpp, written out here as MAME has it (its three devices' write
// and read handlers, sound_stream_update, and sound_stream::update's rule
// of which samples an update makes), is fed random register streams with
// random times, sound enables, stream updates, wave RAM writes and
// register 5 reads. Each of the four chips (the 3-voice, the 15XX, the
// CUS30 in mono and in stereo) has to give the same samples three ways:
// MAME's copy, wsg_tick a tick at a time, and wsg_run's sums over runs of
// random length. Then the register decoding, the write timing, the queue
// and the cart's samples are checked on their own. Exits 1 on a failure.
//
//   cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Ilib lib/wsg/test.c -o /tmp/wsgtest && /tmp/wsgtest
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wsg/wsg.c"

static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(void) {
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (uint32_t)(rng >> 16);
}
static uint32_t below(uint32_t n) { return n ? rnd() % n : 0; }

// ---- MAME's namco.cpp, as it is ----------------------------------------------------------
typedef struct {
	uint32_t frequency, counter;
	int32_t volume[4];
	int32_t noise_sw, noise_state, noise_seed;
	uint32_t noise_counter;
	int32_t noise_hold;
	uint16_t waveform_select;
} channel_t;

typedef struct {
	int type, voices, f_fracbits;
	bool stereo;
	int32_t mix_res;
	uint8_t soundregs[64];
	uint8_t data[256];                  // m_data: the PROM, or the CUS30's wave RAM
	bool sound_enable;
	channel_t ch[8];
	uint64_t write_sample;              // the stream's next sample
	int32_t *out[2];                    // the samples made, as integers over MIX_RES
	uint64_t cap;
} mame_t;

static void mame_init(mame_t *m, int type, uint32_t clock, const uint8_t *prom, bool stereo, uint64_t cap) {
	memset(m, 0, sizeof *m);
	m->type = type;
	m->voices = type == WSG_3VOICE ? 3 : 8;
	m->mix_res = 128 * m->voices;
	m->stereo = stereo;
	int clock_multiple;
	int32_t c = (int32_t)clock;
	for (clock_multiple = 0; c < 192000; clock_multiple++) c *= 2;
	m->f_fracbits = clock_multiple + 15;
	if (prom) memcpy(m->data, prom, 256);
	m->sound_enable = true;
	for (int k = 0; k < 8; k++) m->ch[k].noise_seed = 1;
	m->cap = cap;
	m->out[0] = calloc(cap, sizeof(int32_t));
	m->out[1] = calloc(cap, sizeof(int32_t));
}

static int m_waveform_r(mame_t *m, uint16_t pos) {
	if (m->type == WSG_CUS30) return ((m->data[(pos >> 1) & 0xff] >> ((~pos & 1) << 2)) & 0x0f) - 8;
	return (m->data[pos & 0xff] & 0x0f) - 8;
}

static uint32_t m_update_one(mame_t *m, int base, int n, int output, uint16_t select, int volume, uint32_t counter, uint32_t freq) {
	select <<= 5;
	for (int i = 0; i < n; i++) {
		const int waveform = m_waveform_r(m, (uint16_t)(select + ((counter >> m->f_fracbits) & 0x1f)));
		m->out[output][base + i] += waveform * volume;
		counter += freq;
	}
	return counter;
}

static void m_stream_update(mame_t *m, int base, int n) {
	if (!m->sound_enable) return;
	for (int k = 0; k < m->voices; k++) {
		channel_t *voice = &m->ch[k];
		if (m->type != WSG_CUS30) {
			const int v = voice->volume[0];
			if (v) voice->counter = m_update_one(m, base, n, 0, voice->waveform_select, v, voice->counter, voice->frequency);
			continue;
		}
		const int lv = voice->volume[0];
		const int rv = voice->volume[1];
		if (voice->noise_sw) {
			const int f = voice->frequency & 0xff;
			if (lv || rv) {
				const int hold_time = 1 << (m->f_fracbits - 16);
				int hold = voice->noise_hold;
				const uint32_t delta = (uint32_t)f << 4;
				uint32_t c = voice->noise_counter;
				const int16_t l_noise_data = (int16_t)(0x07 * (lv >> 1));
				const int16_t r_noise_data = (int16_t)(m->stereo ? (0x07 * (rv >> 1)) : 0);
				for (int i = 0; i < n; i++) {
					if (voice->noise_state) {
						m->out[0][base + i] += l_noise_data;
						if (m->stereo) m->out[1][base + i] += r_noise_data;
					} else {
						m->out[0][base + i] -= l_noise_data;
						if (m->stereo) m->out[1][base + i] -= r_noise_data;
					}
					if (hold) {
						hold--;
						continue;
					}
					hold = hold_time;
					c += delta;
					int cnt = (int)(c >> 12);
					c &= (1 << 12) - 1;
					for (; cnt > 0; cnt--) {
						if ((voice->noise_seed + 1) & 2) voice->noise_state ^= 1;
						if (voice->noise_seed & 1) voice->noise_seed ^= 0x28000;
						voice->noise_seed >>= 1;
					}
				}
				voice->noise_counter = c;
				voice->noise_hold = hold;
			}
		} else {
			uint32_t c = voice->counter;
			if (lv) c = m_update_one(m, base, n, 0, voice->waveform_select, lv, voice->counter, voice->frequency);
			if (rv && m->stereo) c = m_update_one(m, base, n, 1, voice->waveform_select, rv, voice->counter, voice->frequency);
			voice->counter = c;
		}
	}
}

// sound_stream::update at sample index `now` (WSG_TIME_ZERO: machine time zero)
static void m_update(mame_t *m, uint64_t now) {
	if (now == WSG_TIME_ZERO) return;
	int64_t samples_to_update = (int64_t)now - (int64_t)m->write_sample + 1;
	if (samples_to_update > 0) {
		if (m->write_sample + (uint64_t)samples_to_update > m->cap) {
			printf("model out of room\n");
			exit(1);
		}
		m_stream_update(m, (int)m->write_sample, (int)samples_to_update);
		m->write_sample += (uint64_t)samples_to_update;
	}
}

static void m_write(mame_t *m, uint64_t now, int offset, uint8_t data) {
	if (m->type == WSG_3VOICE) {            // pacman_sound_w
		int ch;
		data &= 0x0f;
		if (m->soundregs[offset] == data) return;
		m_update(m, now);
		m->soundregs[offset] = data;
		if (offset < 0x10) ch = (offset - 5) / 5;
		else if (offset == 0x10) ch = 0;
		else ch = (offset - 0x11) / 5;
		if ((unsigned)ch >= 3u) return;
		channel_t *voice = &m->ch[ch];
		switch (offset - ch * 5) {
		case 0x05:
			voice->waveform_select = data & 7;
			break;
		case 0x10: case 0x11: case 0x12: case 0x13: case 0x14:
			voice->frequency = (ch == 0) ? m->soundregs[0x10] : 0;
			voice->frequency += (uint32_t)(m->soundregs[ch * 5 + 0x11] << 4);
			voice->frequency += (uint32_t)(m->soundregs[ch * 5 + 0x12] << 8);
			voice->frequency += (uint32_t)(m->soundregs[ch * 5 + 0x13] << 12);
			voice->frequency += (uint32_t)(m->soundregs[ch * 5 + 0x14] << 16);
			break;
		case 0x15:
			voice->volume[0] = data;
			break;
		default:
			break;
		}
		return;
	}
	if (m->type == WSG_15XX) {              // namco_15xx_w
		if (m->soundregs[offset] == data) return;
		m_update(m, now);
		m->soundregs[offset] = data;
		const int ch = offset >> 3;
		channel_t *voice = &m->ch[ch];
		switch (offset & 7) {
		case 0x02:
			voice->counter &= (1u << m->f_fracbits) - 1;
			voice->counter |= (uint32_t)(data & 0x1f) << m->f_fracbits;
			break;
		case 0x03:
			voice->volume[0] = data & 0x0f;
			break;
		case 0x06:
			voice->waveform_select = (data >> 4) & 7;
			// fall through
		case 0x04:
		case 0x05:
			voice->frequency = m->soundregs[ch * 8 + 0x04];
			voice->frequency += (uint32_t)(m->soundregs[ch * 8 + 0x05] << 8);
			voice->frequency += (uint32_t)((m->soundregs[ch * 8 + 0x06] & 15) << 16);
			break;
		default:
			break;
		}
		return;
	}
	if (offset > 63) return;                // cus30_w
	if (m->soundregs[offset] == data) return;
	m_update(m, now);
	m->soundregs[offset] = data;
	const int ch = offset >> 3;
	channel_t *voice = &m->ch[ch];
	switch (offset & 7) {
	case 0x00:
		voice->volume[0] = data & 0x0f;
		break;
	case 0x01:
		voice->waveform_select = (data >> 4) & 15;
		// fall through
	case 0x02:
	case 0x03:
		voice->frequency = (uint32_t)((m->soundregs[ch * 8 + 0x01] & 15) << 16);
		voice->frequency += (uint32_t)(m->soundregs[ch * 8 + 0x02] << 8);
		voice->frequency += m->soundregs[ch * 8 + 0x03];
		break;
	case 0x04:
		voice->volume[1] = data & 0x0f;
		m->ch[(ch + 1) & 7].noise_sw = (data >> 7) & 1;
		break;
	default:
		break;
	}
}

static uint8_t m_read(mame_t *m, uint64_t now, int offset) {   // cus30_r
	if (offset < 0 || offset > 63) return 0;
	const int ch = offset >> 3;
	const int reg = offset & 7;
	if (ch < 8 && reg == 5) {
		m_update(m, now);
		return (uint8_t)((m->ch[ch].counter >> m->f_fracbits) & 0x1f);
	}
	return m->soundregs[offset];
}

// ---- the random streams ------------------------------------------------------------------
typedef struct {
	const char *name;
	int type;
	uint32_t clock;
	bool stereo;
} chip_t;

static wsg_t A, B;                      // A: wsg_run, B: wsg_tick
static mame_t M;
static uint64_t runs, run_ticks;

// a frequency for a voice: as often slow (a step at a time) as fast
static uint32_t rnd_freq(void) {
	switch (below(8)) {
	case 0: return 0;
	case 1: return rnd() & 0xfffff;
	default: return (rnd() & 0xfffff) >> below(20);
	}
}

// both chips and MAME's copy given the same thing
static void both_write(uint64_t now, int reg, uint8_t v) {
	wsg_write(&A, now, reg, v);
	wsg_write(&B, now, reg, v);
	m_write(&M, now, reg, v);
}

static void set_freq(const chip_t *c, uint64_t *t, int ch, uint32_t f) {
	if (c->type == WSG_3VOICE) {
		int base = ch * 5 + 0x11;
		if (ch == 0) both_write(*t, 0x10, (uint8_t)(f & 15));
		for (int i = 0; i < 4; i++) {
			*t += below(3);
			both_write(*t, base + i, (uint8_t)((f >> (4 + 4 * i)) & 15));
		}
	} else if (c->type == WSG_15XX) {
		both_write(*t, ch * 8 + 4, (uint8_t)f);
		*t += below(3);
		both_write(*t, ch * 8 + 5, (uint8_t)(f >> 8));
		*t += below(3);
		both_write(*t, ch * 8 + 6, (uint8_t)((A.regs[ch * 8 + 6] & 0xf0) | ((f >> 16) & 15)));
	} else {
		both_write(*t, ch * 8 + 3, (uint8_t)f);
		*t += below(3);
		both_write(*t, ch * 8 + 2, (uint8_t)(f >> 8));
		*t += below(3);
		both_write(*t, ch * 8 + 1, (uint8_t)((A.regs[ch * 8 + 1] & 0xf0) | ((f >> 16) & 15)));
	}
}

// make the sound as far as MAME's stream has made it, all three ways
static void catch_up(void) {
	CHECK(A.synced == M.write_sample && B.synced == M.write_sample, "synced %llu %llu, MAME's next sample %llu",
		(unsigned long long)A.synced, (unsigned long long)B.synced, (unsigned long long)M.write_sample);
	while (A.pos < A.synced) {
		uint64_t n = 1 + below(below(4) ? 64 : 4000);
		if (n > A.synced - A.pos) n = A.synced - A.pos;
		int32_t want[2] = {0, 0};
		for (uint64_t i = 0; i < n; i++) {
			int32_t s[2];
			wsg_tick(&B, s);
			uint64_t at = B.pos - 1;
			if (s[0] != M.out[0][at] || s[1] != M.out[1][at]) {
				CHECK(0, "wsg_tick at %llu: %d %d, MAME %d %d", (unsigned long long)at, (int)s[0], (int)s[1], (int)M.out[0][at], (int)M.out[1][at]);
				return;
			}
			want[0] += M.out[0][at];
			want[1] += M.out[1][at];
		}
		int32_t got[2];
		uint64_t from = A.pos;
		wsg_run(&A, (int)n, got);
		runs++;
		run_ticks += n;
		if (got[0] != want[0] || got[1] != want[1]) {
			CHECK(0, "wsg_run of %llu at %llu: %d %d, MAME %d %d", (unsigned long long)n, (unsigned long long)from, (int)got[0], (int)got[1], (int)want[0], (int)want[1]);
			return;
		}
	}
}

static void stream_test(const chip_t *c, uint64_t seed, uint64_t ticks) {
	rng = seed;
	uint8_t prom[256];
	for (int i = 0; i < 256; i++) prom[i] = (uint8_t)rnd();
	const uint8_t *p = c->type == WSG_CUS30 ? NULL : prom;
	wsg_init(&A, c->type, c->clock, p);
	wsg_init(&B, c->type, c->clock, p);
	wsg_set_stereo(&A, c->stereo);
	wsg_set_stereo(&B, c->stereo);
	mame_init(&M, c->type, c->clock, p, c->stereo, ticks + 100000);
	CHECK(A.rate == 192000 && A.fracbits == (c->clock == 96000 ? 16 : 18), "%s: rate %u, %d fraction bits", c->name, (unsigned)A.rate, A.fracbits);
	const int nregs = c->type == WSG_3VOICE ? 0x20 : 0x40;
	// writes at machine time zero: the first voices' settings, the wave RAM
	for (int i = 0; i < 12; i++) both_write(WSG_TIME_ZERO, (int)below((uint32_t)nregs), (uint8_t)rnd());
	if (c->type == WSG_CUS30)
		for (int i = 0; i < 256; i++) {
			uint8_t v = (uint8_t)rnd();
			wsg_wave_write(&A, i, v);
			wsg_wave_write(&B, i, v);
			M.data[i] = v;
		}
	uint64_t t = 0, next_50 = 3840;
	int reads = 0, reads_ok = 0;
	while (t < ticks) {
		t += below(4) ? below(40) : below(3000);
		if (t >= next_50) {                 // the sound manager's update, every 1/50 s
			wsg_update(&A, next_50);
			wsg_update(&B, next_50);
			m_update(&M, next_50);
			next_50 += 3840;
		}
		uint64_t now = t;
		if (below(16) == 0 && now > 50) now -= below(50);   // a CPU behind the last update
		int ch = (int)below((uint32_t)A.voices);
		switch (below(16)) {
		case 0: case 1: case 2: case 3:
			set_freq(c, &t, ch, rnd_freq());
			break;
		case 4: case 5: {                   // a volume, often 0
			uint8_t vol = below(3) ? (uint8_t)rnd() : 0;
			if (c->type == WSG_3VOICE) both_write(now, ch * 5 + 0x15, vol);
			else if (c->type == WSG_15XX) both_write(now, ch * 8 + 3, vol);
			else both_write(now, ch * 8 + (below(2) ? 0 : 4), (uint8_t)(vol & (below(4) ? 0x7f : 0xff)));
			break;
		}
		case 6:                             // a waveform
			if (c->type == WSG_3VOICE) both_write(now, ch * 5 + 5, (uint8_t)rnd());
			else if (c->type == WSG_15XX) both_write(now, ch * 8 + 6, (uint8_t)((rnd() & 0xf0) | (A.regs[ch * 8 + 6] & 15)));
			else both_write(now, ch * 8 + 1, (uint8_t)((rnd() & 0xf0) | (A.regs[ch * 8 + 1] & 15)));
			break;
		case 7:                             // any register, any value
			both_write(now, (int)below((uint32_t)nregs), (uint8_t)rnd());
			break;
		case 8:                             // the same value again: nothing happens, no update
			both_write(now, (int)below((uint32_t)nregs), A.regs[below((uint32_t)nregs)]);
			break;
		case 9:
			if (below(8) == 0) {
				bool on = !A.enable;
				wsg_enable(&A, on);
				wsg_enable(&B, on);
				M.sound_enable = on;
			}
			break;
		case 10:
			if (c->type == WSG_15XX) both_write(now, ch * 8 + 2, (uint8_t)rnd());   // the counter's top bits
			if (c->type == WSG_CUS30) {
				for (int k = (int)below(8); k >= 0; k--) {
					int a = (int)below(256);
					uint8_t v = (uint8_t)rnd();
					wsg_wave_write(&A, a, v);
					wsg_wave_write(&B, a, v);
					M.data[a] = v;
				}
			}
			break;
		case 11:
			if (c->type == WSG_CUS30 && below(4) == 0) {
				int reg = ch * 8 + 5;
				uint8_t a = wsg_read(&A, now, reg), b = wsg_read(&B, now, reg), m = m_read(&M, now, reg);
				reads++;
				if (a == m && b == m) reads_ok++;
				else CHECK(0, "%s: register %02x read at %llu: %u %u, MAME %u", c->name, reg, (unsigned long long)now, a, b, m);
			}
			break;
		default:
			break;
		}
		if (A.qt - A.qh > WSG_QUEUE / 2 || below(64) == 0) catch_up();
		if (fails) return;
	}
	wsg_update(&A, t);
	wsg_update(&B, t);
	m_update(&M, t);
	catch_up();
	CHECK(A.late == 0 && A.dropped == 0 && B.late == 0 && B.dropped == 0, "%s: late %u, dropped %u", c->name, (unsigned)A.late, (unsigned)A.dropped);
	printf("%-12s seed %016llx: %llu ticks the same three ways, %d register 5 reads the same, the queue at most %u\n",
		c->name, (unsigned long long)seed, (unsigned long long)A.pos, reads_ok, (unsigned)A.queue_max);
	(void)reads;
	free(M.out[0]);
	free(M.out[1]);
}

// ---- the decoding, on its own ------------------------------------------------------------
static void decode_test(void) {
	static uint8_t prom[256];
	wsg_t *w = &A;
	int32_t s[2];
	// the 3-voice: nibbles (the high 4 bits of a write dropped), voice 0's 20 bits
	wsg_init(w, WSG_3VOICE, 96000, prom);
	const uint8_t f0[5] = {0xf3, 0x04, 0x25, 0x06, 0x07};
	for (int i = 0; i < 5; i++) wsg_write(w, WSG_TIME_ZERO, 0x10 + i, f0[i]);
	for (int i = 0; i < 4; i++) wsg_write(w, WSG_TIME_ZERO, 0x16 + i, (uint8_t)(i + 1));
	for (int i = 0; i < 4; i++) wsg_write(w, WSG_TIME_ZERO, 0x1b + i, (uint8_t)(8 + i));
	wsg_write(w, WSG_TIME_ZERO, 0x15, 0x3c);
	wsg_write(w, WSG_TIME_ZERO, 0x1a, 0x05);
	wsg_write(w, WSG_TIME_ZERO, 0x1f, 0x0f);
	wsg_write(w, WSG_TIME_ZERO, 0x05, 0x0e);
	wsg_write(w, WSG_TIME_ZERO, 0x0a, 0x03);
	wsg_write(w, WSG_TIME_ZERO, 0x0f, 0x0d);
	uint32_t q = w->qt;
	for (int r = 0; r < 0x10; r++)
		if (r != 5 && r != 10) wsg_write(w, WSG_TIME_ZERO, r, 9);   // these registers do nothing
	CHECK(w->qt == q + 1, "the 3-voice's other registers queued %u", (unsigned)(w->qt - q));   // 0x0f again
	wsg_run(w, 1, s);
	CHECK(w->v[0].freq == 0x76543, "3-voice voice 0 frequency %05x", (unsigned)w->v[0].freq);
	CHECK(w->v[1].freq == 0x43210, "3-voice voice 1 frequency %05x", (unsigned)w->v[1].freq);
	CHECK(w->v[2].freq == 0xba980, "3-voice voice 2 frequency %05x", (unsigned)w->v[2].freq);
	CHECK(w->v[0].vol[0] == 12 && w->v[1].vol[0] == 5 && w->v[2].vol[0] == 15, "3-voice volumes %d %d %d", w->v[0].vol[0], w->v[1].vol[0], w->v[2].vol[0]);
	CHECK(w->v[0].sel == 6 && w->v[1].sel == 3 && w->v[2].sel == 1, "3-voice waveforms %d %d %d", w->v[0].sel, w->v[1].sel, w->v[2].sel);
	CHECK(w->regs[0x10] == 3 && w->mix_res == 384, "3-voice register 0x10 %x", w->regs[0x10]);

	// the 15XX
	wsg_init(w, WSG_15XX, 24000, prom);
	wsg_write(w, WSG_TIME_ZERO, 0x0c, 0x12);
	wsg_write(w, WSG_TIME_ZERO, 0x0d, 0x34);
	wsg_write(w, WSG_TIME_ZERO, 0x0e, 0xa5);
	wsg_write(w, WSG_TIME_ZERO, 0x0b, 0xfc);
	wsg_write(w, WSG_TIME_ZERO, 0x0a, 0x3f);
	wsg_write(w, WSG_TIME_ZERO, 0x3e, 0x70);
	wsg_run(w, 1, s);
	CHECK(w->v[1].freq == 0x53412 && w->v[1].sel == 2 && w->v[1].vol[0] == 12, "15XX voice 1: %05x %d %d", (unsigned)w->v[1].freq, w->v[1].sel, w->v[1].vol[0]);
	CHECK(w->v[1].counter == (0x1fu << 18) + 0x53412, "15XX voice 1 counter %08x", (unsigned)w->v[1].counter);
	CHECK(w->v[7].sel == 7 && w->v[7].freq == 0, "15XX voice 7: %d %05x", w->v[7].sel, (unsigned)w->v[7].freq);
	CHECK(wsg_read(w, 0, 0x0e) == 0xa5 && w->mix_res == 1024, "15XX read");

	// the CUS30: left and right volumes, 16 waveforms, the noise switch on the next voice
	wsg_init(w, WSG_CUS30, 24000, NULL);
	wsg_set_stereo(w, true);
	wsg_write(w, WSG_TIME_ZERO, 0x08, 0xf9);
	wsg_write(w, WSG_TIME_ZERO, 0x09, 0xc7);
	wsg_write(w, WSG_TIME_ZERO, 0x0a, 0x65);
	wsg_write(w, WSG_TIME_ZERO, 0x0b, 0x43);
	wsg_write(w, WSG_TIME_ZERO, 0x0c, 0x0b);
	wsg_write(w, WSG_TIME_ZERO, 0x3c, 0x85);
	wsg_wave_write(w, 0xc0, 0x9f);
	wsg_run(w, 1, s);
	CHECK(w->v[1].vol[0] == 9 && w->v[1].vol[1] == 11 && w->v[1].sel == 12 && w->v[1].freq == 0x76543, "CUS30 voice 1: %d %d %d %05x",
		w->v[1].vol[0], w->v[1].vol[1], w->v[1].sel, (unsigned)w->v[1].freq);
	CHECK(w->v[2].noise_sw == 0 && w->v[7].vol[1] == 5 && w->v[0].noise_sw == 1, "CUS30 noise switches");
	CHECK(w->wave[12][0] == 9 - 8 && w->wave[12][1] == 15 - 8, "CUS30 wave RAM: %d %d", w->wave[12][0], w->wave[12][1]);
	// the noise: voice 0 at frequency 0xff steps every 5 ticks (a hold of 4), each step
	// one shift (0xff << 4 each, 4,096 a shift), from the seed 1
	wsg_write(w, 100, 0x03, 0xff);
	wsg_write(w, 100, 0x00, 0x0f);
	wsg_run(w, 1000, s);
	CHECK(w->v[0].noise_state == 0 || w->v[0].noise_state == 1, "noise state");
	wsg_t ref;
	memcpy(&ref, w, sizeof ref);
	for (int i = 0; i < 1000; i++) wsg_tick(&ref, s);
	int32_t s2[2];
	wsg_run(w, 1000, s2);
	CHECK(ref.v[0].noise_seed == w->v[0].noise_seed && ref.v[0].noise_hold == w->v[0].noise_hold && ref.v[0].noise_counter == w->v[0].noise_counter,
		"noise: tick %x %d %x, run %x %d %x", (unsigned)ref.v[0].noise_seed, (int)ref.v[0].noise_hold, (unsigned)ref.v[0].noise_counter,
		(unsigned)w->v[0].noise_seed, (int)w->v[0].noise_hold, (unsigned)w->v[0].noise_counter);
}

// ---- when writes take effect -------------------------------------------------------------
static void timing_test(void) {
	static uint8_t prom[256];
	for (int i = 0; i < 256; i++) prom[i] = (uint8_t)(i & 15);   // waveform 0: steps 0..15, 0..15
	wsg_t *w = &A;
	int32_t s[2];
	wsg_init(w, WSG_15XX, 24000, prom);
	// at time zero a write sounds from tick 0
	wsg_write(w, WSG_TIME_ZERO, 0x03, 15);
	CHECK(w->synced == 0, "time zero moved the stream to %llu", (unsigned long long)w->synced);
	wsg_run(w, 1, s);
	CHECK(s[0] == (0 - 8) * 15, "tick 0: %d", (int)s[0]);
	// a write at tick 100 sounds from tick 101 (MAME makes ticks 0-100 first)
	wsg_write(w, 100, 0x02, 3);
	CHECK(w->synced == 101, "synced %llu", (unsigned long long)w->synced);
	wsg_run(w, 100, s);
	CHECK(s[0] == 100 * (0 - 8) * 15, "ticks 1-100: %d", (int)s[0]);
	wsg_run(w, 1, s);
	CHECK(s[0] == (3 - 8) * 15, "tick 101: %d", (int)s[0]);
	// a write of the value there already: no update
	wsg_write(w, 500, 0x02, 3);
	CHECK(w->synced == 101, "the same value moved the stream to %llu", (unsigned long long)w->synced);
	// a CPU behind the last update: the write sounds from the stream's next tick
	wsg_write(w, 300, 0x02, 4);
	wsg_write(w, 200, 0x02, 5);
	CHECK(w->synced == 301 && w->q[(w->qt - 1) & QMASK].from == 301, "behind: synced %llu", (unsigned long long)w->synced);
	// the enable reaches back to the last update
	wsg_enable(w, false);
	CHECK(w->q[(w->qt - 1) & QMASK].from == 301, "enable from %u", (unsigned)w->q[(w->qt - 1) & QMASK].from);
	wsg_update(w, 999);
	wsg_enable(w, true);
	CHECK(w->q[(w->qt - 1) & QMASK].from == 1000, "enable from %u", (unsigned)w->q[(w->qt - 1) & QMASK].from);
	wsg_run(w, 301 - 102, s);
	wsg_run(w, 1000 - 301, s);
	CHECK(s[0] == 0, "disabled: %d", (int)s[0]);
	wsg_run(w, 1, s);
	CHECK(s[0] == (5 - 8) * 15, "enabled again: %d", (int)s[0]);
	CHECK(w->late == 0 && w->dropped == 0, "late %u dropped %u", (unsigned)w->late, (unsigned)w->dropped);
	// made past the last update, a later enable is late
	wsg_run(w, 100, s);
	wsg_enable(w, false);
	wsg_run(w, 1, s);
	CHECK(w->late == 1, "late %u", (unsigned)w->late);
	// a full queue makes its oldest write early
	wsg_init(w, WSG_15XX, 24000, prom);
	for (int i = 0; i < WSG_QUEUE + 10; i++) wsg_write(w, (uint64_t)i * 10, 0x03, (uint8_t)(i & 1 ? 5 : 6));
	CHECK(w->dropped == 10 && w->queue_max == WSG_QUEUE, "dropped %u, queue %u", (unsigned)w->dropped, (unsigned)w->queue_max);
}

// ---- the cart's samples ------------------------------------------------------------------
static void pcm_test(void) {
	static uint8_t prom[256];
	for (int i = 0; i < 256; i++) prom[i] = 15;   // every step +7
	wsg_t *w = &A;
	wsg_pcm_t p;
	// Mappy's lists: 100 samples in 60,236 console cycles
	const uint64_t num = 192000ull * 60236, den = 100ull * 3579545;
	const float fs = (float)100 * 3579545u / 60236;
	wsg_init(w, WSG_15XX, 24000, prom);
	wsg_write(w, WSG_TIME_ZERO, 0x03, 8);
	wsg_pcm_init(&p, num, den, fs, 15.0f);
	static int16_t out[60000];
	wsg_pcm(w, &p, 2000.0f * 64.0f, out, 60000);
	CHECK(w->pos == 60000ull * num / den, "60,000 samples took %llu ticks, not %llu", (unsigned long long)w->pos, (unsigned long long)(60000ull * num / den));
	// a steady level (7 * 8 / 1024 = 0.0547) starts at its full size and is gone in a few seconds
	CHECK(abs(out[0] - (int)lrintf(7000.0f * p.hp_a)) <= 1, "first sample %d", out[0]);
	CHECK(abs(out[59999]) <= 1, "last sample %d", out[59999]);
	// clamped
	wsg_pcm_init(&p, num, den, fs, 15.0f);
	wsg_init(w, WSG_15XX, 24000, prom);
	wsg_write(w, WSG_TIME_ZERO, 0x03, 15);
	wsg_pcm(w, &p, 2000.0f * 64.0f * 100, out, 10);
	CHECK(out[0] == 32767, "clamped: %d", out[0]);
}

int main(void) {
	static const chip_t chips[] = {
		{"3-voice", WSG_3VOICE, 96000, false},
		{"15XX", WSG_15XX, 24000, false},
		{"CUS30", WSG_CUS30, 24000, false},
		{"CUS30 stereo", WSG_CUS30, 24000, true},
	};
	for (int i = 0; i < 4; i++)
		for (int k = 0; k < 2 && !fails; k++) stream_test(&chips[i], 0x1234567ull * (uint64_t)(i * 2 + k + 1), 600000);
	printf("%llu runs of wsg_run, %.1f ticks each on average\n", (unsigned long long)runs, (double)run_ticks / (double)(runs ? runs : 1));
	decode_test();
	timing_test();
	pcm_test();
	if (fails) {
		printf("%d FAILED\n", fails);
		return 1;
	}
	printf("lib/wsg: all passed\n");
	return 0;
}
