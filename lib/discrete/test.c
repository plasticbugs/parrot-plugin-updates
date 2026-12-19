// lib/discrete's smoke test (lib/test.sh), in doubles and again with
// DISCRETE_FLOAT: each node against what it should do (an RC's step, the
// filters' gain at DC and at their frequency, the square wave's period and
// duty, the LFSR against the same register worked out bit by bit, the
// sample-and-hold's edges). The proof against MAME itself is Asteroids
// Deluxe's graph on the proof board (README.md "How it was proven").
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "discrete/discrete.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("discrete test: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

#ifdef DISCRETE_FLOAT
#define TOL 1e-4
#else
#define TOL 1e-9
#endif

// a sine's gain through a filter, after it settles
static double gain_f1(disc_f1_t *f, double hz, double rate) {
    double peak = 0;
    for (int i = 0; i < (int)rate; i++) {
        double y = disc_f1_step(f, (disc_real)sin(2 * M_PI * hz * i / rate), 1);
        if (i > rate / 2 && fabs(y) > peak) peak = fabs(y);
    }
    return peak;
}
static double gain_f2(disc_f2_t *f, double hz, double rate) {
    double peak = 0;
    for (int i = 0; i < (int)rate; i++) {
        double y = disc_f2_step(f, (disc_real)sin(2 * M_PI * hz * i / rate), 1);
        if (i > rate / 2 && fabs(y) > peak) peak = fabs(y);
    }
    return peak;
}

int main(void) {
    const double rate = 48000;

    // the RC: a step of 1 is 1 - (1 - k)^n after n samples
    disc_rc_t rc;
    disc_rc_reset(&rc, 2200, 1e-6, rate);
    double y = 0;
    for (int n = 1; n <= 500; n++) y = disc_rc_step(&rc, 1);
    CHECK(fabs(y - (1 - pow(1 - rc.k, 500))) < TOL * 10, "rc: %.12f", y);
    CHECK(fabs(rc.k - (1 - exp(-1 / rate / 2.2e-3))) < TOL, "rc: k %.12f", (double)rc.k);

    // FILTER1: a low-pass is 1 at DC and 1/sqrt(2) at its frequency
    disc_f1_t f1;
    disc_f1_reset(&f1, 160, DISC_FILTER_LOWPASS, rate);
    for (int i = 0; i < 48000; i++) y = disc_f1_step(&f1, 1, 1);
    CHECK(fabs(y - 1) < 1e-4, "filter1: DC %.9f", y);
    disc_f1_reset(&f1, 160, DISC_FILTER_LOWPASS, rate);
    double g = gain_f1(&f1, 160, rate);
    CHECK(fabs(g - sqrt(0.5)) < 0.01, "filter1: %.4f at 160 Hz", g);     // (sqrt: M_SQRT1_2 isn't C11, and glibc hides it)
    disc_f1_reset(&f1, 160, DISC_FILTER_LOWPASS, rate);
    CHECK(disc_f1_step(&f1, 1, 0) == 0, "filter1: disabled");

    // FILTER2: a band-pass is 0 at DC and 1 at its frequency
    disc_f2_t f2;
    disc_f2_reset(&f2, 89.5, 1.0 / 7.6, DISC_FILTER_BANDPASS, rate);
    for (int i = 0; i < 96000; i++) y = disc_f2_step(&f2, 1, 1);
    CHECK(fabs(y) < 1e-3, "filter2: DC %.9f", y);
    disc_f2_reset(&f2, 89.5, 1.0 / 7.6, DISC_FILTER_BANDPASS, rate);
    g = gain_f2(&f2, 89.5, rate);
    CHECK(fabs(g - 1) < 0.02, "filter2: %.4f at 89.5 Hz", g);
    disc_f2_reset(&f2, 1000, 1.0, DISC_FILTER_LOWPASS, rate);
    for (int i = 0; i < 48000; i++) y = disc_f2_step(&f2, 1, 1);
    CHECK(fabs(y - 1) < 1e-4, "filter2: low-pass DC %.9f", y);

    // SQUAREWFIX: 1000 Hz, 1/12 on (Asteroids' explosion clock): 1000
    // rises a second, high 1/12 of the time
    disc_sqw_t sq;
    disc_sqw_reset(&sq, rate, 1, 1000, 1, 100.0 / 12, 0.5, 0);
    int rises = 0, high = 0;
    disc_real last = sq.out;
    for (int i = 0; i < 48000; i++) {
        disc_real v = disc_sqw_step(&sq, 1, 1000, 1, (disc_real)(100.0 / 12), 0.5);
        rises += v > last;
        high += v > 0.5;
        last = v;
    }
    CHECK(rises >= 999 && rises <= 1001 && abs(high - 4000) < 20, "squarewfix: %d rises, %d high", rises, high);

    // SAMPLHOLD on a rising edge
    disc_sh_t sh;
    disc_sh_reset(&sh, DISC_SAMPHOLD_REDGE, 5, 0);
    CHECK(sh.out == 5, "samphold: reset %.3f", (double)sh.out);      // (-1 to 0 is a rise)
    disc_sh_step(&sh, 7, 0);
    CHECK(sh.out == 5, "samphold: held");
    disc_sh_step(&sh, 8, 1);
    CHECK(sh.out == 8, "samphold: rise");
    disc_sh_step(&sh, 9, 1);
    CHECK(sh.out == 8, "samphold: high");

    // the LFSR: Asteroids' (16 bits, XNOR of bits 6 and 14, shifted in at
    // bit 0, the output the feedback bit) at 12 kHz, against the same
    // register worked out here
    static const disc_lfsr_desc_t ast = {
        DISC_CLK_IS_FREQ, 16, 0, 6, 14, DISC_LFSR_XNOR, DISC_LFSR_OR, DISC_LFSR_REPLACE, 0x000001, 0, 16,
    };
    disc_lfsr_t l;
    disc_lfsr_reset(&l, &ast, rate, 12000, 1, 0);
    unsigned reg = 0, fb = !(((reg >> 6) ^ (reg >> 14)) & 1);
    int bad = 0, steps = 0;
    double t = 0;
    for (int i = 0; i < 48000; i++) {
        disc_real v = disc_lfsr_step(&l, 1, 1, 12000, 1, 0, 0);
        t += 1.0 / rate;
        while (t >= 1.0 / 12000 - 1e-12) {          // a clock of 12 kHz
            t -= 1.0 / 12000;
            reg = ((reg << 1) | fb) & 0xffff;
            fb = !(((reg >> 6) ^ (reg >> 14)) & 1);
            steps++;
        }
        bad += (v > 0) != (fb == 1);
    }
    CHECK(bad == 0 && steps > 11990, "lfsr: %d samples differ (%d steps)", bad, steps);
    disc_lfsr_step(&l, 1, 0, 12000, 1, 0, 0);       // reset low: back to the start
    CHECK(l.reg == (1 << 16) && l.t_left == 0, "lfsr: reset %x", (unsigned)l.reg);
    CHECK(disc_lfsr_step(&l, 0, 1, 12000, 1, 0, 0) == 0, "lfsr: disabled");

    if (fails) return 1;
    printf("discrete: all passed\n");
    return 0;
}
