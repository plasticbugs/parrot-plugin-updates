// license:BSD-3-Clause
// copyright-holders:Brad Oliver, Eric Smith, Juergen Buchmueller
//
// pokey.h -- Atari's POKEY (C012294) as MAME 0.288's pokey_device
// (src/devices/sound/pokey.cpp) runs it: the four channels with their
// clocks, joins, high-pass filters and polynomial noise, two-tone, the
// timers' IRQs, the pots and ALLPOT, the keyboard scan, the serial port,
// RANDOM, and the output through an RC low-pass (MAME's RC_LOWPASS, as
// Asteroids Deluxe, Major Havoc and Star Wars have it). README.md says
// where it came from, how it was proven, and how its sound goes out
// through the cart.
//
// MAME runs a POKEY as a device of its own on the scheduler, a clock at a
// time, so a board on lib/sched gives it a place there:
//
//   SCHED_RUN(d, n)   pokey_run(&pk, n)     (sched_cpu(d, clock, 1, 1))
//   SCHED_ABORT(d)    pokey_abort(&pk)
//   SCHED_DONE(d)     pokey_done(&pk)
//
// and hands it MAME's synchronize: pk.sync = a function that calls
// sched_synchronize(cb, (what << 16) | param), where cb calls
// pokey_synced(&pk, param >> 16, param & 0xffff). A CPU's write goes
// through it (pokey_write), as MAME's does, and so do the pots and the
// timers' IRQs. A read (pokey_read) synchronizes too, but answers at once,
// from where the POKEY has got to: RANDOM depends on where the timeslices
// fall, as in MAME.
//
// Without a scheduler (pk.sync NULL) writes act at once.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// what a synchronize is for (pokey_synced's `what`)
enum { POKEY_SYNC_NONE, POKEY_SYNC_WRITE, POKEY_SYNC_POT, POKEY_SYNC_IRQST,
       POKEY_SYNC_SEROUT_READY, POKEY_SYNC_SEROUT_COMPLETE, POKEY_SYNC_SEROUT_BIT, POKEY_SYNC_SERIN_READY };

// the registers' offsets
enum { POKEY_AUDF1, POKEY_AUDC1, POKEY_AUDF2, POKEY_AUDC2, POKEY_AUDF3, POKEY_AUDC3, POKEY_AUDF4, POKEY_AUDC4,
       POKEY_AUDCTL, POKEY_STIMER, POKEY_SKREST, POKEY_POTGO, POKEY_SEROUT = 13, POKEY_IRQEN, POKEY_SKCTL };
enum { POKEY_POT0, POKEY_ALLPOT = 8, POKEY_KBCODE, POKEY_RANDOM, POKEY_SERIN = 13, POKEY_IRQST, POKEY_SKSTAT };

typedef struct pokey pokey_t;

typedef struct {
    uint8_t intmask, audf, audc;
    int32_t borrow_cnt, counter;
    uint8_t output, filter_sample;
} pokey_chan_t;

struct pokey {
    pokey_chan_t ch[4];
    uint32_t out_raw;               // the four volumes, a nibble each, as they sound now
    bool old_raw_inval;
    int32_t clock_cnt[3];
    uint32_t p4, p5, p9, p17;       // the polynomials' places
    uint32_t l17;                   // poly17[p17] (MAME keeps the whole table)
    uint8_t potx[8], audctl, allpot, kbcode, serin, serout, irqst, irqen, skstat, skctl;
    uint8_t pot_counter, kbd_cnt, kbd_latch, kbd_state;
    uint16_t serin_shift, serout_shift;
    bool ser_iclk, ser_oclk, serout_full, sod_twotone;
    int32_t icount, slice;          // the running timeslice
    uint64_t clocks;                // clocks run since power on
    bool exact;                     // a step every clock, as MAME's loop (else the quiet ones at once)

    // the board's (NULL: not connected, as an unset devcb)
    void (*sync)(pokey_t *p, int what, int param);      // MAME's synchronize(cb, param)
    uint8_t (*pot_r)(pokey_t *p, int pot);              // for the pots in pot_mask
    uint8_t pot_mask;
    uint8_t (*allpot_r)(pokey_t *p);
    void (*irq_w)(pokey_t *p, int state);
    void (*sod_w)(pokey_t *p, int state);
    void (*oclk_w)(pokey_t *p, int state);
    uint8_t (*keyboard_r)(pokey_t *p, uint8_t k);
    // the output is about to change to raw: MAME's stream update. The
    // samples so far had the old out_raw; p->clocks is the clock now
    void (*out)(pokey_t *p, uint32_t raw);
    void *user;
};

// power on (device_start), then the reset (device_reset). The callbacks
// are set after pokey_init and before pokey_reset.
void pokey_init(pokey_t *p);
void pokey_reset(pokey_t *p);

// the scheduler's side: a timeslice of n clocks (returns the clocks run),
// abort_timeslice, the clocks run so far in it
int pokey_run(pokey_t *p, int n);
static inline void pokey_abort(pokey_t *p) {
    if (p->icount > 0) {
        p->slice -= p->icount;
        p->icount = 0;
    }
}
static inline int pokey_done(const pokey_t *p) { return p->slice - p->icount; }

// the CPU's side
uint8_t pokey_read(pokey_t *p, unsigned offset);
void pokey_write(pokey_t *p, unsigned offset, uint8_t data);
// a synchronize's callback: what pk.sync was asked for, now
void pokey_synced(pokey_t *p, int what, int param);
// the register write itself (write_internal), for a board that times
// writes its own way
void pokey_write_now(pokey_t *p, unsigned offset, uint8_t data);
// the serial input line (sid_w)
void pokey_sid_w(pokey_t *p, int state);

// ---- the output ----------------------------------------------------------------
// MAME's RC_LOWPASS (set_output_rc(r, c, v)): each clock, a sample
//   out += (v0 - out) * mult
// with v0 and mult from the four volumes' resistance. pokey_rc_init gives
// the 65,536 combinations' resistance (MAME's voltab) in doubles, as MAME
// has them, for a Mac test; pokey_rc_set the v0 and mult of one.
typedef struct {
    double r_pullup, cap, v_ref, clock_period;
    double out;                     // the filter's output now (m_out_filter)
    double v0, mult;                // for the raw now
    uint32_t raw;
} pokey_rc_t;
void pokey_rc_init(pokey_rc_t *rc, double r_pullup, double cap, double v_ref, uint32_t clock_hz);
double pokey_rc_rtot(uint32_t raw);                 // MAME's m_voltab[raw]
void pokey_rc_set(pokey_rc_t *rc, uint32_t raw);    // the raw from now on
static inline double pokey_rc_sample(pokey_rc_t *rc) { rc->out += (rc->v0 - rc->out) * rc->mult; return rc->out; }
// n samples at once with the raw held: the mean of them, and out after them
// (the same filter, closed form: for the cart's bins)
double pokey_rc_mean(pokey_rc_t *rc, uint32_t n);

// The same filter in float, for the cart (the M33's FPU has no doubles):
// the mean of n clocks' output with the raw held, for the DAC's bins
// (README.md "Through the DAC"). Within a few parts in a million of the
// double one.
typedef struct {
    float r_pullup, cap, v_ref, clock_period;
    float g[16];                    // a channel's conductance at each volume
    float out, v0, rate, one_a;     // the output, where it heads, -ln(1 - mult), 1 - e^-rate
    uint32_t raw;
} pokey_rcf_t;
void pokey_rcf_init(pokey_rcf_t *rc, float r_pullup, float cap, float v_ref, uint32_t clock_hz);
void pokey_rcf_set(pokey_rcf_t *rc, uint32_t raw);
float pokey_rcf_mean(pokey_rcf_t *rc, uint32_t n);

// For a PSG: each channel as a tone (README.md "Through the PSG")
typedef struct {
    double hz;                      // the square's frequency (0: none)
    uint8_t vol;                    // 0-15
    uint8_t kind;                   // 0 silent, 1 pure tone, 2 noise (poly), 3 volume only (a DAC level)
} pokey_voice_t;
void pokey_voices(const pokey_t *p, uint32_t clock_hz, pokey_voice_t v[4]);
