// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Parrot Cart contributors
//
// proof/ppnet.c -- the Popeye plugin's sound (its src/ppsnd.h) made with
// aynet.h and aycart.h instead of its own sums, to build its Mac host
// (test/pp) with in place of src/ppsnd.c. The two make the same samples
// (README.md, "Resistor output"). Not part of the lib.
#include <math.h>

#include "arcade/arclist.h"
#include "ay8910/aycart.h"
#include "ay8910/aynet.h"
#include "pp.h"
#include "ppsnd.h"

static aynet_t net;
static aycart_t cart;
static uint64_t num, den, rem, made;

static void network(double bin_hz) {
    aynet_init(&net, bin_hz);
    aynet_load(&net, 120000);                       // R61
    aynet_load(&net, 255000);                       // R62 || R64, through C7
    aynet_leg(&net, 5.0, 2000, 2000, 20000, (double)0.047e-6f);   // A: R52, R53, R51, C4 (ppsnd.c's float)
    aynet_leg(&net, 5.0, 2000, 2000, 30000, 0);     // B: R55, R56, R57 (C5 330 pF)
    aynet_leg(&net, 5.0, 2000, 2000, 30000, 0);     // C: R58, R59, R60 (C6 330 pF)
    for (int k = 0; k < 3; k++) aynet_tables(&net, k, &pp_ay, k);
}

void ppsnd_init(uint64_t n, uint64_t d, double bin_hz) {
    num = n;
    den = d;
    rem = made = 0;
    network(bin_hz);
}

uint64_t ppsnd_made(void) { return made; }

static float bin_of(int n) {
    float s[3] = {0, 0, 0}, i[3];
    ay8910_run(&pp_ay, n, s);
    made += (uint64_t)n;
    const float inv = 1.0f / (float)n;     // (as ppsnd.c has it)
    for (int k = 0; k < 3; k++) i[k] = s[k] * inv;
    return aynet_bin(&net, i);
}

float ppsnd_bin(void) {
    int n = (int)(num / den);
    rem += num % den;
    if (rem >= den) {
        rem -= den;
        n++;
    }
    return bin_of(n);
}

void ppsnd_cart_init(void) {
    aycart_init(&cart, pp_ay.rate, ARC_PCM_PERIOD_T, ARC_PCM_N, ARC_CONSOLE_HZ, PPSND_OVER, 15.0f, 1300.0f);
    made = 0;
    network(aycart_bin_hz(&cart));
}

void ppsnd_cart(int16_t *out, int count) {
    for (int k = 0; k < count; k++) {
        float x = 0;
        for (int b = 0; b < cart.over; b++) x += bin_of(aycart_ticks(&cart));
        out[k] = aycart_sample(&cart, x * (1.0f / (float)cart.over));
    }
}
