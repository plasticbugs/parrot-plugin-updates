// license:BSD-3-Clause
// copyright-holders:Couriersud
//
// ay8910.c -- see ay8910.h. MAME 0.288's ay8910.cpp (Couriersud) for the
// AY-3-8910 and YM2149 without the AY8930's expanded mode: the tones, the
// noise, one envelope, the output tables, the ports and the register reads.
// It grew from the Time Pilot plugin's tpay.c. Build it as its own file, or
// include it from one .c file.
#include "ay8910.h"

#include <math.h>
#include <string.h>

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#define AY_HOT __attribute__((section(".time_critical.ay8910")))
#else
#define AY_HOT
#endif

// ---------------------------------------------------------------------------
// MAME's resistor models (ay8910.cpp: ay8910_param, ym2149_param,
// ym2149_param_env, ay8910_mosfet_param)

typedef struct {
    double r_up, r_down;
    int count;
    double res[32];
} ay_par_t;

static const ay_par_t ay_par = {
    800000, 8000000, 16,
    {15950, 15350, 15090, 14760, 14275, 13620, 12890, 11370,
     10600, 8590, 7190, 5985, 4820, 3945, 3017, 2345}};

static const ay_par_t ym_par = {
    630, 801, 16,
    {73770, 37586, 27458, 21451, 15864, 12371, 8922, 6796,
     4763, 3521, 2403, 1737, 1123, 762, 438, 251}};

static const ay_par_t ym_par_env = {
    630, 801, 32,
    {103350, 73770, 52657, 37586, 32125, 27458, 24269, 21451,
     18447, 15864, 14009, 12371, 10506, 8922, 7787, 6796,
     5689, 4763, 4095, 3521, 2909, 2403, 2043, 1737,
     1397, 1123, 925, 762, 578, 438, 332, 251}};

static const double mos_vth = 1.465385778, mos_vg = 4.9;
static const double mos_kn[16] = {
    0.00076, 0.80536, 1.13106, 1.65952, 2.42261, 3.60536, 5.34893, 8.96871,
    10.97202, 19.32370, 29.01935, 38.82026, 55.50539, 78.44395, 109.49257, 153.72985};

// build_single_table
static void single_table(double rl, const ay_par_t *par, int normalize, float *tab, int zero_is_off) {
    double temp[32], mn = 10.0, mx = 0.0;
    for (int j = 0; j < par->count; j++) {
        double rt = 1.0 / par->r_down + 1.0 / rl;
        double rw = 1.0 / par->res[j];
        rt += 1.0 / par->res[j];
        if (!(zero_is_off && j == 0)) {
            rw += 1.0 / par->r_up;
            rt += 1.0 / par->r_up;
        }
        temp[j] = rw / rt;
        if (temp[j] < mn) mn = temp[j];
        if (temp[j] > mx) mx = temp[j];
    }
    for (int j = 0; j < par->count; j++)
        tab[j] = normalize ? (float)(1.0 * (((temp[j] - mn) / (mx - mn)) - 0.25) * 0.5) : (float)(1.0 * temp[j]);
}

// build_mosfet_resistor_table
static void mosfet_table(double rd, float *tab) {
    for (int j = 0; j < 16; j++) {
        const double vd = 5.0;
        const double vg = mos_vg - mos_vth;
        const double kn = mos_kn[j] / 1.0e6;
        const double p2 = 1.0 / (2.0 * kn * rd) + vg;
        const double vs = p2 - sqrt(p2 * p2 - vg * vg);
        tab[j] = (float)(rd * (vd / vs - 1.0));
    }
}

// one entry of build_3D_table before it is normalized: e has a bit for each
// channel on the envelope, j1-j3 their volumes as mix_3D indexes them
static double temp3d(const ay8910_t *c, int e, int j1, int j2, int j3) {
    const ay_par_t *par = c->type == AY8910_AY ? &ay_par : &ym_par;
    const ay_par_t *par_env = c->type == AY8910_AY ? &ay_par : &ym_par_env;
    const ay_par_t *p1 = (e & 1) ? par_env : par, *p2 = (e & 2) ? par_env : par, *p3 = (e & 4) ? par_env : par;
    double n;
    if (c->zero_is_off) {
        n = (j1 != 0 || (e & 1)) ? 1 : 0;
        n += (j2 != 0 || (e & 2)) ? 1 : 0;
        n += (j3 != 0 || (e & 4)) ? 1 : 0;
    } else {
        n = 3.0;
    }
    double rt = n / par->r_up + 3.0 / par->r_down + 1.0 / c->rl0;
    double rw = n / par->r_up;
    rw += 1.0 / p1->res[j1];
    rt += 1.0 / p1->res[j1];
    rw += 1.0 / p2->res[j2];
    rt += 1.0 / p2->res[j2];
    rw += 1.0 / p3->res[j3];
    rt += 1.0 / p3->res[j3];
    return rw / rt;
}

// a 3D table entry as MAME stores it (a float)
static float level3d(const ay8910_t *c, int e, int j1, int j2, int j3) {
    double t = temp3d(c, e, j1, j2, j3);
    if (c->flags & AY8910_LEGACY_OUTPUT) return (float)(1.0 * (((t - c->min3d) / c->range3d)) * 3.0);
    return (float)(1.0 * t);
}

// an AY's channel in the single output as one of 17 states: 0 off, 1-15 a
// volume (fixed or the envelope's, the same level on an AY), 16 on the
// envelope at volume 0 (it still counts as on)
static inline int state17(int e, int j) { return j ? j : e ? 16 : 0; }

#if AY8910_SMALL_3D
// the small table's index for three states in any order: sorted, then
// a in b in c as a tetrahedral, triangular and plain count
static inline int small3d(int a, int b, int c) {
    int t;
    if (a > b) {
        t = a;
        a = b;
        b = t;
    }
    if (b > c) {
        t = b;
        b = c;
        c = t;
    }
    if (a > b) {
        t = a;
        a = b;
        b = t;
    }
    return c * (c + 1) * (c + 2) / 6 + ((b * (b + 1)) >> 1) + a;
}
#endif

static void build_3d(ay8910_t *c) {
    const int cnt_par = 16, cnt_env = c->type == AY8910_AY ? 16 : 32;
    if (c->flags & AY8910_LEGACY_OUTPUT) {  // MAME's min and max, over every entry it makes
        double mn = 10.0, mx = 0.0;
        for (int e = 0; e < 8; e++) {
            int n1 = (e & 1) ? cnt_env : cnt_par, n2 = (e & 2) ? cnt_env : cnt_par, n3 = (e & 4) ? cnt_env : cnt_par;
            for (int j1 = 0; j1 < n1; j1++)
                for (int j2 = 0; j2 < n2; j2++)
                    for (int j3 = 0; j3 < n3; j3++) {
                        double t = temp3d(c, e, j1, j2, j3);
                        if (t < mn) mn = t;
                        if (t > mx) mx = t;
                    }
        }
        c->min3d = mn;
        c->range3d = mx - mn;
    }
    if (c->table3d && c->type == AY8910_AY) {
#if AY8910_SMALL_3D
        c->table3d_small = NULL;        // (table3d wins)
#endif
        for (int s3 = 0; s3 < 17; s3++)
            for (int s2 = 0; s2 < 17; s2++)
                for (int s1 = 0; s1 < 17; s1++) {
                    int e = (s1 == 16 ? 1 : 0) | (s2 == 16 ? 2 : 0) | (s3 == 16 ? 4 : 0);
                    c->table3d[s1 + 17 * s2 + 289 * s3] = level3d(c, e, s1 & 15, s2 & 15, s3 & 15);
                }
#if AY8910_SMALL_3D
    } else if (c->table3d_small && c->type == AY8910_AY) {
        c->table3d = NULL;
        // each entry as the full table has it at its sorted index (s1 <= s2 <= s3)
        for (int s3 = 0; s3 < 17; s3++)
            for (int s2 = 0; s2 <= s3; s2++)
                for (int s1 = 0; s1 <= s2; s1++) {
                    int e = (s1 == 16 ? 1 : 0) | (s2 == 16 ? 2 : 0) | (s3 == 16 ? 4 : 0);
                    c->table3d_small[small3d(s1, s2, s3)] = level3d(c, e, s1 & 15, s2 & 15, s3 & 15);
                }
#endif
    } else {
        c->table3d = NULL;
#if AY8910_SMALL_3D
        c->table3d_small = NULL;
#endif
    }
}

// ---------------------------------------------------------------------------
// the sound side: the registers as the sound has them, at their ticks

static void noise_skip(ay8910_t *c, uint32_t n);

static inline void noise_catch_up(ay8910_t *c) {
    if (c->npend) {
        uint32_t n = c->npend;
        c->npend = 0;
        noise_skip(c, n);
    }
}

// noise ticks owed (nothing hears it), run before there are many
#define NOISE_OWED_MAX 4096u
static inline void owe_noise(ay8910_t *c, uint32_t n) {
    c->npend += n;
    if (c->npend >= NOISE_OWED_MAX) noise_catch_up(c);
}

// envelope_t::set_shape
static void set_shape(ay8910_t *c, uint8_t shape) {
    uint8_t mask = c->env_mask;
    c->eatt = (shape & 0x04) ? mask : 0x00;
    if ((shape & 0x08) == 0) {
        c->ehold = 1;
        c->ealt = c->eatt;
    } else {
        c->ehold = shape & 0x01;
        c->ealt = shape & 0x02;
    }
    c->estep = (int8_t)mask;
    c->eholding = 0;
    c->evol = (uint8_t)(c->estep ^ c->eatt);
}

// ay8910_write_reg's effect on the sound
static AY_HOT void snd_write(ay8910_t *c, int r, uint8_t v) {
    c->sregs[r] = v;
    switch (r) {
    case 0: case 1: c->tper[0] = (uint16_t)(c->sregs[0] | (c->sregs[1] & 0x0f) << 8); break;
    case 2: case 3: c->tper[1] = (uint16_t)(c->sregs[2] | (c->sregs[3] & 0x0f) << 8); break;
    case 4: case 5: c->tper[2] = (uint16_t)(c->sregs[4] | (c->sregs[5] & 0x0f) << 8); break;
    case 6: noise_catch_up(c); c->nper = v & 0x1f; break;     // (the ticks owed run at the old period)
    case 7: c->enable = v; break;
    case 8: case 9: case 10: c->tvol[r - 8] = v; break;
    case 11: case 12: c->eper = (uint32_t)(c->sregs[11] | c->sregs[12] << 8); break;
    default: set_shape(c, v); break;
    }
}

// ay8910_reset_ym's effect on the sound: the tones, the envelope and the
// noise reset, then registers 0-13 written with 0
static void snd_reset(ay8910_t *c) {
    for (int ch = 0; ch < 3; ch++) {
        c->tper[ch] = 0;
        c->tcount[ch] = 0;
        c->tout[ch] = 0;
        c->tvol[ch] = 0;
    }
    c->eper = 0;
    c->ecount = 0;
    c->estep = 0;
    c->evol = c->ehold = c->ealt = c->eatt = c->eholding = 0;
    c->rng = 1;
    c->ncount = c->npre = 0;
    c->npend = 0;
    for (int r = 0; r < 14; r++) snd_write(c, r, 0);
}

static AY_HOT void apply(ay8910_t *c, const ay8910_ev_t *e) {
    if (e->reg == 0xff) snd_reset(c);
    else snd_write(c, e->reg, e->value);
}

// the queue's writes due by the next tick (those at it are heard in it)
static AY_HOT void apply_due(ay8910_t *c) {
    uint32_t now = (uint32_t)c->tick;
    while (c->qhead != c->qtail) {
        const ay8910_ev_t *e = &c->q[c->qhead & (AY8910_QUEUE - 1)];
        if ((int32_t)(e->tick - now) > 0) break;
        c->qhead++;
        apply(c, e);
    }
}

static void put(ay8910_t *c, uint64_t tick, uint8_t reg, uint8_t value) {
    if (c->qtail - c->qhead == AY8910_QUEUE) {  // full: the oldest is made now, early
        apply(c, &c->q[c->qhead++ & (AY8910_QUEUE - 1)]);
        c->early++;
    }
    ay8910_ev_t *e = &c->q[c->qtail++ & (AY8910_QUEUE - 1)];
    e->tick = (uint32_t)tick;
    e->reg = reg;
    e->value = value;
    if (c->qtail - c->qhead > c->qmax) c->qmax = c->qtail - c->qhead;
}

int ay8910_queued(const ay8910_t *c) { return (int)(c->qtail - c->qhead); }

// ---------------------------------------------------------------------------
// the bus side: at once, as the CPU sees it

static void bus_write(ay8910_t *c, uint64_t tick, int r, uint8_t v) {
    r &= 0x0f;
    // MAME brings the stream up to date only for a changed value (or the
    // shape), and the same value again changes nothing: only those are queued
    if (r < 14 && (r == 13 || c->regs[r] != v)) put(c, tick, (uint8_t)r, v);
    c->regs[r] = v;
    switch (r) {
    case 7:
        if ((v & 0x40) != (c->last_enable & 0x40) && c->port_w)    // an input is high impedance
            c->port_w(c->user, 0, (v & 0x40) ? c->regs[14] : 0xff);
        if ((v & 0x80) != (c->last_enable & 0x80) && c->port_w)
            c->port_w(c->user, 1, (v & 0x80) ? c->regs[15] : 0xff);
        c->last_enable = v;
        break;
    case 14:
        if ((c->regs[7] & 0x40) && c->port_w) c->port_w(c->user, 0, v);
        break;
    case 15:
        if ((c->regs[7] & 0x80) && c->port_w) c->port_w(c->user, 1, v);
        break;
    default: break;
    }
}

void ay8910_address_w(ay8910_t *c, uint8_t v) {
    c->active = (v >> 4) == 0;          // the mask-programmed top 4 bits
    if (c->active) c->latch = v & 0x0f;
}

void ay8910_data_w(ay8910_t *c, uint64_t tick, uint8_t v) {
    if (c->active) bus_write(c, tick, c->latch, v);
}

void ay8910_write(ay8910_t *c, uint64_t tick, int reg, uint8_t v) { bus_write(c, tick, reg, v); }

uint8_t ay8910_read(ay8910_t *c, int r) {
    static const uint8_t mask[16] = {0xff, 0x0f, 0xff, 0x0f, 0xff, 0x0f, 0x1f, 0xff,
                                     0x1f, 0x1f, 0x1f, 0xff, 0xff, 0x0f, 0xff, 0xff};
    r &= 0x0f;
    if (r >= 14 && c->port_r) c->regs[r] = c->port_r(c->user, r - 14);  // (an output too)
    return c->mask_reads ? (uint8_t)(c->regs[r] & mask[r]) : c->regs[r];
}

uint8_t ay8910_data_r(ay8910_t *c) {
    if (!c->active) return 0xff;        // high impedance
    return ay8910_read(c, c->latch);
}

void ay8910_reset(ay8910_t *c, uint64_t tick) {
    c->active = 0;
    c->latch = 0;
    c->last_enable = 0xc0;              // (forces the port callbacks)
    for (int r = 0; r < 14; r++) {      // MAME writes them all, the stream not brought up to date
        c->regs[r] = 0;
        if (r == 7) bus_write(c, tick, 7, 0);
    }
    put(c, tick, 0xff, 0);
}

void ay8910_init(ay8910_t *c, const ay8910_config_t *cfg) {
    memset(c, 0, sizeof *c);
    c->type = cfg->type == AY8910_YM ? AY8910_YM : AY8910_AY;
    c->flags = cfg->flags;
    c->single = (cfg->flags & AY8910_SINGLE_OUTPUT) != 0;
    int ay = c->type == AY8910_AY;
    c->env_mask = ay ? 0x0f : 0x1f;
    c->env_step = ay ? 2 : 1;
    c->zero_is_off = (uint8_t)ay;
    c->mask_reads = (uint8_t)ay;
    c->rate = cfg->clock / ((!ay && (cfg->flags & YM2149_PIN26_LOW)) ? 16u : 8u);
    c->user = cfg->user;
    c->port_w = cfg->port_w;
    c->port_r = cfg->port_r;
    double rl[3];
    for (int ch = 0; ch < 3; ch++) rl[ch] = cfg->res_load[ch] ? cfg->res_load[ch] : 1000;
    c->rl0 = rl[0];
    int normalize = (cfg->flags & AY8910_LEGACY_OUTPUT) != 0;
    if (cfg->flags & AY8910_RESISTOR_OUTPUT) {  // (MAME refuses it on a YM)
        for (int ch = 0; ch < 3; ch++) {
            mosfet_table(rl[ch], c->vol[ch]);
            mosfet_table(rl[ch], c->env[ch]);
        }
    } else if (!c->single) {
        for (int ch = 0; ch < 3; ch++) {
            single_table(rl[ch], ay ? &ay_par : &ym_par, normalize, c->vol[ch], c->zero_is_off);
            single_table(rl[ch], ay ? &ay_par : &ym_par_env, normalize, c->env[ch], 0);
        }
    } else {
        c->table3d = cfg->table3d;
#if AY8910_SMALL_3D
        c->table3d_small = cfg->table3d_small;
#endif
        build_3d(c);
    }
    c->rng = 1;
    ay8910_reset(c, 0);
    apply_due(c);
}

int ay8910_outputs(const ay8910_t *c) { return c->single ? 1 : 3; }

// ---------------------------------------------------------------------------
// the tick (sound_stream_update's loop)

// the outputs from the state: the noise's bit as given
static AY_HOT void outputs(const ay8910_t *c, int noise, float *out) {
    uint8_t en = c->enable;
    if (!c->single) {
        for (int ch = 0; ch < 3; ch++) {
            int on = (c->tout[ch] | ((en >> ch) & 1)) & (noise | ((en >> (3 + ch)) & 1));
            uint8_t v = c->tvol[ch];
            out[ch] = (v & 0x10) ? c->env[ch][on ? c->evol : 0] : c->vol[ch][on ? v & 0x0f : 0];
        }
        return;
    }
    int e = 0, j[3];
    for (int ch = 0; ch < 3; ch++) {
        int on = (c->tout[ch] | ((en >> ch) & 1)) & (noise | ((en >> (3 + ch)) & 1));
        uint8_t v = c->tvol[ch];
        if (v & 0x10) {
            e |= 1 << ch;
            j[ch] = on ? c->evol : 0;
        } else {
            j[ch] = on ? v & 0x0f : 0;
        }
    }
    if (c->table3d)
        out[0] = c->table3d[state17(e & 1, j[0]) + 17 * state17(e & 2, j[1]) + 289 * state17(e & 4, j[2])];
#if AY8910_SMALL_3D
    else if (c->table3d_small)
        out[0] = c->table3d_small[small3d(state17(e & 1, j[0]), state17(e & 2, j[1]), state17(e & 4, j[2]))];
#endif
    else
        out[0] = level3d(c, e, j[0], j[1], j[2]);
}

// one tick of the tones in a mask, the noise and the envelope, as MAME's
// loop makes it (what isn't ticked the caller moves on itself)
static inline AY_HOT void tone_tick(ay8910_t *c, int ch) {
    int32_t p = c->tper[ch] < 1 ? 1 : c->tper[ch];
    int32_t cnt = c->tcount[ch] + 1;
    if (cnt >= p) {                     // (MAME's while loop: past a shorter period, several toggles)
        int32_t t = cnt / p;
        cnt -= t * p;
        c->tout[ch] ^= (uint8_t)(t & 1);
    }
    c->tcount[ch] = cnt;
}

static inline AY_HOT void noise_tick(ay8910_t *c) {
    if (++c->ncount >= c->nper) {
        c->ncount = 0;
        c->npre ^= 1;
        if (!c->npre) c->rng = (c->rng >> 1) | (((c->rng ^ (c->rng >> 3)) & 1) << 16);
    }
}

static inline AY_HOT void env_tick(ay8910_t *c) {
    if (!c->eholding) {
        uint32_t period = c->eper * c->env_step;
        if ((uint32_t)(++c->ecount) >= period) {
            c->ecount = 0;
            c->estep--;
            if (c->estep < 0) {
                if (c->ehold) {
                    if (c->ealt) c->eatt ^= c->env_mask;
                    c->eholding = 1;
                    c->estep = 0;
                } else {
                    if (c->ealt && (c->estep & (c->env_mask + 1))) c->eatt ^= c->env_mask;
                    c->estep &= (int8_t)c->env_mask;
                }
            }
        }
    }
    c->evol = (uint8_t)(c->estep ^ c->eatt);
}

void AY_HOT ay8910_tick(ay8910_t *c, float *out) {
    apply_due(c);
    noise_catch_up(c);
    tone_tick(c, 0);
    tone_tick(c, 1);
    tone_tick(c, 2);
    noise_tick(c);
    env_tick(c);
    outputs(c, (int)(c->rng & 1), out);
    c->tick++;
}

// ---------------------------------------------------------------------------
// runs of ticks in closed form

// k noise shifts at once (k at most 14): the i-th shift's new bit is bit i
// ^ bit i + 3 of the register as it was, while those are still the old bits
static inline uint32_t rng_shift(uint32_t r, uint32_t k) {
    uint32_t fb = (r ^ (r >> 3)) & ((1u << k) - 1);
    return (r >> k) | (fb << (17 - k));
}

// the noise moved on n ticks
static AY_HOT void noise_skip(ay8910_t *c, uint32_t n) {
    uint32_t np = c->nper ? c->nper : 1;
    uint32_t f = (uint32_t)c->ncount + 1 >= np ? 1 : np - c->ncount;    // the ticks to the next count that fires
    if (n < f) {
        c->ncount = (uint8_t)(c->ncount + n);
        return;
    }
    uint32_t fires = 1 + (n - f) / np;
    c->ncount = (uint8_t)((n - f) % np);
    uint32_t shifts = c->npre ? (fires + 1) / 2 : fires / 2;        // a shift each time the prescaler comes back to 0
    c->npre ^= (uint8_t)(fires & 1);
    shifts %= 131071u;                  // (the register's period)
    while (shifts >= 14) {
        c->rng = rng_shift(c->rng, 14);
        shifts -= 14;
    }
    if (shifts) c->rng = rng_shift(c->rng, shifts);
}

static inline int ctz17(uint32_t x) {   // x nonzero
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctz(x);
#else
    int n = 0;
    while (!(x & 1)) { x >>= 1; n++; }
    return n;
#endif
}

// the tick (1 the next) at which the noise's bit may change: its bit 0 is
// bit r of the register after r shifts, so the first bit unlike bit 0 says
// when (a later change may come early: a tick made in full is no harm)
static inline AY_HOT int noise_until(const ay8910_t *c) {
    int np = c->nper ? c->nper : 1;
    int f = c->ncount + 1 >= np ? 1 : np - c->ncount;
    int first = c->npre ? f : f + np;
    uint32_t x = (c->rng ^ (0u - (c->rng & 1))) & 0x1fffe;
    int r = x ? ctz17(x) : 16;
    return first + (r - 1) * 2 * np;
}

// the tick at which the envelope steps (it isn't holding)
static inline AY_HOT int env_until(const ay8910_t *c) {
    uint32_t pe = c->eper * c->env_step;
    if (pe < 1) pe = 1;
    uint32_t cnt = (uint32_t)c->ecount + 1;
    return cnt >= pe ? 1 : (int)(pe - c->ecount);
}

// the envelope moved on n ticks
static AY_HOT void env_skip(ay8910_t *c, uint32_t n) {
    if (c->eholding || !n) return;
    uint32_t pe = c->eper * c->env_step;
    if (pe < 1) pe = 1;
    uint32_t f = (uint32_t)c->ecount + 1 >= pe ? 1 : pe - (uint32_t)c->ecount;
    if (n < f) {
        c->ecount += (int32_t)n;
        return;
    }
    uint32_t k = 1 + (n - f) / pe;      // the steps
    c->ecount = (int32_t)((n - f) % pe);
    int32_t m = c->env_mask + 1;
    if ((uint32_t)c->estep >= k) {
        c->estep = (int8_t)(c->estep - (int32_t)k);
    } else if (c->ehold) {
        if (c->ealt) c->eatt ^= c->env_mask;
        c->eholding = 1;
        c->estep = 0;
        c->ecount = 0;                  // (holding, it stops where that step left it)
    } else {
        uint32_t past = k - (uint32_t)c->estep - 1;        // the steps after the first wrap
        uint32_t wraps = 1 + past / (uint32_t)m;
        c->estep = (int8_t)(m - 1 - (int32_t)(past % (uint32_t)m));
        if (c->ealt && (wraps & 1)) c->eatt ^= c->env_mask;
    }
    c->evol = (uint8_t)(c->estep ^ c->eatt);
}

// a tone over n ticks: the ticks its output is high, the state moved on.
// MAME's loop a tick at a time (count up, a toggle each time the count
// reaches the period) summed in closed form: after the first tick, the
// count runs on from cnt to cnt + n; the ticks before the first toggle
// keep the output, then each period's ticks have it the other way, the
// last period cut short
static inline AY_HOT int32_t tone_run(ay8910_t *c, int ch, int32_t n) {
    if (n <= 0) return 0;
    int32_t p = c->tper[ch] < 1 ? 1 : c->tper[ch];
    int32_t cnt = c->tcount[ch] + 1;
    int32_t o = c->tout[ch];
    if (cnt >= p) {
        int32_t t = cnt / p;
        cnt -= t * p;
        o ^= t & 1;
    }
    int32_t high = o;
    n--;
    int32_t T = cnt + n;
    if (T < p) {                        // (the usual in a short run: no toggle)
        high += o * n;
        cnt = T;
    } else {
        int32_t K = T / p;
        int32_t odd = K / 2, even = K - 1 - K / 2;
        high += o * (p - 1 - cnt) + p * (odd * (o ^ 1) + even * o) + (T - K * p + 1) * (o ^ (K & 1));
        o ^= K & 1;
        cnt = T - K * p;
    }
    c->tcount[ch] = cnt;
    c->tout[ch] = (uint8_t)o;
    return high;
}

// the tick at which a tone toggles
static inline AY_HOT int tone_until(const ay8910_t *c, int ch) {
    int32_t p = c->tper[ch] < 1 ? 1 : c->tper[ch];
    return c->tcount[ch] + 1 >= p ? 1 : (int)(p - c->tcount[ch]);
}

// three outputs over n ticks (no write among them). Each output hangs on
// its tone, the noise and the envelope only: between the noise's and the
// envelope's changes, each tone's high ticks in closed form; at a change,
// a tick in full.
static AY_HOT void run3(ay8910_t *c, int32_t n, float *sum) {
    uint8_t en = c->enable;
    float lo[3], hi[3];
    int noise_heard = 0, env_moves = !c->eholding, env_heard = 0;
    for (int ch = 0; ch < 3; ch++) {
        uint8_t v = c->tvol[ch];
        if (v & 0x10) {
            lo[ch] = c->env[ch][0];
            hi[ch] = c->env[ch][c->evol];
            if (env_moves) env_heard = 1;
        } else {
            lo[ch] = c->vol[ch][0];
            hi[ch] = c->vol[ch][v & 0x0f];
        }
        int loud = hi[ch] != lo[ch] || ((v & 0x10) && env_moves);
        if (loud && !((en >> (3 + ch)) & 1)) noise_heard = 1;
    }
    if (!noise_heard && !env_heard) {   // the usual: each output its tone's, in closed form
        float a[3];
        for (int ch = 0; ch < 3; ch++) {
            int32_t high = tone_run(c, ch, n);
            int32_t on = ((en >> ch) & 1) ? n : high;
            a[ch] = lo[ch] * (float)(n - on) + hi[ch] * (float)on;
        }
        sum[0] += a[0];
        sum[1] += a[1];
        sum[2] += a[2];
        owe_noise(c, (uint32_t)n);
        env_skip(c, (uint32_t)n);
        return;
    }
    if (noise_heard) noise_catch_up(c);
    int32_t total = n;
    float a[3] = {0, 0, 0};
    while (n > 0) {
        int32_t m = n + 1;              // the next tick something changes at
        if (noise_heard) {
            int u = noise_until(c);
            if (u < m) m = u;
        }
        int env_live = env_heard && !c->eholding;
        if (env_live) {
            int u = env_until(c);
            if (u < m) m = u;
        }
        int32_t len = m - 1;            // the ticks before it, all alike
        if (len > 0) {
            int nb = noise_heard ? (int)(c->rng & 1) : 1;
            for (int ch = 0; ch < 3; ch++) {
                int32_t high = tone_run(c, ch, len);
                int32_t on;
                if (!(nb | ((en >> (3 + ch)) & 1))) on = 0;
                else on = ((en >> ch) & 1) ? len : high;
                float h = (c->tvol[ch] & 0x10) ? c->env[ch][c->evol] : hi[ch];
                a[ch] += lo[ch] * (float)(len - on) + h * (float)on;
            }
            if (noise_heard) noise_skip(c, (uint32_t)len);
            if (env_live) c->ecount += len;     // (no step in it)
            n -= len;
        }
        if (n > 0) {                    // the tick something changes at, in full
            tone_tick(c, 0);
            tone_tick(c, 1);
            tone_tick(c, 2);
            if (noise_heard) noise_tick(c);
            if (env_live) env_tick(c);
            float o[3];
            outputs(c, noise_heard ? (int)(c->rng & 1) : 1, o);
            a[0] += o[0];
            a[1] += o[1];
            a[2] += o[2];
            n--;
        }
    }
    if (!noise_heard) owe_noise(c, (uint32_t)total);     // (what nothing heard, moved on at once)
    if (!env_heard) env_skip(c, (uint32_t)total);
    sum[0] += a[0];
    sum[1] += a[1];
    sum[2] += a[2];
}

// the single output over n ticks: it hangs on the three tones together, so
// a change of any (while it is heard) ends a stretch, but for one tone
// alone, whose high ticks are counted in closed form. What nothing hears
// (a tone, the noise, the envelope) is moved on once, at the end.
static AY_HOT void run1(ay8910_t *c, int32_t n, float *sum) {
    uint8_t en = c->enable;
    int noise_heard = 0, env_moves = !c->eholding, env_heard = 0;
    int tones = 0, ntones = 0, alone = -1;     // the tones heard (a bit each)
    for (int ch = 0; ch < 3; ch++) {
        uint8_t v = c->tvol[ch];
        int loud = (v & 0x10) ? (env_moves || c->evol) : (v & 0x0f) != 0;
        if (v & 0x10) env_heard |= env_moves;
        if (!loud) continue;
        if (!((en >> (3 + ch)) & 1)) noise_heard = 1;
        if (!((en >> ch) & 1)) {
            tones |= 1 << ch;
            ntones++;
            alone = ch;
        }
    }
    if (ntones != 1) alone = -1;
    if (noise_heard) noise_catch_up(c);
    int32_t total = n;
    float lv = 0;                       // the level now (with no tone alone): each change sets it for the stretch after
    if (alone < 0) outputs(c, noise_heard ? (int)(c->rng & 1) : 1, &lv);
    float acc = 0;
    while (n > 0) {
        int32_t m = n + 1;
        if (noise_heard) {
            int u = noise_until(c);
            if (u < m) m = u;
        }
        int env_live = env_heard && !c->eholding;
        if (env_live) {
            int u = env_until(c);
            if (u < m) m = u;
        }
        if (alone < 0)
            for (int ch = 0; ch < 3; ch++)
                if (tones & (1 << ch)) {
                    int u = tone_until(c, ch);
                    if (u < m) m = u;
                }
        int32_t len = m - 1;
        if (len > 0) {
            if (alone >= 0) {           // the level with that tone low, and high
                int nb = noise_heard ? (int)(c->rng & 1) : 1;
                uint8_t keep = c->tout[alone];
                float l2[2];
                c->tout[alone] = 0;
                outputs(c, nb, &l2[0]);
                c->tout[alone] = 1;
                outputs(c, nb, &l2[1]);
                c->tout[alone] = keep;
                int32_t high = tone_run(c, alone, len);
                acc += l2[0] * (float)(len - high) + l2[1] * (float)high;
            } else {
                acc += lv * (float)len;
                for (int ch = 0; ch < 3; ch++)
                    if (tones & (1 << ch)) c->tcount[ch] += len;    // (no toggle in it)
            }
            if (noise_heard) noise_skip(c, (uint32_t)len);
            if (env_live) c->ecount += len;     // (no step in it)
            n -= len;
        }
        if (n > 0) {                    // the tick something changes at, in full
            for (int ch = 0; ch < 3; ch++)
                if (tones & (1 << ch)) tone_tick(c, ch);
            if (noise_heard) noise_tick(c);
            if (env_live) env_tick(c);
            outputs(c, noise_heard ? (int)(c->rng & 1) : 1, &lv);
            acc += lv;
            n--;
        }
    }
    for (int ch = 0; ch < 3; ch++)
        if (!(tones & (1 << ch))) tone_run(c, ch, total);
    if (!noise_heard) owe_noise(c, (uint32_t)total);
    if (!env_heard) env_skip(c, (uint32_t)total);
    sum[0] += acc;
}

void AY_HOT ay8910_run(ay8910_t *c, int n, float *sum) {
    apply_due(c);
    while (n > 0) {
        int32_t run = n;
        if (c->qhead != c->qtail) {     // up to the next write
            int32_t d = (int32_t)(c->q[c->qhead & (AY8910_QUEUE - 1)].tick - (uint32_t)c->tick);
            if (d < run) run = d;
        }
        if (c->single) run1(c, run, sum);
        else run3(c, run, sum);
        c->tick += (uint64_t)run;
        n -= run;
        apply_due(c);
    }
}

float ay8910_rc_k(double r, double c, double rate) {
    return (float)(1.0 - exp(-1 / (r * c) / rate));
}
