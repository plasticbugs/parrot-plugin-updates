// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Parrot Cart contributors
//
// aycart.h -- the cart's samples from an AY's sound: the bins of ticks a
// sample is the mean of, and the step from the board's output to the DAC's
// int16_t (the resting level taken off, 64 to a DAC level, clamped). Part
// of lib/ay8910 (README.md, "The cart's samples"). From the Time Pilot and
// Popeye plugins (tpsnd.c, ppsnd.c), which do the same.
//
// A sample is the mean of `over` bins (2: about 11,860 bins a second for
// lib/arcade's lists), each the mean of a run of ticks (ay8910_run). The
// board's filters run once a bin, so a bin must be short beside them; two
// bins a sample is the most the cart's budget allows and keeps the filters
// near MAME's. The bins' ticks come from a whole part and a remainder, so
// over a whole game the ticks made are exactly the ticks heard: nothing
// drifts against the board.
//
//   static aycart_t snd;
//   aycart_init(&snd, ay.rate, ARC_PCM_PERIOD_T, ARC_PCM_N, ARC_CONSOLE_HZ, 2, 15.0f, 1300.0f);
//   // the board's filters at aycart_bin_hz(&snd): ay8910_rc_k(r, c, aycart_bin_hz(&snd)), aynet_init
//   int16_t pcm[ARC_PCM_N];
//   for (int k = 0; k < ARC_PCM_N; k++) {
//       float x = 0;
//       for (int b = 0; b < snd.over; b++) {
//           const int n = aycart_ticks(&snd);
//           float s[3] = {0, 0, 0};
//           ay8910_run(&ay, n, s);
//           x += the board's output for the bin's means s[i] / n (gains, filters, aynet_bin);
//       }
//       pcm[k] = aycart_sample(&snd, x / snd.over);
//   }
//   arc_dac_samples(&dac, pcm, ARC_PCM_N);              // lib/arcade
#ifndef AYCART_H
#define AYCART_H

#include <math.h>
#include <stdint.h>

typedef struct {
    uint64_t num, den, rem;             // a bin is num / den ticks
    int over;                           // bins a sample
    double sample_hz;                   // samples a second
    float hp_a, hp_x, hp_y;             // the high-pass, and its last input and output
    float scale;                        // the DAC's units for 1.0 of the board's output
} aycart_t;

// rate: the AY's ticks a second (ay.rate). The samples: pcm_n of them every
// list_t cycles of a console_hz clock (lib/arcade: ARC_PCM_N, ARC_PCM_PERIOD_T,
// ARC_CONSOLE_HZ). over: bins a sample. hp_hz: the high-pass's pole, which
// takes the resting level off (15). levels: the DAC's levels for 1.0 of
// the board's output, its loudness (tools/loudness.sh).
static inline void aycart_init(aycart_t *s, uint32_t rate, uint32_t list_t, uint32_t pcm_n, uint32_t console_hz, int over,
                               float hp_hz, float levels) {
    *s = (aycart_t){0};
    s->over = over > 0 ? over : 1;
    s->num = (uint64_t)rate * list_t;
    s->den = (uint64_t)pcm_n * console_hz * (uint64_t)s->over;
    s->sample_hz = (double)pcm_n * console_hz / list_t;
    s->hp_a = expf(-2.0f * 3.14159265f * hp_hz / (float)s->sample_hz);
    s->scale = levels * 64.0f;
}

// bins a second, for the board's filters
static inline double aycart_bin_hz(const aycart_t *s) { return s->sample_hz * s->over; }

// the next bin's ticks
static inline int aycart_ticks(aycart_t *s) {
    int n = (int)(s->num / s->den);
    s->rem += s->num % s->den;
    if (s->rem >= s->den) {
        s->rem -= s->den;
        n++;
    }
    return n;
}

// a sample from the mean of its bins' output: the resting level taken off
// (a pole at hp_hz), then 64 to a DAC level, clamped to +-32767
static inline int16_t aycart_sample(aycart_t *s, float x) {
    s->hp_y = s->hp_a * (s->hp_y + x - s->hp_x);
    s->hp_x = x;
    float v = s->hp_y * s->scale;
    if (v > 32767.0f) v = 32767.0f;
    if (v < -32767.0f) v = -32767.0f;
    return (int16_t)lrintf(v);
}

#endif
