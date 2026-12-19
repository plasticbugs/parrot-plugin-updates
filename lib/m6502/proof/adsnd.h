// license:BSD-3-Clause
// copyright-holders:K.Wilkins,Derrick Renaud
//
// adsnd.h -- Asteroids Deluxe's discrete sound (the thrust and the
// explosions), MAME 0.288's astdelux_discrete (src/mame/atari/asteroid_a.cpp)
// on lib/discrete, node for node in the graph's order. The POKEY makes the
// rest. The board's writes:
//
//   $3600 explode   ad_snd_explode(s, data): volume (data & 0x3c) >> 2,
//                   pitch from data & 0xc0 (asteroid_explode_w)
//   $3C03 latch q3  ad_snd_thrust(s, on): THRUST_EN (the audio latch's Q3)
//   $3E00 noise     ad_snd_noise_reset(s): a one-sample pulse that restarts
//                   the noise's LFSR
//
// Each write first brings the samples up to its time, as MAME's
// update_to_current_time does: through the sample at floor(t * rate), so
// the change counts from the next one (astdelux.c's disc_to()).
// ad_snd_sample() makes one sample, MAME's stream value
// (NODE_90 * 65534 / 1600 / 32768). With DISCRETE_FLOAT and a lower rate,
// the same graph is the cart's (bench.c, README.md "Discrete sound").
#pragma once
#include "discrete/discrete.h"

static const disc_lfsr_desc_t ad_lfsr = {
    DISC_CLK_IS_FREQ, 16, 0, 6, 14, DISC_LFSR_XNOR, DISC_LFSR_OR, DISC_LFSR_REPLACE, 0x000001, 0, 16,
};

typedef struct {
    double rate;
    // the inputs
    disc_real thrust_en;                // DISCRETE_INPUT_LOGIC(ASTEROID_THRUST_EN)
    int pulse;                          // DISCRETE_INPUT_PULSE(ASTEROID_NOISE_RESET, 1)'s data
    disc_real noise_reset;              // and its output
    disc_real explode_data, explode_pitch;   // DISCRETE_INPUTX_DATA: gain 1000/15, and 1 (init 12)
    // the nodes
    disc_lfsr_t noise;
    disc_rc_t rc71, rc85;
    disc_f2_t f73;
    disc_f1_t f74;
    disc_sqw_t sq82;
    disc_sh_t sh83;
    disc_real n70, n72, n80, n81, n84, n90;
} ad_snd_t;

static inline void ad_snd_reset(ad_snd_t *s, double rate) {
    s->rate = rate;
    s->thrust_en = 0;
    s->pulse = 1;
    s->noise_reset = 1;
    s->explode_data = (disc_real)(0 * (1000.0 / 15.0) + 0.0);
    s->explode_pitch = 12 * 1 + 0;
    disc_lfsr_reset(&s->noise, &ad_lfsr, rate, 12000.0, 1.0, 0);
    s->n70 = s->noise.out * (disc_real)(1000.0 * 7.6) + 0;
    disc_rc_reset(&s->rc71, 2200, 1e-6, rate);
    s->n72 = s->rc71.out * s->thrust_en + 0;
    disc_f2_reset(&s->f73, 89.5, 1.0 / 7.6, DISC_FILTER_BANDPASS, rate);
    disc_f1_reset(&s->f74, 160, DISC_FILTER_LOWPASS, rate);
    s->n80 = 12000 / s->explode_pitch;
    s->n81 = 100 / s->explode_pitch;
    disc_sqw_reset(&s->sq82, rate, 1, s->n80, 1.0, s->n81, (disc_real)(1.0 / 2), 0);
    disc_sh_reset(&s->sh83, DISC_SAMPHOLD_REDGE, s->noise.out, s->sq82.out);
    s->n84 = s->sh83.out * s->explode_data + 0;
    disc_rc_reset(&s->rc85, 3042, 1e-6, rate);
    s->n90 = s->f74.y1 + s->rc85.out + 0 + 0;
}

// one sample: the nodes in the graph's order
static inline disc_real ad_snd_sample(ad_snd_t *s) {
    s->noise_reset = (disc_real)s->pulse;   // the pulse input's step
    s->pulse = 1;
    const disc_real noise = disc_lfsr_step(&s->noise, s->noise_reset, s->noise_reset, 12000.0, 1.0, 0, 0);
    s->n70 = noise * (disc_real)(1000.0 * 7.6) + 0;
    const disc_real n71 = disc_rc_step(&s->rc71, s->n70);
    s->n72 = n71 * s->thrust_en + 0;
    const disc_real n73 = disc_f2_step(&s->f73, s->n72, 1);
    const disc_real thrust = disc_f1_step(&s->f74, n73, 1);
    // (n80 = 12000 / pitch and n81 = 100 / pitch, worked out when the pitch changes)
    const disc_real n82 = disc_sqw_step(&s->sq82, 1, s->n80, 1.0, s->n81, (disc_real)(1.0 / 2));
    const disc_real n83 = disc_sh_step(&s->sh83, noise, n82);
    s->n84 = n83 * s->explode_data + 0;
    const disc_real explode = disc_rc_step(&s->rc85, s->n84);
    s->n90 = thrust + explode + 0 + 0;
    return s->n90 * (disc_real)(65534.0 / (1000 + 600)) * (disc_real)(1.0 / 32768.0);
}

// the board's writes (call them after bringing the samples up to now)
static inline void ad_snd_thrust(ad_snd_t *s, int on) { s->thrust_en = on ? 1 : 0; }
static inline void ad_snd_noise_reset(ad_snd_t *s) { s->pulse = 0; }
static inline void ad_snd_explode(ad_snd_t *s, uint8_t data) {
    static const uint8_t pitch[4] = { 12, 6, 3, 5 };
    s->explode_data = (disc_real)(((data & 0x3c) >> 2) * (1000.0 / 15.0) + 0.0);
    s->explode_pitch = pitch[data >> 6];
    s->n80 = 12000 / s->explode_pitch;      // the math nodes on the pitch alone
    s->n81 = 100 / s->explode_pitch;
}
// whether a write would change anything (MAME brings the stream up to
// date only then; the samples come out the same either way)
static inline int ad_snd_explode_changes(const ad_snd_t *s, uint8_t data) {
    static const uint8_t pitch[4] = { 12, 6, 3, 5 };
    return s->explode_data != (disc_real)(((data & 0x3c) >> 2) * (1000.0 / 15.0) + 0.0) ||
           s->explode_pitch != pitch[data >> 6];
}
