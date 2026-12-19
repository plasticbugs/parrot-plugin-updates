// license:BSD-3-Clause
// copyright-holders:K.Wilkins,Couriersud,Derrick Renaud,Frank Palazzolo
//
// discrete.h -- some of MAME 0.288's discrete sound nodes
// (src/devices/sound/disc_*.hxx), the ones a game's noise, filters and
// square waves are made of, as plain C: each node is a struct, its reset
// is MAME's reset and its step is MAME's step, so a graph written out
// node by node in the graph's order makes MAME's samples. README.md says
// how a graph ports, how it was proven, and what to do for the cart.
//
//   disc_rc_t      DISCRETE_RCFILTER(NODE, IN, R, C), R and C fixed
//   disc_f1_t      DISCRETE_FILTER1(NODE, ENAB, IN, FREQ, TYPE)
//   disc_f2_t      DISCRETE_FILTER2(NODE, ENAB, IN, FREQ, DAMP, TYPE)
//   disc_lfsr_t    DISCRETE_LFSR_NOISE(NODE, ENAB, RESET, CLK, AMPL, FEED, BIAS, LFSRTB)
//   disc_sqw_t     DISCRETE_SQUAREWFIX(NODE, ENAB, FREQ, AMPL, DUTY, BIAS, PHASE)
//   disc_sh_t      DISCRETE_SAMPLHOLD(NODE, IN, CLOCK, CLKTYPE)
//
// The math nodes are C: DISCRETE_GAIN(N, IN, G) is IN * G + 0,
// DISCRETE_MULTIPLY(N, A, B) is A * B + 0, DISCRETE_DIVIDE(N, EN, A, B) is
// A / B, DISCRETE_ADDER2(N, EN, A, B) is A + B + 0 + 0. Write them the
// same way for MAME's last bit. A node that MAME resets by stepping (the
// math nodes) has its value at reset too: the nodes after it read it.
//
// Every value is a disc_real: a double, as MAME's, or a float with
// DISCRETE_FLOAT for the cart (the M33 has no double FPU). The nodes that
// keep time (the LFSR's clock, the square wave's) do it in a disc_time,
// a double or, with DISCRETE_FLOAT, a float too. A node's coefficients
// are worked out in doubles either way, once, at reset.
//
// Copyright (c) K.Wilkins, Couriersud, Derrick Renaud, Frank Palazzolo and
// the MAME team; the C version, the Parrot Cart contributors. LICENSE has
// the BSD 3-Clause terms in full.
#pragma once
#include <math.h>
#include <stdint.h>

#ifdef DISCRETE_FLOAT
typedef float disc_real;
typedef float disc_time;
#else
typedef double disc_real;
typedef double disc_time;
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// MAME's constants (discrete.h)
enum { DISC_FILTER_LOWPASS = 0, DISC_FILTER_HIGHPASS = 1, DISC_FILTER_BANDPASS = 2 };
enum { DISC_CLK_ON_F_EDGE = 0, DISC_CLK_ON_R_EDGE = 1, DISC_CLK_BY_COUNT = 2, DISC_CLK_IS_FREQ = 3 };
enum { DISC_LFSR_XOR, DISC_LFSR_OR, DISC_LFSR_AND, DISC_LFSR_XNOR, DISC_LFSR_NOR, DISC_LFSR_NAND, DISC_LFSR_IN0,
       DISC_LFSR_IN1, DISC_LFSR_NOT_IN0, DISC_LFSR_NOT_IN1, DISC_LFSR_REPLACE, DISC_LFSR_XOR_INV_IN0,
       DISC_LFSR_XOR_INV_IN1 };
enum { DISC_LFSR_FLAG_OUT_INVERT = 0x01, DISC_LFSR_FLAG_RESET_TYPE_H = 0x02, DISC_LFSR_FLAG_OUTPUT_F0 = 0x04 };
enum { DISC_SAMPHOLD_REDGE = 0, DISC_SAMPHOLD_FEDGE = 1, DISC_SAMPHOLD_HLATCH = 2, DISC_SAMPHOLD_LLATCH = 3 };

// ---- DISCRETE_RCFILTER, R and C fixed, VREF 0 (MAME's fast path) -----------------
typedef struct {
    disc_real k;                        // 1 - e^(-T/RC)
    disc_real out;
} disc_rc_t;
static inline void disc_rc_reset(disc_rc_t *f, double r, double c, double rate) {
    const double sample_time = 1.0 / rate;
    f->k = (disc_real)(1.0 - exp(-sample_time / (r * c)));
    f->out = 0;
}
static inline disc_real disc_rc_step(disc_rc_t *f, disc_real in) {
    f->out += (in - f->out) * f->k;
    return f->out;
}

// ---- DISCRETE_FILTER1: first order, pre-warped bilinear -------------------------
typedef struct {
    disc_real a1, b0, b1;
    disc_real x1, y1;
} disc_f1_t;
static inline void disc_f1_reset(disc_f1_t *f, double fc, int type, double rate) {
    const double wc = rate * 2.0 * tan(M_PI * fc / rate), two_over_t = 2.0 * rate, den = wc + two_over_t;
    double b0 = 0, b1 = 0;
    if (type == DISC_FILTER_LOWPASS) b0 = b1 = wc / den;
    else if (type == DISC_FILTER_HIGHPASS) { b0 = two_over_t / den; b1 = -b0; }
    f->a1 = (disc_real)((wc - two_over_t) / den);
    f->b0 = (disc_real)b0;
    f->b1 = (disc_real)b1;
    f->x1 = f->y1 = 0;
}
static inline disc_real disc_f1_step(disc_f1_t *f, disc_real in, int enable) {
    const disc_real gain = enable ? 1 : 0;
    const disc_real v = -f->a1 * f->y1 + f->b0 * gain * in + f->b1 * f->x1;
    f->x1 = gain * in;
    f->y1 = v;
    return v;
}

// ---- DISCRETE_FILTER2: second order (damp is 1/Q) --------------------------------
typedef struct {
    disc_real a1, a2, b0, b1, b2;
    disc_real x1, x2, y1, y2;
} disc_f2_t;
static inline void disc_f2_reset(disc_f2_t *f, double fc, double d, int type, double rate) {
    const double two_over_t = 2 * rate, tt = two_over_t * two_over_t;
    const double wc = rate * 2.0 * tan(M_PI * fc / rate), wc2 = wc * wc;
    const double den = tt + d * wc * two_over_t + wc2;
    double b0 = 0, b1 = 0, b2 = 0;
    if (type == DISC_FILTER_LOWPASS) { b0 = b2 = wc2 / den; b1 = 2.0 * b0; }
    else if (type == DISC_FILTER_BANDPASS) { b0 = d * wc * two_over_t / den; b1 = 0.0; b2 = -b0; }
    else if (type == DISC_FILTER_HIGHPASS) { b0 = b2 = tt / den; b1 = -2.0 * b0; }
    f->a1 = (disc_real)(2.0 * (-tt + wc2) / den);
    f->a2 = (disc_real)((tt - d * wc * two_over_t + wc2) / den);
    f->b0 = (disc_real)b0;
    f->b1 = (disc_real)b1;
    f->b2 = (disc_real)b2;
    f->x1 = f->x2 = f->y1 = f->y2 = 0;
}
static inline disc_real disc_f2_step(disc_f2_t *f, disc_real in, int enable) {
    const disc_real gain = enable ? 1 : 0;
    const disc_real v = -f->a1 * f->y1 - f->a2 * f->y2 + f->b0 * gain * in + f->b1 * f->x1 + f->b2 * f->x2;
    f->x2 = f->x1;
    f->x1 = gain * in;
    f->y2 = f->y1;
    f->y1 = v;
    return v;
}

// ---- DISCRETE_LFSR_NOISE ------------------------------------------------------------
// MAME's discrete_lfsr_desc, field for field
typedef struct {
    int clock_type, bitlength, reset_value, bitsel0, bitsel1;
    int function0, function1, function2, function2_mask, flags, output_bit;
} disc_lfsr_desc_t;
typedef struct {
    const disc_lfsr_desc_t *d;
    disc_time sample_time, t_clock, t_left, per_clock;  // per_clock: 1 / t_clock (DISCRETE_FLOAT's multiply)
    int reg, last, reset_on_high, invert, out_is_f0;
    disc_real out;
} disc_lfsr_t;
static inline int disc_lfsr_fn(int f, int in0, int in1, int mask) {
    in0 &= mask;
    in1 &= mask;
    switch (f) {
    case DISC_LFSR_XOR: return in0 ^ in1;
    case DISC_LFSR_OR: return in0 | in1;
    case DISC_LFSR_AND: return in0 & in1;
    case DISC_LFSR_XNOR: return (in0 ^ in1) ^ mask;
    case DISC_LFSR_NOR: return (in0 | in1) ^ mask;
    case DISC_LFSR_NAND: return (in0 & in1) ^ mask;
    case DISC_LFSR_IN0: return in0;
    case DISC_LFSR_IN1: return in1;
    case DISC_LFSR_NOT_IN0: return in0 ^ mask;
    case DISC_LFSR_NOT_IN1: return in1 ^ mask;
    case DISC_LFSR_REPLACE: return (in0 & ~in1) | in1;
    case DISC_LFSR_XOR_INV_IN0: return (in0 ^ mask) ^ in1;
    case DISC_LFSR_XOR_INV_IN1: return (in1 ^ mask) ^ in0;
    }
    return 0;
}
// MAME's reset, with the inputs it reads (the clock, the amplitude, the bias)
static inline void disc_lfsr_reset(disc_lfsr_t *l, const disc_lfsr_desc_t *d, double rate, disc_real clock,
                                   disc_real amp, disc_real bias) {
    l->d = d;
    l->sample_time = (disc_time)(1.0 / rate);
    l->reset_on_high = (d->flags & DISC_LFSR_FLAG_RESET_TYPE_H) ? 1 : 0;
    l->invert = d->flags & DISC_LFSR_FLAG_OUT_INVERT;
    l->out_is_f0 = (d->flags & DISC_LFSR_FLAG_OUTPUT_F0) ? 1 : 0;
    l->last = clock != 0;
    if (d->clock_type == DISC_CLK_IS_FREQ) {
        l->t_clock = (disc_time)1.0 / clock;
        l->per_clock = (disc_time)clock;
    }
    l->t_left = 0;
    l->reg = d->reset_value;
    const int fb0 = (l->reg >> d->bitsel0) & 1, fb1 = (l->reg >> d->bitsel1) & 1;
    const int fb = disc_lfsr_fn(d->function0, fb0, fb1, 1);
    l->reg = disc_lfsr_fn(DISC_LFSR_REPLACE, l->reg, fb << d->bitlength, (2 << d->bitlength) - 1);
    int v = (l->reg >> d->output_bit) & 1;
    if (d->flags & DISC_LFSR_FLAG_OUT_INVERT) v = !v;
    l->out = (v ? amp / 2 : -amp / 2) + bias;
}
static inline disc_real disc_lfsr_step(disc_lfsr_t *l, disc_real enable, disc_real reset, disc_real clock,
                                       disc_real amp, disc_real feed, disc_real bias) {
    const disc_lfsr_desc_t *d = l->d;
    int inc = 0;
    if (d->clock_type == DISC_CLK_IS_FREQ) {        // the clock runs on, even while disabled
#ifdef DISCRETE_FLOAT
        const disc_time cycles = (l->t_left + l->sample_time) * l->per_clock;   // (no divide a sample)
#else
        const disc_time cycles = (l->t_left + l->sample_time) / l->t_clock;
#endif
        inc = (int)cycles;
        l->t_left = (cycles - inc) * l->t_clock;
    }
    if ((reset == 0 ? 0 : 1) == l->reset_on_high) {
        disc_lfsr_reset(l, d, 1.0 / (double)l->sample_time, clock, amp, bias);
        return l->out;
    }
    if (d->clock_type == DISC_CLK_ON_F_EDGE || d->clock_type == DISC_CLK_ON_R_EDGE) {
        const int c = clock != 0;
        if (l->last != c) {
            l->last = c;
            if (d->clock_type == c) inc = 1;
        }
    } else if (d->clock_type == DISC_CLK_BY_COUNT)
        inc = (int)clock;
    if (inc > 0) {
        const int noise_feed = feed != 0;
        int fb = 0;
        for (int i = 0; i < inc; i++) {
            fb = (l->reg >> d->bitlength) & 1;
            fb = disc_lfsr_fn(d->function1, fb, noise_feed, 1);
            fb = fb * d->function2_mask;
            l->reg = l->reg << 1;
            l->reg = disc_lfsr_fn(d->function2, fb, l->reg, (1 << d->bitlength) - 1);
            const int fb0 = (l->reg >> d->bitsel0) & 1, fb1 = (l->reg >> d->bitsel1) & 1;
            fb = disc_lfsr_fn(d->function0, fb0, fb1, 1);
            l->reg = disc_lfsr_fn(DISC_LFSR_REPLACE, l->reg, fb << d->bitlength, (2 << d->bitlength) - 1);
        }
        int v = l->out_is_f0 ? (fb & 1) : ((l->reg >> d->output_bit) & 1);
        if (l->invert) v = !v;
        l->out = (v ? amp / 2 : -amp / 2) + bias;
    }
    if (!enable) l->out = 0;
    return l->out;
}

// ---- DISCRETE_SQUAREWFIX: a square wave by time, not by sample ---------------------
typedef struct {
    disc_time sample_step, t_left, t_on, t_off;
    disc_real freq, duty;               // what t_on and t_off were worked out from
    int flip_flop;
    disc_real out;
} disc_sqw_t;
static inline disc_real disc_sqw_step(disc_sqw_t *s, disc_real enable, disc_real freq, disc_real amp, disc_real duty,
                                      disc_real bias) {
    s->t_left -= s->sample_step;
    while (s->t_left <= 0) {                // the phase turns while disabled too
        s->flip_flop = !s->flip_flop;
        s->t_left += s->flip_flop ? s->t_on : s->t_off;
    }
    if (enable) {
        if (freq != s->freq || duty != s->duty) {   // (MAME works them out every sample: the same values)
            s->t_off = (disc_time)1.0 / freq;
            s->t_on = s->t_off * (duty / (disc_time)100.0);
            s->t_off -= s->t_on;
            s->freq = freq;
            s->duty = duty;
        }
        s->out = (s->flip_flop ? amp / (disc_real)2.0 : -(amp / (disc_real)2.0)) + bias;
    } else
        s->out = 0;
    return s->out;
}
// MAME's reset, which ends with a step (the inputs as they are at reset)
static inline void disc_sqw_reset(disc_sqw_t *s, double rate, disc_real enable, disc_real freq, disc_real amp,
                                  disc_real duty, disc_real bias, double phase) {
    s->sample_step = (disc_time)(1.0 / rate);
    s->flip_flop = 1;
    s->t_off = (disc_time)1.0 / freq;
    s->t_left = (disc_time)(phase / 360.0);
    s->t_left = s->t_left - (int)s->t_left;
    s->t_left = s->t_left < 0 ? 1 + s->t_left : s->t_left;
    s->t_left *= s->t_off;
    s->t_on = s->t_off * (duty / (disc_time)100.0);
    s->t_off -= s->t_on;
    s->freq = freq;
    s->duty = duty;
    s->t_left = -s->t_left;
    while (s->t_left <= 0) {
        s->flip_flop = !s->flip_flop;
        s->t_left += s->flip_flop ? s->t_on : s->t_off;
    }
    disc_sqw_step(s, enable, freq, amp, duty, bias);
}

// ---- DISCRETE_SAMPLHOLD -------------------------------------------------------------
typedef struct {
    disc_real last, out;
    int type;
} disc_sh_t;
static inline disc_real disc_sh_step(disc_sh_t *s, disc_real in, disc_real clock) {
    switch (s->type) {
    case DISC_SAMPHOLD_REDGE: if (clock > s->last) s->out = in; break;
    case DISC_SAMPHOLD_FEDGE: if (clock < s->last) s->out = in; break;
    case DISC_SAMPHOLD_HLATCH: if (clock) s->out = in; break;
    case DISC_SAMPHOLD_LLATCH: if (clock == 0) s->out = in; break;
    }
    s->last = clock;
    return s->out;
}
// MAME's reset, which ends with a step
static inline void disc_sh_reset(disc_sh_t *s, int type, disc_real in, disc_real clock) {
    s->out = 0;
    s->last = -1;
    s->type = type;
    disc_sh_step(s, in, clock);
}
