// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Parrot Cart contributors
//
// vgdraw.h -- a vector game's points (lib/avgdvg's add_point, in MAME's
// vector units) drawn as lines one pixel wide into the TMS9918's Graphics
// II bitmap, 256 x 192, as porting.md's "Vector games" says: clipped to the
// screen, the colour drawn last winning in each 8-pixel row. The line code
// is the Star Wars plugin's (swcv.c), made general.
//
//   static vgdraw_t d;
//   vgdraw_init(&d, 1045, 789);          // the screen's visible area in MAME's units
//   vgdraw_clear(&d);                    // at the DVG's go, when its frame starts
//   vg.add_point = point;                // point() calls vgdraw_point(&d, x, y, rgb, i)
//   ... then d.pat and d.col (6,144 bytes each) go to the VDP's pattern and
//   colour tables, with the names 0-255 three times.
//
// MAME's vector device draws a line from each point to the next one whose
// intensity isn't 0, in the next one's colour; vgdraw_point does the same.
#pragma once
#include <stdint.h>

#define VGDRAW_W 256
#define VGDRAW_H 192

typedef struct {
    uint8_t pat[6144];                  // the bitmap's patterns: (y >> 3) * 256 + (x & ~7) + (y & 7)
    uint8_t col[6144];                  // and their colours: foreground << 4 | background
    int64_t kx, ky;                     // MAME's 16.16 units to pixels (<< 40)
    int lastx, lasty;                   // the last point, in pixels
    int min_intensity;                  // a line dimmer than this isn't drawn (default 1)
    uint8_t colour[8];                  // the TMS9918 colour byte for MAME's colour, by its R G B top bits
    uint32_t lines;                     // lines drawn since the last vgdraw_clear
} vgdraw_t;

// vis_w x vis_h: the screen's visible area in MAME's units (Asteroids'
// 522-1566 x 394-1182 is 1045 x 789). All colours white on black.
void vgdraw_init(vgdraw_t *d, int vis_w, int vis_h);
// a new picture: the patterns cleared (the colours stay: a cell with no
// pixel shows its background whatever its foreground)
void vgdraw_clear(vgdraw_t *d);
// a point from lib/avgdvg (or MAME's add_point): a line from the last one
// if its intensity is min_intensity or more
void vgdraw_point(vgdraw_t *d, int x, int y, uint32_t rgb, int intensity);
// a line in pixels, clipped to the screen
void vgdraw_line(vgdraw_t *d, int x0, int y0, int x1, int y1, uint8_t col);
