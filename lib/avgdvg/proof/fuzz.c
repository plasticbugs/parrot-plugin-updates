// fuzz.c -- lib/avgdvg against MAME 0.288's own avgdvg.cpp (mamevg.cpp),
// side by side on random vector memory: every type, the DVG with its real
// PROM (034602-01, from a ROM set: never in the kit) and the AVGs with
// random PROMs (any 256 bytes drive every handler; the code is what is
// compared). Each timer adjust, point, clear and done_r of the two must be
// the same, in the same order. fuzz.sh builds and runs it.
//
//   fuzz DVG_PROM_FILE [trials]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "avgdvg/avgdvg.h"
#include "mamevg.h"

typedef struct { int kind; int64_t a, b, c, d; } ev_t;     // 0 timer, 1 point, 2 clear
#define MAXEV 300000
typedef struct { ev_t ev[MAXEV]; int n; } log_t;
static log_t L[2];
static uint8_t mem[0x10000], prom[256], dvgprom[256], colorram[32], bank[0x8000];
static uint16_t colorram16[16];
static int64_t pend[2][2];                  // [side][which]: when (-1 none), relative to now
static int pparam[2][2];
static uint64_t rng = 88172645463325252ULL;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }
static uint32_t rand_seq[2];                // each side's own copy of one rand() sequence

static void put(int s, int kind, int64_t a, int64_t b, int64_t c, int64_t d) {
    log_t *l = &L[s];
    if (l->n < MAXEV) l->ev[l->n++] = (ev_t){ kind, a, b, c, d };
}
static uint8_t rd(uint32_t a) { return mem[a & 0xffff]; }
static uint16_t rd16(uint32_t a) { a &= 0x7fff; return (uint16_t)(mem[2 * a] << 8 | mem[2 * a + 1]); }
static uint32_t srand_(int s) { rand_seq[s] = rand_seq[s] * 1103515245u + 12345u; return rand_seq[s] >> 8; }

// lib/avgdvg's side
static uint8_t k_rd(avgdvg_t *v, uint32_t a) { (void)v; return rd(a); }
static uint16_t k_rd16(avgdvg_t *v, uint32_t a) { (void)v; return rd16(a); }
static void k_timer(avgdvg_t *v, int w, int64_t d, int p) { (void)v; put(0, 0, w, d, p, 0); pend[0][w] = d; pparam[0][w] = p; }
static void k_point(avgdvg_t *v, int x, int y, uint32_t c, int i) { (void)v; put(0, 1, x, y, c, i); }
static void k_clear(avgdvg_t *v) { (void)v; put(0, 2, 0, 0, 0, 0); }
static uint32_t k_rand(avgdvg_t *v) { (void)v; return srand_(0); }
// MAME's
static uint8_t m_rd(void *u, uint32_t a) { (void)u; return rd(a); }
static uint16_t m_rd16(void *u, uint32_t a) { (void)u; return rd16(a); }
static void m_timer(void *u, int w, int64_t d, int p) { (void)u; put(1, 0, w, d, p, 0); pend[1][w] = d; pparam[1][w] = p; }
static void m_point(void *u, int x, int y, uint32_t c, int i) { (void)u; put(1, 1, x, y, c, i); }
static void m_clear(void *u) { (void)u; put(1, 2, 0, 0, 0, 0); }
static uint32_t m_rand(void *u) { (void)u; return srand_(1); }

static avgdvg_t vg;
static long total_points, total_events, type_points[7], held_points;
static mamevg_t *cur;

static int same(const char *what, int trial) {
    if (L[0].n != L[1].n || memcmp(L[0].ev, L[1].ev, sizeof(ev_t) * (size_t)L[0].n)) {
        int i = 0;
        while (i < L[0].n && i < L[1].n && !memcmp(&L[0].ev[i], &L[1].ev[i], sizeof(ev_t))) i++;
        printf("trial %d type %d: %s differs at event %d of %d/%d\n", trial, vg.type, what, i, L[0].n, L[1].n);
        for (int s = 0; s < 2; s++)
            if (i < L[s].n) printf("  %s: kind %d %lld %lld %lld %lld\n", s ? "MAME" : "kit ", L[s].ev[i].kind,
                                   (long long)L[s].ev[i].a, (long long)L[s].ev[i].b, (long long)L[s].ev[i].c, (long long)L[s].ev[i].d);
        return 0;
    }
    if (vg.nvect != mamevg_nvect(cur)) { printf("trial %d type %d: %s: %d points held vs %d\n", trial, vg.type, what, vg.nvect, mamevg_nvect(cur)); return 0; }
    for (int i = 0; i < vg.nvect; i++) {
        int32_t m[7];
        const avgdvg_vec_t *e = &vg.vectbuf[i];
        mamevg_vect(cur, i, m);
        // (a clip's colour and intensity are left as they were: not compared)
        if (m[6] != e->status || m[0] != e->x || m[1] != e->y ||
            (e->status == 0 && ((uint32_t)m[2] != e->color || m[3] != e->intensity)) ||
            (e->status == 1 && (m[4] != e->arg1 || m[5] != e->arg2))) {
            printf("trial %d type %d: %s: held point %d differs\n", trial, vg.type, what, i);
            return 0;
        }
        held_points++;
    }
    for (int i = 0; i < L[0].n; i++) { total_points += L[0].ev[i].kind == 1; type_points[vg.type] += L[0].ev[i].kind == 1; }
    total_events += L[0].n;
    L[0].n = L[1].n = 0;
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: fuzz DVG_PROM [trials]\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f || fread(dvgprom, 1, 256, f) != 256) { fprintf(stderr, "fuzz: can't read %s\n", argv[1]); return 2; }
    fclose(f);
    int trials = argc > 2 ? atoi(argv[2]) : 2000;
    int per_type[7] = { 0 };
    for (int t = 0; t < trials; t++) {
        int type = t % 7;
        // memory: random, with runs of a few byte values (the DVG's halts, jumps
        // and short vectors come up often enough)
        for (int i = 0; i < 0x10000; i++) {
            uint32_t r = rnd();
            mem[i] = (r & 0x300) ? (uint8_t)(r >> 16) : (uint8_t)((r >> 12) & 0xf0);
        }
        for (int i = 0; i < 0x8000; i++) bank[i] = (uint8_t)rnd();
        for (int i = 0; i < 32; i++) colorram[i] = (uint8_t)rnd();
        for (int i = 0; i < 16; i++) colorram16[i] = (uint16_t)rnd();
        if (type == AVGDVG_DVG) memcpy(prom, dvgprom, 256);
        else for (int i = 0; i < 256; i++) {          // (mostly with ST3 set, so the handlers run)
            uint32_t r = rnd();
            prom[i] = (uint8_t)((r & 0xf7) | ((r & 0x700) ? 0x08 : 0));
        }
        uint32_t membase = type == AVGDVG_DVG ? 0x4000 : (rnd() & 0x7000);
        int vis[4] = { 522, 1566, 394, 1182 };
        if (type != AVGDVG_DVG) { vis[0] = 0; vis[1] = 580 + (int)(rnd() % 500); vis[2] = 0; vis[3] = 400 + (int)(rnd() % 600); }
        int fx = (rnd() & 7) == 0, fy = (rnd() & 7) == 0;
        rand_seq[0] = rand_seq[1] = rnd();

        avgdvg_init(&vg, type, prom);
        vg.rd = k_rd; vg.rd16 = k_rd16; vg.timer = k_timer; vg.add_point = k_point; vg.clear_list = k_clear; vg.rand = k_rand;
        vg.colorram = colorram; vg.colorram16 = colorram16; vg.bank_region = bank; vg.membase = membase;
        vg.flip_x = fx; vg.flip_y = fy;
        vg.exact = (t / 7) & 1;           // the DVG's vectors at once, and a step at a time (MAME's loop)
        avgdvg_screen(&vg, vis[0], vis[1], vis[2], vis[3]);
        mamevg_io_t io = { m_rd, m_rd16, m_timer, m_point, m_clear, m_rand, NULL };
        static mamevg_t *mv[7];
        mv[type] = mamevg_new(type, prom, colorram, colorram16, bank, membase, vis[0], vis[1], vis[2], vis[3], &io);
        mamevg_flip(mv[type], fx, fy);
        cur = mv[type];

        memset(pend, -1, sizeof pend);
        avgdvg_reset(&vg); mamevg_reset(mv[type]);
        int ok = same("reset", t);
        for (int frame = 0; ok && frame < 3; frame++) {
            avgdvg_go(&vg); mamevg_go(mv[type]);
            ok = same("go", t);
            for (int runs = 0; ok && runs < 40; runs++) {
                if (avgdvg_done(&vg) != mamevg_done(mv[type])) { printf("trial %d: done_r differs\n", t); ok = 0; break; }
                if (pend[0][0] != pend[1][0] || pend[0][1] != pend[1][1]) { printf("trial %d: timers differ\n", t); ok = 0; break; }
                // the next timer: halt first when they tie (it was set during the run)
                int w = pend[0][1] >= 0 && (pend[0][0] < 0 || pend[0][1] <= pend[0][0]) ? 1 : 0;
                if (pend[0][w] < 0) break;
                int64_t dt = pend[0][w];
                for (int s = 0; s < 2; s++) for (int k = 0; k < 2; k++) if (pend[s][k] >= 0) pend[s][k] -= dt;
                pend[0][w] = pend[1][w] = -1;
                if (w == 1) { avgdvg_halt_timer(&vg, pparam[0][1]); mamevg_halt_timer(mv[type], pparam[1][1]); }
                else { avgdvg_run_timer(&vg); mamevg_run_timer(mv[type]); }
                ok = same(w ? "halt timer" : "run", t);
                if (avgdvg_done(&vg) && w == 1) break;
            }
            // the CPU writes vector memory between frames
            for (int i = 0; i < 0x200; i++) mem[(membase + (rnd() & 0xfff)) & 0xffff] = (uint8_t)rnd();
        }
        if (!ok) return 1;
        per_type[type]++;
    }
    printf("avgdvg fuzz: %d trials (DVG %d, AVG %d, Tempest %d, Major Havoc %d, Star Wars %d, Quantum %d, Battlezone %d), "
           "%ld events the same, %ld of them points\n", trials, per_type[0], per_type[1], per_type[2], per_type[3],
           per_type[4], per_type[5], per_type[6], total_events, total_points);
    printf("  points held compared after each step: %ld\n", held_points);
    printf("  points by type:");
    for (int k = 0; k < 7; k++) printf(" %ld", type_points[k]);
    printf("\n");
    return 0;
}
