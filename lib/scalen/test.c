// lib/scalen's smoke test (the kit's own), run by lib/test.sh
// N = 4k to 3k must be cvscale34's picture exactly; other sizes must keep
// a one-pixel stroke, spread the pairs evenly, and give the same result a
// band at a time as all at once. Then scalen_half_line and scfit.h's
// helpers (sections 5 on).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cvscale.h"
#include "scalen/scalen.h"
#include "scalen/scfit.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static uint32_t seed = 1;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }

int main(void) {
    static uint8_t src[256 * 304], a[192 * 256], b[192 * 256];
    static scalen_map_t cols, rows;

    // 1. 224 x 256 to 168 x 192: cvscale34's, on random blocks, strokes and noise
    for (int t = 0; t < 20; t++) {
        for (int i = 0; i < 224 * 256; i++) src[i] = (uint8_t)(t < 10 ? (rnd() % 7 == 0 ? rnd() % 4 : 0) : rnd() % 3);
        cvscale34(src, 224, 224, 256, 0, 224, a, 168);
        CHECK(scalen_map(&cols, 224, 168) && scalen_map(&rows, 256, 192), "map 224/256");
        scalen(src, 224, 224, 256, &cols, &rows, 0, 192, b, 168);
        CHECK(!memcmp(a, b, 168 * 192), "picture %d differs from cvscale34's", t);
    }

    // 2. 278 x 215 to 256 x 179: a one-pixel line in every column and every
    //    line, alone on black, survives as one line
    CHECK(scalen_map(&cols, 278, 256) && scalen_map(&rows, 215, 179), "map 278/215");
    for (int x = 0; x < 278; x++) {
        memset(src, 0, sizeof src);
        for (int y = 0; y < 215; y++) src[y * 278 + x] = 5;
        scalen(src, 278, 278, 215, &cols, &rows, 0, 179, b, 256);
        int lit = 0;
        for (int k = 0; k < 256; k++) lit += b[100 * 256 + k] == 5;
        CHECK(lit == 1, "column %d: %d lit after scaling", x, lit);
    }
    for (int y = 0; y < 215; y++) {
        memset(src, 0, sizeof src);
        memset(src + y * 278, 5, 278);
        scalen(src, 278, 278, 215, &cols, &rows, 0, 179, b, 256);
        int lit = 0;
        for (int r = 0; r < 179; r++) lit += b[r * 256 + 100] == 5;
        CHECK(lit == 1, "line %d: %d lit after scaling", y, lit);
    }

    // 3. the pairs evenly spread: never two outputs in a row both pairs,
    //    and the map uses every source once
    static const int sizes[][2] = {{278, 256}, {215, 179}, {292, 256}, {240, 192}, {256, 256}, {512, 256}, {257, 256}};
    for (unsigned s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
        const int n = sizes[s][0], m = sizes[s][1];
        CHECK(scalen_map(&cols, n, m), "map %d/%d", n, m);
        int used = 0, pairs = 0, gap = m, last = -m;
        for (int k = 0; k < m; k++) {
            CHECK(cols.pos[k] == used, "%d/%d: output %d starts at %d, not %d", n, m, k, cols.pos[k], used);
            used += cols.pair[k] ? 2 : 1;
            if (cols.pair[k]) {
                if (pairs) gap = gap < k - last ? gap : k - last;
                last = k;
                pairs++;
            }
        }
        CHECK(used == n && pairs == n - m, "%d/%d: %d used, %d pairs", n, m, used, pairs);
        if (pairs > 1 && 2 * pairs < m) CHECK(gap >= m / pairs - 1, "%d/%d: two pairs %d apart", n, m, gap);
    }
    CHECK(!scalen_map(&cols, 100, 200) && !scalen_map(&cols, 600, 256) && !scalen_map(&cols, 600, 300), "bad sizes refused");

    // 4. a band at a time, and a piece of a line, are the whole's
    CHECK(scalen_map(&cols, 292, 256) && scalen_map(&rows, 240, 192), "map 292/240");
    for (int i = 0; i < 292 * 240; i++) src[i] = (uint8_t)(rnd() % 5 ? 0 : rnd() % 16);
    scalen(src, 292, 292, 240, &cols, &rows, 0, 192, a, 256);
    for (int r0 = 0; r0 < 192; r0 += 8) scalen(src, 292, 292, 240, &cols, &rows, r0, r0 + 8, b + r0 * 256, 256);
    CHECK(!memcmp(a, b, 256 * 192), "by bands differs");
    uint8_t line[292], piece[256];
    scalen_row(src, 292, 292, 240, &rows, 77, line);
    memset(piece, 0xEE, sizeof piece);
    scalen_line(line, &cols, 40, 48, piece);
    CHECK(!memcmp(piece + 40, a + 77 * 256 + 40, 8) && piece[39] == 0xEE && piece[48] == 0xEE, "a piece of a line differs");

    // ---- pictures bigger than the screen (scalen_half_line, scfit.h) ----------------------
    // 5. half size a line at a time is scalen's with maps of n = 2m, a
    //    picture drawn at twice its size comes back exactly, and a stroke
    //    one pixel wide stays one line, at any offset
    {
        static uint8_t big[448 * 512], half[224 * 256], ref[224 * 256];
        static scalen_map_t c2, r2;
        for (int t = 0; t < 4; t++) {
            const int w = t ? 64 + 32 * t : 512, h = t ? 48 + 16 * t : 448;
            for (int i = 0; i < w * h; i++) big[i] = (uint8_t)(t & 1 ? rnd() % 3 : (rnd() % 9 ? 0 : rnd() % 16));
            CHECK(scalen_map(&c2, w, w / 2) && scalen_map(&r2, h, h / 2), "map %d/%d to half", w, h);
            scalen(big, w, w, h, &c2, &r2, 0, h / 2, ref, w / 2);
            for (int y = 0; y < h / 2; y++)
                scalen_half_line(y ? big + (2 * y - 1) * w : NULL, big + 2 * y * w, big + (2 * y + 1) * w,
                                 2 * y + 2 < h ? big + (2 * y + 2) * w : NULL, w, half + y * (w / 2));
            CHECK(!memcmp(half, ref, (size_t)(w / 2 * h / 2)), "%d x %d at half size: a line at a time differs", w, h);
        }
        for (int i = 0; i < 224 * 256; i++) ref[i] = (uint8_t)(rnd() % 4 ? rnd() % 2 : rnd() % 16);
        for (int y = 0; y < 448; y++)
            for (int x = 0; x < 512; x++) big[y * 512 + x] = ref[(y / 2) * 256 + x / 2];
        for (int y = 0; y < 224; y++)
            scalen_half_line(y ? big + (2 * y - 1) * 512 : NULL, big + 2 * y * 512, big + (2 * y + 1) * 512,
                             y < 223 ? big + (2 * y + 2) * 512 : NULL, 512, half + y * 256);
        CHECK(!memcmp(half, ref, 224 * 256), "a picture at twice its size didn't come back exactly");
        for (int x = 0; x < 512; x++) {
            uint8_t l0[512], l1[512], out[256];
            memset(l0, 0, sizeof l0);
            l0[x] = 7;
            memcpy(l1, l0, sizeof l1);
            scalen_half_line(l1, l0, l1, l0, 512, out);
            int lit = 0;
            for (int k = 0; k < 256; k++) lit += out[k] == 7;
            CHECK(lit == 1, "a column at %d: %d lit at half size", x, lit);
        }
        for (int y = 0; y < 448; y++) {
            memset(big, 0, 448 * 512);
            memset(big + y * 512, 7, 512);
            int lit = 0;
            for (int r = 0; r < 224; r++) {
                uint8_t out[256];
                scalen_half_line(r ? big + (2 * r - 1) * 512 : NULL, big + 2 * r * 512, big + (2 * r + 1) * 512,
                                 r < 223 ? big + (2 * r + 2) * 512 : NULL, 512, out);
                lit += out[100] == 7;
            }
            CHECK(lit == 1, "a line at %d: %d lit at half size", y, lit);
        }
    }

    // 6. sprites at half size: the Popeye plugin's rule (its ppcv.c, here
    //    as it is) for every 2 x 2 of pens 0-3, the bytes and the packed
    //    rows the same, a stroke kept and a lone pixel gone
    {
        int n_bad = 0;
        for (int i = 0; i < 256; i++) {
            const int p[4] = {i & 3, i >> 2 & 3, i >> 4 & 3, i >> 6 & 3};
            int n[4] = {0, 0, 0, 0}, drawn = 0, best = 0;
            for (int j = 0; j < 4; j++) {
                n[p[j]]++;
                drawn += p[j] != 0;
            }
            for (int j = 0; j < 4; j++)
                if (p[j] && (!best || n[p[j]] > n[best])) best = p[j];
            if (drawn < 2) best = 0;
            n_bad += scfit_half4((uint8_t)p[0], (uint8_t)p[1], (uint8_t)p[2], (uint8_t)p[3]) != best;
        }
        CHECK(n_bad == 0, "scfit_half4: %d of 256 differ from Popeye's", n_bad);
        static uint8_t spr[32 * 48], sh[16 * 24];
        static uint16_t sp2[24 * 2];
        for (int i = 0; i < 32 * 48; i++) spr[i] = (uint8_t)(rnd() % 3 ? 0 : rnd() % 4);
        scfit_sprite_half(spr, 32, 32, 48, sh, 16);
        scfit_sprite_half2(spr, 32, 32, 48, sp2);
        int same = 1;
        for (int y = 0; y < 24; y++)
            for (int x = 0; x < 16; x++) same &= scfit_px2(sp2 + 2 * y, x) == sh[y * 16 + x];
        CHECK(same, "packed sprite rows differ from the bytes");
        memset(spr, 0, sizeof spr);
        for (int y = 0; y < 16; y++) spr[y * 32 + 5] = 2;            // a stroke 1 pixel wide
        spr[20 * 32 + 20] = 3;                                         // a lone pixel
        scfit_sprite_half(spr, 32, 32, 48, sh, 16);
        int stroke = 0, lone = 0;
        for (int y = 0; y < 8; y++) stroke += sh[y * 16 + 2] == 2;
        lone = sh[10 * 16 + 10];
        CHECK(stroke == 8 && lone == 0, "half-size sprite: stroke %d of 8, lone pixel %d", stroke, lone);
    }

    // 7. squeezed: Popeye's 224 lines to 192 with the score line at full
    //    size (its ppcv.c: 8 lines, then scalen_row of the other 216 to
    //    184), and the bands to remake: a band left out never changes
    {
        static uint8_t pic[256 * 256], out0[192 * 256], out1[192 * 256];
        static scfit_squeeze_t q;
        static scalen_map_t m216;
        CHECK(scfit_squeeze_init(&q, 224, 192, 8, 0) && scalen_map(&m216, 216, 184), "squeeze 224 to 192");
        for (int i = 0; i < 224 * 256; i++) pic[i] = (uint8_t)(rnd() % 6 ? 0 : rnd() % 8);
        int differ = 0;
        for (int r = 0; r < 192; r++) {
            uint8_t want[256];
            if (r < 8) memcpy(want, pic + r * 256, 256);
            else scalen_row(pic + 8 * 256, 256, 256, 216, &m216, r - 8, want);
            scfit_squeeze_row(&q, pic, 256, 256, r, out0 + r * 256);
            differ += memcmp(want, out0 + r * 256, 256) != 0;
        }
        CHECK(differ == 0, "squeezed 224 to 192: %d lines differ from Popeye's", differ);
        static const int cases[][4] = {{224, 192, 8, 0}, {240, 192, 16, 16}, {256, 192, 0, 24}, {192, 192, 8, 8}};
        for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; c++) {
            const int sh = cases[c][0], oh = cases[c][1];
            CHECK(scfit_squeeze_init(&q, sh, oh, cases[c][2], cases[c][3]), "squeeze %d to %d", sh, oh);
            for (int i = 0; i < sh * 256; i++) pic[i] = (uint8_t)(rnd() % 6 ? 0 : rnd() % 8);
            for (int r = 0; r < oh; r++) scfit_squeeze_row(&q, pic, 256, 256, r, out0 + r * 256);
            int missed = 0, extra = 0;
            for (int y = 0; y < sh; y++) {
                uint8_t keep[256], changed[256];
                memcpy(keep, pic + y * 256, 256);
                for (int x = 0; x < 256; x++) pic[y * 256 + x] = (uint8_t)(rnd() % 8);
                memset(changed, 0, sizeof changed);
                changed[y] = 1;
                const uint32_t bands = scfit_squeeze_bands(&q, changed);
                for (int r = 0; r < oh; r++) scfit_squeeze_row(&q, pic, 256, 256, r, out1 + r * 256);
                for (int b = 0; b < oh / 8; b++) {
                    const int moved = memcmp(out0 + b * 8 * 256, out1 + b * 8 * 256, 8 * 256) != 0;
                    missed += moved && !(bands >> b & 1);
                    extra += !moved && (bands >> b & 1);
                }
                memcpy(pic + y * 256, keep, 256);
            }
            CHECK(missed == 0, "squeeze %d to %d: %d changed bands not marked", sh, oh, missed);
            CHECK(extra <= sh / 2, "squeeze %d to %d: %d bands marked that didn't change", sh, oh, extra);
        }
        CHECK(!scfit_squeeze_init(&q, 224, 300, 8, 0) && !scfit_squeeze_init(&q, 500, 192, 8, 0) &&
                  !scfit_squeeze_init(&q, 224, 192, 100, 100),
              "bad squeezes refused");
    }

    // 8. a score line narrowed: Popeye's (1UP and its score, TOP, the high
    //    score, 2UP and its score, 14 pixels in, the gaps 4), one group in
    //    the middle, and groups that don't fit refused
    {
        static const scfit_span_t pp[] = {{8, 72}, {88, 24}, {120, 48}, {176, 72}};
        int16_t map[256], want[256];
        for (int x = 0; x < 256; x++) want[x] = -1;
        static const struct { int col, n; } groups[] = {{1, 9}, {11, 3}, {15, 6}, {22, 9}};
        int x = 14;
        for (unsigned g = 0; g < 4; g++) {
            for (int i = 0; i < groups[g].n * 8; i++) want[x + i] = (int16_t)(groups[g].col * 8 + i);
            x += groups[g].n * 8 + 4;
        }
        CHECK(scfit_hud_map(map, 256, pp, 4, 14) && !memcmp(map, want, sizeof map), "Popeye's score line differs");
        const scfit_span_t one = {100, 40};
        CHECK(scfit_hud_map(map, 256, &one, 1, 8) && map[107] == -1 && map[108] == 100 && map[147] == 139 && map[148] == -1,
              "one group not in the middle");
        const scfit_span_t three[] = {{0, 50}, {100, 50}, {200, 50}};
        CHECK(scfit_hud_map(map, 256, three, 3, 10) && map[10] == 0 && map[245] == 249 && map[102] == -1 && map[103] == 100,
              "three groups: the ends or the first gap wrong");
        CHECK(!scfit_hud_map(map, 256, pp, 4, 21), "groups wider than the room taken");
        uint8_t src[256], line[256];
        for (int i = 0; i < 256; i++) src[i] = (uint8_t)i;
        scfit_hud_map(map, 256, pp, 4, 14);
        scfit_hud_line(map, 256, src, 0xEE, line);
        CHECK(line[0] == 0xEE && line[14] == 8 && line[86] == 0xEE && line[90] == 88, "scfit_hud_line");
    }

    // 9. a band at a time from a window: every band of each layout the same
    //    as the whole picture's, from a window of exactly the band's lines
    //    and from one moved band to band (each source line made once a
    //    picture); a window short of a line refused. Jungle King's layout
    //    (224 to 192, 16 kept at the top, 8 at the bottom) needs 11 lines.
    {
        static uint8_t pic[256 * 256], whole[256], part[256], win[32 * 256];
        static scfit_squeeze_t q;
        static const int cases[][4] = {{224, 192, 16, 8}, {224, 192, 8, 0}, {240, 192, 16, 16}, {256, 192, 0, 24},
                                       {200, 192, 0, 0}, {192, 192, 8, 8}};
        for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; c++) {
            const int sh = cases[c][0], oh = cases[c][1];
            CHECK(scfit_squeeze_init(&q, sh, oh, cases[c][2], cases[c][3]), "squeeze %d to %d", sh, oh);
            for (int i = 0; i < sh * 256; i++) pic[i] = (uint8_t)(rnd() % 6 ? 0 : rnd() % 8);
            const int cap = scfit_squeeze_window(&q);
            if (c == 0) CHECK(cap == 11, "Jungle King's layout: a window of %d lines, not 11", cap);
            int differ = 0, refused = 0, made = 0, lo = 0, n = 0;
            for (int b = 0; b < q.bands; b++) {
                // (a) a window of exactly band b's lines
                const int blo = q.band_lo[b], bn = q.band_hi[b] - blo + 1;
                for (int r = 8 * b; r < 8 * b + 8 && r < oh; r++) {
                    scfit_squeeze_row(&q, pic, 256, 256, r, whole);
                    memset(part, 0xEE, sizeof part);
                    differ += !scfit_squeeze_row_win(&q, pic + blo * 256, 256, 256, blo, bn, r, part) ||
                              memcmp(whole, part, 256) != 0;
                    // one line short at either end: refused unless the line needs none there
                    int l, h;
                    scfit_squeeze_src(&q, r, &l, &h);
                    if (l == blo) refused += !scfit_squeeze_row_win(&q, pic + (blo + 1) * 256, 256, 256, blo + 1, bn - 1, r, part);
                    if (h == blo + bn - 1) refused += !scfit_squeeze_row_win(&q, pic + blo * 256, 256, 256, blo, bn - 1, r, part);
                }
                // (b) the window moved on band to band
                int y = scfit_window_to_band(&q, b, win, 256, cap, &lo, &n);
                for (; y <= q.band_hi[b]; y++, n++, made++) memcpy(win + (y - lo) * 256, pic + y * 256, 256);
                for (int r = 8 * b; r < 8 * b + 8 && r < oh; r++) {
                    scfit_squeeze_row(&q, pic, 256, 256, r, whole);
                    differ += !scfit_squeeze_row_win(&q, win, 256, 256, lo, n, r, part) || memcmp(whole, part, 256) != 0;
                }
            }
            // (c) some bands skipped: the window keeps what it can or starts again
            for (int pass = 0; pass < 8; pass++) {
                n = 0;
                for (int b = 0; b < q.bands; b++) {
                    if (pass && rnd() % 3 == 0) continue;
                    int y = scfit_window_to_band(&q, b, win, 256, cap, &lo, &n);
                    CHECK(y >= q.band_lo[b] && lo == q.band_lo[b], "squeeze %d to %d: band %d's window starts at %d", sh, oh, b, lo);
                    for (; y <= q.band_hi[b]; y++, n++) memcpy(win + (y - lo) * 256, pic + y * 256, 256);
                    for (int r = 8 * b; r < 8 * b + 8 && r < oh; r++) {
                        scfit_squeeze_row(&q, pic, 256, 256, r, whole);
                        differ += !scfit_squeeze_row_win(&q, win, 256, 256, lo, n, r, part) || memcmp(whole, part, 256) != 0;
                    }
                }
            }
            CHECK(differ == 0, "squeeze %d to %d: %d lines from a window differ", sh, oh, differ);
            CHECK(refused > 0, "squeeze %d to %d: a window short of a line never refused", sh, oh);
            CHECK(made == q.band_hi[q.bands - 1] + 1 - q.band_lo[0], "squeeze %d to %d: %d source lines made for %d",
                  sh, oh, made, q.band_hi[q.bands - 1] + 1 - q.band_lo[0]);
        }
        int lo = 0, n = 0;
        scfit_squeeze_init(&q, 224, 192, 16, 8);
        CHECK(scfit_window_to_band(&q, 5, win, 256, 4, &lo, &n) == -1, "a window too small taken");
        lo = 150, n = 5;
        CHECK(scfit_window_to_band(&q, 2, win, 256, 11, &lo, &n) == q.band_lo[2] && n == 0, "a window ahead not started again");
    }

    printf(fails ? "lib/scalen: %d FAILED\n" : "lib/scalen: ok\n", fails);
    return fails != 0;
}
