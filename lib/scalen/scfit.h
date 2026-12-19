// scfit.h -- an arcade picture bigger than the console's 256 x 192 made to
// fit: sprites at half size, a picture squeezed to 192 lines with its
// score line kept at full size, and a score line narrowed to stay clear
// of the screen's edges. Part of lib/scalen (README.md there, "Pictures
// bigger than the screen"). From the cart's Popeye plugin (ppcv.c).
//
// Pens in, pens out, as scalen.h: any 8-bit values, 0 is "clear" for
// sprites. The source lines a plugin keeps are its own; these say which
// output lines a changed source line touches, so only those are remade.
#pragma once
#include <stdint.h>

#include "scalen.h"

// ---- sprites at half size ---------------------------------------------------------------
// A 2 x 2 block of a sprite's pens (0 clear) made one: clear unless two or
// more of the four are drawn, then the pen most of them have (the first of
// a tie, in the order given: top left, top right, bottom left, bottom
// right). A stroke one pixel wide is two of the four, so it stays; a lone
// pixel goes.
static inline uint8_t scfit_half4(uint8_t p0, uint8_t p1, uint8_t p2, uint8_t p3) {
    const uint8_t p[4] = {p0, p1, p2, p3};
    if ((p0 != 0) + (p1 != 0) + (p2 != 0) + (p3 != 0) < 2) return 0;
    uint8_t best = 0;
    int most = 0;
    for (int i = 0; i < 4; i++) {
        if (!p[i]) continue;
        const int n = (p[i] == p0) + (p[i] == p1) + (p[i] == p2) + (p[i] == p3);
        if (n > most) {
            best = p[i];
            most = n;
        }
    }
    return best;
}

// a w x h sprite (w and h even) at half size: w / 2 x h / 2 pens into dst
void scfit_sprite_half(const uint8_t *src, int sstride, int w, int h, uint8_t *dst, int dstride);

// The same for a sprite of pens 0-3, packed 2 bits a pixel: each output
// row is w / 16 words of 8 pixels, pixel x at bits 2x and 2x + 1 (w a
// multiple of 16). 512 sprites of 16 x 16 take 8 KB this way, against
// 32 KB as bytes at half size.
void scfit_sprite_half2(const uint8_t *src, int sstride, int w, int h, uint16_t *dst);
// pixel x (0 to w / 2 - 1) of a packed row
static inline int scfit_px2(const uint16_t *row, int x) { return row[x >> 3] >> (2 * (x & 7)) & 3; }

// ---- a picture squeezed to fewer lines, its score lines kept -------------------------------
// The first `top` and last `bottom` source lines kept at full size (a score
// line, a status line), and the lines between them scaled to what's left
// (scalen's rule, the pairs spread evenly, the middle taken as a picture of
// its own). Popeye's 224 lines to 192: top 8, bottom 0, 216 lines to 184.
typedef struct {
    int src_h, out_h, top, bottom;
    scalen_map_t mid;                   // the middle's lines (scalen_map's)
    int bands;                          // the output's bands of 8 lines
    uint16_t band_lo[32], band_hi[32];  // the source lines each band reads
} scfit_squeeze_t;

// 0 if it can't: out_h over 256, more kept lines than either picture has,
// or a middle that would shrink to less than half (scalen_map's limit)
int scfit_squeeze_init(scfit_squeeze_t *q, int src_h, int out_h, int top, int bottom);
// output line r (0 to out_h - 1): w pens, a source line or two made one
void scfit_squeeze_row(const scfit_squeeze_t *q, const uint8_t *src, int sstride, int w, int r, uint8_t *line);
// the source lines output line r reads, *lo to *hi (with the neighbours
// the stroke rule looks at)
void scfit_squeeze_src(const scfit_squeeze_t *q, int r, int *lo, int *hi);
// The bands of the output to make again when the source lines marked in
// changed (src_h bytes, nonzero: changed) are new: bit b for band b, lines
// 8b to 8b + 7
uint32_t scfit_squeeze_bands(const scfit_squeeze_t *q, const uint8_t *changed);

// ---- the same a band at a time, from a window of source lines --------------------------------
// A plugin that makes its source lines as it goes, a band at a time, keeps
// only the lines the band reads (band_lo[b] to band_hi[b]) in a window:
// lines lo to lo + n - 1, a line every sstride bytes from win.
//
//   static uint8_t win[WIN][256];                // WIN >= scfit_squeeze_window(&q)
//   int lo = 0, n = 0;                           // n = 0 for a new picture
//   for (int b = 0; b < q.bands; b++) {
//       for (int y = scfit_window_to_band(&q, b, win[0], 256, WIN, &lo, &n); y <= q.band_hi[b]; y++, n++)
//           make_source_line(y, win[y - lo]);    // each source line made once a picture
//       for (int r = 8 * b; r < 8 * b + 8; r++) {
//           scfit_squeeze_row_win(&q, win[0], 256, 256, lo, n, r, line);
//           ...                                  // line r of the output
//       }
//   }
//
// the most source lines one band reads: the window's size
int scfit_squeeze_window(const scfit_squeeze_t *q);
// Move a window (cap lines at win, holding lines *lo to *lo + *n - 1) on to
// band b: the lines it holds that band b reads move to its start, the rest
// go. Returns the first line band b still needs (*lo + *n after), which
// the caller makes at win + (y - *lo) * sstride for each y up to
// band_hi[b], adding 1 to *n for each. A window ahead of band b starts
// again (*n = 0). -1 if band b's lines don't fit in cap.
int scfit_window_to_band(const scfit_squeeze_t *q, int b, uint8_t *win, int sstride, int cap, int *lo, int *n);
// Output line r from the window, as scfit_squeeze_row() makes it from the
// whole picture: 1, or 0 (and line left alone) if a line it reads isn't
// in the window.
int scfit_squeeze_row_win(const scfit_squeeze_t *q, const uint8_t *win, int sstride, int w, int lo, int n, int r,
                          uint8_t *line);

// ---- a score line narrowed to stay clear of the edges -----------------------------------
// A line of groups kept whole (1UP and its score, HIGH SCORE, ...) set
// across out_w columns: the first starts `margin` in, the last ends
// `margin` from the right edge, and the gaps between them are shared out
// evenly. One group goes in the middle. The map is a source column for
// each output column, or -1 for a blank one.
typedef struct {
    int16_t x, w;                       // source columns x to x + w - 1
} scfit_span_t;
// 0 if the groups don't fit between the margins
int scfit_hud_map(int16_t *map, int out_w, const scfit_span_t *spans, int n, int margin);
// one line through the map: blank where it's -1
static inline void scfit_hud_line(const int16_t *map, int out_w, const uint8_t *src, uint8_t blank, uint8_t *out) {
    for (int x = 0; x < out_w; x++) out[x] = map[x] < 0 ? blank : src[map[x]];
}
