// lib/avgdvg's smoke test (lib/test.sh): the DVG's vectors at once against
// MAME's step-at-a-time loop, whole programs in both ways, vg_flush's
// clipping, and vgdraw's lines. The proof against MAME's own avgdvg.cpp
// and the Asteroids Deluxe board is in proof/ (README.md).
#include <stdio.h>
#include <stdlib.h>

#include "avgdvg/avgdvg.c"
#include "avgdvg/vgdraw.c"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("avgdvg test: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static uint64_t rng = 0x2545F4914F6CDD1DULL;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }

typedef struct { int kind; int64_t a, b, c, d; } ev_t;
static ev_t ev[2][400000];
static int nev[2], cur;
static uint8_t mem[0x10000], prom[256];
static void put(int kind, int64_t a, int64_t b, int64_t c, int64_t d) {
    if (nev[cur] < 400000) ev[cur][nev[cur]++] = (ev_t){ kind, a, b, c, d };
}
static uint8_t t_rd(avgdvg_t *v, uint32_t a) { (void)v; return mem[a & 0xffff]; }
static uint16_t t_rd16(avgdvg_t *v, uint32_t a) { (void)v; a &= 0x7fff; return (uint16_t)(mem[2 * a] << 8 | mem[2 * a + 1]); }
static int64_t pend[2];
static int pparam;
static void t_timer(avgdvg_t *v, int w, int64_t d, int p) { (void)v; put(0, w, d, p, 0); pend[w] = d; if (w) pparam = p; }
static void t_point(avgdvg_t *v, int x, int y, uint32_t c, int i) { (void)v; put(1, x, y, c, i); }
static void t_clear(avgdvg_t *v) { (void)v; put(2, 0, 0, 0, 0); }

// a whole run of a random program, until it halts or 30 runs
static void run_program(avgdvg_t *v) {
    pend[0] = pend[1] = -1;
    avgdvg_reset(v);
    avgdvg_go(v);
    for (int k = 0; k < 30; k++) {
        int w = pend[1] >= 0 && (pend[0] < 0 || pend[1] <= pend[0]) ? 1 : 0;
        if (pend[w] < 0) break;
        int64_t dt = pend[w];
        for (int i = 0; i < 2; i++) if (pend[i] >= 0) pend[i] -= dt;
        pend[w] = -1;
        if (w) { avgdvg_halt_timer(v, pparam); if (avgdvg_done(v)) break; }
        else avgdvg_run_timer(v);
    }
    avgdvg_go(v);                           // (the flush)
}

int main(void) {
    static avgdvg_t a, b;
    // 1. one vector, every scale, both ways: the same points, place and cycles
    long vecs = 0, crossing = 0;
    for (int t = 0; t < 300000; t++) {
        avgdvg_init(&a, AVGDVG_DVG, prom);
        avgdvg_screen(&a, 522, 1566, 394, 1182);
        a.op = (uint8_t)(rnd() % 16);
        a.scale = (uint8_t)(rnd() % 16);
        a.dvx = (uint16_t)(rnd() & 0xfff);
        a.dvy = (uint16_t)(rnd() & 0xfff);
        // (half the time near an edge, where the vector crosses into or out of the screen)
        uint32_t r = rnd();
        a.xpos = (int32_t)((r & 1) ? ((0x400 * (rnd() % 4) + (int)(rnd() % 64) - 32) & 0xfff) : (rnd() & 0xfff));
        a.ypos = (int32_t)((r & 2) ? ((0x400 * (rnd() % 4) + (int)(rnd() % 64) - 32) & 0xfff) : (rnd() & 0xfff));
        a.intensity = (uint8_t)(rnd() % 16);
        a.flip_x = (rnd() & 15) == 0;
        b = a;
        b.exact = true;
        int ca = dvg_gostrobe(&a), cb = dvg_gostrobe(&b);
        vecs++;
        crossing += b.nvect > 1;
        CHECK(ca == cb && a.xpos == b.xpos && a.ypos == b.ypos && a.nvect == b.nvect && a.dvx == b.dvx && a.dvy == b.dvy,
              "gostrobe %d: at once and a step at a time differ", t);
        for (int i = 0; i < a.nvect && i < b.nvect; i++)
            CHECK(!memcmp(&a.vectbuf[i], &b.vectbuf[i], sizeof a.vectbuf[i]), "gostrobe %d: point %d differs", t, i);
        if (fails) return 1;
    }
    printf("avgdvg: %ld vectors the same at once as a step at a time (%ld crossing the edges)\n", vecs, crossing);

    // 2. whole random programs (a random PROM, any type), the DVG both ways
    long events = 0;
    for (int t = 0; t < 600; t++) {
        int type = t % 7;
        for (int i = 0; i < 0x10000; i++) mem[i] = (uint8_t)rnd();
        for (int i = 0; i < 256; i++) prom[i] = (uint8_t)(rnd() | ((rnd() & 3) ? 8 : 0));
        static uint8_t colorram[32], bank[0x8000];
        static uint16_t colorram16[16];
        for (int s = 0; s < 2; s++) {
            avgdvg_t *v = s ? &b : &a;
            avgdvg_init(v, type, prom);
            v->rd = t_rd; v->rd16 = t_rd16; v->timer = t_timer; v->add_point = t_point; v->clear_list = t_clear;
            v->colorram = colorram; v->colorram16 = colorram16; v->bank_region = bank;
            v->membase = type == AVGDVG_DVG ? 0x4000 : 0x2000;
            v->exact = s == 1;
            avgdvg_screen(v, type ? 0 : 522, type ? 580 : 1566, type ? 0 : 394, type ? 570 : 1182);
            cur = s;
            nev[s] = 0;
            run_program(v);
        }
        CHECK(nev[0] == nev[1] && !memcmp(ev[0], ev[1], sizeof(ev_t) * (size_t)nev[0]), "program %d (type %d): the two ways differ",
              t, type);
        events += nev[0];
        if (fails) return 1;
    }
    printf("avgdvg: 600 random programs, %ld events the same both ways\n", events);

    // 3. vg_flush's clipping: a vector half out of a clip window is cut at its edge
    avgdvg_init(&a, AVGDVG_BZONE, prom);
    a.add_point = t_point;
    cur = 0;
    nev[0] = 0;
    vg_add_clip(&a, 0, 0, 100 << 16, 100 << 16);
    vg_add_point_buf(&a, 50 << 16, 50 << 16, 0xffffffff, 0);
    vg_add_point_buf(&a, 150 << 16, 50 << 16, 0xffffffff, 200);
    vg_flush(&a);
    CHECK(nev[0] == 4 && ev[0][3].a == (100 << 16) && ev[0][3].b == (50 << 16), "clip: %d points, ends at %lld", nev[0],
          (long long)ev[0][3].a);

    // 4. vgdraw: a line across, one down, one clipped, one off the screen
    static vgdraw_t d;
    vgdraw_init(&d, 1045, 789);
    vgdraw_clear(&d);
    vgdraw_line(&d, 3, 5, 12, 5, 0x51);
    CHECK(d.pat[5] == 0x1f && d.pat[8 + 5] == 0xf8 && d.col[5] == 0x51, "line across: %02X %02X", d.pat[5], d.pat[13]);
    vgdraw_line(&d, 20, 2, 20, 10, 0xF1);
    CHECK(d.pat[16 + 2] == 0x08 && d.pat[16 + 7] == 0x08 && d.pat[256 + 16 + 2] == 0x08 && d.pat[256 + 16 + 3] == 0, "line down");
    vgdraw_line(&d, 250, 100, 300, 100, 0xF1);
    CHECK(d.pat[12 * 256 + 31 * 8 + 4] == 0x3f, "clipped: %02X", d.pat[12 * 256 + 31 * 8 + 4]);
    uint32_t before = d.lines;
    vgdraw_line(&d, -50, -5, -10, -40, 0xF1);
    CHECK(d.lines == before, "off the screen: drawn");
    // MAME's units: the DVG's (522 + x - 512) << 16 across 1045 to 256 pixels
    vgdraw_clear(&d);
    vgdraw_point(&d, 0, 0, 0xffffffff, 0);
    vgdraw_point(&d, 1044 << 16, 788 << 16, 0xffffffff, 240);
    CHECK(d.lastx == 255 && d.lasty == 191 && (d.pat[23 * 256 + 31 * 8 + 7] & 1), "corner to corner: ends at %d,%d", d.lastx, d.lasty);

    if (fails) return 1;
    printf("avgdvg: all passed\n");
    return 0;
}
