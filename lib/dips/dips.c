// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// dips.c -- see dips.h.
#include "dips.h"

#include <string.h>

// (built for size: it runs a few times a second at most, from the plugin's RAM)
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("Os")
#endif

#define REPEAT_FIRST 20                 // lists a direction is held before it repeats
#define REPEAT_EVERY 5                  // and then every this many

// ---- the settings ------------------------------------------------------------------------
static bool shown(const dips_option_t *o, const uint8_t *ports) {
    if (o->cport == DIPS_ALWAYS) return true;
    const bool eq = (ports[o->cport & 0x7F] & o->cmask) == o->cvalue;
    return (o->cport & DIPS_NE) ? !eq : eq;
}

const char *dips_label(const dips_t *d, int s, const uint8_t *ports) {
    const dips_switch_t *w = &d->g->sw[s];
    const uint8_t v = ports[w->port] & w->mask;
    for (int i = 0; i < w->n; i++) {
        const dips_option_t *o = &d->g->opt[w->first + i];
        if (o->value == v && shown(o, ports)) return o->label;
    }
    return NULL;
}

// two labels alike (a loop, not strcmp(): a plugin without newlib's would
// take its 442 bytes for this)
static bool same(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

// switch s in edit to its next setting shown (dir 1) or the one before (-1).
// Settings with the label it has now are passed over (MAME gives Dragon's
// Lair's Difficulty three "Easy"s), so a press always shows a change.
static void turn(dips_t *d, int s, int dir) {
    const dips_switch_t *w = &d->g->sw[s];
    const uint8_t v = d->edit[w->port] & w->mask;
    const char *now = dips_label(d, s, d->edit);
    int at = -1;
    for (int i = 0; i < w->n; i++) {
        const dips_option_t *o = &d->g->opt[w->first + i];
        if (o->value == v && shown(o, d->edit)) at = i;
    }
    for (int k = 1; k <= w->n; k++) {
        // from where it is (or, with no setting shown, from the first)
        const int i = at < 0 ? (dir > 0 ? k - 1 : w->n - k) : ((at + dir * k) % w->n + w->n) % w->n;
        const dips_option_t *o = &d->g->opt[w->first + i];
        if (!shown(o, d->edit) || (now && same(o->label, now))) continue;
        d->edit[w->port] = (uint8_t)((d->edit[w->port] & ~w->mask) | o->value);
        return;
    }
}

void dips_init(dips_t *d, const dips_game_t *g) {
    memset(d, 0, sizeof *d);
    d->g = g;
    memcpy(d->port, g->defaults, sizeof d->port);
    memcpy(d->edit, g->defaults, sizeof d->edit);
}

// ---- the page's keys ---------------------------------------------------------------------
int dips_step(dips_t *d, unsigned keys) {
    const uint8_t now = (uint8_t)keys, pressed = (uint8_t)(now & ~d->held);
    d->held = now;
    if (!d->open) {
        if (!(pressed & DIPS_KEY)) return DIPS_GAME;
        d->open = d->dirty = true;
        d->rep = 0;
        memcpy(d->edit, d->port, sizeof d->edit);
        return DIPS_OPENED;
    }
    // fire, 3 or Home closes it when let go, so the game never sees the
    // press (a fire button is a jump in most games)
    if (d->closing || (pressed & (DIPS_KEY | DIPS_OK))) {
        d->closing = (now & (DIPS_KEY | DIPS_OK)) != 0;
        if (d->closing) return DIPS_PAGE;
        d->open = false;
        const size_t n = d->g->nports;
        if (!memcmp(d->edit, d->port, n)) return DIPS_SAME;
        memcpy(d->port, d->edit, n);
        return DIPS_CHANGED;
    }
    if (pressed & DIPS_ZERO) {
        for (int p = 0; p < d->g->nports; p++)
            d->edit[p] = (uint8_t)((d->edit[p] & ~d->g->shown[p]) | (d->g->defaults[p] & d->g->shown[p]));
        d->dirty = true;
    }
    // a direction: once when pressed, then again and again while it's held
    const uint8_t dirs = now & (DIPS_UP | DIPS_DOWN | DIPS_LEFT | DIPS_RIGHT);
    uint8_t go = pressed & dirs;
    if (!dirs) {
        d->rep = 0;
    } else if (++d->rep >= REPEAT_FIRST) {
        d->rep = REPEAT_FIRST - REPEAT_EVERY;
        go = dirs;
    }
    const int n = d->g->nswitches;
    if (n && (go & DIPS_UP)) d->line = (uint8_t)((d->line + n - 1) % n);
    if (n && (go & DIPS_DOWN)) d->line = (uint8_t)((d->line + 1) % n);
    if (n && (go & DIPS_LEFT)) turn(d, d->line, -1);
    if (n && (go & DIPS_RIGHT)) turn(d, d->line, 1);
    if (go) d->dirty = true;
    return DIPS_PAGE;
}

// ---- the page ------------------------------------------------------------------------------
// 32 x 24 characters: the title on row 1, the switches from row 3 (every
// other row when there are few), the keys at the bottom, all clear of the
// TV's edges (columns 1-30, rows 1-22).
enum { YELLOW = 11, WHITE = 15, GRAY = 14, CYAN = 7 };

static void put(char *line, int col, const char *s) {
    for (; *s && col < 32; s++) line[col++] = *s;
}

void dips_draw(dips_t *d, dips_text_fn *text, void *ctx) {
    const dips_game_t *g = d->g;
    char line[33];
    const int n = g->nswitches > DIPS_LINES_MAX ? DIPS_LINES_MAX : g->nswitches;
    const int gap = n <= 7 ? 2 : 1, top = 3;
    for (int row = 0; row < 24; row++) {
        memset(line, ' ', 32);
        line[32] = 0;
        uint8_t colour = GRAY;
        if (row == 1) {
            put(line, 2, g->title);
            put(line, 2 + (int)strlen(g->title), " SETTINGS");
            colour = YELLOW;
        } else if (row >= top && row < top + n * gap && (row - top) % gap == 0) {
            const int s = (row - top) / gap;
            const char *v = dips_label(d, s, d->edit);
            line[1] = s == d->line ? '*' : ' ';
            put(line, 2, g->sw[s].name);
            put(line, 14, v ? v : "?");
            colour = s == d->line ? YELLOW : WHITE;
        } else if (row == 18 && memcmp(d->edit, d->port, g->nports)) {
            put(line, 2, g->flags & DIPS_LIVE ? "CHANGED" : "CHANGES START THE GAME AGAIN");
            colour = CYAN;
        } else if (row == 19 && !d->kept && memcmp(d->edit, d->port, g->nports)) {
            put(line, 2, "NOT SAVED: GET FIRMWARE 1.14");
        } else if (row == 20) {
            put(line, 2, "STICK: PICK AND CHANGE");
        } else if (row == 21) {
            put(line, 2, "0: FACTORY SETTINGS");
        } else if (row == 22) {
            put(line, 2, "FIRE OR 3: BACK TO THE GAME");
        }
        text(ctx, 0, row, line, colour);
    }
    d->dirty = false;
}

// ---- the card's file -----------------------------------------------------------------------
static uint8_t check(const uint8_t *b) {
    uint8_t c = 0x5A;
    for (int i = 0; i < DIPS_FILE - 1; i++) c = (uint8_t)((c << 1 | c >> 7) ^ b[i]);
    return c;
}

void dips_encode(const dips_t *d, uint8_t out[DIPS_FILE]) {
    memset(out, 0, DIPS_FILE);
    memcpy(out, "DIPS", 4);
    out[4] = 1;
    out[5] = d->g->nports;
    memcpy(out + 6, d->port, d->g->nports);
    out[DIPS_FILE - 1] = check(out);
}

bool dips_decode(dips_t *d, const uint8_t in[DIPS_FILE]) {
    const dips_game_t *g = d->g;
    if (memcmp(in, "DIPS", 4) || in[4] != 1 || in[5] != g->nports || in[DIPS_FILE - 1] != check(in)) return false;
    for (int p = 0; p < g->nports; p++)     // only the page's bits: the rest stay MAME's
        d->port[p] = (uint8_t)((g->defaults[p] & ~g->shown[p]) | (in[6 + p] & g->shown[p]));
    memcpy(d->edit, d->port, sizeof d->edit);
    return true;
}
