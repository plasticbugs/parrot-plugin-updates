# lib/scalen

A picture's pens scaled from N columns to M and N lines to M, keeping
strokes one pixel wide, for pictures that don't scale by 3/4. It uses the
same rules as the SDK's `cvscale34()` (`sdk/firmware/revc/sdk/cvscale.h`)
with the pairs spread evenly, so 4k to 3k gives exactly `cvscale34()`'s
picture. Robotron needed 278 to 256, 215 to 179, 292 to 256 and 240 to
192.

| File | What |
|---|---|
| `scalen.h` | the API, with an example |
| `scalen.c` | the scaler |
| `scfit.h`, `scfit.c` | for pictures bigger than the screen: sprites at half size, a picture squeezed with its score line kept (whole or a band at a time), a score line kept off the edges |
| `test.c` | the smoke test |

Add it to the plugin's sources. `lib/` is on the include path already,
and `cvscale.h` comes with every frame plugin (a screen plugin adds
`${PARROTCART_SDK}/sdk/cvscale.c` as well):

```cmake
target_sources(mygame PRIVATE ${PARROTCART_DIR}/lib/scalen/scalen.c)
```

`scalen()` makes a range of output lines, so a plugin can scale one
8-line band at a time into a small buffer instead of keeping the whole
scaled screen. `scalen_row()` and `scalen_line()` are the two halves, for
redrawing only the places that changed.

## Pictures bigger than the screen

Some boards draw 512 x 448 (Popeye), and many landscape games 256 x 224.
The console shows 256 x 192. The cart's Popeye plugin fits its picture
like this, and `scfit.h` has the general parts (add `scfit.c` to the
sources with `scalen.c`).

**Half size.** First check whether the board's 512 x 448 is really
256 x 224 drawn twice the size: every layer's pixels, places and scroll
steps on even coordinates (MAME's driver multiplies them by 2). Popeye's
background, sprites and text all are. Then draw each layer at half size
directly. It's exact, and the picture takes 57 KB (256 x 224 bytes)
instead of 229 KB. Where a layer has detail of its own at full size,
halve it a line at a time with `scalen_half_line()`: two source lines and
the ones either side in, one line out, the same as `scalen()` with maps of
n = 2m. A stroke one pixel wide stays, and a picture drawn twice the size
comes back exactly.

**Sprites at half size.** `scfit_half4()` makes a 2 x 2 block one pixel:
clear unless two or more of the four are drawn, then the pen most of them
have. A stroke one pixel wide is two of four, so it stays, and a lone
pixel goes. Do it once when the plugin starts: `scfit_sprite_half2()`
packs a 16 x 16 sprite of pens 0-3 into 8 rows of 16 bits, 8 KB for 512
sprites, and `scfit_px2()` reads a pixel back. Then compose the sprites
at half size with the other layers.

**224 lines to 192.** Scaling every line shrinks the score text too, and
scaled 8 x 8 text loses strokes (porting.md, "The arcade layout"). Keep
the score line at full size and scale the rest:

```c
static scfit_squeeze_t q;
scfit_squeeze_init(&q, 224, 192, 8, 0);     // 8 lines kept at the top, 216 to 184
// each output line r: scfit_squeeze_row(&q, pic, 256, 256, r, line)
// a picture that changed in a few lines (changed[y] != 0 for each):
uint32_t bands = scfit_squeeze_bands(&q, changed);   // bit b: remake lines 8b to 8b + 7
```

A plugin that keeps which source lines changed (the sprites that moved,
the tiles written) remakes only those bands. On the cart's M33,
Popeye's average list took 10 ms that way, against 22 ms when it made the
whole picture every time.

**A band at a time.** `scfit_squeeze_row()` reads the whole picture. A
plugin that makes its source lines as it goes, a band at a time (the
cart's Jungle King plugin), needs only the lines a band reads:
`q.band_lo[b]` to `q.band_hi[b]`, and `scfit_squeeze_window(&q)` lines at
most (11 for 224 to 192 with 16 lines kept at the top and 8 at the
bottom). Keep those in a window and draw from it with
`scfit_squeeze_row_win()`. `scfit_window_to_band()` moves the window on
to the next band: the lines both bands read move to its start, and it
says which line to make next, so each source line is made once a picture.

```c
static uint8_t win[11][256];                  // scfit_squeeze_window(&q) lines
int lo = 0, n = 0;                            // n = 0 at the start of a picture
for (int b = 0; b < q.bands; b++) {
    for (int y = scfit_window_to_band(&q, b, win[0], 256, 11, &lo, &n); y <= q.band_hi[b]; y++, n++)
        make_source_line(y, win[y - lo]);
    for (int r = 8 * b; r < 8 * b + 8; r++)
        scfit_squeeze_row_win(&q, win[0], 256, 256, lo, n, r, line);   // line r, as scfit_squeeze_row makes it
}
```

A plugin can skip bands (`scfit_squeeze_bands()`): the window then keeps
what the next band still reads, or starts again. `scfit_squeeze_row_win()` returns 0 and leaves the line
alone if a line it needs isn't in the window. `scalen_pair_row()` is the
pair merge underneath, from the four lines themselves, for a plugin that
keeps its lines some other way.

**A score line off the edges.** A full-width score line puts its first
and last characters in the screen's outer columns. Nothing in the kit
measures how much of the picture a TV hides. The console draws a border
round its 256 x 192 (MAME's snapshot is 280 x 216, 12 pixels each side),
so the picture's edge columns sit next to the border, where an old set's
overscan can reach. `scfit_hud_map()` keeps groups of the score line
whole (1UP and its score, the high score, 2UP and its score) and closes
the gaps between them, so the line starts and ends a margin in from the
edges. Popeye's starts 14 pixels in, its gaps 4 pixels instead of 8. The
play field can still run edge to edge. Check the edges on a real TV.

```c
static const scfit_span_t groups[] = {{8, 72}, {88, 24}, {120, 48}, {176, 72}};   // source columns
static int16_t hud[256];
scfit_hud_map(hud, 256, groups, 4, 14);
scfit_hud_line(hud, 256, score_line_pens, 0, line);
```

`lib/test.sh` runs its smoke test, `test.c`. It checks these against the
Popeye plugin's own rules (its sprites, its 224 lines to 192, its score
line), that half size a line at a time is `scalen()`'s, that a band
`scfit_squeeze_bands()` leaves out never changes, and that every band
drawn from a window is the same as from the whole picture.

It's the kit's own code (MIT).
