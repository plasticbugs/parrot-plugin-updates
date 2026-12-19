// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Parrot Cart contributors
//
// aydac.h -- what a board's AY ports drive besides the AY: a DAC whose
// code one port writes, its volume set by another port through a resistor
// ladder, a gate on the sound. Each bin gets each level's mean over it.
// Part of lib/ay8910 (README.md, "A DAC on the ports"). From the Jungle
// King plugin's jksnd.c (MAME's taitosj.cpp).
//
// The lib calls port_w at once, as the CPU writes the port, and never
// queues it, so a port's new value starts at the CPU's time, which no
// tick in the AY's queue marks. port_w pushes the change with that time
// (aydac_push), in a clock the board picks (the AY's clock pin is a good
// one: 8 to a tick, or 16 for a YM with pin 26 low). Each bin then makes
// the changes before its end at their times (aydac_bin). Between changes
// the levels hold, so a bin's mean is each level weighted by how long it
// held.
//
// What a change does is the board's: apply(user, kind, value, level) sets
// the levels (up to AYDAC_LEVELS) after it. Jungle King has three kinds
// (the DAC's code from ay[1]'s port A, its volume from port B, the sound
// gate from d50e) and two levels (the DAC's output with the gate, and the
// gate for the AYs):
//
//   static aydac_t dacq;
//   static aydac_ev_t q[512];
//   static uint8_t code, gate = 1;
//   static float vol;
//   static void apply(void *user, int kind, uint8_t v, float *level) {
//       if (kind == 0) code = v;
//       else if (kind == 1) vol = (float)(aydac_r1(8, ladder, 3.4, v ^ 0xff, 0, 0, 0) * 9637.0 / 32768.0);
//       else gate = v;
//       level[0] = gate ? 0.15f * aydac_dac(code, 8, -vol, vol) : 0.0f;
//       level[1] = gate;
//   }
//   // at power on, before ay8910_init (its reset writes 0xff to the ports)
//   aydac_init(&dacq, q, 512, 2, apply, NULL, 0);
//   apply(NULL, 1, 0xff, dacq.level);    // the levels before any change
//   // in port_w and the gate's handler
//   aydac_push(&dacq, (uint32_t)now_in_the_ay_clock, kind, v);
//   // a bin of n ticks from tick
//   float m[2];
//   aydac_bin(&dacq, (uint32_t)((tick + n) * 8), m);
//   x = ays_sum / n * m[1] + m[0];
//
// Times are the clock's low 32 bits; a bin and a change may be up to
// 2^31 apart (23 minutes at 1.5 MHz).
#ifndef AYDAC_H
#define AYDAC_H

#include <stdint.h>

#define AYDAC_LEVELS 4

typedef struct __attribute__((packed, aligned(2))) {   // 6 bytes
    uint32_t t;                         // the change's time, in the board's clock
    uint8_t kind, value;
} aydac_ev_t;

typedef void (*aydac_apply_t)(void *user, int kind, uint8_t value, float *level);

typedef struct {
    aydac_ev_t *q;                      // the board's queue
    uint32_t mask, head, tail;
    uint32_t t;                         // where the bins have got to: the next one's start
    uint32_t qmax;                      // the most changes there have been in the queue
    uint32_t early;                     // changes made early, because the queue was full
    int levels;
    float level[AYDAC_LEVELS];          // the levels now
    aydac_apply_t apply;
    void *user;
} aydac_t;

// q: room for size changes (a power of 2), kept by the board. t0: the
// clock's time of the first bin's start (0 at power on). The levels start
// at 0: set them with apply, or in level[], before the first bin.
static inline void aydac_init(aydac_t *d, aydac_ev_t *q, uint32_t size, int levels, aydac_apply_t apply, void *user,
                              uint32_t t0) {
    *d = (aydac_t){0};
    d->q = q;
    d->mask = size - 1;
    d->t = t0;
    d->levels = levels < 0 ? 0 : levels > AYDAC_LEVELS ? AYDAC_LEVELS : levels;
    d->apply = apply;
    d->user = user;
}

// a change at time t, from port_w (or any handler). With the queue full,
// the oldest change is made at once (early) to make room.
static inline void aydac_push(aydac_t *d, uint32_t t, int kind, uint8_t value) {
    if (d->head - d->tail > d->mask) {
        const aydac_ev_t *o = &d->q[d->tail & d->mask];
        d->apply(d->user, o->kind, o->value, d->level);
        d->tail++;
        d->early++;
    }
    aydac_ev_t *e = &d->q[d->head & d->mask];
    e->t = t;
    e->kind = (uint8_t)kind;
    e->value = value;
    d->head++;
    if (d->head - d->tail > d->qmax) d->qmax = d->head - d->tail;
}

// the bin from where the last ended to t1: each level's mean over it in
// mean[], with each change before t1 made at its time (one at or before
// the bin's start at once; one at t1 or after waits for the next bin)
static inline void aydac_bin(aydac_t *d, uint32_t t1, float *mean) {
    float sum[AYDAC_LEVELS] = {0};
    const uint32_t t0 = d->t;
    uint32_t t = t0;
    while (d->tail != d->head) {
        const aydac_ev_t *e = &d->q[d->tail & d->mask];
        if ((int32_t)(e->t - t1) >= 0) break;
        if ((int32_t)(e->t - t) > 0) {
            const float w = (float)(e->t - t);
            for (int k = 0; k < d->levels; k++) sum[k] += d->level[k] * w;
            t = e->t;
        }
        d->apply(d->user, e->kind, e->value, d->level);
        d->tail++;
    }
    d->t = t1;
    if (t1 == t0) {                     // an empty bin: the levels now
        for (int k = 0; k < d->levels; k++) mean[k] = d->level[k];
        return;
    }
    const float w = (float)(t1 - t);
    for (int k = 0; k < d->levels; k++) sum[k] += d->level[k] * w;
    const float span = (float)(t1 - t0);
    for (int k = 0; k < d->levels; k++) mean[k] = sum[k] / span;
}

// MAME's DISCRETE_DAC_R1 (disc_mth.hxx) for the input `data`: n resistors
// r[0] (bit 0) to r[n-1], each from a bit that is v_on when set and 0 V
// when clear (0 for no resistor), a resistor r_bias to v_bias and one
// r_gnd to ground (0 for none). Its filter capacitor is left out. The
// voltage, summed in MAME's order. Work it out when the input changes, or
// once into a table.
static inline double aydac_r1(int n, const double *r, double v_on, unsigned data, double v_bias, double r_bias,
                              double r_gnd) {
    double r_total = 0, i_total = r_bias > 0 ? v_bias / r_bias : 0;
    for (int b = 0; b < n; b++)
        if (r[b] > 0) r_total += 1.0 / r[b];
    if (r_bias > 0) r_total += 1.0 / r_bias;
    if (r_gnd > 0) r_total += 1.0 / r_gnd;
    r_total = 1.0 / r_total;
    for (int b = 0; b < n; b++)
        if (r[b] > 0 && ((data >> b) & 1)) i_total += v_on / r[b];
    return i_total * r_total;
}

// MAME's dac.cpp for an unsigned code of `bits` bits (DAC_8BIT_R2R and the
// like): lo at code 0, towards hi (reached at 2^bits). lo and hi are its
// DAC_INPUT_RANGE_LO and _HI inputs (-1 and 1 when nothing drives them).
static inline float aydac_dac(unsigned code, int bits, float lo, float hi) {
    const float v = (float)(code & ((1u << bits) - 1)) * (1.0f / (float)(1u << bits));
    return lo + v * (hi - lo);
}

#endif
