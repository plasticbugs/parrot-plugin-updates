// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Parrot Cart contributors
//
// aynet.h -- an AY's outputs through the board's resistors, a bin at a
// time: for AY8910_RESISTOR_OUTPUT, where the lib gives each output as the
// chip's resistance in ohms and the board's network makes the sound
// (MAME's netlist, as Popeye's nl_popeye.cpp). Part of lib/ay8910
// (README.md, "Resistor output"). From the Popeye plugin's ppsnd.c.
//
// The network this solves, which most such boards have:
//
//   supply v --[ the AY's r ]--+--[ r_series ]--+--[ r_mix ]--+-- output node
//                              |                |             |
//                           r_load            c (if any)    loads to ground
//                              |                |
//                             gnd              gnd
//
// one such leg for each output (up to AYNET_LEGS, from any number of
// chips), all meeting at one output node. r_load 0 is no load, r_series 0
// no resistor (the capacitor, if any, is then at the first node), and
// r_mix 0 ties the leg straight to the output node (no capacitor then).
//
// Seen from its far node, a leg is a current I in parallel with a
// conductance G (Norton), and G is a straight line in I:
//
//   I = v r_load / (r (r_load + r_series) + r_load r_series)
//   G = g0 + gi I,   g0 = 1 / (r_load + r_series),   gi = r_load / (v (r_load + r_series))
//
// So put each level's current in the AY's tables (aynet_tables) and let
// ay8910_run sum currents: a bin's mean current then gives the leg's mean
// current and conductance exactly, where a mean of resistances would not.
// The nodes without a capacitor settle at once; one with a capacitor
// moves towards where the rest of the network would hold it, exactly for
// a bin's constant inputs. With several capacitors each moves with the
// others held for the bin, which is close when the bins are short beside
// their time constants. The output node's own capacitors (Popeye's
// 680 pF) are left out, as is anything after it but its load: the DC
// coupling and the output stage go into the cart's high-pass (aycart.h).
//
//   static aynet_t net;
//   aynet_init(&net, bin_hz);
//   aynet_load(&net, 120000);                              // R61
//   aynet_load(&net, 255000);                              // R62 || R64, through C7
//   aynet_leg(&net, 5.0, 2000, 2000, 20000, 0.047e-6);     // A: R52, R53, R51, C4
//   aynet_leg(&net, 5.0, 2000, 2000, 30000, 0);            // B: 330 pF, too small to hear
//   aynet_leg(&net, 5.0, 2000, 2000, 30000, 0);            // C
//   for (int k = 0; k < 3; k++) aynet_tables(&net, k, &ay, k);
//   ...
//   float s[3] = {0, 0, 0}, i[3];
//   ay8910_run(&ay, n, s);                                 // a bin of n ticks
//   for (int k = 0; k < 3; k++) i[k] = s[k] / n;
//   float volts = aynet_bin(&net, i);                      // the output node
#ifndef AYNET_H
#define AYNET_H

#include <math.h>

#include "ay8910.h"

#define AYNET_LEGS 8

typedef struct {
    double v, r_load, r_series;         // for aynet_current
    float g0, gi;                       // its conductance: g0 + gi * its current
    float gm;                           // to the output node (0: tied straight to it)
    float kc;                           // seconds a bin / its capacitance (0: none)
    float vc;                           // the capacitor's voltage
} aynet_leg_t;

typedef struct {
    int n;                              // legs
    double bin_hz;
    float g_out;                        // the output node's loads to ground
    aynet_leg_t leg[AYNET_LEGS];
} aynet_t;

// bins a second (for the capacitors)
static inline void aynet_init(aynet_t *net, double bin_hz) {
    *net = (aynet_t){0};
    net->bin_hz = bin_hz;
}

// a resistor from the output node to ground (as many as the board has)
static inline void aynet_load(aynet_t *net, double r) { net->g_out += (float)(1.0 / r); }

// a leg (above); returns its number, or -1 when there are AYNET_LEGS already
static inline int aynet_leg(aynet_t *net, double v, double r_load, double r_series, double r_mix, double c) {
    if (net->n >= AYNET_LEGS) return -1;
    aynet_leg_t *l = &net->leg[net->n];
    *l = (aynet_leg_t){0};
    l->v = v;
    l->r_load = r_load;
    l->r_series = r_series;
    if (r_load > 0) {
        l->g0 = (float)(1.0 / (r_load + r_series));
        l->gi = (float)(r_load / (v * (r_load + r_series)));
    } else {                            // no load: the AY and r_series in a row
        l->g0 = 0;
        l->gi = (float)(1.0 / v);
    }
    l->gm = r_mix > 0 ? (float)(1.0 / r_mix) : 0;
    l->kc = r_mix > 0 && c > 0 ? (float)(1.0 / net->bin_hz / c) : 0;
    return net->n++;
}

// the leg's current for the AY's resistance r (ohms)
static inline float aynet_current(const aynet_t *net, int leg, double r) {
    const aynet_leg_t *l = &net->leg[leg];
    if (l->r_load > 0) return (float)(l->v * l->r_load / (r * (l->r_load + l->r_series) + l->r_load * l->r_series));
    return (float)(l->v / (r + l->r_series));
}

// output `out` of the AY (after ay8910_init with AY8910_RESISTOR_OUTPUT):
// each level's resistance in its tables becomes the leg's current, so
// ay8910_run sums currents. Once: it reads the resistances it replaces.
static inline void aynet_tables(const aynet_t *net, int leg, ay8910_t *ay, int out) {
    for (int k = 0; k < 16; k++) ay->vol[out][k] = aynet_current(net, leg, ay->vol[out][k]);
    for (int k = 0; k < 32; k++) ay->env[out][k] = aynet_current(net, leg, ay->env[out][k]);
}

// a bin: each leg's mean current over it (in leg order) to the output
// node's voltage, its value at the bin's end for the capacitors' nodes
static inline float aynet_bin(aynet_t *net, const float *cur) {
    // the output node's conductance to ground, with each leg's part, and
    // the current the legs without a capacitor put into it
    float den = 0, inst = 0;
    for (int k = 0; k < net->n; k++) den += net->leg[k].gm > 0 ? net->leg[k].gm : net->leg[k].g0 + net->leg[k].gi * cur[k];
    den += net->g_out;
    for (int k = 0; k < net->n; k++) {
        const aynet_leg_t *l = &net->leg[k];
        if (l->gm == 0) {
            inst += cur[k];             // tied: its current, its conductance (above)
        } else if (l->kc == 0) {
            // settles at once: the part of its current that reaches the
            // output node, and its conductance seen from there
            const float kap = l->gm / (l->g0 + l->gi * cur[k] + l->gm);
            den -= kap * l->gm;
            inst += kap * cur[k];
        }
    }
    const float d = 1.0f / den;
    const float p = inst * d;           // the output node, less the capacitors' parts
    float caps = 0;                     // the capacitors' parts so far
    for (int k = 0; k < net->n; k++) {
        aynet_leg_t *l = &net->leg[k];
        if (l->kc == 0) continue;
        // the others' parts, as they are now
        float other = 0;
        for (int j = 0; j < net->n; j++)
            if (j != k && net->leg[j].kc != 0) other += net->leg[j].gm * net->leg[j].vc * d;
        const float rest = p + other;
        // its node, through gm to the rest: moved towards where it would settle
        const float g = l->g0 + l->gi * cur[k] + l->gm - l->gm * l->gm * d;
        const float target = (cur[k] + l->gm * rest) / g;
        l->vc += (target - l->vc) * (1.0f - expf(-g * l->kc));
    }
    for (int k = 0; k < net->n; k++)
        if (net->leg[k].kc != 0) caps += net->leg[k].gm * net->leg[k].vc * d;
    return caps + p;
}

#endif
