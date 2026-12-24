// ui.c -- see ui.h.
// SPDX-License-Identifier: MIT
#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "cvfont.h"

static canvas_t *cv;
static uint32_t sum;
unsigned ui_cuts;

// ---- the sum, and the tests' log -----------------------------------------------------
static void mix(uint32_t v) { sum = (sum ^ v) * 16777619u; }
static void mix4(int a, int b, int c, int d) {
    mix((uint32_t)(a & 0xFFFF) | (uint32_t)b << 16);
    mix((uint32_t)(c & 0xFFFF) | (uint32_t)d << 16);
}
static void mix_text(int x, int y, uint8_t colour, const char *s) {
    mix4(x, y, colour, 0);
    while (*s) mix((uint8_t)*s++);
}

// The tests' view of the screen (UPDATES_LOG): each text as it comes up, on
// the standard output: the time in ms, where it starts (y in pixels), and
// the whole of it, before it's cut into rows.
#ifdef UPDATES_LOG
#include "pico/stdlib.h"
#define LOGGED 96
static char now_on[LOGGED][200], was_on[LOGGED][200];
static int n_now, n_was;
static void log_text(int y, const char *s) {
    if (cv || !*s || n_now == LOGGED) return;
    char *t = now_on[n_now++];
    snprintf(t, sizeof now_on[0], "%3d|%s", y, s);
    for (; *t; t++) if (*t == 1) *t = '>';
}
static void log_end(void) {
    if (cv) return;
    for (int i = 0; i < n_now; i++) {
        bool was = false;
        for (int k = 0; k < n_was && !was; k++) was = !strcmp(now_on[i], was_on[k]);
        if (!was) printf("%8lu %s\n", (unsigned long)(time_us_32() / 1000), now_on[i]);
    }
    memcpy(was_on, now_on, sizeof was_on);
    n_was = n_now;
}
#else
#define log_text(y, s) ((void)0)
#define log_end() ((void)0)
#endif
#ifdef UPDATES_LOG
static void log_only(int y, const char *s) { log_text(y, s); }
#else
#define log_only(y, s) ((void)0)
#endif

void ui_cut(const char *s) {
    ui_cuts++;
#if defined(UPDATES_LOG) || defined(UPDATES_WORDS)
    printf("CUT %s\n", s);
#else
    (void)s;
#endif
}

void ui_begin(canvas_t *c) {
    cv = c;
    sum = 2166136261u;
#ifdef UPDATES_LOG
    if (!c) n_now = 0;
#endif
}

uint32_t ui_end(void) {
    log_end();
    cv = NULL;
    return sum;
}

// ---- the tiles that changed ----------------------------------------------------------
// A page is drawn over a cleared one, so every tile gets drawn on. What a
// tile came out as is kept as a sum, and one that is as it was isn't sent.
// (It also keeps what's sent in short runs, a row of the screen at a time:
// a long run's patterns all go before its colours, and it would show.)
static uint32_t tile_sum[VDP_H / 8][32];
static uint8_t was_dirty[VDP_H / 8][32];

void ui_tiles_before(canvas_t *c) {
    memcpy(was_dirty, c->dirty, sizeof was_dirty);
}

void ui_tiles_after(canvas_t *c, bool all) {
    for (int ty = 0; ty < VDP_H / 8; ty++)
        for (int tx = 0; tx < 32; tx++) {
            uint32_t s = 2166136261u;
            for (int y = 0; y < 8; y++) {
                uint32_t w[2];
                memcpy(w, &c->px[ty * 8 + y][tx * 8], 8);
                s = (s ^ w[0]) * 16777619u;
                s ^= s >> 15;
                s = (s ^ w[1]) * 16777619u;
                s ^= s >> 13;
            }
            c->dirty[ty][tx] = all || was_dirty[ty][tx] || s != tile_sum[ty][tx];
            tile_sum[ty][tx] = s;
        }
}

// ---- pixels ----------------------------------------------------------------------------
void ui_fill(int x, int y, int w, int h, uint8_t colour) {
    mix4(x, y, w, h);
    mix(colour);
    if (!cv || w <= 0) return;
    if (x < 0 || y < 0 || x + w > VDP_W || y + h > VDP_H) return;
    for (int j = y; j < y + h; j++) memset(&cv->px[j][x], colour, (size_t)w);
}

// one row of a bit pattern (bit 7 the left pixel), its set pixels only
static void bits(int x, int y, uint8_t b, uint8_t colour) {
    if (!cv || (unsigned)y >= VDP_H) return;
    for (; b; b = (uint8_t)(b << 1), x++)
        if (b & 0x80 && (unsigned)x < VDP_W) cv->px[y][x] = colour;
}

static void glyph8(int x, int y, const uint8_t g[8], uint8_t colour) {
    mix4(x, y, g[1] << 8 | g[3], g[5] << 8 | g[6]);
    mix(colour);
    for (int r = 0; r < 8; r++) bits(x, y + r, g[r], colour);
}

void ui_panel(int x, int y, int w, int h, uint8_t colour) {
    ui_fill(x + 2, y, w - 4, 1, colour);
    ui_fill(x + 1, y + 1, w - 2, 1, colour);
    ui_fill(x, y + 2, w, h - 4, colour);
    ui_fill(x + 1, y + h - 2, w - 2, 1, colour);
    ui_fill(x + 2, y + h - 1, w - 4, 1, colour);
}

// ---- words -----------------------------------------------------------------------------
static const uint8_t *glyph(char ch) {
    static const uint8_t arrow[8] = {0x00, 0x20, 0x30, 0xF8, 0x30, 0x20, 0x00, 0x00};     // UI_TO's
    if (ch == 1) return arrow;
    return cvfont[ch < 32 || ch > 126 ? '?' - 32 : ch - 32];
}

static void text(int x, int y, uint8_t colour, const char *s) {
    if (x + CVFONT_W * (int)strlen(s) > 249) ui_cut(s);
    mix_text(x, y, colour, s);
    if (!cv) return;
    for (; *s; s++, x += CVFONT_W) {
        const uint8_t *g = glyph(*s);
        for (int r = 0; r < 8; r++) bits(x, y + r, g[r], colour);
    }
}

void ui_text(int x, int y, uint8_t colour, const char *s) {
    log_text(y, s);
    text(x, y, colour, s);
}

void ui_right(int x, int y, uint8_t colour, const char *s) { ui_text(x - CVFONT_W * (int)strlen(s) + 1, y, colour, s); }

void ui_bold(int x, int y, uint8_t colour, const char *s) {
    log_text(y, s);
    if (x + 8 * (int)strlen(s) > VDP_W) ui_cut(s);
    mix_text(x, y, colour, s);
    mix(1);
    if (!cv) return;
    for (; *s; s++, x += 8) {
        const uint8_t *g = glyph(*s);
        for (int r = 0; r < 8; r++) bits(x + 1, y + r, (uint8_t)(g[r] | g[r] >> 1), colour);
    }
}

void ui_big(int x, int y, uint8_t colour, const char *s) {
    log_text(y, s);
    if (x + UI_BIG_W * (int)strlen(s) > VDP_W) ui_cut(s);
    mix_text(x, y, colour, s);
    mix(2);
    if (!cv) return;
    for (; *s; s++, x += UI_BIG_W) {
        const uint8_t *g = glyph(*s);
        for (int r = 0; r < 16; r++) {
            uint16_t wide = 0;
            for (int b = 0; b < 8; b++)
                if (g[r >> 1] >> (7 - b) & 1) wide |= (uint16_t)(0xC000 >> (2 * b));
            bits(x, y + r, (uint8_t)(wide >> 8), colour);
            bits(x + 8, y + r, (uint8_t)wide, colour);
        }
    }
}

const char *ui_row(const char *s, int cols, int *len) {
    const int nl = (int)strcspn(s, "\n");
    int cut = nl;
    if (nl > cols) {                    // at the last space that fits (in a word only if it's wider than the row)
        cut = cols;
        while (cut > 0 && s[cut] != ' ') cut--;
        if (!cut) cut = cols;
    }
    *len = cut;
    s += cut;
    if (*s == '\n') s++;
    while (*s == ' ') s++;
    return s;
}

int ui_rows(const char *s, int cols) {
    int n = 0, len;
    for (; *s; n++) s = ui_row(s, cols, &len);
    return n;
}

int ui_wrap(int x, int y, int cols, int nrows, int pitch, uint8_t colour, const char *s) {
    char one[48];
    const char *whole = s;
    int n = 0;
    log_only(y, s);
    if (cols > (int)sizeof one - 1) cols = sizeof one - 1;
    for (; *s && n < nrows; n++) {
        int len;
        const char *next = ui_row(s, cols, &len);
        memcpy(one, s, (size_t)len);
        one[len] = 0;
        text(x, y + n * pitch, colour, one);
        s = next;
    }
    if (*s) ui_cut(whole);
    return n;
}

// ---- controls --------------------------------------------------------------------------
void ui_button(int x, int y, int w, const char *label, bool on) {
    const int n = (int)strlen(label);
    if (8 * n > w) ui_cut(label);
    ui_panel(x, y, w, 16, on ? UI_PICK : UI_CARD);
    ui_bold(x + (w - 8 * n) / 2, y + 4, on ? C_BLACK : C_WHITE, label);
}

void ui_bar(int x, int y, int w, int h, uint32_t part, uint32_t whole, uint8_t colour, uint8_t track) {
    int done = whole ? (int)((uint64_t)w * (part < whole ? part : whole) / whole) : 0;
    ui_fill(x, y, w, h, track);
    ui_fill(x, y, done, h, colour);
}

void ui_tick(int x, int y, bool ticked, uint8_t colour) {
    static const uint8_t box[8] = {0xFE, 0x82, 0x82, 0x82, 0x82, 0x82, 0xFE, 0};
    static const uint8_t full[8] = {0xFE, 0xFC, 0xFA, 0x76, 0xAE, 0xDE, 0xFE, 0};
    glyph8(x, y, ticked ? full : box, colour);
}

void ui_signal(int x, int y, int rssi, uint8_t colour) {
    const int n = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
    for (int i = 0; i < 4; i++) {       // a bar the signal doesn't reach is a dot
        const int h = i < n ? 2 + 2 * i : 1;
        ui_fill(x + 4 * i, y + 8 - h, 3, h, colour);
    }
}

void ui_lock(int x, int y, uint8_t colour) {
    static const uint8_t lock[8] = {0x38, 0x44, 0x44, 0xFE, 0xEE, 0xEE, 0xFE, 0};
    glyph8(x, y, lock, colour);
}

void ui_number(int x, int y, int n, uint8_t colour) {
    const char s[2] = {(char)('0' + n), 0};
    ui_panel(x, y, 16, 12, colour);
    ui_bold(x + 4, y + 2, colour == UI_PICK ? C_BLACK : C_WHITE, s);
}

void ui_dots(int x, int y, unsigned beat) {
    static const uint8_t colours[3] = {UI_RED, UI_PICK, UI_CARD};
    for (unsigned i = 0; i < 3; i++) {
        const bool up = beat % 4 == i;
        if (up) ui_panel(x + 24 * (int)i, y, 16, 8, colours[i]);
        else ui_fill(x + 24 * (int)i + 4, y + 3, 8, 3, colours[i]);
    }
}

void ui_scroll(int x, int y, int h, int top, int shown, int all) {
    if (all <= shown) return;
    int len = h * shown / all;
    if (len < 8) len = 8;
    ui_fill(x + 2, y, 3, h, UI_CARD);
    ui_fill(x + 2, y + (h - len) * top / (all - shown), 3, len, C_WHITE);
}

// A key: a grey cap, black letters or arrows on it. Its width.
int ui_key(int x, int y, const char *key) {
    static const uint8_t left[8] = {0x08, 0x18, 0x38, 0x78, 0x38, 0x18, 0x08, 0};
    static const uint8_t right[8] = {0x40, 0x60, 0x70, 0x78, 0x70, 0x60, 0x40, 0};
    static const uint8_t up[8] = {0, 0x10, 0x38, 0x7C, 0xFE, 0, 0, 0};
    static const uint8_t down[8] = {0, 0, 0xFE, 0x7C, 0x38, 0x10, 0, 0};
    const int n = (int)strlen(key);
    const bool lr = !strcmp(key, "<>"), ud = !strcmp(key, "^v");
    const int w = lr || ud ? 16 : (CVFONT_W * n + 2 + 7) & ~7;
    ui_panel(x, y, w, 11, C_GRAY);
    if (lr || ud) {
        glyph8(x, y + 2, lr ? left : up, C_BLACK);
        glyph8(x + 8, y + 2, lr ? right : down, C_BLACK);
    } else {
        text(x + (w - CVFONT_W * n + 1) / 2, y + 2, C_BLACK, key);
    }
    return w;
}

void ui_hints(const char *s) {
    const char *whole = s;
    int x = 8;
    const int y = 178;
    log_only(y, whole);
    while (*s) {
        char key[8], what[32];
        const int n = (int)strcspn(s, " ");
        snprintf(key, sizeof key, "%.*s", n, s);
        s += n + (s[n] == ' ');
        const int m = (int)strcspn(s, "|");
        snprintf(what, sizeof what, "%.*s", m, s);
        s += m + (s[m] == '|');
        x += ui_key(x, y, key) + 3;
        if (x + CVFONT_W * m > 250) ui_cut(whole);
        text(x, y + 2, C_WHITE, what);
        x = (x + CVFONT_W * m + 6 + 7) & ~7;
    }
}

// How a thing stands: a tick, an arrow up (something newer), dots, a cross
void ui_state(int x, int y, int state, uint8_t colour) {
    static const uint8_t marks[4][8] = {{0x01, 0x03, 0x06, 0xCC, 0xF8, 0x70, 0x20, 0}, {0x18, 0x3C, 0x7E, 0xFF, 0x3C, 0x3C, 0x3C, 0},
                                        {0, 0, 0, 0xDB, 0xDB, 0, 0, 0}, {0xC6, 0xEE, 0x7C, 0x38, 0x7C, 0xEE, 0xC6, 0}};
    glyph8(x, y, marks[state & 3], colour);
}

// ---- pictures --------------------------------------------------------------------------
// The cart menu's mark (its mark.txt), a colour for each of its letters
const ui_art_t ART_PARROT = {
    "................",
    "................",
    "........88......",
    ".....8888.......",
    "...88888888.....",
    "..88888888......",
    ".E88FFF888......",
    "EEEFF.FF88......",
    "EEE.FFF8888.....",
    "EE...F88888.....",
    ".E..8888888.....",
    "....888888A.....",
    "...888888AA4....",
    "...8888AA444....",
    "...888AA444.....",
    "...88AA44.......",
};
// a cartridge: its grip, a label with the menu's stripe, the contacts
const ui_art_t ART_CART = {
    "................",
    ".55555555555555.",
    ".5E5E5E55E5E5E5.",
    ".55555555555555.",
    ".5AAAAAAAAAAAA5.",
    ".5AAAAA88AAAAA5.",
    ".5AAAA888AAAAA5.",
    ".5AAAE88F8AAAA5.",
    ".5AAAAA888AAAA5.",
    ".5AAAAA8884AAA5.",
    ".5AAAAAAAAAAAA5.",
    ".55555555555555.",
    "..555555555555..",
    "..5E5E5EE5E5E5..",
    "..5E5E5EE5E5E5..",
    "................",
};
// a Pico 2 W: the board, its chip and Wi-Fi can, and the waves
const ui_art_t ART_PICO = {
    "....AAAAAAAA....",
    "..AA........AA..",
    ".A...AAAAAA...A.",
    "...AA......AA...",
    "......AAAA......",
    ".....A....A.....",
    ".......AA.......",
    "................",
    "ACACACACACACACAC",
    "CCCCCCCCCCCCCCCC",
    "EECCC111CCCEEEEC",
    "EECCC111CCCEEEEC",
    "EECCC111CCCEEEEC",
    "CCCCCCCCCCCCCCCC",
    "ACACACACACACACAC",
    "................",
};
const ui_art_t ART_PHONE = {
    "................",
    "...EEEEEEEEEE...",
    "...E11111111E...",
    "...E14444441E...",
    "...E14444441E...",
    "...E14F44F41E...",
    "...E14444441E...",
    "...E14F44F41E...",
    "...E144FF441E...",
    "...E14444441E...",
    "...E14AAAA41E...",
    "...E14444441E...",
    "...E11111111E...",
    "...EEEE11EEEE...",
    "...EEEEEEEEEE...",
    "................",
};
const ui_art_t ART_HELP = {
    "................",
    "....44444444....",
    "..444444444444..",
    ".44444FFFF44444.",
    ".4444FF44FF4444.",
    "4444444444FF4444",
    "444444444FF44444",
    "44444444FF444444",
    "4444444FF4444444",
    "4444444FF4444444",
    "4444444444444444",
    ".444444FF444444.",
    ".444444FF444444.",
    "..444444444444..",
    "....44444444....",
    "................",
};
const ui_art_t ART_CARD = {
    "................",
    "...44444444.....",
    "...4A4A4A444....",
    "...4A4A4A4A44...",
    "...4A4A4A4A44...",
    "...4444444444...",
    "...4444444444...",
    "...4FFFFFFFF4...",
    "...4F888888F4...",
    "...4FAAAAAAF4...",
    "...4F555555F4...",
    "...4FFFFFFFF4...",
    "...4444444444...",
    "...4444444444...",
    "................",
    "................",
};

void ui_art(int x, int y, const ui_art_t art, int from, int to) {
    mix4(x, y, from, to);
    mix((uint32_t)(uintptr_t)art);
    if (!cv) return;
    for (int r = from; r < to; r++)
        for (int k = 0; k < 16; k++) {
            const char ch = art[r][k];
            if (ch != '.') ui_fill(x + 4 * k, y + 4 * (r - from), 4, 4, (uint8_t)(ch <= '9' ? ch - '0' : ch - 'A' + 10));
        }
}

// ---- the mark: sprites ---------------------------------------------------------------------
#define MARK_X 240                      // (where the menu has it)
#define MARK_Y 2
#define VRAM_SPAT 0x1800                // the kernel's sprite patterns (register 6)

void ui_mark_face(void) {
    static const uint8_t face[8] = {0x0E, 0x1B, 0x0E, 0x04, 0, 0, 0, 0};    // (the mark's W: rows 6-9)
    glyph8(MARK_X, MARK_Y + 6, face, C_WHITE);
}

static size_t copy(vdp_t *v, uint8_t *list, size_t n, uint16_t addr, const uint8_t *src, int len) {
    list[n] = (uint8_t)len;
    list[n + 1] = (uint8_t)addr;
    list[n + 2] = (uint8_t)(addr >> 8 | 0x40);
    memcpy(list + n + 3, src, (size_t)len);
    memcpy(v->vram + addr, src, (size_t)len);
    return n + 3 + (size_t)len;
}

size_t ui_sprites(vdp_t *v, uint8_t *list, size_t n) {
    static const char digits[4] = {'8', 'E', 'A', '4'};    // red, grey, yellow, blue
    uint8_t pat[32], sat[17];
    n--;                                // (over the end mark)
    list[n++] = 0;                      // register 1: the kernel's own value, with 16x16 sprites
    list[n++] = 0xE2;
    list[n++] = 0x81;
    for (int s = 0; s < 4; s++) {
        memset(pat, 0, sizeof pat);
        for (int r = 0; r < 16; r++)
            for (int k = 0; k < 16; k++)
                if (ART_PARROT[r][k] == digits[s]) pat[(k >> 3) * 16 + r] |= (uint8_t)(0x80 >> (k & 7));
        n = copy(v, list, n, (uint16_t)(VRAM_SPAT + 32 * s), pat, 32);
        sat[4 * s] = MARK_Y - 1;
        sat[4 * s + 1] = MARK_X;
        sat[4 * s + 2] = (uint8_t)(4 * s);
        sat[4 * s + 3] = (uint8_t)(digits[s] <= '9' ? digits[s] - '0' : digits[s] - 'A' + 10);
    }
    sat[16] = 0xD0;
    n = copy(v, list, n, VRAM_SAT, sat, sizeof sat);
    list[n++] = LIST_END;
    return n;
}
