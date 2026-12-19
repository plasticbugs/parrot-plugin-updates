// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// dips.h -- an arcade board's DIP switches on a settings page of the
// plugin's own, opened with keypad 3, and kept on the card beside the set
// (<set>.dip, next to <set>.zip and <set>.nv). README.md has the whole of it.
//
// The switches are a table made from MAME's (tools/mkdips.py SET writes
// it from `mame -listxml SET`): each switch's name, its port and bits, and
// its settings with MAME's values and labels. The page is drawn in the
// cart's 8x8 font from those names, never from the game's own test screens,
// which are often too small to read on the console. The values are MAME's
// port values, as the board's port reads them, so a plugin's port is
//
//   board_dsw = dips_port(&dips, 0, board_dsw);     // the bits the page shows, the rest as they were
//
//   static dips_t dips;
//   dips_init(&dips, &game_dips);                   // MAME's defaults
//   dips_load(&dips, &fs, folder, sector);          // <set>.dip, if the card has one (dipscard.h)
//   ... the board's ports from dips_port(), then the board starts
//   once a list, dips_frame() (dipscard.h) with the plugin's three calls:
//   if (dips_frame(&dips, dips_keys(...), &fs, folder, sector, &calls, ctx)) {
//       ... the game's list, as before
//   }
//
// or the same by hand, with dips_step():
//   case DIPS_GAME:    run the board, its list
//   case DIPS_OPENED:  the screen black, the sound off   (then as DIPS_PAGE)
//   case DIPS_PAGE:    dips_draw(&dips, text, ctx) if dips.dirty; a plain list
//   case DIPS_SAME:    the game's picture drawn again; it carries on
//   case DIPS_CHANGED: dips_save(); the ports from dips_port(); the board restarted
//
// Most games read their switches once, at power on, so a change restarts
// the board (its NVRAM or EAROM kept). A game that reads them as it runs can
// say so (DIPS_LIVE) and carry on instead.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DIPS_PORTS_MAX  4               // DIP switch bytes (MAME's ports) a game can have
#define DIPS_NAME_MAX   11              // a switch's name on the page, in characters
#define DIPS_LABEL_MAX  17              // a setting's label
#define DIPS_LINES_MAX  15              // switches on the page
#define DIPS_TITLE_MAX  20              // the page's title (" SETTINGS" follows it)

// a setting's condition (MAME's PORT_CONDITION): shown only when another
// switch is set so. cport is the port's index, or DIPS_ALWAYS; DIPS_NE
// added to it for "not equal".
#define DIPS_ALWAYS 0xFF
#define DIPS_NE     0x80

typedef struct {
    uint8_t value;                      // the switch's bits for this setting (within its mask)
    uint8_t cport, cmask, cvalue;       // shown when (port[cport & 0x7F] & cmask) == cvalue (!= with DIPS_NE)
    const char *label;                  // up to DIPS_LABEL_MAX characters, upper case
} dips_option_t;

typedef struct {
    const char *name;                   // up to DIPS_NAME_MAX characters, upper case
    uint8_t port, mask;                 // which byte, which bits
    uint8_t first, n;                   // its settings: opt[first] .. opt[first + n - 1], MAME's order
} dips_switch_t;

enum {
    DIPS_LIVE = 1,                      // the game reads its switches as it runs: no restart
};

typedef struct {
    const char *title;                  // the page's top line ("DIG DUG")
    const char *set;                    // the set's file name, MAME's set or its parent: <set>.dip (dipscard.c names it after NEEDS's first file)
    uint8_t nports, nswitches;
    uint8_t flags;                      // DIPS_LIVE
    uint8_t defaults[DIPS_PORTS_MAX];   // MAME's default for each port's switches
    uint8_t shown[DIPS_PORTS_MAX];      // the bits the page sets (the rest: the plugin's, as they were)
    const dips_switch_t *sw;
    const dips_option_t *opt;
} dips_game_t;

// what dips_step() is given, once a list: held, 1 = down
enum {
    DIPS_UP = 1, DIPS_DOWN = 2, DIPS_LEFT = 4, DIPS_RIGHT = 8,   // the stick, a pad's d-pad or stick
    DIPS_OK = 16,                       // a fire button, a pad's face button: closes the page (when let go)
    DIPS_KEY = 32,                      // keypad 3, a pad's Home: opens the page, and closes it (when let go)
    DIPS_ZERO = 64,                     // keypad 0: MAME's defaults (the factory's)
};

// what dips_step() says
enum {
    DIPS_GAME,                          // no page: the game runs
    DIPS_OPENED,                        // the page has just opened: stop the board, black screen, no sound
    DIPS_PAGE,                          // the page is up (draw it when dirty)
    DIPS_SAME,                          // the page has just closed with nothing changed: the game carries on
    DIPS_CHANGED,                       // just closed, changed: save, set the ports, restart (or carry on, DIPS_LIVE)
    // (it closes when fire, 3 and Home are all let go, so the game's first
    // list after it sees none of them: no jump or shot from the closing press)
};

typedef struct {
    const dips_game_t *g;
    uint8_t port[DIPS_PORTS_MAX];       // the board's switches (MAME's port values)
    uint8_t edit[DIPS_PORTS_MAX];       // the page's
    uint8_t line;                       // the switch picked
    bool open;
    bool dirty;                         // the page wants drawing again
    bool loaded;                        // dips_load() found a good file
    bool kept;                          // a change can be kept on the card (else the page says it isn't)
    bool saved;                         // dips_frame(): the last change was written
    bool closing;                       // fire, 3 or Home pressed to close: closes when they're let go
    uint8_t held;                       // last list's keys
    uint8_t rep;                        // lists a direction has been held
} dips_t;

void dips_init(dips_t *d, const dips_game_t *g);
// the keys, the same in every plugin: the stick (or a pad's d-pad), a fire
// button, keypad 3 or a pad's Home to open and close, keypad 0 for the
// factory's settings (key1, key2: each controller's keypad key, 0-9, or
// anything else for none)
static inline unsigned dips_keys(bool up, bool down, bool left, bool right, bool fire, int key1, int key2, bool home) {
    return (up ? DIPS_UP : 0u) | (down ? DIPS_DOWN : 0u) | (left ? DIPS_LEFT : 0u) | (right ? DIPS_RIGHT : 0u) |
           (fire ? DIPS_OK : 0u) | (key1 == 3 || key2 == 3 || home ? DIPS_KEY : 0u) | (key1 == 0 || key2 == 0 ? DIPS_ZERO : 0u);
}
// once a list, with the keys held (DIPS_*): what the plugin does this list
int dips_step(dips_t *d, unsigned keys);
// port p for the board: the page's bits from the settings, the rest from board
static inline uint8_t dips_port(const dips_t *d, int p, uint8_t board) {
    const uint8_t m = d->g->shown[p];
    return (uint8_t)((board & ~m) | (d->port[p] & m));
}
// switch s's label as set in ports (NULL: no setting has its bits)
const char *dips_label(const dips_t *d, int s, const uint8_t *ports);

// The page, a line at a time: text(ctx, col, row, s, colour) for each of
// the 32 x 24 screen's lines, padded with spaces to its width so what was
// there before goes (TMS9918 colours; the background is black). It draws
// every line each time: the plugin's screen sends only what changed.
typedef void dips_text_fn(void *ctx, int col, int row, const char *s, uint8_t colour);
void dips_draw(dips_t *d, dips_text_fn *text, void *ctx);

// ---- the card's file -------------------------------------------------------------------
// DIPS_FILE bytes: "DIPS", a version (1), the ports' count, the ports, and
// a check byte. A file that isn't so, or for another number of ports, is
// left alone and MAME's defaults are used.
#define DIPS_FILE 16
void dips_encode(const dips_t *d, uint8_t out[DIPS_FILE]);
bool dips_decode(dips_t *d, const uint8_t in[DIPS_FILE]);
