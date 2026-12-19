// license:BSD-3-Clause
// copyright-holders:Nicola Salmoria, Aaron Giles
//
// wsg.h -- Namco's wavetable sound chips as MAME 0.288 makes them
// (src/devices/sound/namco.cpp), in C for the cart:
//
//   WSG_3VOICE   namco_wsg_device: three voices, 4-bit registers (Pac-Man,
//                Galaga, Dig Dug, Bosconian and the rest of that family)
//   WSG_15XX     namco_15xx_device: the 15XX, eight voices (Mappy, Dig Dug
//                II, The Tower of Druaga, Super Pac-Man)
//   WSG_CUS30    namco_cus30_device: the CUS30, eight voices, its own wave
//                RAM, a noise mode, mono or stereo (Rolling Thunder and the
//                rest of System 86, System 1)
//
// Each voice plays a 32-step 4-bit waveform at a 20-bit frequency, added
// to a counter every tick of the chip's stream (192 kHz for the usual
// clocks). The waveforms come from the sound PROM (3-voice, 15XX) or the
// CUS30's wave RAM. MAME's output is the sum of (step - 8) * volume over
// the voices, over MIX_RES (384 for three voices, 1024 for eight); this
// keeps the integer sum, exactly.
//
// The board hands each write over as it happens, with MAME's time for it
// as a tick (`now`, below); the write is queued and takes effect from the
// tick MAME's would. The sound is made from the queue later, a run of
// ticks at a time:
//
//   wsg_run(w, n, sums)    the sum over the next n ticks, a waveform step
//                          at a time where a voice is slow enough (the
//                          cart's way)
//   wsg_tick(w, sums)      one tick, MAME's loop as it is (the tests')
//
// Both give exactly what MAME's stream has. README.md has the details,
// and LICENSE MAME's license.
//
//   #include "wsg/wsg.h"                // wsg.c built with the plugin, or included from one .c file
#ifndef WSG_H
#define WSG_H

#include <stdbool.h>
#include <stdint.h>

enum { WSG_3VOICE, WSG_15XX, WSG_CUS30 };

// `now` for a write at machine time zero (MAME makes no samples first then)
#define WSG_TIME_ZERO UINT64_MAX

#ifndef WSG_QUEUE
#define WSG_QUEUE 512                   // writes waiting to be made into sound (a power of 2)
#endif

typedef struct {
	uint32_t freq, counter;             // MAME's frequency and counter
	uint32_t noise_seed, noise_counter; // the CUS30's noise
	int32_t noise_hold;
	uint8_t vol[2];                     // volume[0] (left, or the only one) and volume[1] (the CUS30's right)
	uint8_t sel;                        // waveform_select
	uint8_t noise_sw, noise_state;
} wsg_voice_t;

typedef struct {
	uint32_t from;                      // the first tick it sounds in (its low 32 bits: compared as a difference)
	uint8_t kind, reg, val;
} wsg_ev_t;

typedef struct wsg {
	uint8_t type, voices, fracbits;
	bool stereo;                        // the CUS30's set_stereo
	uint32_t rate;                      // ticks a second: MAME's stream rate (the clock doubled to 192 kHz or more)
	uint32_t mix_res;                   // MAME's MIX_RES: an output's sum over this is MAME's sample
	// as written so far (MAME's m_soundregs, wave RAM and m_sound_enable)
	uint8_t regs[64];
	uint8_t ram[256];                   // the PROM, or the CUS30's wave RAM (the board reads it here)
	bool enable;
	uint64_t synced;                    // MAME's stream: the first tick its last update didn't make
	uint32_t front[8], front_rate[8];   // the CUS30's counters at `synced`, and their ticks' steps
	// what the sound is made from: as the queue's writes up to `pos` leave it
	bool enabled;
	uint8_t areg[64], aram[256];
	int8_t wave[16][32];                // each waveform's steps, less 8
	wsg_voice_t v[8];
	uint64_t pos;                       // the next tick to make
	wsg_ev_t q[WSG_QUEUE];
	uint32_t qh, qt;                    // taken from qh, put at qt
	uint32_t queue_max;                 // the most ever waiting
	uint32_t dropped;                   // writes made early because the queue was full (should stay 0)
	uint32_t late;                      // writes made late because the sound was made past their tick (should stay 0)
} wsg_t;

// ---- power on ----------------------------------------------------------------------------
// type: WSG_3VOICE, WSG_15XX or WSG_CUS30; clock: the chip's clock in Hz
// (MAME's device clock: Galaga 96,000, Mappy and Rolling Thunder 24,000);
// prom: the 256-byte sound PROM (3-voice and 15XX; NULL for the CUS30).
// MAME's device_start: every voice 0, the sound enabled.
void wsg_init(wsg_t *w, int type, uint32_t clock, const uint8_t *prom);
// the CUS30's set_stereo(true): a second output from each voice's volume[1]
void wsg_set_stereo(wsg_t *w, bool on);

// ---- the board's side, in MAME's order --------------------------------------------------
// now: MAME's sample index at the write, floor(machine time x w->rate)
// from power on, or WSG_TIME_ZERO at time zero. With lib/sched:
//   now = sched_now() == 0 && sched_epoch() == 0 ? WSG_TIME_ZERO : sched_ticks(sched_now() + delay, w->rate)
// with delay the write's place in its instruction, if the CPU core charges
// an instruction at its start (lib/m6809: its wofs, README.md).
//
// A register write (pacman_sound_w, namco_15xx_w, cus30_w): reg 0-0x1f
// (3-voice: only the value's low 4 bits count) or 0-0x3f. As MAME's, a
// write of the value already there does nothing; any other brings the
// stream up to now first (w->synced = now + 1), so it sounds from the
// tick after now.
void wsg_write(wsg_t *w, uint64_t now, int reg, uint8_t v);
// the CUS30's wave RAM (its map's 0x000-0x0ff): plain RAM, so no update
// first, and the samples MAME has still to make use it: it sounds from
// w->synced, MAME's last update
void wsg_wave_write(wsg_t *w, int offset, uint8_t v);
// sound_enable_w: no update first either, so it acts from w->synced too
// (the 3-voice's and the 15XX's, on a 74LS259 latch, whose reset clears it)
void wsg_enable(wsg_t *w, bool on);
// any other update of MAME's stream: the sound manager's, every 1/50 s.
// Only the enable and the wave RAM care. For them to act where MAME's do,
// make no sound past w->synced (README.md); one made later than its tick
// is counted in w->late.
void wsg_update(wsg_t *w, uint64_t now);
// a read: the register as written, except the CUS30's register 5 of a
// voice, which brings the stream up to now and gives the voice's waveform
// position then (namco_cus30_device::cus30_r; Baraduke reads it)
uint8_t wsg_read(wsg_t *w, uint64_t now, int reg);

// ---- the sound ---------------------------------------------------------------------------
// The next n ticks, each output summed over them (sums[0] the mono or left
// output, sums[1] the CUS30's right in stereo, else 0), the queue's writes
// made at their ticks. MAME's sample is sum / mix_res. n up to 2^20 (the
// sums stay well inside 32 bits). wsg_tick is one tick the way MAME's
// sound_stream_update runs, from the PROM or wave RAM's bytes, for the
// tests.
void wsg_run(wsg_t *w, int n, int32_t sums[2]);
void wsg_tick(wsg_t *w, int32_t sums[2]);

// ---- the cart's samples ------------------------------------------------------------------
// The lists' samples from the chip: each the mean of the ticks it spans
// (a bin, ticks_num / ticks_den ticks a sample, kept as a whole part and a
// remainder so nothing drifts), less a slow high-pass (the resting level
// off), times gain, as int16 clamped to +-32767. With the cart's DAC, 64
// is a level: gain = MAME's route gain x the DAC levels for MAME's 1.0 x
// 64. fs is the samples' rate, for the high-pass (hp_hz, 15 Hz is usual).
typedef struct {
	uint32_t q;                         // whole ticks a sample
	uint64_t r, den, rem;               // and the remainder, over den
	float hp_a, hp_x, hp_y;
} wsg_pcm_t;
void wsg_pcm_init(wsg_pcm_t *p, uint64_t ticks_num, uint64_t ticks_den, float fs, float hp_hz);
int wsg_pcm_ticks(wsg_pcm_t *p);                // the next sample's ticks
// one sample from MAME's value x (the mix of the board's sounds, in MAME's units)
int16_t wsg_pcm_out(wsg_pcm_t *p, float x, float gain);
// n samples of the chip alone: every output into one mono speaker, as a
// route of ALL_OUTPUTS does (halve gain for two speakers, left and right)
void wsg_pcm(wsg_t *w, wsg_pcm_t *p, float gain, int16_t *out, int n);

#endif
