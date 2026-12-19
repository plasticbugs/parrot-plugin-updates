// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Parrot Cart contributors
//
// vgdraw.c -- see vgdraw.h.
#include "vgdraw.h"

#include <stddef.h>
#include <string.h>

void vgdraw_init(vgdraw_t *d, int vis_w, int vis_h) {
    memset(d, 0, sizeof *d);
    d->kx = ((int64_t)VGDRAW_W << 40) / ((int64_t)vis_w << 16);
    d->ky = ((int64_t)VGDRAW_H << 40) / ((int64_t)vis_h << 16);
    d->min_intensity = 1;
    for (int i = 0; i < 8; i++) d->colour[i] = 0xF1;
    memset(d->col, 0xF1, sizeof d->col);
}

void vgdraw_clear(vgdraw_t *d) {
    memset(d->pat, 0, sizeof d->pat);
    d->lines = 0;
}

static int outcode(int x, int y) {
    return (x < 0 ? 1 : x >= VGDRAW_W ? 2 : 0) | (y < 0 ? 4 : y >= VGDRAW_H ? 8 : 0);
}

// Cohen-Sutherland, then Bresenham's with the pixel's place kept as a byte
// address and a bit: a step across moves the bit, a step down the address
// (by 1 inside a cell, by 249 to the cell below)
void vgdraw_line(vgdraw_t *d, int x0, int y0, int x1, int y1, uint8_t col) {
    int c0 = outcode(x0, y0), c1 = outcode(x1, y1);
    for (int i = 0; i < 8 && (c0 | c1); i++) {
        if (c0 & c1) return;
        int c = c0 ? c0 : c1, x, y;
        if (c & 8) { x = x0 + (x1 - x0) * (VGDRAW_H - 1 - y0) / (y1 - y0); y = VGDRAW_H - 1; }
        else if (c & 4) { x = x0 + (x1 - x0) * (0 - y0) / (y1 - y0); y = 0; }
        else if (c & 2) { y = y0 + (y1 - y0) * (VGDRAW_W - 1 - x0) / (x1 - x0); x = VGDRAW_W - 1; }
        else { y = y0 + (y1 - y0) * (0 - x0) / (x1 - x0); x = 0; }
        if (c == c0) { x0 = x; y0 = y; c0 = outcode(x0, y0); }
        else { x1 = x; y1 = y; c1 = outcode(x1, y1); }
    }
    if (c0 | c1) return;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy;
    uint8_t *pat = d->pat + ((y0 >> 3) * 32 + (x0 >> 3)) * 8 + (y0 & 7);
    unsigned bit = 0x80u >> (x0 & 7);
    int n = dx > dy ? dx : dy, yin = y0 & 7;
    for (;; n--) {
        *pat |= (uint8_t)bit;
        d->col[pat - d->pat] = col;     // (its colour byte: the same place in col)
        if (!n) break;
        int e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            if (sx > 0) { bit >>= 1; if (!bit) { bit = 0x80; pat += 8; } }
            else { bit <<= 1; if (bit == 0x100) { bit = 1; pat -= 8; } }
        }
        if (e2 < dx) {
            err += dx;
            if (sy > 0) { if (++yin == 8) { yin = 0; pat += 249; } else pat++; }
            else { if (--yin < 0) { yin = 7; pat -= 249; } else pat--; }
        }
    }
    d->lines++;
}

void vgdraw_point(vgdraw_t *d, int x, int y, uint32_t rgb, int intensity) {
    int px = (int)(((int64_t)x * d->kx) >> 40), py = (int)(((int64_t)y * d->ky) >> 40);
    if (intensity >= d->min_intensity) {
        int c = (int)((rgb >> 21 & 4) | (rgb >> 14 & 2) | (rgb >> 7 & 1));
        vgdraw_line(d, d->lastx, d->lasty, px, py, d->colour[c]);
    }
    d->lastx = px;
    d->lasty = py;
}
