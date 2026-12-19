// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// arcdac.c -- see arcdac.h. From the cart's Donkey Kong, Time Pilot and
// Mappy plugins (their dkcv.c, tpcv.c and mpcv.c), which share it.
#include "arcdac.h"

#include <math.h>
#include <string.h>

#include "arcdac3.h"

void arc_dac_init_table(arc_dac_t *d, const uint16_t *table, int levels, float top, const float ladder[3][16]) {
    memset(d, 0, sizeof *d);
    d->table = table;
    d->levels = levels;
    d->top = top;
    memcpy(d->ladder, ladder, sizeof d->ladder);
    const float half = (float)ARC_DAC_MID, knee = (float)ARC_DAC_KNEE;
    for (int i = 0; i < 512; i++) {
        float v = (float)i;
        if (v > knee) v = knee + (half - knee) * (1.0f - expf(-(v - knee) / (half - knee)));
        d->limit[i] = (uint8_t)(v + 0.5f);
    }
    for (int c = 0; c < 3; c++)
        for (int a = 0; a < 16; a++) d->lq[c][a] = (int16_t)lrintf(ladder[c][a] * 16384.0f);
    d->att[0] = d->att[1] = d->att[2] = 15;
    d->pcm.ns = 3;
}

void arc_dac_init(arc_dac_t *d) { arc_dac_init_table(d, arc_dac3, ARCDAC3_LEVELS, ARCDAC3_TOP, arc_dac3_ladder); }

float arc_dac_level(const arc_dac_t *d, int a0, int a1, int a2) {
    return d->ladder[0][a0 & 15] + d->ladder[1][a1 & 15] + d->ladder[2][a2 & 15];
}

// the table's level for a sample, the knee applied
static inline int level_of(const arc_dac_t *d, int16_t s, bool *kneed) {
    const int32_t v = s >> 6;                       // 64 a level
    int32_t a = v < 0 ? -v : v;
    *kneed = a > ARC_DAC_KNEE;
    a = d->limit[a > 511 ? 511 : a];
    return ARC_DAC_MID + (v < 0 ? -a : a);
}

float arc_dac_want(const arc_dac_t *d, int16_t s) {
    bool k;
    int lvl = level_of(d, s, &k);
    lvl = lvl < 0 ? 0 : lvl > d->levels - 1 ? d->levels - 1 : lvl;
    const uint16_t t = d->table[lvl];
    return arc_dac_level(d, t >> 8, t >> 4 & 15, t & 15);
}

// A sample's three writes, in the order whose two partial sums (the chip
// between the writes, 52 cycles each) are nearest the new level, in
// integers (Donkey Kong's put_sample)
static const uint8_t order[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
static inline int32_t iabs(int32_t x) { return x < 0 ? -x : x; }
static void put_sample(const arc_dac_t *d, uint8_t *out, uint8_t *att, uint16_t t) {
    const int w0 = t >> 8, w1 = t >> 4 & 15, w2 = t & 15;
    const int32_t d0 = d->lq[0][w0] - d->lq[0][att[0]], d1 = d->lq[1][w1] - d->lq[1][att[1]], d2 = d->lq[2][w2] - d->lq[2][att[2]];
    const int32_t sum = d0 + d1 + d2;
    const int32_t f0 = iabs(sum - d0), f1 = iabs(sum - d1), f2 = iabs(sum - d2);
    const int32_t l0 = iabs(d0), l1 = iabs(d1), l2 = iabs(d2);
    int32_t best = f0 + l2, v;
    int pick = 0;
    if ((v = f0 + l1) < best) { best = v; pick = 1; }
    if ((v = f1 + l2) < best) { best = v; pick = 2; }
    if ((v = f1 + l0) < best) { best = v; pick = 3; }
    if ((v = f2 + l1) < best) { best = v; pick = 4; }
    if ((v = f2 + l0) < best) pick = 5;
    const uint32_t b = (uint32_t)(0x90 | w0) | (uint32_t)(0xB0 | w1) << 8 | (uint32_t)(0xD0 | w2) << 16;
    out[0] = (uint8_t)(b >> 8 * order[pick][0]);
    out[1] = (uint8_t)(b >> 8 * order[pick][1]);
    out[2] = (uint8_t)(b >> 8 * order[pick][2]);
    att[0] = (uint8_t)w0;
    att[1] = (uint8_t)w1;
    att[2] = (uint8_t)w2;
}

const arc_pcm_t *arc_dac_samples(arc_dac_t *d, const int16_t *s, int n) {
    if (!d->on) {
        d->on = true;
        d->gain = 0;
        d->att[0] = d->att[1] = d->att[2] = 15;     // (as silence left them)
    }
    // Every list: the three tones parked at a period of 1, the noise
    // silent, so every register is written each list
    static const uint8_t park[] = {0x81, 0x00, 0xA1, 0x00, 0xC1, 0x00, 0xE4, 0xFF};
    arc_pcm_t *p = &d->pcm;
    p->ns = 3;
    memcpy(p->more, park, sizeof park);
    p->nmore = sizeof park;
    int32_t gain = d->gain;
    for (int k = 0; k < ARC_PCM_N; k++) {
        bool kneed;
        int32_t lvl = n > 0 ? level_of(d, s[k < n ? k : n - 1], &kneed) : ARC_DAC_MID;
        if (n > 0 && kneed) d->knee++;
        if (gain < 32 && !(k & 7)) gain++;          // (up to its rest over 43 ms)
        lvl = lvl * gain / 32;
        put_sample(d, p->s[k], d->att, d->table[lvl < 0 ? 0 : lvl > d->levels - 1 ? d->levels - 1 : lvl]);
    }
    d->gain = (uint8_t)gain;
    return p;
}

int arc_dac_silence(arc_dac_t *d, uint8_t *psg) {
    static const uint8_t off[10] = {0x80, 0x00, 0x9F, 0xA0, 0x00, 0xBF, 0xC0, 0x00, 0xDF, 0xFF};
    memcpy(psg, off, sizeof off);
    d->on = false;
    return (int)sizeof off;
}
