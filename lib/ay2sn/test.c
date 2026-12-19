// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// test.c -- lib/ay2sn's smoke test, run by lib/test.sh. Each frame's bytes
// go to a model of the console's SN76489 (its registers as MAME 0.288's
// sn76496.cpp keeps them), and what the console then plays is checked
// against the machine's sound:
//
//   envelope  ay2sn_env_level against the AY's 16 shapes stepped one step
//             at a time, as MAME's ay8910.cpp steps them
//   machine's SN76489 alone (a ColecoVision, an SG-1000): every tone
//             it sounds is on the console at its pitch and volume, and its
//             noise with its register, its third tone too when that clocks it
//   AY        the console plays the loudest three of the AY's tones, folded
//             into the SN's range; the noise as loud as the loudest channel
//             with it on, at its exact rate while the third tone is free;
//             a frame the same as the last sends nothing (only changes) and
//             moves no voice; the envelope played as a wave is a tone
//   AY and the machine's SN together (a Super Game Module): the loudest
//             three of all of them, and the louder noise
//   full      every frame has all four volumes and every sounding tone, so
//             a register the console read wrong is right a frame later
//
// From the kit's folder (lib/test.sh builds it the same way):
//   cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -I lib
//       lib/ay2sn/test.c lib/ay2sn/ay2sn.c -o /tmp/ay2sn-test
//   (one command, on two lines here)
//   /tmp/ay2sn-test               # 200,000 frames each way, seed 1
//   /tmp/ay2sn-test 2000000 7
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ay2sn/ay2sn.h"

static int fails;
#define CHECK(c, ...)                                     \
    do {                                                  \
        if (!(c)) {                                       \
            printf("lib/ay2sn: FAIL line %d: ", __LINE__); \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
            if (++fails > 20) exit(1);                    \
        }                                                 \
    } while (0)

static uint32_t rng = 1;
static uint32_t rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
static uint32_t below(uint32_t n) { return rnd() % n; }

// the AY's levels as the README gives them
static const uint8_t AY_ATT[16] = {15, 15, 14, 14, 14, 12, 11, 9, 8, 6, 5, 3, 2, 2, 1, 0};

// ---- the console's SN76489: sn76496.cpp's write() ----------------------------------------
typedef struct {
    uint16_t reg[8];
    int last;
} psg_t;

static void psg_write(psg_t *p, uint8_t d) {
    int r;
    if (d & 0x80) {
        r = (d & 0x70) >> 4;
        p->last = r;
        p->reg[r] = (uint16_t)((p->reg[r] & 0x3F0) | (d & 0x0F));
    } else {
        r = p->last;
    }
    switch (r) {
    case 0: case 2: case 4:
        if (!(d & 0x80)) p->reg[r] = (uint16_t)((p->reg[r] & 0x0F) | ((d & 0x3F) << 4));
        break;
    default:
        if (!(d & 0x80)) p->reg[r] = (uint16_t)((p->reg[r] & 0x3F0) | (d & 0x0F));
        break;
    }
}
static unsigned psg_period(const psg_t *p, int c) { return p->reg[2 * c] ? p->reg[2 * c] : 0x400; }   // TI's chips: 0 is 0x400
static unsigned psg_att(const psg_t *p, int c) { return p->reg[2 * c + 1] & 15; }

// the frame's bytes to the console: false if they aren't what a list should carry
static bool apply(psg_t *p, const uint8_t *b, int n) {
    for (int i = 0; i < n; i++) {
        if (!(b[i] & 0x80)) return false;                  // a data byte only after a tone's latch
        const int r = b[i] >> 4 & 7;
        psg_write(p, b[i]);
        if (r == 0 || r == 2 || r == 4) {
            if (i + 1 >= n || (b[i + 1] & 0x80)) return false;   // a tone's latch, then its high bits
            psg_write(p, b[++i]);
        }
    }
    return n <= 11;
}

static unsigned fold(unsigned n) {
    if (n == 1024) return n;
    while (n > 1023) n >>= 1;
    return n ? n : 1;
}

// ---- the envelope ------------------------------------------------------------------------
// ay8910.cpp's envelope (lib/ay8910's env_tick): the step counts down 15
// to 0 in each ramp and the level is step ^ attack, one step each 16 * period
// clocks
static int env_stepped(uint8_t shape, uint16_t period, uint32_t t) {
    const uint32_t steps = t / (16u * (period ? period : 1));
    int attack = shape & 4 ? 15 : 0, hold, alternate;
    if (!(shape & 8)) {
        hold = 1;
        alternate = attack;
    } else {
        hold = shape & 1;
        alternate = shape & 2;
    }
    int step = 15;
    for (uint32_t s = 0; s < steps; s++) {
        if (--step < 0) {
            if (hold) {
                if (alternate) attack ^= 15;
                step = 0;
                break;                          // holding
            }
            if (alternate && (step & 16)) attack ^= 15;
            step &= 15;
        }
    }
    return step ^ attack;
}

static void test_envelope(void) {
    int n = 0;
    for (int shape = 0; shape < 16; shape++)
        for (int k = 0; k < 4000; k++) {
            const uint16_t period = (uint16_t)(1 + below(k < 2000 ? 8 : 3000));
            const uint32_t t = below(16u * period * 16 * 6);
            const int a = ay2sn_env_level((uint8_t)shape, period, t), b = env_stepped((uint8_t)shape, period, t);
            CHECK(a == b, "envelope shape %d period %u t %u: %d, stepped %d", shape, period, t, a, b);
            n++;
        }
    printf("lib/ay2sn: the envelope's 16 shapes, %d times against MAME's way, a step at a time\n", n);
}

// ---- the machine's sound, made up ---------------------------------------------------------
static uint8_t ay[16];
static uint32_t env_restarts;
static ay2sn_sn_t own;
static psg_t own_check;                         // the same writes through the test's model

static void own_write(uint8_t d) {
    ay2sn_sn_write(&own, d);
    psg_write(&own_check, d);
}

static void random_own(void) {
    for (int c = 0; c < 3; c++) {
        if (below(3) == 0) {                    // a new pitch
            const unsigned p = below(8) == 0 ? below(4) : below(16) == 0 ? 0 : below(1024);
            own_write((uint8_t)(0x80 | c << 5 | (p & 15)));
            own_write((uint8_t)(p >> 4 | (below(4) == 0 ? 0x40 : 0)));   // (bit 6 is ignored)
        }
        if (below(3) == 0) {                    // a new volume, as latch or as data
            const unsigned a = below(3) == 0 ? 15 : below(16);
            if (below(4)) own_write((uint8_t)(0x90 | c << 5 | a));
            else { own_write((uint8_t)(0x90 | c << 5 | below(16))); own_write((uint8_t)a); }
        }
    }
    if (below(6) == 0) own_write((uint8_t)(0xE0 | below(8)));
    if (below(4) == 0) own_write((uint8_t)(0xF0 | (below(3) == 0 ? 15 : below(16))));
}

static void random_ay(bool env) {
    for (int i = 0; i < 3; i++) {
        if (below(3) == 0) {
            const unsigned tp = below(4) ? 20 + below(1500) : below(8) == 0 ? 1024 : below(4096);
            ay[2 * i] = (uint8_t)tp;
            ay[2 * i + 1] = (uint8_t)(tp >> 8 | (below(4) == 0 ? rnd() & 0xF0 : 0));   // (high bits ignored)
        }
        if (below(3) == 0) ay[8 + i] = (uint8_t)(below(3) == 0 ? 0 : below(16) | (env && below(3) == 0 ? 0x10 : 0));
        if (!env) ay[8 + i] &= 15;
    }
    if (below(4) == 0) ay[7] = (uint8_t)(0xC0 | (rnd() & 0x3F));
    if (below(8) == 0) ay[6] = (uint8_t)rnd();
    if (env && below(16) == 0) {
        const unsigned ep = below(3) == 0 ? 1 + below(50) : below(4000);
        ay[11] = (uint8_t)ep;
        ay[12] = (uint8_t)(ep >> 8);
        ay[13] = (uint8_t)below(16);
        env_restarts++;
    }
}

// what the console must play
typedef struct {
    int id;
    unsigned n, att;
} cand_t;

static int cmp_att(const void *a, const void *b) { return (int)((const cand_t *)a)->att - (int)((const cand_t *)b)->att; }
static int cmp_pair(const void *a, const void *b) {
    const cand_t *x = a, *y = b;
    if (x->att != y->att) return (int)x->att - (int)y->att;
    return (int)x->n - (int)y->n;
}

typedef struct {
    int frames, exact_noise, own_noise, ay_noise, riders, fixed, bytes, max_bytes;
} counts_t;

// with no envelope in use: the voices and the noise the console must have
static void expect(const psg_t *con, const ay2sn_t *s, bool use_ay, const ay2sn_voice_t *extra, int ne,
                   const ay2sn_noise_t *own_noise, counts_t *ct) {
    cand_t c[16];
    int nc = 0, noise_lvl = 0;
    if (use_ay)
        for (int i = 0; i < 3; i++) {
            const int lvl = ay[8 + i] & 15;
            if (!(ay[7] >> (i + 3) & 1) && lvl > noise_lvl) noise_lvl = lvl;
            const unsigned tp = (unsigned)(ay[2 * i] | (ay[2 * i + 1] & 15) << 8);
            if (!(ay[7] >> i & 1) && tp >= 4 && AY_ATT[lvl] < 15) c[nc++] = (cand_t){i, fold(tp), AY_ATT[lvl]};
        }
    for (int j = 0; j < ne; j++)
        if (extra[j].att < 15 && extra[j].n >= 4) c[nc++] = (cand_t){3 + j, fold(extra[j].n), extra[j].att};
    qsort(c, (size_t)nc, sizeof c[0], cmp_att);

    cand_t all[16];                             // (before a voice goes to the noise's clock)
    const int nall = nc;
    memcpy(all, c, sizeof all);
    const unsigned ay_att = use_ay ? AY_ATT[noise_lvl] : 15;
    const bool own_on = own_noise && own_noise->att < 15 && own_noise->att <= ay_att;
    const bool noise_on = own_on || ay_att < 15;
    bool clock = false, own_clock = false;
    unsigned clock_n = 0, clock_att = 15, want_reg = 0;
    if (own_on) {
        want_reg = own_noise->reg & 7;
        ct->own_noise++;
        if ((want_reg & 3) == 3) {
            const unsigned p = fold(own_noise->n);
            int rider = -1;
            for (int k = 0; k < nc && rider < 0; k++)
                if (c[k].n == p) rider = k;
            if (nc - (rider >= 0) <= 2) {
                clock = own_clock = true;
                clock_n = p;
                if (rider >= 0) {
                    clock_att = c[rider].att;
                    memmove(c + rider, c + rider + 1, (size_t)(nc - rider - 1) * sizeof c[0]);
                    nc--;
                    ct->riders++;
                }
            } else {
                want_reg = (want_reg & 4) | (p < 23 ? 0 : p < 46 ? 1 : 2);
                ct->fixed++;
            }
        }
    } else if (noise_on) {
        ct->ay_noise++;
        const unsigned np = ay[6] & 31;
        if (nc < 3) {
            clock = true;
            clock_n = np ? np : 1;
            want_reg = 7;
        } else {
            want_reg = 4 | (np < 23 ? 0 : 1);
            ct->fixed++;
        }
    }
    ct->exact_noise += clock;

    // the tones: the console's sounding ones (the clock's channel aside) are the loudest candidates
    cand_t got[3];
    int ng = 0;
    for (int ch = 0; ch < (clock ? 2 : 3); ch++)
        if (psg_att(con, ch) < 15) got[ng++] = (cand_t){0, psg_period(con, ch), psg_att(con, ch)};
    const int keep = nc < (clock ? 2 : 3) ? nc : (clock ? 2 : 3);
    if (own_clock) ng = 0, nc = 0;              // (below: all three tones at once)
    CHECK(own_clock || ng == keep, "frame %d: %d tones sound, want %d", ct->frames, ng, keep);
    qsort(got, (size_t)ng, sizeof got[0], cmp_pair);
    // every tone sounding is a candidate, and their volumes are the loudest ones
    for (int k = 0; k < ng && k < keep; k++) {
        bool found = false;
        for (int j = 0; j < nc && !found; j++) found = c[j].n == got[k].n && c[j].att == got[k].att;
        CHECK(found, "frame %d: the console plays %u at %u, which nothing sounds", ct->frames, got[k].n, got[k].att);
        CHECK(got[k].att == c[k].att, "frame %d: tone %d at %u, the %d-loudest is %u", ct->frames, k, got[k].att, k + 1, c[k].att);
    }
    if (nc <= keep) {                           // all of them: the same set exactly
        qsort(c, (size_t)nc, sizeof c[0], cmp_pair);
        for (int k = 0; k < ng && k < nc; k++)
            CHECK(c[k].n == got[k].n && c[k].att == got[k].att, "frame %d: tone %u at %u, want %u at %u", ct->frames, got[k].n,
                  got[k].att, c[k].n, c[k].att);
    }
    // the noise
    CHECK(psg_att(con, 3) == (noise_on ? (own_on ? own_noise->att : ay_att) : 15u), "frame %d: noise volume %u", ct->frames,
          psg_att(con, 3));
    if (noise_on) CHECK((con->reg[6] & 7) == want_reg, "frame %d: noise register %u, want %u", ct->frames, con->reg[6] & 7, want_reg);
    if (clock) CHECK(psg_period(con, 2) == clock_n, "frame %d: tone 3 %u clocks the noise, want %u", ct->frames, psg_period(con, 2), clock_n);
    if (clock && !own_clock) CHECK(psg_att(con, 2) == 15, "frame %d: tone 3, the AY's noise clock, at %u", ct->frames, psg_att(con, 2));
    if (own_clock) {                            // tone 3 carries one voice at its pitch, if one sounds: all three are the voices
        cand_t g3[3];
        int n3 = 0;
        for (int ch = 0; ch < 3; ch++)
            if (psg_att(con, ch) < 15) g3[n3++] = (cand_t){0, psg_period(con, ch), psg_att(con, ch)};
        qsort(g3, (size_t)n3, sizeof g3[0], cmp_pair);
        qsort(all, (size_t)nall, sizeof all[0], cmp_pair);
        CHECK(n3 == nall, "frame %d: %d tones with the noise on tone 3, want %d", ct->frames, n3, nall);
        for (int k = 0; k < n3 && k < nall; k++)
            CHECK(all[k].n == g3[k].n && all[k].att == g3[k].att, "frame %d: tone %u at %u, want %u at %u", ct->frames, g3[k].n,
                  g3[k].att, all[k].n, all[k].att);
        if (clock_att == 15) CHECK(psg_att(con, 2) == 15, "frame %d: tone 3 sounds with nothing at its pitch", ct->frames);
    }
    (void)s;
}

// ---- runs ---------------------------------------------------------------------------------
enum { OWN, AY_ONLY, AY_ENV, SGM, SCC };

static void run(int kind, int frames, bool full) {
    static const char *const name[] = {"the machine's SN76489", "an AY", "an AY with its envelope",
                                       "an AY and the machine's SN76489", "an AY and an SCC"};
    ay2sn_t s;
    ay2sn_reset(&s);
    s.full = full;
    psg_t con;
    memset(&con, 0, sizeof con);
    for (int c = 0; c < 4; c++) con.reg[2 * c + 1] = 15;   // the kernel starts the chip silent
    memset(ay, 0, sizeof ay);
    ay[7] = 0xFF;
    env_restarts = 0;
    ay2sn_sn_reset(&own);
    memset(&own_check, 0, sizeof own_check);
    uint8_t scc[0x90] = {0};
    counts_t ct = {0};
    for (int f = 0; f < frames; f++) {
        ct.frames = f;
        const bool use_ay = kind != OWN, use_own = kind == OWN || kind == SGM;
        if (use_ay) random_ay(kind == AY_ENV);
        if (use_own) random_own();
        if (kind == SCC)
            for (int i = (int)below(4); i > 0; i--) scc[0x80 + below(16)] = (uint8_t)rnd();
        ay2sn_voice_t extra[5] = {{0, 15}};
        ay2sn_noise_t noise = {0, 15, 1};
        int ne = 0;
        if (use_own) {
            ay2sn_sn_in(&own, extra, &noise);
            ne = 3;
            for (int r = 0; r < 8; r++) CHECK(own.reg[r] == own_check.reg[r], "ay2sn_sn_write: register %d %03X, MAME's way %03X", r, own.reg[r], own_check.reg[r]);
        } else if (kind == SCC) {
            ne = ay2sn_scc(scc, extra);
            for (int j = 0; j < 5; j++) {
                const unsigned p = (unsigned)(scc[0x80 + 2 * j] | (scc[0x81 + 2 * j] & 15) << 8), vol = scc[0x8A + j] & 15;
                const bool on = (scc[0x8F] >> j & 1) && vol && p >= 8;
                CHECK(on ? extra[j].n == p + 1 && extra[j].att < 15 : extra[j].att == 15, "the SCC's voice %d", j);
            }
        }
        const ay2sn_in_t in = {use_ay ? ay : NULL, env_restarts, ne ? extra : NULL, ne, use_own ? &noise : NULL};
        uint8_t out[AY2SN_OUT_MAX];
        const int n = ay2sn_frame(&s, &in, out);
        CHECK(apply(&con, out, n), "frame %d: %d bytes the console shouldn't get", f, n);
        ct.bytes += n;
        if (n > ct.max_bytes) ct.max_bytes = n;
        // the console now holds what ay2sn thinks it does
        for (int c = 0; c < 4; c++) CHECK(psg_att(&con, c) == s.att[c], "frame %d: volume %d", f, c);
        for (int c = 0; c < 3; c++)
            if (s.att[c] < 15) CHECK(psg_period(&con, c) == s.n[c], "frame %d: tone %d %u, ay2sn thinks %u", f, c, psg_period(&con, c), s.n[c]);
        if (full) {
            int vols = 0;
            for (int i = 0; i < n; i++) vols += (out[i] & 0x90) == 0x90;
            CHECK(vols == 4, "frame %d: %d volumes, full", f, vols);
        }
        if (kind != AY_ENV) {
            expect(&con, &s, use_ay, extra, ne, use_own ? &noise : NULL, &ct);
            // the same again: nothing changes, nothing moves
            psg_t before = con;
            int8_t vo[3];
            memcpy(vo, s.voice, 3);
            if (full && below(4) == 0) {        // and with a register gone wrong on the console, put right
                const int r = (int)below(8);
                if (r != 6) con.reg[r] = (uint16_t)(rnd() & (r & 1 ? 15 : 0x3FF));
            }
            const int n2 = ay2sn_frame(&s, &in, out);
            CHECK(apply(&con, out, n2), "frame %d again: bytes the console shouldn't get", f);
            CHECK(full || n2 == 0, "frame %d again: %d bytes for no change", f, n2);
            CHECK(!memcmp(vo, s.voice, 3), "frame %d again: a voice moved", f);
            for (int c = 0; c < 4; c++) CHECK(psg_att(&con, c) == psg_att(&before, c), "frame %d again: volume %d", f, c);
            for (int c = 0; c < 3; c++)
                if (psg_att(&before, c) < 15 || (c == 2 && psg_att(&before, 3) < 15 && (before.reg[6] & 3) == 3))
                    CHECK(psg_period(&con, c) == psg_period(&before, c), "frame %d again: tone %d", f, c);
        } else {
            int sounding = 0;
            for (int c = 0; c < 3; c++) sounding += psg_att(&con, c) < 15;
            CHECK(sounding <= 3, "frame %d", f);
        }
    }
    printf("lib/ay2sn: %d frames of %s (%s): %.1f bytes a frame, %d at most", frames, name[kind], full ? "full" : "changes",
           (double)ct.bytes / frames, ct.max_bytes);
    if (kind == AY_ENV) printf("\n");          // (its noise isn't checked frame by frame)
    else
        printf("; noise %d the AY's, %d the machine's SN76489's, %d clocked by tone 3 (%d with its tone on it), %d at a fixed rate\n",
               ct.ay_noise, ct.own_noise, ct.exact_noise, ct.riders, ct.fixed);
}

// a few cases by hand
static void test_cases(void) {
    ay2sn_t s;
    psg_t con;
    uint8_t out[AY2SN_OUT_MAX];
    // the AY's lowest notes: an octave up at a time, 1024 as it is (written 0)
    static const struct { unsigned tp, n; } F[] = {{1023, 1023}, {1024, 1024}, {1025, 512}, {1500, 750}, {2048, 512}, {4095, 1023}};
    for (int i = 0; i < 6; i++) {
        ay2sn_reset(&s);
        memset(&con, 0, sizeof con);
        memset(ay, 0, sizeof ay);
        ay[7] = 0xFE;                           // tone A only
        ay[0] = (uint8_t)F[i].tp;
        ay[1] = (uint8_t)(F[i].tp >> 8);
        ay[8] = 15;
        const ay2sn_in_t in = {ay, 0, NULL, 0, NULL};
        const int n = ay2sn_frame(&s, &in, out);
        CHECK(apply(&con, out, n) && psg_period(&con, 0) == F[i].n && psg_att(&con, 0) == 0, "AY period %u: the console %u", F[i].tp,
              psg_period(&con, 0));
    }
    // the envelope as the wave: tone off, a fast sawtooth: a tone at 16 times its period
    ay2sn_reset(&s);
    memset(&con, 0, sizeof con);
    memset(ay, 0, sizeof ay);
    ay[7] = 0xFF;
    ay[8] = 0x10;
    ay[11] = 10;
    ay[13] = 8;
    {
        const ay2sn_in_t in = {ay, 1, NULL, 0, NULL};
        const int n = ay2sn_frame(&s, &in, out);
        CHECK(apply(&con, out, n) && psg_period(&con, 0) == 160 && psg_att(&con, 0) == AY_ATT[12], "the envelope as a wave: %u at %u",
              psg_period(&con, 0), psg_att(&con, 0));
    }
    // a ColecoVision's periodic noise on tone 3 for a bass, with tone 3 silent
    ay2sn_reset(&s);
    memset(&con, 0, sizeof con);
    ay2sn_sn_reset(&own);
    for (int c = 0; c < 4; c++) ay2sn_sn_write(&own, (uint8_t)(0x9F | c << 5));
    ay2sn_sn_write(&own, 0xC0 | 0x0A);          // tone 3: 0x2FA
    ay2sn_sn_write(&own, 0x2F);
    ay2sn_sn_write(&own, 0xE3);                 // periodic, tone 3's rate
    ay2sn_sn_write(&own, 0xF2);
    {
        ay2sn_voice_t v[3];
        ay2sn_noise_t nz;
        ay2sn_sn_in(&own, v, &nz);
        const ay2sn_in_t in = {NULL, 0, v, 3, &nz};
        const int n = ay2sn_frame(&s, &in, out);
        CHECK(apply(&con, out, n) && psg_period(&con, 2) == 0x2FA && psg_att(&con, 2) == 15 && (con.reg[6] & 7) == 3 &&
                  psg_att(&con, 3) == 2,
              "periodic noise on tone 3: %X %u %u %u", psg_period(&con, 2), psg_att(&con, 2), con.reg[6] & 7, psg_att(&con, 3));
        CHECK(n == 7, "full: tone 3 for the noise and four volumes and the noise register: %d bytes", n);
    }
    // MAME's reset: tones 0 (1024 on TI's chips), loud
    ay2sn_sn_reset(&own);
    {
        ay2sn_voice_t v[3];
        ay2sn_noise_t nz;
        ay2sn_sn_in(&own, v, &nz);
        CHECK(v[0].n == 1024 && v[0].att == 0 && nz.att == 0 && nz.n == 1024, "the SN76489A at power on");
    }
}

int main(int argc, char **argv) {
    const int frames = argc > 1 ? atoi(argv[1]) : 200000;
    rng = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) : 1;
    if (!rng) rng = 1;
    test_envelope();
    test_cases();
    for (int full = 1; full >= 0; full--) {
        run(OWN, frames, full);
        run(AY_ONLY, frames, full);
        run(AY_ENV, frames / 4, full);
        run(SGM, frames, full);
        run(SCC, frames / 4, full);
    }
    if (fails) {
        printf("lib/ay2sn: %d FAILED\n", fails);
        return 1;
    }
    printf("lib/ay2sn: ok\n");
    return 0;
}
