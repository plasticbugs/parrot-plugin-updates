// license:BSD-3-Clause
// copyright-holders:Couriersud
//
// lib/ay8910/test.c -- the smoke test of lib/ay8910. No ROMs. It checks:
//   - ay8910_tick against a model written from MAME 0.288's loop line by
//     line (its while loops, the tone's duty cycle, the noise a tick at a
//     time), on random register streams;
//   - ay8910_run against the sum of ay8910_tick over the same ticks, on
//     random streams with writes inside the runs, five chips at once (AY and
//     YM, three outputs and one, the resistor output): with whole-number
//     levels the sums must be equal, and the chips' states after;
//   - all 16 envelope shapes on both chips, against what the datasheet draws;
//   - the noise and envelope skips, and the noise register's period;
//   - MAME's tables: the legacy levels, and every entry of the 3D table on
//     both chips (built here as build_3D_table does it);
//   - the bus: reads with MAME's masks, the latch, the ports and their
//     callbacks, reset, and that a write of the same value isn't queued;
//   - aynet.h against the network worked out directly, against the Popeye
//     plugin's own sums, and against MAME's netlist for Popeye stepped
//     finely; aycart.h's bins, high-pass, scale and clamp.
// Exits 1 on a failure. Build and run (README.md):
//   cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Ilib lib/ay8910/test.c -o /tmp/aytest -lm && /tmp/aytest
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ay8910/ay8910.c"
#include "ay8910/aycart.h"
#include "ay8910/aydac.h"
#include "ay8910/aynet.h"

static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; if (fails < 40) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t seed = 0x2545f491u;
static uint32_t rnd(void) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}
static int rn(int n) { return (int)(rnd() % (uint32_t)n); }

// ---------------------------------------------------------------------------
// a model of MAME's sound_stream_update, written from ay8910.cpp line by line

typedef struct {
    uint8_t regs[16];
    struct { uint32_t period; uint8_t volume; int32_t count; uint8_t duty_cycle, output; } tone[3];
    struct { uint32_t period; int32_t count; int8_t step; uint32_t volume; uint8_t hold, alternate, attack, holding; } env;
    uint32_t rng;
    uint8_t count_noise, prescale_noise;
    uint8_t mask, step;
    const ay8910_t *tables;             // the levels: the lib's (they are checked on their own)
} ref_t;

static void ref_write(ref_t *r, int reg, uint8_t v) {
    r->regs[reg] = v;
    switch (reg) {
    case 0: case 1: r->tone[0].period = (uint32_t)(r->regs[0] | (r->regs[1] & 0xf) << 8); break;
    case 2: case 3: r->tone[1].period = (uint32_t)(r->regs[2] | (r->regs[3] & 0xf) << 8); break;
    case 4: case 5: r->tone[2].period = (uint32_t)(r->regs[4] | (r->regs[5] & 0xf) << 8); break;
    case 8: case 9: case 10: r->tone[reg - 8].volume = v; break;
    case 11: case 12: r->env.period = (uint32_t)(r->regs[11] | r->regs[12] << 8); break;
    case 13:
        r->env.attack = (v & 0x04) ? r->mask : 0x00;
        if ((v & 0x08) == 0) {
            r->env.hold = 1;
            r->env.alternate = r->env.attack;
        } else {
            r->env.hold = v & 0x01;
            r->env.alternate = v & 0x02;
        }
        r->env.step = (int8_t)r->mask;
        r->env.holding = 0;
        r->env.volume = (uint32_t)(r->env.step ^ r->env.attack);
        break;
    default: break;
    }
}

static void ref_reset(ref_t *r) {
    memset(r->tone, 0, sizeof r->tone);
    memset(&r->env, 0, sizeof r->env);
    r->rng = 1;
    r->count_noise = r->prescale_noise = 0;
    for (int i = 0; i < 14; i++) ref_write(r, i, 0);
}

static void ref_init(ref_t *r, const ay8910_t *lib) {
    memset(r, 0, sizeof *r);
    r->tables = lib;
    r->mask = lib->type == AY8910_AY ? 0x0f : 0x1f;
    r->step = lib->type == AY8910_AY ? 2 : 1;
    ref_reset(r);
}

static void ref_tick(ref_t *r, float *out) {
    for (int chan = 0; chan < 3; chan++) {
        const int period = r->tone[chan].period < 1 ? 1 : (int)r->tone[chan].period;
        r->tone[chan].count += 1;
        while (r->tone[chan].count >= period) {
            r->tone[chan].duty_cycle = (r->tone[chan].duty_cycle - 1) & 0x1f;
            r->tone[chan].output = r->tone[chan].duty_cycle & 1;
            r->tone[chan].count -= period;
        }
    }
    if ((++r->count_noise) >= (r->regs[6] & 0x1f)) {
        r->count_noise = 0;
        r->prescale_noise ^= 1;
        if (!r->prescale_noise) r->rng = (r->rng >> 1) | (((r->rng & 1) ^ ((r->rng >> 3) & 1)) << 16);
    }
    int vol_enabled[3];
    for (int chan = 0; chan < 3; chan++)
        vol_enabled[chan] = (r->tone[chan].output | ((r->regs[7] >> chan) & 1)) & ((r->rng & 1) | ((r->regs[7] >> (3 + chan)) & 1));
    if (r->env.holding == 0) {
        const uint32_t period = r->env.period * r->step;
        if ((uint32_t)(++r->env.count) >= period) {
            r->env.count = 0;
            r->env.step--;
            if (r->env.step < 0) {
                if (r->env.hold) {
                    if (r->env.alternate) r->env.attack ^= r->mask;
                    r->env.holding = 1;
                    r->env.step = 0;
                } else {
                    if (r->env.alternate && (r->env.step & (r->mask + 1))) r->env.attack ^= r->mask;
                    r->env.step &= (int8_t)r->mask;
                }
            }
        }
    }
    r->env.volume = (uint32_t)(r->env.step ^ r->env.attack);
    const ay8910_t *t = r->tables;
    if (!t->single) {
        for (int chan = 0; chan < 3; chan++) {
            if (r->tone[chan].volume & 0x10) out[chan] = t->env[chan][vol_enabled[chan] ? r->env.volume : 0];
            else out[chan] = t->vol[chan][vol_enabled[chan] ? r->tone[chan].volume & 0x0f : 0];
        }
    } else {                            // mix_3D
        int e = 0, j[3];
        for (int chan = 0; chan < 3; chan++) {
            if (r->tone[chan].volume & 0x10) {
                e |= 1 << chan;
                j[chan] = vol_enabled[chan] ? (int)r->env.volume : 0;
            } else {
                j[chan] = vol_enabled[chan] ? r->tone[chan].volume & 0x0f : 0;
            }
        }
        if (t->table3d) out[0] = t->table3d[state17(e & 1, j[0]) + 17 * state17(e & 2, j[1]) + 289 * state17(e & 4, j[2])];
        else out[0] = level3d(t, e, j[0], j[1], j[2]);
    }
}

// ---------------------------------------------------------------------------
// MAME's build_3D_table and build_single_table, as ay8910.cpp has them

static void mame_3d(int ay, double rl, int normalize, float *tab) {
    const ay_par_t *par = ay ? &ay_par : &ym_par, *par_env = ay ? &ay_par : &ym_par_env;
    int zero_is_off = ay;
    double mn = 10.0, mx = 0.0;
    double *temp = calloc(8 * 32 * 32 * 32, sizeof *temp);
    for (int e = 0; e < 8; e++) {
        const ay_par_t *p1 = (e & 1) ? par_env : par, *p2 = (e & 2) ? par_env : par, *p3 = (e & 4) ? par_env : par;
        for (int j1 = 0; j1 < p1->count; j1++)
            for (int j2 = 0; j2 < p2->count; j2++)
                for (int j3 = 0; j3 < p3->count; j3++) {
                    double n;
                    if (zero_is_off) {
                        n = (j1 != 0 || (e & 0x01)) ? 1 : 0;
                        n += (j2 != 0 || (e & 0x02)) ? 1 : 0;
                        n += (j3 != 0 || (e & 0x04)) ? 1 : 0;
                    } else {
                        n = 3.0;
                    }
                    double rt = n / par->r_up + 3.0 / par->r_down + 1.0 / rl;
                    double rw = n / par->r_up;
                    rw += 1.0 / p1->res[j1];
                    rt += 1.0 / p1->res[j1];
                    rw += 1.0 / p2->res[j2];
                    rt += 1.0 / p2->res[j2];
                    rw += 1.0 / p3->res[j3];
                    rt += 1.0 / p3->res[j3];
                    int indx = (e << 15) | (j3 << 10) | (j2 << 5) | j1;
                    temp[indx] = rw / rt;
                    if (temp[indx] < mn) mn = temp[indx];
                    if (temp[indx] > mx) mx = temp[indx];
                }
    }
    const float max_output = 1.0f;
    for (int j = 0; j < 32 * 32 * 32 * 8; j++)
        tab[j] = normalize ? (float)(max_output * (((temp[j] - mn) / (mx - mn))) * 3) : (float)(max_output * temp[j]);
    free(temp);
}

static void test_tables(void) {
    // the legacy levels: normalized to -0.125 .. 0.375
    ay8910_config_t cfg = {1789772, AY8910_AY, AY8910_LEGACY_OUTPUT, {0, 0, 0}, NULL, NULL, NULL, NULL};
    static ay8910_t c;
    ay8910_init(&c, &cfg);
    CHECK(c.rate == 223721, "AY rate %u", (unsigned)c.rate);
    CHECK(c.vol[0][0] == -0.125f && c.vol[0][15] == 0.375f, "AY legacy ends %g %g", c.vol[0][0], c.vol[0][15]);
    CHECK(c.env[2][0] == -0.125f && c.env[2][15] == 0.375f, "AY env ends %g %g", c.env[2][0], c.env[2][15]);
    for (int j = 1; j < 16; j++) CHECK(c.vol[1][j] > c.vol[1][j - 1], "AY legacy rises at %d", j);
    cfg.type = AY8910_YM;
    cfg.flags = AY8910_LEGACY_OUTPUT | YM2149_PIN26_LOW;
    cfg.clock = 2000000;
    ay8910_init(&c, &cfg);
    CHECK(c.rate == 125000, "YM pin 26 low rate %u", (unsigned)c.rate);
    CHECK(c.env[0][0] == -0.125f && c.env[0][31] == 0.375f && c.vol[0][15] == 0.375f, "YM legacy ends");
    for (int j = 1; j < 32; j++) CHECK(c.env[1][j] > c.env[1][j - 1], "YM envelope levels rise at %d", j);
    cfg.flags = AY8910_LEGACY_OUTPUT;   // (pin 26 means nothing to an AY)
    cfg.type = AY8910_AY;
    ay8910_init(&c, &cfg);
    CHECK(c.rate == 250000, "AY rate at 2 MHz %u", (unsigned)c.rate);
    // without LEGACY, MAME's levels as they are: fractions of the supply
    cfg.flags = AY8910_DISCRETE_OUTPUT;
    ay8910_init(&c, &cfg);
    CHECK(c.vol[0][0] > 0 && c.vol[0][15] < 1 && c.vol[0][1] > c.vol[0][0] && c.vol[0][0] < c.env[0][0], "unnormalized %g %g", c.vol[0][0], c.env[0][0]);
    // (an RC filter's coefficient: 1 - exp(-1) at one time constant a sample)
    CHECK(fabsf(ay8910_rc_k(1000, 1e-6, 1000) - 0.6321206f) < 1e-6f, "rc_k %g", ay8910_rc_k(1000, 1e-6, 1000));
    // the resistor output: ohms, falling with the volume
    cfg.flags = AY8910_RESISTOR_OUTPUT;
    cfg.res_load[0] = cfg.res_load[1] = cfg.res_load[2] = 2000;
    ay8910_init(&c, &cfg);
    CHECK(c.vol[0][0] > 1e8f && c.vol[0][15] < 10000.0f, "resistances %g %g", c.vol[0][0], c.vol[0][15]);
    for (int j = 1; j < 16; j++) CHECK(c.vol[2][j] < c.vol[2][j - 1] && c.env[2][j] == c.vol[2][j], "resistance at %d", j);

    // every 3D entry, both chips, normalized or not
    float *mame = malloc(8 * 32 * 32 * 32 * sizeof *mame);
    static float tab[AY8910_TABLE3D_N];
    for (int ay = 0; ay < 2; ay++)
        for (int norm = 0; norm < 2; norm++) {
            mame_3d(ay, 1000, norm, mame);
            ay8910_config_t c3 = {1500000, (uint8_t)(ay ? AY8910_AY : AY8910_YM), (uint8_t)(AY8910_SINGLE_OUTPUT | (norm ? AY8910_LEGACY_OUTPUT : 0)), {0, 0, 0}, tab, NULL, NULL, NULL};
            ay8910_init(&c, &c3);
            CHECK((c.table3d != NULL) == (ay != 0), "a table for an AY only");
            int bad = 0, n = 0;
            int cnt_env = ay ? 16 : 32;
            for (int e = 0; e < 8; e++)
                for (int j1 = 0; j1 < ((e & 1) ? cnt_env : 16); j1++)
                    for (int j2 = 0; j2 < ((e & 2) ? cnt_env : 16); j2++)
                        for (int j3 = 0; j3 < ((e & 4) ? cnt_env : 16); j3++) {
                            float want = mame[(e << 15) | (j3 << 10) | (j2 << 5) | j1];
                            float got = level3d(&c, e, j1, j2, j3);
                            if (ay) {
                                float t = tab[state17(e & 1, j1) + 17 * state17(e & 2, j2) + 289 * state17(e & 4, j3)];
                                if (t != want) bad++;
                            }
                            if (got != want) bad++;
                            n++;
                        }
            CHECK(bad == 0, "3D %s norm %d: %d of %d entries differ from MAME's", ay ? "AY" : "YM", norm, bad, n);
        }
    free(mame);                         // (LeakSanitizer, on Linux: macOS's ASan doesn't look for leaks)
#if AY8910_SMALL_3D
    // the small form, against MAME's own table, for loads of every size
    // (with its own random numbers: the tests after see the same as before).
    // Over every load from 1 to 65,535, raw and normalized, it is MAME's
    // table exactly but for 8 entries at the three normalized loads here
    // (47,826, 54,022, 59,566), where the order MAME adds the outputs in
    // moves the float by 1 ulp: those are allowed 1 ulp.
    const uint32_t keep = seed;
    static float small[AY8910_TABLE3D_SMALL_N];
    static const double loads[] = {1000, 1, 47, 470, 2200, 10000, 33000, 65535, 47826, 54022, 59566};
    int ulp_off = 0;
    for (int li = 0; li < (int)(sizeof loads / sizeof loads[0]) + 4; li++)
        for (int norm = 0; norm < 2; norm++) {
            const double rl = li < (int)(sizeof loads / sizeof loads[0]) ? loads[li] : (double)(1 + rn(65535));
            mame_3d(1, rl, norm, mame = malloc(8 * 32 * 32 * 32 * sizeof *mame));
            ay8910_config_t c3 = {1500000, AY8910_AY, (uint8_t)(AY8910_SINGLE_OUTPUT | (norm ? AY8910_LEGACY_OUTPUT : 0)), {(uint16_t)rl, 0, 0}, NULL, NULL, NULL, NULL};
            c3.table3d_small = small;
            ay8910_init(&c, &c3);
            CHECK(c.table3d == NULL && c.table3d_small == small, "the small table taken");
            int bad = 0, n = 0;
            const int known = norm && (rl == 47826 || rl == 54022 || rl == 59566);
            static unsigned char off[AY8910_TABLE3D_N];     // the full table's entries 1 ulp off
            memset(off, 0, sizeof off);
            for (int e = 0; e < 8; e++)
                for (int j1 = 0; j1 < 16; j1++)
                    for (int j2 = 0; j2 < 16; j2++)
                        for (int j3 = 0; j3 < 16; j3++) {
                            float want = mame[(e << 15) | (j3 << 10) | (j2 << 5) | j1];
                            float t = small[small3d(state17(e & 1, j1), state17(e & 2, j2), state17(e & 4, j3))];
                            if (t != want) {
                                const int i = state17(e & 1, j1) + 17 * state17(e & 2, j2) + 289 * state17(e & 4, j3);
                                if (known && fabsf(t - want) <= fabsf(want) * 1.2e-7f) {
                                    ulp_off += !off[i];
                                    off[i] = 1;
                                } else {
                                    bad++;
                                }
                            }
                            n++;
                        }
            CHECK(bad == 0, "the small 3D table, load %g, norm %d: %d of %d entries differ from MAME's", rl, norm, bad, n);
            free(mame);
        }
    CHECK(ulp_off <= 8, "the small 3D table: %d entries 1 ulp off at the three loads", ulp_off);
    // and both given: the full one, as before
    {
        ay8910_config_t c3 = {1500000, AY8910_AY, AY8910_SINGLE_OUTPUT, {0, 0, 0}, tab, NULL, NULL, NULL};
        c3.table3d_small = small;
        ay8910_init(&c, &c3);
        CHECK(c.table3d == tab && c.table3d_small == NULL, "table3d wins");
        c3.type = AY8910_YM;            // (a YM has neither)
        ay8910_init(&c, &c3);
        CHECK(c.table3d == NULL && c.table3d_small == NULL, "a YM's single output: no table");
    }
    // the index: every set of three states once, the whole table
    {
        static unsigned char seen[AY8910_TABLE3D_SMALL_N];
        memset(seen, 0, sizeof seen);
        int bad = 0;
        for (int a = 0; a < 17; a++)
            for (int b = 0; b < 17; b++)
                for (int d = 0; d < 17; d++) {
                    const int i = small3d(a, b, d);
                    if (i < 0 || i >= AY8910_TABLE3D_SMALL_N || i != small3d(d, a, b) || i != small3d(b, d, a)) bad++;
                    else seen[i] = 1;
                }
        int used = 0;
        for (int i = 0; i < AY8910_TABLE3D_SMALL_N; i++) used += seen[i];
        CHECK(bad == 0 && used == AY8910_TABLE3D_SMALL_N, "the small index: %d bad, %d of %d used", bad, used, AY8910_TABLE3D_SMALL_N);
    }
    seed = keep;
#endif
}

// ---------------------------------------------------------------------------
// the noise and envelope skips, a tick at a time

static void test_skips(void) {
    // the register's period, and k shifts at once
    uint32_t r = 1;
    for (uint32_t i = 0; i < 131071u; i++) {
        r = (r >> 1) | (((r ^ (r >> 3)) & 1) << 16);
        CHECK(i == 131070u || r != 1, "the noise repeats after %u", (unsigned)(i + 1));
        if (r == 1 && i != 131070u) break;
    }
    CHECK(r == 1, "the noise's period isn't 131071");
    for (int t = 0; t < 2000; t++) {
        uint32_t x = (rnd() & 0x1ffff) | 1, y = x;
        uint32_t k = 1 + (uint32_t)rn(14);
        for (uint32_t i = 0; i < k; i++) y = (y >> 1) | (((y ^ (y >> 3)) & 1) << 16);
        CHECK(rng_shift(x, k) == y, "%u shifts of %05x", (unsigned)k, (unsigned)x);
    }
    static ay8910_t a, b;
    ay8910_config_t cfg = {1500000, AY8910_AY, AY8910_LEGACY_OUTPUT, {0, 0, 0}, NULL, NULL, NULL, NULL};
    for (int t = 0; t < 3000; t++) {
        cfg.type = (uint8_t)(t & 1);
        ay8910_init(&a, &cfg);
        a.nper = (uint8_t)rn(32);
        a.ncount = (uint8_t)rn(40);     // (past a shorter period, sometimes)
        a.npre = (uint8_t)rn(2);
        a.rng = t == 7 ? 0x1ffff : (rnd() & 0x1ffff) | 1;     // (and once all ones: no change in sight)
        a.eper = (uint32_t)(rn(4) ? rn(5) : rn(70000));
        set_shape(&a, (uint8_t)rn(16));
        a.estep = (int8_t)rn(a.env_mask + 1);
        a.evol = (uint8_t)(a.estep ^ a.eatt);
        a.ecount = rn(3) ? rn(6) : rn(100000);
        b = a;
        uint32_t n = (uint32_t)(rn(4) ? rn(200) : rn(300000));
        noise_skip(&a, n);
        env_skip(&a, n);
        for (uint32_t i = 0; i < n; i++) {
            noise_tick(&b);
            env_tick(&b);
        }
        CHECK(a.ncount == b.ncount && a.npre == b.npre && a.rng == b.rng, "noise skip %u: %d %d %05x, ticks %d %d %05x",
              (unsigned)n, a.ncount, a.npre, (unsigned)a.rng, b.ncount, b.npre, (unsigned)b.rng);
        CHECK(a.ecount == b.ecount && a.estep == b.estep && a.eatt == b.eatt && a.eholding == b.eholding && a.evol == b.evol,
              "envelope skip %u (shape %d)", (unsigned)n, a.sregs[13]);
        // and noise_until says when the bit can change
        a = b;
        int u = noise_until(&a);
        int bit = a.rng & 1;
        for (int i = 1; i < u; i++) {
            noise_tick(&a);
            CHECK((int)(a.rng & 1) == bit, "noise bit changed at %d of %d", i, u);
        }
    }
}

// ---------------------------------------------------------------------------
// the 16 shapes

static void test_shapes(void) {
    static ay8910_t c;
    for (int ym = 0; ym < 2; ym++) {
        ay8910_config_t cfg = {1500000, (uint8_t)ym, AY8910_LEGACY_OUTPUT, {0, 0, 0}, NULL, NULL, NULL, NULL};
        int top = ym ? 31 : 15, steps = top + 1;
        for (int shape = 0; shape < 16; shape++) {
            ay8910_init(&c, &cfg);
            for (int ch = 0; ch < 3; ch++)
                for (int i = 0; i < 32; i++) c.env[ch][i] = (float)i;     // the level is the volume
            ay8910_write(&c, 0, 7, 0x3f);       // tone and noise off: the output is the volume
            ay8910_write(&c, 0, 8, 0x10);
            ay8910_write(&c, 0, 11, 1);         // a step every 2 ticks (AY) or every tick (YM)
            ay8910_write(&c, 0, 13, (uint8_t)shape);
            int per = ym ? 1 : 2;
            int bad = 0;
            for (int i = 0; i < 4 * steps * per; i++) {
                float o[3];
                ay8910_tick(&c, o);
                // the steps taken by the end of this tick, and the volume the datasheet draws for them
                int k = (i + 1) / per, cyc = k / steps, pos = k % steps;
                int up = (shape & 4) != 0, want;
                if (!(shape & 8)) want = cyc == 0 ? (up ? pos : top - pos) : 0;      // one ramp, then 0
                else if (shape & 1) want = cyc == 0 ? (up ? pos : top - pos) : (((shape & 2) != 0) == up ? 0 : top);   // one, then held
                else want = (up ^ ((shape & 2) ? (cyc & 1) : 0)) ? pos : top - pos;    // repeated, turned round or not
                if ((int)o[0] != want) bad++;
            }
            CHECK(bad == 0, "%s shape %d: %d ticks unlike the datasheet's", ym ? "YM" : "AY", shape, bad);
            // and the same over runs
            static ay8910_t t, r;
            ay8910_init(&t, &cfg);
            for (int ch = 0; ch < 3; ch++)
                for (int i = 0; i < 32; i++) t.env[ch][i] = (float)(i + 1);
            r = t;
            for (int pass = 0; pass < 2; pass++) {
                ay8910_t *x = pass ? &r : &t;
                ay8910_write(x, 0, 7, 0x3e);    // tone A on
                ay8910_write(x, 0, 0, 3);
                ay8910_write(x, 0, 8, 0x10);
                ay8910_write(x, 0, 11, (uint8_t)(shape & 3));
                ay8910_write(x, 0, 13, (uint8_t)shape);
            }
            float st[3] = {0, 0, 0}, sr[3] = {0, 0, 0};
            for (int i = 0; i < 700; i++) {
                float o[3];
                ay8910_tick(&t, o);
                st[0] += o[0];
            }
            int left = 700;
            while (left > 0) {
                int n = 1 + rn(40);
                if (n > left) n = left;
                ay8910_run(&r, n, sr);
                left -= n;
            }
            CHECK(st[0] == sr[0], "%s shape %d: runs %g, ticks %g", ym ? "YM" : "AY", shape, sr[0], st[0]);
        }
    }
}

// ---------------------------------------------------------------------------
// random streams: five chips, ticked, run and modelled

#define NCHIPS 5
static ay8910_t tk[NCHIPS], rn_[NCHIPS];
static ref_t model[NCHIPS];
static float tab3d[AY8910_TABLE3D_N];

static const ay8910_config_t chip_cfg[NCHIPS] = {
    {1789772, AY8910_AY, AY8910_LEGACY_OUTPUT, {0, 0, 0}, NULL, NULL, NULL, NULL},
    {2000000, AY8910_YM, AY8910_LEGACY_OUTPUT, {0, 0, 0}, NULL, NULL, NULL, NULL},
    {1500000, AY8910_AY, AY8910_SINGLE_OUTPUT, {0, 0, 0}, tab3d, NULL, NULL, NULL},
    {1500000, AY8910_YM, AY8910_SINGLE_OUTPUT | AY8910_LEGACY_OUTPUT, {0, 0, 0}, NULL, NULL, NULL, NULL},
    {2000000, AY8910_AY, AY8910_RESISTOR_OUTPUT, {2000, 2000, 2000}, NULL, NULL, NULL, NULL},
};

// whole-number levels, so sums are exact (each output's levels apart)
static void whole_levels(ay8910_t *c, int k) {
    for (int ch = 0; ch < 3; ch++) {
        for (int i = 0; i < 16; i++) c->vol[ch][i] = (float)(1 + i + 20 * ch + 100 * k);
        for (int i = 0; i < 32; i++) c->env[ch][i] = (float)(60 + i + 40 * ch + 100 * k);
    }
}

static int same_state(ay8910_t *a, ay8910_t *b) {
    noise_catch_up(a);
    noise_catch_up(b);
    int ok = a->tick == b->tick && !memcmp(a->sregs, b->sregs, sizeof a->sregs);
    for (int ch = 0; ch < 3; ch++)
        ok = ok && a->tper[ch] == b->tper[ch] && a->tcount[ch] == b->tcount[ch] && a->tout[ch] == b->tout[ch] && a->tvol[ch] == b->tvol[ch];
    ok = ok && a->enable == b->enable && a->nper == b->nper && a->ncount == b->ncount && a->npre == b->npre && a->rng == b->rng;
    ok = ok && a->eper == b->eper && a->ecount == b->ecount && a->estep == b->estep && a->evol == b->evol && a->ehold == b->ehold &&
         a->ealt == b->ealt && a->eatt == b->eatt && a->eholding == b->eholding;
    return ok;
}

static int same_as_model(const ay8910_t *a, const ref_t *m) {
    int ok = a->rng == m->rng && a->ncount == m->count_noise && a->npre == m->prescale_noise;
    for (int ch = 0; ch < 3; ch++) ok = ok && a->tout[ch] == m->tone[ch].output && a->tcount[ch] == m->tone[ch].count;
    ok = ok && a->ecount == m->env.count && a->estep == m->env.step && a->evol == m->env.volume && a->eholding == m->env.holding;
    return ok;
}

// a random value for a register, the edges often
static uint8_t pick(int reg) {
    switch (reg) {
    case 0: case 2: case 4: { static const uint8_t v[] = {0, 1, 2, 3, 0xff}; return rn(2) ? v[rn(5)] : (uint8_t)rnd(); }
    case 1: case 3: case 5: return rn(2) ? 0 : (uint8_t)rnd();    // (top bits ignored)
    case 6: return rn(3) ? (uint8_t)rn(3) : (uint8_t)rnd();
    case 7: return (uint8_t)rnd();
    case 8: case 9: case 10: return rn(4) ? (uint8_t)(rn(2) << 4 | rn(16)) : (uint8_t)rnd();
    case 11: return rn(2) ? (uint8_t)rn(4) : (uint8_t)rnd();
    case 12: return rn(4) ? 0 : (uint8_t)rn(3);
    case 13: return (uint8_t)rn(16);
    default: return (uint8_t)rnd();
    }
}

static void test_streams(void) {
    long long ticks = 0, writes = 0, runs = 0;
    for (int trial = 0; trial < 60; trial++) {
        int whole = trial % 4 != 3;     // a quarter with MAME's own levels (and the YM's single output always)
        for (int k = 0; k < NCHIPS; k++) {
            ay8910_init(&tk[k], &chip_cfg[k]);
            if (whole) {
                whole_levels(&tk[k], k);
                if (chip_cfg[k].table3d)
                    for (int i = 0; i < AY8910_TABLE3D_N; i++) tab3d[i] = (float)(i + 1);
            }
            rn_[k] = tk[k];
            ref_init(&model[k], &tk[k]);
        }
        if (!whole) ay8910_init(&tk[2], &chip_cfg[2]), rn_[2] = tk[2];    // (MAME's 3D levels back)
        uint64_t frame_start = 0;
        for (int frame = 0; frame < 40; frame++) {
            int flen = 200 + rn(3000);
            for (int k = 0; k < NCHIPS; k++) {
                // the CPU's writes for the frame, in order, at their ticks
                int nw = rn(60);
                uint64_t at[64];
                for (int i = 0; i < nw; i++) at[i] = frame_start + (uint64_t)rn(flen);
                for (int i = 1; i < nw; i++)    // (sorted)
                    for (int j = i; j > 0 && at[j] < at[j - 1]; j--) { uint64_t x = at[j]; at[j] = at[j - 1]; at[j - 1] = x; }
                struct { uint64_t t; int reg; uint8_t v; } w[64];
                for (int i = 0; i < nw; i++) {
                    w[i].t = at[i];
                    w[i].reg = rn(40) == 0 ? -1 : rn(14);       // -1: a reset
                    w[i].v = w[i].reg >= 0 ? pick(w[i].reg) : 0;
                    if (w[i].reg >= 0) {
                        ay8910_write(&tk[k], w[i].t, w[i].reg, w[i].v);
                        ay8910_write(&rn_[k], w[i].t, w[i].reg, w[i].v);
                    } else {
                        ay8910_reset(&tk[k], w[i].t);
                        ay8910_reset(&rn_[k], w[i].t);
                    }
                }
                writes += nw;
                // ticked, beside the model fed the same writes at the same ticks
                float st[3] = {0, 0, 0};
                int wi = 0, bad = 0;
                for (int i = 0; i < flen; i++) {
                    uint64_t t = frame_start + (uint64_t)i;
                    while (wi < nw && w[wi].t <= t) {
                        if (w[wi].reg >= 0) ref_write(&model[k], w[wi].reg, w[wi].v);
                        else ref_reset(&model[k]);
                        wi++;
                    }
                    float o[3], m[3];
                    ay8910_tick(&tk[k], o);
                    ref_tick(&model[k], m);
                    for (int x = 0; x < ay8910_outputs(&tk[k]); x++) {
                        if (o[x] != m[x]) bad++;
                        st[x] += o[x];
                    }
                }
                CHECK(bad == 0, "trial %d frame %d chip %d: %d ticks unlike MAME's loop", trial, frame, k, bad);
                CHECK(same_as_model(&tk[k], &model[k]), "trial %d frame %d chip %d: state unlike MAME's loop", trial, frame, k);
                // run, in random pieces
                float sr[3] = {0, 0, 0};
                int left = flen;
                while (left > 0) {
                    int n = rn(3) ? 1 + rn(64) : 1 + rn(2000);
                    if (n > left) n = left;
                    ay8910_run(&rn_[k], n, sr);
                    left -= n;
                    runs++;
                }
                for (int x = 0; x < ay8910_outputs(&tk[k]); x++) {
                    if (whole && k != 3) CHECK(sr[x] == st[x], "trial %d frame %d chip %d out %d: runs %.1f, ticks %.1f", trial, frame, k, x, sr[x], st[x]);
                    else CHECK(fabs(sr[x] - st[x]) <= 1e-4 * (fabs(st[x]) + flen), "trial %d frame %d chip %d out %d: runs %g, ticks %g",
                               trial, frame, k, x, sr[x], st[x]);
                }
                CHECK(same_state(&rn_[k], &tk[k]), "trial %d frame %d chip %d: state after runs", trial, frame, k);
                CHECK(ay8910_queued(&rn_[k]) == 0 && rn_[k].early == 0, "queue left %d, early %u", ay8910_queued(&rn_[k]), (unsigned)rn_[k].early);
                ticks += flen;
            }
            frame_start += (uint64_t)flen;
        }
    }
    printf("ay8910: %lld ticks of 5 chips' random streams (%lld writes, %lld runs)\n", ticks, writes, runs);
}

#if AY8910_SMALL_3D
// the small table in use: two single-output chips, the full table and the
// small, fed the same random writes and runs, make the same sums, and the
// same cart samples through aycart
static void test_small_streams(void) {
    static float full[AY8910_TABLE3D_N], small[AY8910_TABLE3D_SMALL_N];
    static ay8910_t a, b;
    long long ticks = 0;
    int bad = 0, pcm_bad = 0;
    for (int trial = 0; trial < 12; trial++) {
        ay8910_config_t cfg = {1500000, AY8910_AY, (uint8_t)(AY8910_SINGLE_OUTPUT | (trial & 1 ? AY8910_LEGACY_OUTPUT : 0)),
                               {(uint16_t)(trial < 2 ? 0 : 1 + rn(20000)), 0, 0}, full, NULL, NULL, NULL};
        ay8910_init(&a, &cfg);
        cfg.table3d = NULL;
        cfg.table3d_small = small;
        ay8910_init(&b, &cfg);
        aycart_t sa, sb;
        aycart_init(&sa, a.rate, 60359, 100, 3579545, 2, 15.0f, 2000.0f);
        sb = sa;
        uint64_t tick = 0;
        for (int frame = 0; frame < 60; frame++) {
            const int nw = rn(40);
            uint64_t at = tick;
            for (int i = 0; i < nw; i++) {     // (in order, as a board's are)
                const int reg = rn(14);
                const uint8_t v = pick(reg);
                at += (uint64_t)rn(80);
                ay8910_write(&a, at, reg, v);
                ay8910_write(&b, at, reg, v);
            }
            for (int k = 0; k < 5; k++) {   // 5 samples a frame of 3,000 ticks or so
                float xa = 0, xb = 0;
                for (int bin = 0; bin < 2; bin++) {
                    const int n = aycart_ticks(&sa);
                    (void)aycart_ticks(&sb);
                    float s1 = 0, s2 = 0;
                    ay8910_run(&a, n, &s1);
                    ay8910_run(&b, n, &s2);
                    bad += s1 != s2;
                    xa += s1 / (float)n;
                    xb += s2 / (float)n;
                    tick += (uint64_t)n;
                    ticks += n;
                }
                pcm_bad += aycart_sample(&sa, xa * 0.5f) != aycart_sample(&sb, xb * 0.5f);
            }
            // the rest of the frame
            int left = 3000 - (int)(tick % 3000);
            while (left > 0) {
                const int n = left < 700 ? left : 1 + rn(700);
                float s1 = 0, s2 = 0;
                ay8910_run(&a, n, &s1);
                ay8910_run(&b, n, &s2);
                bad += s1 != s2;
                tick += (uint64_t)n;
                ticks += n;
                left -= n;
            }
        }
    }
    CHECK(bad == 0 && pcm_bad == 0, "the small table: %d runs and %d cart samples unlike the full table's", bad, pcm_bad);
    printf("ay8910: the small single-output table: %lld ticks the same as the full table's\n", ticks);
}
#endif

// ---------------------------------------------------------------------------
// the bus

static int pw_count, pw_port[16];
static uint8_t pw_val[16];
static uint8_t port_in[2] = {0x5a, 0xa5};
static void port_w(void *user, int port, uint8_t v) {
    (void)user;
    if (pw_count < 16) { pw_port[pw_count] = port; pw_val[pw_count] = v; }
    pw_count++;
}
static uint8_t port_r(void *user, int port) { (void)user; return port_in[port]; }

static void test_bus(void) {
    static ay8910_t c;
    ay8910_config_t cfg = {1789772, AY8910_AY, AY8910_LEGACY_OUTPUT, {0, 0, 0}, NULL, NULL, port_w, port_r};
    pw_count = 0;
    ay8910_init(&c, &cfg);
    CHECK(pw_count == 2 && pw_port[0] == 0 && pw_val[0] == 0xff && pw_port[1] == 1 && pw_val[1] == 0xff, "power on: ports to inputs (%d)", pw_count);
    CHECK(ay8910_data_r(&c) == 0xff, "nothing latched reads 0xff");
    // every register with 0xff, read back through the latch: MAME's masks
    static const uint8_t mask[16] = {0xff, 0x0f, 0xff, 0x0f, 0xff, 0x0f, 0x1f, 0xff, 0x1f, 0x1f, 0x1f, 0xff, 0xff, 0x0f, 0xff, 0xff};
    for (int r = 0; r < 14; r++) {
        if (r == 7) continue;
        ay8910_address_w(&c, (uint8_t)r);
        ay8910_data_w(&c, 10, 0xff);
        CHECK(ay8910_data_r(&c) == mask[r], "AY reg %d reads %02x", r, ay8910_data_r(&c));
    }
    // the ports: inputs read through port_r
    ay8910_address_w(&c, 14);
    CHECK(ay8910_data_r(&c) == 0x5a, "port A in");
    ay8910_address_w(&c, 15);
    CHECK(ay8910_data_r(&c) == 0xa5, "port B in");
    pw_count = 0;
    ay8910_address_w(&c, 14);
    ay8910_data_w(&c, 10, 0x12);        // an input: no callback
    CHECK(pw_count == 0, "a write to an input port called back");
    ay8910_address_w(&c, 7);
    ay8910_data_w(&c, 10, 0x40);        // port A an output: its register goes out
    CHECK(pw_count == 1 && pw_port[0] == 0 && pw_val[0] == 0x12, "port A to output: %d %02x", pw_count, pw_val[0]);
    ay8910_data_w(&c, 10, 0x40);        // the same: nothing
    CHECK(pw_count == 1, "reg 7 again called back");
    ay8910_address_w(&c, 14);
    ay8910_data_w(&c, 10, 0x34);
    ay8910_data_w(&c, 10, 0x34);        // an output port is written every time
    CHECK(pw_count == 3 && pw_val[2] == 0x34, "port A writes %d", pw_count);
    CHECK(ay8910_data_r(&c) == 0x5a, "an output port still reads its input");
    ay8910_address_w(&c, 7);
    ay8910_data_w(&c, 10, 0x80);        // A back to input (0xff), B out
    CHECK(pw_count == 5 && pw_port[3] == 0 && pw_val[3] == 0xff && pw_port[4] == 1 && pw_val[4] == 0xa5, "ports swap %d", pw_count);
    ay8910_address_w(&c, 15);
    ay8910_data_w(&c, 10, 0x66);
    CHECK(pw_count == 6 && pw_port[5] == 1 && pw_val[5] == 0x66, "port B out %d", pw_count);
    ay8910_address_w(&c, 14);
    ay8910_data_w(&c, 10, 0x77);        // A an input again
    CHECK(pw_count == 6, "port A in called back");
    // the latch: a top nibble other than 0 latches nothing
    ay8910_address_w(&c, 0x12);
    CHECK(ay8910_data_r(&c) == 0xff, "address 0x12 latched");
    ay8910_data_w(&c, 10, 0x77);
    CHECK(c.regs[2] == 0xff && c.regs[7] == 0x80, "a write through no latch landed");
    ay8910_address_w(&c, 0x02);
    CHECK(ay8910_data_r(&c) == 0xff, "reg 2 after");
    // the same value again isn't queued (but the shape is)
    int q = ay8910_queued(&c);
    ay8910_write(&c, 20, 2, 0xff);
    ay8910_write(&c, 20, 8, 0xff);
    CHECK(ay8910_queued(&c) == q, "a write of the same value was queued");
    ay8910_write(&c, 20, 13, 0x0f);
    ay8910_write(&c, 20, 13, 0x0f);
    CHECK(ay8910_queued(&c) == q + 2, "the shape again wasn't queued");
    ay8910_write(&c, 20, 14, 0x99);     // ports: never queued
    CHECK(ay8910_queued(&c) == q + 2, "a port write was queued");
    // reset: ports to inputs, registers 0-13 cleared, 14 and 15 kept, nothing latched
    pw_count = 0;
    ay8910_reset(&c, 30);
    CHECK(pw_count == 2 && pw_val[0] == 0xff && pw_val[1] == 0xff, "reset's port callbacks %d", pw_count);
    CHECK(ay8910_data_r(&c) == 0xff, "reset latched something");
    int zero = 1;
    for (int r = 0; r < 14; r++) zero = zero && ay8910_read(&c, r) == 0;
    CHECK(zero, "reset left registers");
    CHECK(c.regs[14] == 0x99 && c.regs[15] == 0x66, "reset changed the port registers");
    float s[3] = {0, 0, 0};
    ay8910_run(&c, 60, s);
    // (shape 0 at period 0: down a step a tick, then held at 0)
    CHECK(c.tper[0] == 0 && c.tvol[0] == 0 && c.eholding && c.evol == 0 && c.rng == 1 && ay8910_queued(&c) == 0, "reset's sound");
    // a YM reads back what was written
    cfg.type = AY8910_YM;
    ay8910_init(&c, &cfg);
    for (int r = 0; r < 14; r++) {
        if (r == 7) continue;
        ay8910_write(&c, 0, r, 0xff);
        CHECK(ay8910_read(&c, r) == 0xff, "YM reg %d reads %02x", r, ay8910_read(&c, r));
    }
    // a full queue makes its oldest write early instead of losing it
    cfg.type = AY8910_AY;
    ay8910_init(&c, &cfg);
    for (int i = 0; i < AY8910_QUEUE + 5; i++) ay8910_write(&c, 1000 + (uint64_t)i, 13, 0x08);
    CHECK(ay8910_queued(&c) == AY8910_QUEUE && c.early == 5 && c.qmax == AY8910_QUEUE, "full queue %d early %u", ay8910_queued(&c), (unsigned)c.early);
    // ticks keep their order past 2^32
    ay8910_init(&c, &cfg);
    c.tick = 0xfffffff0u;
    ay8910_write(&c, 0x100000005ull, 8, 0x0f);
    ay8910_run(&c, 0x14, s);
    CHECK(c.tvol[0] == 0 && c.tick == 0x100000004ull, "a write past 2^32 made early");
    ay8910_run(&c, 1, s);
    CHECK(c.tvol[0] == 0x0f, "a write past 2^32 not made");
}

// a long stretch with the noise heard by nothing: what it owes is run as it goes
static void test_owed_noise(void) {
    static ay8910_t a, b;
    ay8910_config_t cfg = {1500000, AY8910_AY, AY8910_LEGACY_OUTPUT, {0, 0, 0}, NULL, NULL, NULL, NULL};
    ay8910_init(&a, &cfg);
    whole_levels(&a, 0);
    ay8910_write(&a, 0, 6, 3);
    ay8910_write(&a, 0, 7, 0x3a);       // tone A and noise B on; B silent
    ay8910_write(&a, 0, 0, 77);
    ay8910_write(&a, 0, 8, 12);
    ay8910_write(&a, 100000, 9, 9);     // B heard at last
    b = a;
    float sa[3] = {0, 0, 0}, sb[3] = {0, 0, 0}, o[3];
    for (int i = 0; i < 150000; i++) {
        ay8910_tick(&a, o);
        for (int x = 0; x < 3; x++) sa[x] += o[x];
    }
    for (int left = 150000; left > 0;) {
        int n = 1 + rn(500);
        if (n > left) n = left;
        ay8910_run(&b, n, sb);
        left -= n;
        CHECK(b.npend < NOISE_OWED_MAX, "owed %u", (unsigned)b.npend);
    }
    CHECK(sa[0] == sb[0] && sa[1] == sb[1] && sa[2] == sb[2], "owed noise: runs %g %g, ticks %g %g", sb[0], sb[1], sa[0], sa[1]);
    CHECK(same_state(&a, &b), "owed noise: state");
}

// ---------------------------------------------------------------------------
// aynet.h: a leg's Norton source against the network worked out directly;
// Popeye's network against the Popeye plugin's own sums (ppsnd.c, copied
// here) and against the whole of MAME's netlist (nl_popeye.cpp's parts, up
// to the output node) stepped finely; legs tied straight to the output

// the leg worked out directly: the AY's r from v, r_load, then r_series
static void norton(double v, double r, double rl, double rs, double *i, double *g) {
    double vth = v, rth = r;
    if (rl > 0) {
        vth = v * rl / (r + rl);
        rth = r * rl / (r + rl);
    }
    rth += rs;
    *i = vth / rth;
    *g = 1.0 / rth;
}

static void test_aynet_norton(void) {
    static const double rls[] = {0, 470, 1000, 2000, 10000, 100000}, rss[] = {0, 100, 2000, 47000};
    aynet_t net;
    aynet_init(&net, 12000);
    double worst_i = 0, worst_g = 0;
    for (int t = 0; t < 4000; t++) {
        const double v = 3 + rn(10), rl = rls[rn(6)], rs = rss[rn(4)], r = 50 * pow(2e4, rn(1000) / 1000.0);
        net.n = 0;
        aynet_leg(&net, v, rl, rs, 10000, 0);
        double i, g;
        norton(v, r, rl, rs, &i, &g);
        const float ai = aynet_current(&net, 0, r), ag = net.leg[0].g0 + net.leg[0].gi * ai;
        worst_i = fmax(worst_i, fabs(ai - i) / i);
        worst_g = fmax(worst_g, fabs(ag - g) / g);
    }
    CHECK(worst_i < 2e-7 && worst_g < 2e-6, "aynet: a leg's current off by %g, its conductance by %g (relative)", worst_i, worst_g);
}

// the Popeye plugin's ppsnd_bin (ppsnd.c, 0.1.0), its arithmetic as it is
typedef struct { float dt_c, va; } pp_ref_t;
static float pp_ref_bin(pp_ref_t *r, float ia, float ib, float ic) {
    const float G_OA = 1.0f / 20000.0f, G_OB = 1.0f / 30000.0f, G_OC = 1.0f / 30000.0f;
    const float G_OUT = 1.0f / 120000.0f + 1.0f / 255000.0f;
    const float kb = G_OB / (2.5e-4f + 0.1f * ib + G_OB);
    const float kc = G_OC / (2.5e-4f + 0.1f * ic + G_OC);
    const float d = 1.0f / (G_OA + G_OB + G_OC + G_OUT - kb * G_OB - kc * G_OC);
    const float p = (kb * ib + kc * ic) * d;
    const float g = 2.5e-4f + 0.1f * ia + G_OA - G_OA * G_OA * d;
    const float target = (ia + G_OA * p) / g;
    const float a = g * r->dt_c;
    r->va += (target - r->va) * (1.0f - expf(-a));
    return G_OA * r->va * d + p;
}

// Popeye's network (nl_popeye.cpp): R52, R53, R51 and C4 for A, 2k, 2k
// and 30k for B and C (their 330 pF settle in a microsecond), R61 and the
// output stage's bias through C7
static void pp_net(aynet_t *net, double bin_hz) {
    aynet_init(net, bin_hz);
    aynet_load(net, 120000);
    aynet_load(net, 255000);
    aynet_leg(net, 5.0, 2000, 2000, 20000, (double)0.047e-6f);
    aynet_leg(net, 5.0, 2000, 2000, 30000, 0);
    aynet_leg(net, 5.0, 2000, 2000, 30000, 0);
}

// the currents an AY's levels give (its resistances from the lib, as Popeye's)
static float pp_levels[16];
static void pp_currents(const aynet_t *net) {
    ay8910_t ay;
    ay8910_config_t cfg = {2000000, AY8910_AY, AY8910_RESISTOR_OUTPUT, {2000, 2000, 2000}, NULL, NULL, NULL, NULL};
    ay8910_init(&ay, &cfg);
    for (int k = 0; k < 16; k++) pp_levels[k] = aynet_current(net, 0, ay.vol[0][k]);
}

// a bin's mean current: a level, or a mix of two (a tone in the bin)
static float pp_mean(void) {
    const float a = pp_levels[rn(16)], b = pp_levels[rn(16)];
    const float f = (float)rn(1001) / 1000.0f;
    return a * f + b * (1 - f);
}

static void test_aynet_popeye(void) {
    const double bin_hz = 11861.0;
    aynet_t net;
    pp_net(&net, bin_hz);
    pp_currents(&net);
    pp_ref_t ref = {(float)(1.0 / bin_hz / 0.047e-6f), 0};
    double worst = 0, peak = 0;
    for (int b = 0; b < 300000; b++) {
        float i[3] = {pp_mean(), pp_mean(), pp_mean()};
        if (rn(64) == 0) i[0] = i[1] = i[2] = pp_levels[0];        // silence now and then
        const float x = aynet_bin(&net, i), y = pp_ref_bin(&ref, i[0], i[1], i[2]);
        worst = fmax(worst, fabs(x - y));
        peak = fmax(peak, fabs(y));
    }
    CHECK(worst <= 2e-6 * peak, "aynet: Popeye's network off the plugin's by %g V (its peak %g V)", worst, peak);
    // the currents Popeye's ppsnd.c puts in the tables: 5 / (2 R + 2000)
    ay8910_t a, b;
    ay8910_config_t cfg = {2000000, AY8910_AY, AY8910_RESISTOR_OUTPUT, {2000, 2000, 2000}, NULL, NULL, NULL, NULL};
    ay8910_init(&a, &cfg);
    ay8910_init(&b, &cfg);
    for (int k = 0; k < 3; k++) aynet_tables(&net, k, &a, k);
    double tw = 0;
    for (int c = 0; c < 3; c++) {
        for (int l = 0; l < 16; l++) tw = fmax(tw, fabs(a.vol[c][l] - 5.0 / (2.0 * b.vol[c][l] + 2000.0)) / a.vol[c][l]);
        for (int l = 0; l < 32; l++) tw = fmax(tw, fabs(a.env[c][l] - 5.0 / (2.0 * b.env[c][l] + 2000.0)) / a.env[c][l]);
    }
    CHECK(tw < 2e-7, "aynet: the tables' currents off Popeye's by %g (relative)", tw);
}

// Gaussian elimination, n unknowns (in place)
static void solve(int n, double a[][9], double *x) {
    for (int c = 0; c < n; c++) {
        int p = c;
        for (int r = c + 1; r < n; r++)
            if (fabs(a[r][c]) > fabs(a[p][c])) p = r;
        for (int k = 0; k <= n; k++) {
            const double t = a[c][k];
            a[c][k] = a[p][k];
            a[p][k] = t;
        }
        for (int r = c + 1; r < n; r++) {
            const double f = a[r][c] / a[c][c];
            for (int k = c; k <= n; k++) a[r][k] -= f * a[c][k];
        }
    }
    for (int c = n - 1; c >= 0; c--) {
        double t = a[c][n];
        for (int k = c + 1; k < n; k++) t -= a[c][k] * x[k];
        x[c] = t / a[c][c];
    }
}

// MAME's netlist for Popeye up to its output node, every part as
// nl_popeye.cpp has it, stepped by backward Euler: nodes 0-2 the AY's side
// of R52/R55/R58, 3-5 C4/C5/C6, 6 the output node (C40, R61, and the
// output stage's 255k through C7, a short at these rates)
static double nl_v[7];
static void nl_step(const double r_ay[3], double h, double c40) {
    static const double r_load[3] = {2000, 2000, 2000}, r_ser[3] = {2000, 2000, 2000}, r_mix[3] = {20000, 30000, 30000};
    static const double cap[3] = {0.047e-6, 330e-12, 330e-12};
    double a[7][9];
    memset(a, 0, sizeof a);
    for (int k = 0; k < 3; k++) {
        const double gay = 1 / r_ay[k], gl = 1 / r_load[k], gs = 1 / r_ser[k], gm = 1 / r_mix[k];
        a[k][k] += gay + gl + gs;           // the AY's side: from 5 V, to ground, on to the capacitor's node
        a[k][3 + k] -= gs;
        a[k][7] += gay * 5.0;
        a[3 + k][3 + k] += gs + gm + cap[k] / h;
        a[3 + k][k] -= gs;
        a[3 + k][6] -= gm;
        a[3 + k][7] += cap[k] / h * nl_v[3 + k];
        a[6][6] += gm;
        a[6][3 + k] -= gm;
    }
    a[6][6] += 1 / 120000.0 + 1 / 255000.0 + c40 / h;
    a[6][7] += c40 / h * nl_v[6];
    double x[7];
    double m[7][9];
    for (int r = 0; r < 7; r++) {
        for (int k = 0; k < 7; k++) m[r][k] = a[r][k];
        m[r][7] = a[r][7];
    }
    // (solve wants the right side in column n: here 7)
    solve(7, m, x);
    memcpy(nl_v, x, sizeof x);
}

// c40: the output node's capacitor (aynet leaves it out: with Popeye's
// 680 pF the output lags a bin's step by about 6 us, a pole near 28 kHz)
static void netlist_run(double c40, double *worst, double *peak, double *db) {
    const double bin_hz = 11861.0;
    const int steps = 400;              // a bin, finely
    aynet_t net;
    pp_net(&net, bin_hz);
    ay8910_t ay;
    ay8910_config_t cfg = {2000000, AY8910_AY, AY8910_RESISTOR_OUTPUT, {2000, 2000, 2000}, NULL, NULL, NULL, NULL};
    ay8910_init(&ay, &cfg);
    memset(nl_v, 0, sizeof nl_v);
    double err2 = 0, sig2 = 0;
    *worst = *peak = 0;
    int lv[3] = {0, 0, 0};
    for (int b = 0; b < 6000; b++) {
        // each output's level for the bin: held for a while, then another (a tone, slowly)
        for (int k = 0; k < 3; k++)
            if (rn(8) == 0) lv[k] = rn(16);
        double r[3];
        float i[3];
        for (int k = 0; k < 3; k++) {
            r[k] = ay.vol[k][lv[k]];
            i[k] = aynet_current(&net, k, r[k]);
        }
        for (int s = 0; s < steps; s++) nl_step(r, 1.0 / bin_hz / steps, c40);
        const float x = aynet_bin(&net, i);
        if (b < 200) continue;          // (both from rest: the first bins settle)
        const double e = x - nl_v[6];
        *worst = fmax(*worst, fabs(e));
        *peak = fmax(*peak, fabs(nl_v[6]));
        err2 += e * e;
        sig2 += nl_v[6] * nl_v[6];
    }
    *db = 10 * log10(sig2 / (err2 + 1e-30));
}

static void test_aynet_netlist(void) {
    double worst, peak, db;
    netlist_run(0, &worst, &peak, &db);
    CHECK(worst < 1e-3 * peak, "aynet: Popeye's network off MAME's netlist by %g V at worst (its peak %g V)", worst, peak);
    printf("aynet: Popeye's network against its netlist without C40: worst %.2g V of %.2g V, %.0f dB under\n", worst, peak, db);
    netlist_run(680e-12, &worst, &peak, &db);
    CHECK(worst < 2e-2 * peak && db > 40, "aynet: Popeye's network off MAME's netlist with C40 by %g V at worst (%.0f dB under)", worst, db);
    printf("aynet: and with C40, which it leaves out: worst %.2g V, %.0f dB under\n", worst, db);
}

static void test_aynet_tied(void) {
    aynet_t net;
    aynet_init(&net, 12000);
    aynet_load(&net, 10000);
    aynet_leg(&net, 5.0, 1000, 0, 0, 0);       // tied straight to the output
    aynet_leg(&net, 5.0, 0, 470, 0, 0);
    aynet_leg(&net, 5.0, 2200, 1000, 0, 1e-6); // (a capacitor needs a mixing resistor: none here)
    double worst = 0;
    for (int t = 0; t < 1000; t++) {
        const double r[3] = {100 + rn(100000), 100 + rn(100000), 100 + rn(100000)};
        static const double rl[3] = {1000, 0, 2200}, rs[3] = {0, 470, 1000};
        float i[3];
        double si = 0, sg = 1 / 10000.0;
        for (int k = 0; k < 3; k++) {
            double ii, gg;
            norton(5.0, r[k], rl[k], rs[k], &ii, &gg);
            si += ii;
            sg += gg;
            i[k] = aynet_current(&net, k, r[k]);
        }
        worst = fmax(worst, fabs(aynet_bin(&net, i) - si / sg) / (si / sg));
    }
    CHECK(worst < 1e-5, "aynet: tied legs off by %g (relative)", worst);
    CHECK(aynet_leg(&net, 5, 1, 1, 1, 0) == 3 && net.n == 4, "aynet: the fourth leg");
    while (net.n < AYNET_LEGS) aynet_leg(&net, 5, 1, 1, 1, 0);
    CHECK(aynet_leg(&net, 5, 1, 1, 1, 0) == -1, "aynet: a leg past AYNET_LEGS");
}

// aycart.h: the bins' ticks, the high-pass, the scale and the clamp
static void test_aycart(void) {
    aycart_t s;
    aycart_init(&s, 250000, 60359, 100, 3579545, 2, 15.0f, 1300.0f);
    uint64_t made = 0;
    const uint64_t bins = 10000000;
    int lo = 1 << 30, hi = 0;
    for (uint64_t b = 0; b < bins; b++) {
        const int n = aycart_ticks(&s);
        made += (uint64_t)n;
        if (n < lo) lo = n;
        if (n > hi) hi = n;
    }
    CHECK(made == bins * s.num / s.den && hi - lo == 1, "aycart: %llu ticks in %llu bins, %llu wanted (bins of %d to %d)",
          (unsigned long long)made, (unsigned long long)bins, (unsigned long long)(bins * s.num / s.den), lo, hi);
    CHECK(fabs(aycart_bin_hz(&s) - 2 * 100.0 * 3579545 / 60359) < 1e-6, "aycart: bins a second");
    // the resting level goes; a tone of 1 kHz stays, 64 to a level
    aycart_init(&s, 250000, 60359, 100, 3579545, 2, 15.0f, 1300.0f);
    int16_t last = 0;
    int peak = 0;
    for (int k = 0; k < (int)s.sample_hz * 2; k++) last = aycart_sample(&s, 0.4f);
    for (int k = 0; k < (int)s.sample_hz; k++) {
        const int16_t v = aycart_sample(&s, 0.4f + 0.1f * sinf(2 * 3.14159265f * 1000.0f * (float)k / (float)s.sample_hz));
        if (k > (int)s.sample_hz / 2 && abs(v) > peak) peak = abs(v);
    }
    CHECK(abs(last) <= 1 && abs(peak - (int)(0.1 * 1300 * 64)) < 0.01 * 0.1 * 1300 * 64, "aycart: rest %d, a 1 kHz tone's peak %d of %d",
          last, peak, (int)(0.1 * 1300 * 64));
    aycart_init(&s, 250000, 60359, 100, 3579545, 2, 15.0f, 1300.0f);
    CHECK(aycart_sample(&s, 1.0f) == 32767, "aycart: the clamp up");
    aycart_init(&s, 250000, 60359, 100, 3579545, 2, 15.0f, 1300.0f);
    CHECK(aycart_sample(&s, -1.0f) == -32767, "aycart: the clamp down");
}

// ---------------------------------------------------------------------------
// aydac.h

// the Jungle King plugin's own sums (its src/jksnd.c: the DAC's part of
// bin() and vol_of), to check aydac against
static uint8_t jkr_gate = 1, jkr_dac, jkr_dacvol = 0xff;
static float jkr_vol;
static float jkr_vol_of(uint8_t v) {
    static const double r[8] = {680e3, 330e3, 150e3, 82e3, 39e3, 20e3, 10e3, 4.7e3};
    double g = 0, i = 0;
    const int data = v ^ 0xff;
    for (int b = 0; b < 8; b++) {
        g += 1.0 / r[b];
        if (data >> b & 1) i += 3.4 / r[b];
    }
    return (float)(i / g * 9637.0 / 32768.0);
}
typedef struct { uint32_t t; uint8_t kind, value; } jkr_ev_t;
static jkr_ev_t jkr_q[512];
static uint32_t jkr_head, jkr_tail;
static float jkr_level(void) { return jkr_gate ? 0.15f * jkr_vol * (2.0f * jkr_dac / 256.0f - 1.0f) : 0.0f; }
static void jkr_bin(uint32_t t0, uint32_t t1, float *dmean, float *gmean) {
    float dsum = 0, gsum = 0;
    uint32_t t = t0;
    while (jkr_tail != jkr_head) {
        const jkr_ev_t *e = &jkr_q[jkr_tail & 511];
        if ((int32_t)(e->t - t1) >= 0) break;
        if ((int32_t)(e->t - t) > 0) {
            const float d = (float)(e->t - t);
            dsum += jkr_level() * d;
            gsum += jkr_gate * d;
            t = e->t;
        }
        if (e->kind == 0) jkr_dac = e->value;
        else if (e->kind == 1) jkr_vol = jkr_vol_of(jkr_dacvol = e->value);
        else jkr_gate = e->value;
        jkr_tail++;
    }
    const float d = (float)(t1 - t);
    dsum += jkr_level() * d;
    gsum += jkr_gate * d;
    const float span = (float)(t1 - t0);
    *dmean = dsum / span;
    *gmean = gsum / span;
}

// the same board on aydac.h: kinds 0 the code, 1 the volume, 2 the gate
static const double jk_ladder[8] = {680e3, 330e3, 150e3, 82e3, 39e3, 20e3, 10e3, 4.7e3};
static uint8_t jd_gate, jd_dac;
static float jd_vol;
static int jd_applied;
static void jd_apply(void *user, int kind, uint8_t v, float *level) {
    (void)user;
    jd_applied++;
    if (kind == 0) jd_dac = v;
    else if (kind == 1) jd_vol = (float)(aydac_r1(8, jk_ladder, 3.4, v ^ 0xffu, 0, 0, 0) * 9637.0 / 32768.0);
    else jd_gate = v;
    level[0] = jd_gate ? 0.15f * jd_vol * (2.0f * jd_dac / 256.0f - 1.0f) : 0.0f;
    level[1] = jd_gate;
}

static void test_aydac(void) {
    // the ladder: Jungle King's volumes, all 256, as the plugin works them out
    int bad = 0;
    for (unsigned v = 0; v < 256; v++)
        bad += (float)(aydac_r1(8, jk_ladder, 3.4, v ^ 0xffu, 0, 0, 0) * 9637.0 / 32768.0) != jkr_vol_of((uint8_t)v);
    CHECK(bad == 0, "aydac_r1: %d of Jungle King's 256 volumes unlike its own", bad);
    // a ladder with a bias and a ground resistor: no current left at its node
    double worst = 0;
    for (int trial = 0; trial < 2000; trial++) {
        double r[6], v_on = 1 + rn(50) / 10.0, vb = rn(100) / 10.0 - 5, rb = rn(3) ? 1e3 * (1 + rn(1000)) : 0, rg = rn(3) ? 1e3 * (1 + rn(1000)) : 0;
        const int n = 2 + rn(5);
        for (int b = 0; b < n; b++) r[b] = rn(6) ? 1e3 * (1 + rn(1000)) : 0;
        const unsigned data = (unsigned)rn(1 << n);
        const double v = aydac_r1(n, r, v_on, data, vb, rb, rg);
        double i = 0, g = 0;
        for (int b = 0; b < n; b++)
            if (r[b] > 0) i += (((data >> b) & 1) ? v_on - v : -v) / r[b], g += 1 / r[b];
        if (rb > 0) i += (vb - v) / rb, g += 1 / rb;
        if (rg > 0) i += -v / rg, g += 1 / rg;
        if (g > 0) worst = fmax(worst, fabs(i / g));
    }
    CHECK(worst < 1e-12, "aydac_r1: %g V off its node's balance", worst);
    // the DAC: MAME's arithmetic, against the plugin's
    float dworst = 0;
    for (unsigned code = 0; code < 256; code++)
        for (int k = 0; k < 8; k++) {
            const float vol = jkr_vol_of((uint8_t)(k * 37));
            dworst = fmaxf(dworst, fabsf(aydac_dac(code, 8, -vol, vol) - vol * (2.0f * code / 256.0f - 1.0f)) / (vol + 1e-30f));
        }
    CHECK(dworst < 3e-7f && aydac_dac(0, 8, -1.0f, 1.0f) == -1.0f && aydac_dac(128, 8, -0.7f, 0.7f) == 0.0f &&
              aydac_dac(0x1ff, 8, 0.0f, 1.0f) == 255.0f / 256.0f,
          "aydac_dac: %g of the swing from the plugin's sums", dworst);

    // the bins against the plugin's own, change for change, from just before the clock's wrap
    static aydac_t d;
    static aydac_ev_t q[512];
    const uint32_t t0 = 0xffff0000u;
    aydac_init(&d, q, 512, 2, jd_apply, NULL, t0);
    jd_gate = 1;
    jd_dac = 0;
    jd_vol = jkr_vol = jkr_vol_of(0xff);
    jkr_gate = 1;
    jkr_dac = 0;
    jd_apply(NULL, 2, 1, d.level);      // the levels at power on
    uint32_t te = t0, tb = t0;          // the next change's time, the next bin's start
    long long diff = 0, bins = 0, changes = 0;
    double mworst = 0;
    // and both against the levels worked out clock by clock, in doubles
    uint8_t s_dac = 0, s_gate = 1;
    double s_vol = jkr_vol;
    jkr_ev_t pend[2048];
    int np = 0, pi = 0;
    for (int b = 0; b < 200000; b++) {
        const uint32_t t1 = tb + 8u * (uint32_t)(15 + rn(2));   // Jungle King's bins: 15 or 16 ticks of 8
        // the board runs ahead of the sound: its changes up to a little past the bin
        const uint32_t ahead = t1 + (uint32_t)rn(400);
        while ((int32_t)(te - ahead) < 0 && np < 2048) {
            jkr_ev_t e = {te, (uint8_t)rn(3), 0};
            e.value = e.kind == 2 ? (uint8_t)(rn(8) != 0) : (uint8_t)rnd();
            aydac_push(&d, e.t, e.kind, e.value);
            jkr_q[jkr_head++ & 511] = e;
            pend[np++] = e;
            changes++;
            te += (uint32_t)(rn(4) == 0 ? 0 : rn(4) == 0 ? rn(8) : rn(200));
        }
        float m[2], dm, gm;
        aydac_bin(&d, t1, m);
        jkr_bin(tb, t1, &dm, &gm);
        diff += m[0] != dm || m[1] != gm;
        // clock by clock
        double acc = 0;
        for (uint32_t u = tb; u != t1; u++) {
            while (pi < np && (int32_t)(pend[pi].t - u) <= 0) {
                const jkr_ev_t *e = &pend[pi++];
                if (e->kind == 0) s_dac = e->value;
                else if (e->kind == 1) s_vol = aydac_r1(8, jk_ladder, 3.4, e->value ^ 0xffu, 0, 0, 0) * 9637.0 / 32768.0;
                else s_gate = e->value;
            }
            acc += s_gate ? 0.15 * s_vol * (2.0 * s_dac / 256.0 - 1.0) : 0.0;
        }
        mworst = fmax(mworst, fabs(m[0] - acc / (double)(t1 - tb)));
        if (pi > 1024) {                // (the clock-by-clock list, kept short)
            memmove(pend, pend + pi, (size_t)(np - pi) * sizeof pend[0]);
            np -= pi;
            pi = 0;
        }
        tb = t1;
        bins++;
    }
    CHECK(diff == 0, "aydac: %lld of %lld bins unlike the Jungle King plugin's", diff, bins);
    CHECK(mworst < 1e-6, "aydac: a bin's mean %g off the levels clock by clock", mworst);
    CHECK(d.early == 0 && d.qmax <= 512, "aydac: %u early, %u the most queued", (unsigned)d.early, (unsigned)d.qmax);
    printf("aydac: %lld bins, %lld changes, the same as the Jungle King plugin's sums (the clock's wrap among them)\n", bins, changes);

    // a full queue makes its oldest change at once
    static aydac_ev_t q8[8];
    aydac_init(&d, q8, 8, 2, jd_apply, NULL, 0);
    jd_applied = 0;
    for (int i = 0; i < 20; i++) aydac_push(&d, 100u + (uint32_t)i, 0, (uint8_t)i);
    CHECK(d.early == 12 && d.qmax == 8 && jd_applied == 12 && jd_dac == 11, "aydac: a full queue: %u early, qmax %u, dac %u",
          (unsigned)d.early, (unsigned)d.qmax, jd_dac);
    float m[2];
    aydac_bin(&d, 1000, m);
    CHECK(jd_dac == 19 && d.tail == d.head && d.t == 1000, "aydac: the queue's rest in the bin");
    // an empty bin: the levels as they are; a change at the bin's end waits
    aydac_push(&d, 2000, 0, 200);
    aydac_bin(&d, 1000, m);
    CHECK(m[0] == d.level[0] && m[1] == d.level[1], "aydac: an empty bin");
    aydac_bin(&d, 2000, m);
    CHECK(jd_dac == 19 && d.tail != d.head, "aydac: a change at the bin's end, in the next");
    aydac_bin(&d, 2001, m);
    CHECK(jd_dac == 200 && d.tail == d.head, "aydac: and made there");
}

int main(void) {
    test_tables();
    test_skips();
    test_shapes();
    test_bus();
    test_owed_noise();
    test_streams();
    test_aynet_norton();
    test_aynet_popeye();
    test_aynet_netlist();
    test_aynet_tied();
    test_aycart();
#if AY8910_SMALL_3D
    test_small_streams();
#endif
    test_aydac();
    if (fails) {
        printf("ay8910: %d FAILED\n", fails);
        return 1;
    }
    printf("ay8910: all passed\n");
    return 0;
}
