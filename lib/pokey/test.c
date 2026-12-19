// lib/pokey's smoke test (lib/test.sh): the polynomials against MAME's
// tables, the fast way (pokey_run's quiet clocks at once) against a step
// every clock on random register writes, and the RC filter's closed form.
// The proof against MAME itself is the Asteroids Deluxe board
// (lib/m6502/proof, README.md "How it was proven").
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static long bulk_calls, bulk_wraps;
#define POKEY_STATS(k) (bulk_calls++, bulk_wraps += (k))
#include "pokey/pokey.c"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("pokey test: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static uint64_t rng = 0x9E3779B97F4A7C15ULL;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }

// ---- MAME's tables, made as pokey.cpp's poly_init_9_17 makes them
static uint32_t mame17[0x1ffff];
static void mame_poly17(void) {
    uint32_t lfsr = 0x1ffff;
    for (int i = 0; i < 0x1ffff; i++) {
        const uint32_t in8 = ((lfsr >> 8) & 1) ^ ((lfsr >> 13) & 1);
        const uint32_t in = lfsr & 1;
        lfsr = lfsr >> 1;
        lfsr = (lfsr & 0xff7f) | (in8 << 7);
        lfsr = (in << 16) | lfsr;
        mame17[i] = lfsr;
    }
}

// ---- two POKEYs, one stepping every clock, side by side
typedef struct { uint64_t clock; int kind, a, b; } ev_t;
#define MAXEV 4096
static ev_t evs[2][MAXEV];
static int nev[2];
static pokey_t pk[2];
static uint8_t pots[8];
static int side(pokey_t *p) { return p == &pk[1]; }
static void put(pokey_t *p, int kind, int a, int b) {
    int s = side(p);
    if (nev[s] < MAXEV) evs[s][nev[s]++] = (ev_t){ p->clocks, kind, a, b };
}
static void t_sync(pokey_t *p, int what, int param) { put(p, 1, what, param); pokey_synced(p, what, param); }
static void t_out(pokey_t *p, uint32_t raw) { put(p, 2, (int)raw, 0); }
static void t_irq(pokey_t *p, int state) { put(p, 3, state, 0); }
static uint8_t t_pot(pokey_t *p, int pot) { (void)p; return pots[pot]; }
static uint8_t t_kbd(pokey_t *p, uint8_t k) { put(p, 4, k, 0); return (uint8_t)((k * 7 + (p->clocks >> 12)) & 3); }
static uint8_t t_allpot(pokey_t *p) { (void)p; return 0x5a; }

static int same_state(void) {
    pokey_t a = pk[0], b = pk[1];
    a.exact = b.exact = false;
    a.user = b.user = NULL;
    return !memcmp(&a, &b, sizeof a);
}

static void fuzz(int trials) {
    static const uint8_t ctls[] = { 0x00, 0x01, 0x40, 0x20, 0x50, 0x28, 0x78, 0x06, 0x80, 0x81, 0xff };
    long clocks = 0, events = 0, quiet_runs = 0;
    for (int t = 0; t < trials; t++) {
        int kbd = (t % 4) == 3;
        for (int s = 0; s < 2; s++) {
            pokey_init(&pk[s]);
            pk[s].exact = s == 0;
            pk[s].sync = t_sync;
            pk[s].out = t_out;
            pk[s].irq_w = t_irq;
            pk[s].pot_r = t_pot;
            pk[s].pot_mask = (uint8_t)rnd();
            pk[s].allpot_r = (t & 1) ? t_allpot : NULL;
            pk[s].keyboard_r = kbd ? t_kbd : NULL;
        }
        uint32_t m = rnd();
        pk[1].pot_mask = pk[0].pot_mask;
        for (int i = 0; i < 8; i++) pots[i] = (uint8_t)(m >> (i * 4) & 1 ? rnd() % 240 : 0);
        pokey_reset(&pk[0]);
        pokey_reset(&pk[1]);
        nev[0] = nev[1] = 0;
        for (int step = 0; step < 60; step++) {
            uint32_t r = rnd();
            unsigned reg = r % 16;
            uint8_t v = (uint8_t)(r >> 8);
            if (reg == POKEY_AUDCTL) v = ctls[(r >> 16) % sizeof ctls];
            if (reg == POKEY_SKCTL) v = (uint8_t)((v & 0xfc) | 0x03) & (uint8_t)((r & 0x30000) ? 0x0f : 0xff);
            if ((reg == POKEY_AUDC1 || reg == POKEY_AUDC2 || reg == POKEY_AUDC3 || reg == POKEY_AUDC4) && (r & 0x1000000))
                v &= 0xf0;                          // silent, half the time (bulk())
            if ((reg == POKEY_AUDF1 || reg == POKEY_AUDF2 || reg == POKEY_AUDF3 || reg == POKEY_AUDF4) && (r & 0x2000000))
                v &= 0x07;                          // and fast
            if ((r >> 20) % 3) {                    // a write (two in three)
                pokey_write(&pk[0], reg, v);
                pokey_write(&pk[1], reg, v);
            } else {
                uint8_t a = pokey_read(&pk[0], reg), b = pokey_read(&pk[1], reg);
                CHECK(a == b, "trial %d: read %u: %02X vs %02X", t, reg, a, b);
            }
            int n = 1 + (int)(rnd() % ((rnd() & 1) ? 40000 : 300));
            int ra = pokey_run(&pk[0], n), rb = pokey_run(&pk[1], n);
            CHECK(ra == rb, "trial %d: ran %d vs %d", t, ra, rb);
            clocks += n;
            if (!same_state() || nev[0] != nev[1] || memcmp(evs[0], evs[1], sizeof(ev_t) * (size_t)nev[0])) {
                printf("pokey test: trial %d step %d (reg %u = %02X, %d clocks): the fast way differs at clock %llu\n", t,
                       step, reg, v, n, (unsigned long long)pk[0].clocks);
                fails++;
                return;
            }
            events += nev[0];
            nev[0] = nev[1] = 0;
            quiet_runs += quiet(&pk[1]) >= 8;
        }
    }
    printf("pokey: the fast way matched a step a clock over %d trials, %ld clocks, %ld events, %ld silent wraps at once\n",
           trials, clocks, events, bulk_wraps);
    CHECK(bulk_calls > 1000 && bulk_wraps > 100000, "bulk: only %ld calls, %ld wraps", bulk_calls, bulk_wraps);
    (void)quiet_runs;
}

int main(void) {
    polys_init();
    mame_poly17();
    // the 17-bit polynomial, as MAME's table: step by step, and at once
    uint32_t l = s_l17_first;
    int bad = 0;
    for (int i = 0; i < 0x1ffff; i++) {
        if (l != mame17[i]) bad++;
        l = (i + 1 == 0x1ffff) ? s_l17_first : l17_step(l);
    }
    CHECK(bad == 0, "poly17: %d of 131071 places differ from MAME's table", bad);
    for (int k = 0; k < 20000; k++) {
        uint32_t i = rnd() % 0x1ffff, n = rnd() % (0x1ffff - i);
        if (l17_jump(mame17[i], n) != mame17[i + n]) { bad++; break; }
    }
    CHECK(bad == 0, "poly17: a jump ahead differs from MAME's table");

    fuzz(400);

    // the RC filter: n samples at once against one at a time
    pokey_rc_t a, b;
    pokey_rc_init(&a, 10000.0, 0.015e-6, 5.0, 1512000);
    for (int k = 0; k < 200; k++) {
        uint32_t raw = rnd() & 0xffff, n = 1 + rnd() % 5000;
        pokey_rc_set(&a, raw);
        b = a;
        double sum = 0;
        for (uint32_t i = 0; i < n; i++) sum += pokey_rc_sample(&a);
        double mean = pokey_rc_mean(&b, n);
        CHECK(fabs(mean - sum / n) < 1e-9 && fabs(a.out - b.out) < 1e-9, "rc: %u samples at once: mean %.12f vs %.12f", n,
              mean, sum / n);
        b = a;
    }

    // the float one against the double one
    pokey_rcf_t f;
    pokey_rc_init(&a, 10000.0, 0.015e-6, 5.0, 1512000);
    pokey_rcf_init(&f, 10000.0f, 0.015e-6f, 5.0f, 1512000);
    double worst = 0;
    for (int k = 0; k < 2000; k++) {
        uint32_t raw = rnd() & 0xffff, n = 1 + rnd() % 3000;
        pokey_rc_set(&a, raw);
        pokey_rcf_set(&f, raw);
        double m1 = pokey_rc_mean(&a, n), m2 = pokey_rcf_mean(&f, n);
        if (fabs(m1 - m2) > worst) worst = fabs(m1 - m2);
    }
    CHECK(worst < 2e-5, "rcf: %.3g from the double filter", worst);

    // a pure tone through pokey_voices: 64 kHz / (AUDF + 1) / 2
    pokey_t p;
    pokey_init(&p);
    pokey_reset(&p);
    pokey_write(&p, POKEY_AUDF1, 99);
    pokey_write(&p, POKEY_AUDC1, 0xa8);
    pokey_voice_t v[4];
    pokey_voices(&p, 1789773, v);
    CHECK(v[0].kind == 1 && v[0].vol == 8 && fabs(v[0].hz - 1789773.0 / 28 / 100 / 2) < 0.01, "voices: %d %d %.3f", v[0].kind,
          v[0].vol, v[0].hz);

    if (fails) return 1;
    printf("pokey: all passed\n");
    return 0;
}
