// license:BSD-3-Clause
// copyright-holders:Couriersud
//
// ay8910.h -- the AY-3-8910 and the YM2149 as MAME 0.288's ay8910.cpp makes
// them: any number of chips, each an ay8910_t the board owns. README.md has
// the story, how a board feeds it and how it was proven.
//
// The CPU's reads and writes take effect at once on the registers, the
// ports and their callbacks, as in MAME. Each write that changes the sound
// is queued with the AY tick it is first heard at (the board works it out:
// with lib/sched, sched_ticks(sched_now(), c->rate) + 1). The sound is made
// from the queue later, in one of two ways:
//
//   ay8910_tick   one tick as MAME's loop makes it (for tests)
//   ay8910_run    each output's sum over n ticks, exactly what n ticks of
//                 ay8910_tick would add up to, in a few steps (for the cart)
//
// A chip has three outputs (A, B, C), or one with AY8910_SINGLE_OUTPUT
// (MAME's 3D table: the three tied together).
//
//   static ay8910_t ay;
//   ay8910_config_t cfg = { .clock = 1789772, .type = AY8910_AY, .flags = AY8910_LEGACY_OUTPUT };
//   ay8910_init(&ay, &cfg);
//   ay8910_address_w(&ay, d);                     // the CPU's writes and reads
//   ay8910_data_w(&ay, sched_ticks(sched_now(), ay.rate) + 1, d);
//   d = ay8910_data_r(&ay);
//   float sum[3] = {0, 0, 0};
//   ay8910_run(&ay, n, sum);                      // later: the next n ticks
#ifndef AY8910_H
#define AY8910_H

#include <stdint.h>

enum { AY8910_AY = 0, AY8910_YM = 1 };  // the chip: AY-3-8910 (PSG_TYPE_AY) or YM2149 (PSG_TYPE_YM)

// MAME's set_flags. A driver that doesn't call it has AY8910_LEGACY_OUTPUT.
#define AY8910_LEGACY_OUTPUT   0x01     // the levels normalized, as most drivers have them
#define AY8910_SINGLE_OUTPUT   0x02     // one output: the three tied together (MAME's 3D table)
#define AY8910_DISCRETE_OUTPUT 0x04     // (no effect in MAME 0.288: the levels unnormalized, as without LEGACY)
#define AY8910_RESISTOR_OUTPUT 0x08     // each output is the chip's resistance in ohms (an AY only)
#define YM2149_PIN26_LOW       0x10     // a YM2149 with its clock halved (the tick rate clock / 16)

#define AY8910_TABLE3D_N 4913           // floats in an AY's single-output table (17 states a channel, cubed)
#define AY8910_TABLE3D_SMALL_N 969      // floats in the small form: each set of 3 states once, in any order

// The small form of the single-output table is built in only with
// -DAY8910_SMALL_3D=1 (for ay8910.c and the board's files alike), so the
// default build is as it was. The structs are laid out the same either way.
#ifndef AY8910_SMALL_3D
#define AY8910_SMALL_3D 0
#endif
#define AY8910_QUEUE 128                // writes queued a chip, at most

typedef struct {
    uint32_t clock;                     // the chip's clock pin, Hz
    uint8_t type;                       // AY8910_AY or AY8910_YM
    uint8_t flags;                      // as above
    uint16_t res_load[3];               // set_resistors_load, ohms (0: MAME's 1000)
    // AY8910_SINGLE_OUTPUT on an AY: AY8910_TABLE3D_N floats for ay8910_init
    // to fill, shared by the chips with the same flags and res_load[0]. Without
    // one, each level is worked out when it is needed, in doubles (slower).
    float *table3d;
    void *user;                         // handed to the callbacks
    // port A (0) or B (1) written while it is an output, and 0xff when it
    // becomes an input (MAME's port_a/b_write_callback); may be NULL
    void (*port_w)(void *user, int port, uint8_t value);
    // a read of port A or B, output or not (port_a/b_read_callback); NULL
    // reads back what was last written or read
    uint8_t (*port_r)(void *user, int port);
    // With AY8910_SMALL_3D, instead of table3d, for a board short of RAM:
    // AY8910_TABLE3D_SMALL_N floats (3.9 KB, not 19.6). The three outputs
    // are alike, so the table keeps each set of three states once, in any
    // order: MAME's levels exactly, but for 8 entries at three loads, 1
    // float step off (README.md). Each level found costs a few cycles
    // more. Like table3d it can be shared, and table3d wins if both are
    // given. (An ay8910.c built without AY8910_SMALL_3D leaves it be: the
    // levels are then worked out each time, the same but slower.)
#if AY8910_SMALL_3D
    float *table3d_small;
#else
    float *table3d_small_needs_AY8910_SMALL_3D;
#endif
} ay8910_config_t;

typedef struct {
    uint32_t tick;                      // (its low 32 bits)
    uint8_t reg, value;                 // reg 0xff: a reset
} ay8910_ev_t;

typedef struct ay8910 {
    // ---- set by ay8910_init
    uint32_t rate;                      // ticks a second: clock / 8 (clock / 16 for a YM with pin 26 low)
    uint8_t type, flags, single;        // single: one output
    uint8_t env_mask, env_step;         // 0x0f and 2 for an AY, 0x1f and 1 for a YM
    uint8_t zero_is_off;                // an AY: volume 0 cuts the output off
    uint8_t mask_reads;                 // reads masked as an AY-3-8910's (clear it for an 8912 or 8913)
    // each output's level for a volume (MAME's m_vol_table) and for an
    // envelope volume (m_env_table). A board may put its own levels here
    // after ay8910_init (a voltage into its load, a conductance).
    float vol[3][16], env[3][32];
    float *table3d;                     // the single output's levels, or NULL
    double rl0, min3d, range3d;         // the single output's load, and its normalizing
    void *user;
    void (*port_w)(void *user, int port, uint8_t value);
    uint8_t (*port_r)(void *user, int port);

    // ---- the bus: the registers as the CPU sees them, at once
    uint8_t regs[16];
    uint8_t active, latch, last_enable;

    // ---- the sound, as made so far
    uint64_t tick;                      // the next tick to make
    uint8_t sregs[14];                  // the registers the sound has
    uint16_t tper[3];
    int32_t tcount[3];
    uint8_t tout[3], tvol[3];
    uint8_t enable, nper;               // register 7, register 6 & 0x1f
    uint8_t ncount, npre;
    uint32_t rng;
    uint32_t npend;                     // noise ticks not run yet (while nothing hears it)
    uint32_t eper;
    int32_t ecount;
    int8_t estep;
    uint8_t evol, ehold, ealt, eatt, eholding;

    // ---- the queue
    ay8910_ev_t q[AY8910_QUEUE];
    uint32_t qhead, qtail;
    uint32_t qmax;                      // the most ever queued
    uint32_t early;                     // writes made early because the queue was full

    float *table3d_small;               // AY8910_SMALL_3D: the single output's levels in the small form, or NULL
} ay8910_t;

// power on: the tables, then ay8910_reset at tick 0 (the port callbacks see it)
void ay8910_init(ay8910_t *c, const ay8910_config_t *cfg);

// device_reset at a tick. The bus resets at once (the latch, registers 0-13,
// the ports to inputs through port_w); the sound at the tick. MAME doesn't
// bring the stream up to date first, so its reset reaches back to the
// stream's last update. Registers 14 and 15 are kept.
void ay8910_reset(ay8910_t *c, uint64_t tick);

// the CPU's side (ay8910_write_ym, ay8910_read_ym)
void ay8910_address_w(ay8910_t *c, uint8_t v);              // the address port: a register when the top 4 bits are 0
void ay8910_data_w(ay8910_t *c, uint64_t tick, uint8_t v);  // the data port: the latched register
uint8_t ay8910_data_r(ay8910_t *c);                         // the data port: 0xff with no register latched
void ay8910_write(ay8910_t *c, uint64_t tick, int reg, uint8_t v);  // a register, without the latch
uint8_t ay8910_read(ay8910_t *c, int reg);                          // a register, without the latch

// the sound
int ay8910_outputs(const ay8910_t *c);          // 3, or 1 with AY8910_SINGLE_OUTPUT
void ay8910_tick(ay8910_t *c, float *out);      // one tick: each output's level (MAME's stream)
void ay8910_run(ay8910_t *c, int n, float *sum);    // adds each output's sum over the next n ticks to sum[]
int ay8910_queued(const ay8910_t *c);           // writes not yet made into sound

// an RC low-pass's coefficient at a rate, as MAME's filter_rc has it:
// 1 - exp(-1 / (r c) / rate), for y += (x - y) * k
float ay8910_rc_k(double r, double c, double rate);

#endif
