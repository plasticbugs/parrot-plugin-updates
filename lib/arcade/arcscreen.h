// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// arcscreen.h -- an arcade picture on the console as a Graphics II bitmap,
// and the frame lists that send it. Part of lib/arcade (README.md there).
//
// The console's screen is a bitmap: each third's name table holds names
// 0-255 in order, so every 8x1 run of pixels has a pattern byte and a
// colour byte of its own (two TMS9918 colours). arc_screen_t keeps two
// copies: the picture wanted, and the console's video RAM as the lists so
// far leave it. A list sends what differs, a run at a time, from where the
// last list stopped, and when nothing differs it sends what's there again
// (the time has to be filled either way, and a byte the console misread
// is then put right).
//
// Draw a picture by 8-pixel runs (arc_screen_span), or as a whole 256x192
// canvas (arc_screen_canvas). A run keeps the console's colour byte where
// the new pixels allow it, so a still picture costs nothing to send.
//
// Two kinds of list:
//   arc_screen_plain_list  the console waits for the vertical blank: the
//                          sound bytes (tones, or silence) and the changes
//   arc_screen_pcm_list    back to back, with ARC_PCM_N samples (arcdac.h)
//                          evenly spaced and the changes between them
// Going from samples to plain lists takes two short lists (the first one
// doesn't start in the blank); the lists handle that themselves.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "arclist.h"

#define ARC_W       256
#define ARC_H       192
#define ARC_BYTES   6144                // pattern bytes, and as many colour bytes
#define ARC_PATTERNS 0x0000             // the console's tables (cvframes' Graphics II)
#define ARC_COLOURS  0x2000
#define ARC_NAMES    0x1800
#define ARC_BLACK   1

typedef struct {
    uint32_t pictures;                  // arc_screen_canvas calls, and arc_screen_done
    uint32_t pat_bytes, col_bytes;      // changes sent
    uint32_t refreshed;                 // bytes sent again
    uint32_t runs;
    uint32_t settled;                   // lists that ended with nothing left to send
    uint32_t pcm_lists, plain_lists;
    uint32_t t_max;                     // the longest plain list, in cycles from the NMI
} arc_screen_stats_t;

// ---- the TMS9918's sprites over the bitmap (optional) ------------------------------------
// A game's moving characters as the console's own 16x16 sprites, so they
// stay sharp over the bitmap's two colours a run. Off unless the plugin
// gives the screen their tables' room (arc_sprites_t, 2.4 KB, anywhere:
// Mr. Do's Castle puts it where the card's file system was):
//
//   static arc_sprites_t spr;
//   arc_screen_init(&screen);
//   arc_screen_sprites(&screen, &spr);
//   ... each picture, with its spans:
//   arc_sprites_set(&screen, list, n);      // front first, as the TMS9918 shows them
//
// The lists then set R1 to $E2 (16x16 sprites, not magnified; the heal's
// R1 too), keep the attributes at $1B00 (R5 $36) and the patterns at
// $3800 (R6 7), the kernel's places, and send what changed before the
// bitmap's changes: a new pattern always into a slot no sprite shows, then
// the attributes, from the end back, each sprite's 4 bytes in one run (a
// longer table is in place before the old end mark goes, a shorter one's
// end mark goes first). A plain list sends them in its blank part. A list
// with samples has no blank part, so there they go in its first gaps, a
// few lines' time from first to last.
//
// The TMS9918 shows 4 sprites on a line and drops the rest: keep every
// line to 4 (each sprite takes all 16 of its lines, its pattern's empty
// ones too). arc_sprites_set doesn't check.
#define ARC_SAT        0x1B00           // the attributes (R5 $36)
#define ARC_SPATTERNS  0x3800           // the patterns (R6 7): 64 of 16x16, 32 bytes each
#define ARC_SPR_MAX    32
#define ARC_SPR_SLOTS  64

typedef struct {
    int16_t x, y;                       // its top left on the TV: x -32 to 255 (below 0: the early clock), y -31 to 191
    uint8_t colour;                     // TMS9918 colour 1-15
    uint16_t rows[16];                  // its 16x16, a line each, bit 15 the left pixel
} arc_sprite_t;

typedef struct {
    uint8_t want_sat[128], vram_sat[128];   // the attributes: wanted, and as the console has them
    uint8_t want_pat[ARC_SPR_SLOTS][32];    // the patterns, in the TMS9918's order (left half, then right)
    uint64_t pat_known;                 // slots the console has as want_pat
    uint64_t pat_dirty;                 // slots being sent their want_pat (sent before any attribute)
    uint8_t pat_sent[ARC_SPR_SLOTS];    // bytes of a dirty slot sent so far
    uint32_t sat_again[4];              // attribute bytes to send again whatever vram_sat says (the heal)
    uint8_t next;                       // where the search for a free slot starts
    bool r1;                            // R1 = $E2 sent
    bool pending;                       // something may be left to send
    uint32_t bytes, sets;               // bytes sent, arc_sprites_set calls
} arc_sprites_t;

typedef struct {
    // the console's video RAM as the lists so far leave it, and the picture wanted
    uint8_t vram_pat[ARC_BYTES], vram_col[ARC_BYTES];
    uint8_t want_pat[ARC_BYTES], want_col[ARC_BYTES];
    bool names_done;                    // the name tables are sent (once)
    uint16_t names_at;
    uint16_t cursor;                    // where the next list looks for changes
    uint16_t refresh_at;                // where sending the same again got to
    bool dirty;                         // want_* may differ from vram_* somewhere
    uint32_t bands;                     // the same, a bit for each band of 8 lines (256 bytes)
    uint8_t resync;                     // plain lists to go before the blank part is safe again
    arc_sprites_t *spr;                 // the sprites' tables (NULL: no sprites, $1B00 = $D0)
    arc_screen_stats_t stats;
} arc_screen_t;

void arc_screen_init(arc_screen_t *s);
// Nothing is known of what the console shows: every byte of the tables
// goes again, and the names. For a screen whose arc_screen_t was lent as
// scratch (the ROMs read through it) and made again with
// arc_screen_init(), or a screen something else drew on. Draw the picture
// first; what isn't drawn comes out black. The sprites start again with
// arc_screen_sprites().
void arc_screen_unknown(arc_screen_t *s);

// 8 pixels, TMS9918 colours 1-15, at byte a of the tables ((y / 8) * 256 +
// (x / 8) * 8 + y % 8): the two colours the console shows for them, keeping
// its colour byte where the pixels allow it. Then arc_screen_band(s, a / 256)
// once a band is done (or arc_screen_done once the picture is).
void arc_screen_span(arc_screen_t *s, unsigned a, const uint8_t c[8]);
// The same for a run already made as the two bytes the console shows (a
// pattern byte, and a colour byte with the foreground in the high
// nibble), as a plugin keeps ready runs of a scrolling world. If the
// console's bytes show the same 8 pixels (the colours swapped and the
// pattern turned over, say), they stay, and nothing is sent.
void arc_screen_span_bytes(arc_screen_t *s, unsigned a, uint8_t pat, uint8_t col);
static inline void arc_screen_band(arc_screen_t *s, unsigned band) {
    s->bands |= 1u << band;
    s->dirty = true;
}
// the picture is done: count it (the lists send it either way)
static inline void arc_screen_done(arc_screen_t *s) { s->stats.pictures++; }
// a whole picture: 256 x 192 pixels, TMS9918 colours (0 is black)
void arc_screen_canvas(arc_screen_t *s, const uint8_t *px);
// the changes not sent yet, in bytes (a picture the lists can't keep up with)
uint32_t arc_screen_backlog(const arc_screen_t *s);
// the console's screen as the lists leave it, or the picture wanted: 256 x 192 TMS9918 colours
// (the sprites over the bitmap, 4 to a line, as the TMS9918 shows them)
void arc_screen_shown(const arc_screen_t *s, uint8_t *px);
void arc_screen_wanted(const arc_screen_t *s, uint8_t *px);

// The sprites on (above, "the TMS9918's sprites"): after arc_screen_init,
// with their tables' room, which the screen keeps using. No sprites until
// the first arc_sprites_set.
void arc_screen_sprites(arc_screen_t *s, arc_sprites_t *spr);
// the picture's sprites: n (up to ARC_SPR_MAX), the front one first; each
// pattern goes into a slot (one with the same pattern if there is one)
void arc_sprites_set(arc_screen_t *s, const arc_sprite_t *list, int n);
// the attributes' length in bytes, up to and with the end mark ($D0)
int arc_sat_len(const uint8_t *sat);

// A plain list into out (CVF_LIST_MAX of room): psg's n bytes (0: none;
// the whole chip's, every list, so a misread byte lasts a list at most),
// then the changes. Returns its length.
size_t arc_screen_plain_list(arc_screen_t *s, uint8_t *out, const uint8_t *psg, int n);
// A back-to-back list into out: p's samples (arc_dac_samples) and the
// changes between them. Returns its length.
size_t arc_screen_pcm_list(arc_screen_t *s, uint8_t *out, const arc_pcm_t *p);

// ---- runs left as they are -------------------------------------------------------------
// Most of a game's picture is black from one picture to the next, and a
// run drawn black that was drawn black last time comes out the same. With
// a bit for each 8-pixel run (arc_black_t), skip those. Mark the band
// only if a run in it was drawn.
//
//   static arc_black_t bw;              // arc_black_all(&bw) where the screen is made all black
//   if (!arc_black_skip(&bw, a, all_black)) { arc_screen_span(s, a, px); drawn = true; }
//
// A run written any other way (a message's text) must be forgotten:
// arc_black_forget(&bw, a). Galaga's play.c tests its pens for 0 before it
// maps them to colours, so a skipped run costs two loads and a compare.
typedef struct {
    uint32_t bit[ARC_BYTES / 32];
} arc_black_t;
// true: the run at a is black now and was black when last drawn, so leave it
static inline bool arc_black_skip(arc_black_t *b, unsigned a, bool black) {
    uint32_t *const w = &b->bit[a >> 5];
    const uint32_t m = 1u << (a & 31);
    if (!black) {
        *w &= ~m;
        return false;
    }
    if (*w & m) return true;
    *w |= m;
    return false;
}
static inline void arc_black_forget(arc_black_t *b, unsigned a) { b->bit[a >> 5] &= ~(1u << (a & 31)); }
static inline void arc_black_all(arc_black_t *b) {
    for (unsigned i = 0; i < ARC_BYTES / 32; i++) b->bit[i] = 0xFFFFFFFFu;
}

// ---- putting right what the console misread --------------------------------------------
// Now and then the console reads a byte of a list wrong off the cart's
// bus. A wrong video RAM byte is a stray block. A wrong address byte can
// make a VDP register write: the border's colour, or a table's address,
// which turns the whole screen to garbage. The lists send the pattern and
// colour tables again only when the picture is still, and never the names,
// the sprite table's end ($1B00) or the registers. With arc_heal_t, each
// back-to-back list also has, in turn:
//
//   - `places` bytes of the pattern and colour tables forgotten, so they go
//     again with the changes (unless the last list sent as many again of
//     its own, the picture being still);
//   - one VDP register, at the frame kernel's value, in its blank part,
//     and a run of the names and $1B00 in place of two of its runs near
//     the start. The register costs 114 cycles and the run 4 bytes fewer
//     (124), so the list's length and its samples' times move by 10
//     cycles at most, and the samples before the first run it replaces
//     (within the first 3; mostly just the first) come 114 cycles late.
//     The runs it replaced are forgotten and go with the next lists.
//
// So a wrong register is put right within 8 lists, a wrong name or $1B00
// within about 2 seconds, and a pattern or colour byte within 3 at 32
// places a list (Galaga's numbers; tools/mame-heal.sh checks a plugin's
// lists). In busy play it costs Galaga about a fifth of its pictures.
//
//   arc_heal_t heal;
//   arc_heal_init(&heal);
//   ... a list:
//   arc_heal_tables(&heal, &screen, 32);
//   n = arc_heal_list(&heal, &screen, out, arc_screen_pcm_list(&screen, out, samples));
//   ... next picture: arc_run_picture(&run, arc_heal_busy(&heal, &screen))
//
// Only back-to-back lists (arc_screen_pcm_list): a plain list is left as
// it is. A plugin that sets a register of its own (arc_list_reg) keeps it
// in heal.regs, or the heal puts the kernel's back.
//
// With sprites on (arc_screen_sprites), R1 goes as $E2, the names' run
// stops at $1AFF, and the sprites' tables go again a piece every 4 lists
// instead: all the attributes, then each pattern a sprite shows, in turn.
// A run of the sprites' is never one the heal takes the place of.
typedef struct {
    uint8_t regs[8];                    // the registers it sends (the frame kernel's, after its start)
    uint8_t reg;                        // the next one
    uint16_t at;                        // the next table place to forget
    uint16_t name;                      // where the names' run got to (768: $1B00)
    uint32_t refreshed_was;             // stats.refreshed after the last list
    uint32_t forgot[2];                 // the bands forgotten in this list and the last
    uint32_t healed;                    // lists that had a register and names
    uint8_t spr_tick, spr_at;           // the sprites': lists since the last piece, and the next piece (0 the attributes, 1-64 a pattern)
} arc_heal_t;
void arc_heal_init(arc_heal_t *h);
// before the list: `places` bytes of the tables forgotten (0: none)
void arc_heal_tables(arc_heal_t *h, arc_screen_t *s, int places);
// after it: the list (n bytes, from arc_screen_pcm_list) with a register
// and names in it; returns its new length
size_t arc_heal_list(arc_heal_t *h, arc_screen_t *s, uint8_t *out, size_t n);
// A plain list (arc_screen_plain_list) with the heal: `places` bytes of
// the tables forgotten before it, as arc_heal_tables, and in its blank
// part, after the sound, one VDP register and a run of `names` bytes
// (1-255) of the names and $1B00. The register and run cost 114 + 106 +
// 23 a byte cycles of the blank's (32 names: 956, about a sixteenth of
// it), so a wrong register is put right within 8 lists and the names and
// $1B00 within 769 / names lists.
//
//   n = arc_screen_plain_list_heal(&screen, &heal, out, psg, npsg, 32, 32);
//   ... next picture: wait while arc_heal_busy(&heal, &screen)
size_t arc_screen_plain_list_heal(arc_screen_t *s, arc_heal_t *h, uint8_t *out, const uint8_t *psg, int npsg, int places, int names);
// changes of the picture left to send, the places forgotten aside: what
// arc_run_picture waits for (screen.dirty would wait for those too)
static inline bool arc_heal_busy(const arc_heal_t *h, const arc_screen_t *s) {
    return s->dirty && (s->bands & ~(h->forgot[0] | h->forgot[1]));
}

// ---- colours -------------------------------------------------------------------------
// the TMS9918's colours as 0xRRGGBB (lib/tms9918_rgb.h's)
extern const uint32_t arc_tms_rgb[16];
// the nearest TMS9918 colour (1-15) to rgb in OKLab, but `avoid` (0: none);
// a grey (little colour in it) only to black, grey or white. Check the
// result by eye: the nearest can be the wrong hue (porting.md, "The arcade
// picture"), and a plugin keeps a short list of its own picks.
uint8_t arc_nearest(uint32_t rgb, int avoid);
// true if TMS9918 colour c is at least as near a as b (in OKLab)
bool arc_nearer(int c, int a, int b);
