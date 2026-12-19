// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// dipsarc.h -- the settings page (dips.h) on lib/arcade's screen, in the
// cart's 8x8 font (font8.h), for a plugin whose picture is an arc_screen_t.
// Header only: include it in the one file that draws the page, which can
// share font8 with the plugin's messages.
//
//   open(ctx):  dips_arc_open(&screen);
//   page(ctx):  send(dips_arc_list(&dips, &screen, list, silence, ns));
//
// The lists send only what changed, so the page costs the console a
// screen's worth of bytes when it opens, and a line's when it changes. The
// screen's copy of the console's tables stays right throughout: when the
// page closes, the game draws its whole picture again over it (its
// "everything again" call: forget runs left as they were, arc_black_t, and
// any cells it thinks are drawn), and the lists send what differs.
#pragma once
#include <stdint.h>

#include "arcade/arcscreen.h"
#include "dips.h"
#include "font8.h"

// the screen black, sprites off, and the name tables sent again: the page
// has no heal (arc_heal_t), and a heal can have put its own names in place
// of the last of the first ones sent, which it sends again only when its
// round comes to them (Dig Dug's page, opened as the game started, showed
// ten cells of the bottom third wrong). 768 bytes, once.
static inline void dips_arc_open(arc_screen_t *s) {
    static const uint8_t black[8] = {ARC_BLACK, ARC_BLACK, ARC_BLACK, ARC_BLACK, ARC_BLACK, ARC_BLACK, ARC_BLACK, ARC_BLACK};
    s->names_done = false;
    s->names_at = 0;
    for (unsigned a = 0; a < ARC_BYTES; a++) arc_screen_span(s, a, black);
    for (unsigned b = 0; b < ARC_BYTES / 256; b++) arc_screen_band(s, b);
#ifdef ARC_SPR_MAX
    if (s->spr) arc_sprites_set(s, NULL, 0);
#endif
}

// dips_draw()'s text function: ctx is the arc_screen_t
static inline void dips_arc_text(void *ctx, int col, int row, const char *str, uint8_t colour) {
    arc_screen_t *s = (arc_screen_t *)ctx;
    for (; *str && col < 32; str++, col++) {
        int c = *str >= 'a' && *str <= 'z' ? *str - 32 : *str;
        if (c < 32 || c >= 96) c = '?';
        for (int r = 0; r < 8; r++) {
            uint8_t px[8];
            for (int i = 0; i < 8; i++) px[i] = (font8[c - 32][r] >> (7 - i) & 1) ? colour : ARC_BLACK;
            arc_screen_span(s, (unsigned)(row * 256 + col * 8 + r), px);
        }
    }
    arc_screen_band(s, (unsigned)row);
}

// a list of the page: drawn again if it changed, then a plain list with
// psg's n bytes (arc_dac_silence()'s, the sound off). Returns its length.
static inline size_t dips_arc_list(dips_t *d, arc_screen_t *s, uint8_t *out, const uint8_t *psg, int n) {
    if (d->dirty) dips_draw(d, dips_arc_text, s);
    return arc_screen_plain_list(s, out, psg, n);
}
