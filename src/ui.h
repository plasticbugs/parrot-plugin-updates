// ui.h -- how Online Updater looks: the pieces its pages are drawn with.
//
// A page is a function that draws all of itself, with ui_text(), ui_panel()
// and the others below, into the kit's canvas (cvscreen.h). It runs twice:
// first with no canvas, every 20 ms, only to see whether anything on it is
// new (ui_begin(NULL), and a sum of all it would draw), and then for real if
// it is. So a page can be drawn whole each time, and a still page costs
// next to nothing.
//
// The VDP shows two colours in each run of 8 pixels along a row, so what is
// filled, a panel or a button, starts and ends on an 8-pixel column.
// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cvscreen.h"

// what a page's colours mean
#define UI_PAGE   C_BLACK               // behind everything
#define UI_CARD   C_DBLUE               // panels, the tabs, a button you aren't on
#define UI_PICK   C_DYELLOW             // what fire works on, always black words on it
#define UI_RED    C_MRED                // the parrot's red

// ---- a drawing -----------------------------------------------------------------------
void ui_begin(canvas_t *c);             // NULL: only the sum (and the tests' log)
uint32_t ui_end(void);                  // the sum of all that was drawn
// The canvas's tiles that came out as they were aren't sent again: around a
// drawing. all: the console's screen is blank.
void ui_tiles_before(canvas_t *c);
void ui_tiles_after(canvas_t *c, bool all);

extern unsigned ui_cuts;                // words that didn't fit where they went: never on purpose (the tests fail on any)
void ui_cut(const char *s);

// ---- the pieces ----------------------------------------------------------------------
void ui_fill(int x, int y, int w, int h, uint8_t colour);
void ui_panel(int x, int y, int w, int h, uint8_t colour);         // a filled box with round corners
void ui_text(int x, int y, uint8_t colour, const char *s);         // the small font, 6 wide (cvfont.h)
void ui_bold(int x, int y, uint8_t colour, const char *s);         // the same letters, bold, 8 wide
void ui_big(int x, int y, uint8_t colour, const char *s);          // and twice the size: 12 wide, 16 tall
void ui_right(int x, int y, uint8_t colour, const char *s);        // small, ending at x
#define UI_BIG_W 12
#define UI_TO " \x01 "                  // an arrow to the right, between two versions

// Words on rows of at most cols small letters, cut at spaces and at a \n, on
// at most nrows rows, pitch apart. The rows used.
int ui_wrap(int x, int y, int cols, int nrows, int pitch, uint8_t colour, const char *s);
int ui_rows(const char *s, int cols);                              // the rows s takes
const char *ui_row(const char *s, int cols, int *len);             // the first row's length, and where the next starts

void ui_button(int x, int y, int w, const char *label, bool on);   // 16 tall; on: fire works on it
void ui_bar(int x, int y, int w, int h, uint32_t part, uint32_t whole, uint8_t colour, uint8_t track);
void ui_tick(int x, int y, bool ticked, uint8_t colour);           // a tick box, 8x8
void ui_signal(int x, int y, int rssi, uint8_t colour);            // Wi-Fi bars, 16x8
void ui_lock(int x, int y, uint8_t colour);                        // 8x8
void ui_number(int x, int y, int n, uint8_t colour);               // n in a round spot, 16x12
void ui_dots(int x, int y, unsigned beat);                         // red, yellow, blue: working on it, 64x8
void ui_scroll(int x, int y, int h, int top, int shown, int all);  // where a list is, 8 wide

// The keys that do something, along the bottom: "FIRE Choose|2 Check again",
// a key and what it does, with | between them. <> is the stick left and
// right, ^v up and down.
void ui_hints(const char *s);
int ui_key(int x, int y, const char *key);                         // one key, 11 tall: its width
enum { UI_OK, UI_NEW, UI_WAIT, UI_BAD };
void ui_state(int x, int y, int state, uint8_t colour);            // how a thing stands: a small mark, 8x8

// A picture: 16 rows of 16 characters, a hex digit for a colour and . for
// nothing, each pixel 4x4, so no two neighbours can clash.
typedef const char *ui_art_t[16];
extern const ui_art_t ART_PARROT, ART_CART, ART_PICO, ART_PHONE, ART_HELP, ART_CARD;
void ui_art(int x, int y, const ui_art_t art, int from, int to);   // its rows from..to-1

// ---- the parrot at the top right -------------------------------------------------------
// The menu's own mark in the menu's own place, four sprites and a white face
// (ui_mark_face() in the drawing). ui_sprites() adds the sprites to a list
// that is a whole screen, over its end mark at list + n; it returns the new
// length.
void ui_mark_face(void);
size_t ui_sprites(vdp_t *v, uint8_t *list, size_t n);
#define UI_SPRITE_ROOM 176              // what it needs in the list
