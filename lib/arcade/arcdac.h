// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// arcdac.h -- samples through the SN76489 used as a DAC: its three tones
// parked at a period of 1, their volumes summed (porting.md, "The sound").
// Part of lib/arcade (README.md there).
//
// A list's samples go in as int16_t, the DAC's levels either side of its
// middle (ARC_DAC_MID), 64 to a level. Up to +-12,224 (ARC_DAC_KNEE
// levels, 3/4 of the way) they pass as they are; louder is rounded off by
// a soft knee that comes to the DAC's ends at +-32,767, so nothing clips
// (porting.md, "How loud"). Out come each sample's three writes, in the order that keeps
// the chip nearest the new level between them, and the rest of the chip's
// bytes (the tones' periods and the noise, written every list, since a
// byte the console misreads then lasts a list at most): an arc_pcm_t for
// arclist.h's or arcscreen.h's back-to-back list.
//
// The DAC comes up from silence over the first 32 x 8 samples after
// silence, so it starts without a click. The default table is arcdac3.h,
// made by tools/mkdac3.py from tools/ladder.json (a console's levels);
// arc_dac_init_table takes another from mkdac3.py.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "arclist.h"

#define ARC_DAC_MID   255               // the DAC's middle level, where it rests
#define ARC_DAC_KNEE  191               // levels from the middle before the knee

typedef struct {
    const uint16_t *table;              // mkdac3.py's: a level to three attenuations
    int levels;                         // its size (512)
    float top;                          // its top level (2.40)
    float ladder[3][16];                // each tone's level at each attenuation
    int16_t lq[3][16];                  // the same in 1/16384ths
    uint8_t limit[512];                 // |level from the middle| to 0-255: straight to the knee, then soft
    bool on;                            // samples are playing (else silence)
    uint8_t gain;                       // 0-32: coming up after silence
    uint8_t att[3];                     // the attenuations the last sample left
    uint32_t knee;                      // samples the knee took in, since the start
    arc_pcm_t pcm;                      // the last list's
} arc_dac_t;

// with arcdac3.h's table
void arc_dac_init(arc_dac_t *d);
// with a table of mkdac3.py's (PREFIX_dac3, PREFIXDAC3_LEVELS, PREFIXDAC3_TOP, PREFIX_dac3_ladder)
void arc_dac_init_table(arc_dac_t *d, const uint16_t *table, int levels, float top, const float ladder[3][16]);

// A list's samples, n of them (ARC_PCM_N; fewer: the last again). Returns
// d->pcm, the list's sound bytes.
const arc_pcm_t *arc_dac_samples(arc_dac_t *d, const int16_t *s, int n);
// No samples: the bytes that turn the chip's tones and noise off, for a
// plain list (into psg, 10 of them; returns 10). The DAC comes up from
// silence again with the next samples.
int arc_dac_silence(arc_dac_t *d, uint8_t *psg);
// A triple's level, in the table's units (0 to about 3)
float arc_dac_level(const arc_dac_t *d, int a0, int a1, int a2);
// The level an int16_t sample stands for, for a model of the DAC: the
// table's level it picks, before the order of the writes
float arc_dac_want(const arc_dac_t *d, int16_t s);
