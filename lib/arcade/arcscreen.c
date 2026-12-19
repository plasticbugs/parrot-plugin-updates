// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// arcscreen.c -- see arcscreen.h. From the cart's Time Pilot and Mappy
// plugins (tpcv.c, mpcv.c), which share it with Donkey Kong's and Q*bert's.
#include "arcscreen.h"

#include <math.h>
#include <string.h>

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#define ARC_HOT __attribute__((section(".time_critical.arcscreen")))
#else
#define ARC_HOT
#endif
// the sprites' work that isn't each list's: small rather than unrolled
#if defined(__GNUC__) && !defined(__clang__)
#define ARC_SMALL __attribute__((noinline, optimize("Os")))
#else
#define ARC_SMALL __attribute__((noinline))
#endif

// ---- colours -------------------------------------------------------------------------
const uint32_t arc_tms_rgb[16] = {0x000000, 0x000000, 0x21C842, 0x5EDC78, 0x5455ED, 0x7D76FC, 0xD4524D, 0x42EBF5,
                                  0xFC5554, 0xFF7978, 0xD4C154, 0xE6CE80, 0x21B03B, 0xC95BBA, 0xCCCCCC, 0xFFFFFF};
static float tms_lab[16][3];
static uint16_t nearer[16][16];         // [c][a] bit b: c is at least as near a as b
static bool colours_ready;

static void oklab(uint32_t rgb, float *out) {
    float c[3];
    for (int i = 0; i < 3; i++) {
        const float v = (float)((rgb >> (16 - 8 * i)) & 255) / 255.0f;
        c[i] = v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
    }
    const float l = cbrtf(0.4122214708f * c[0] + 0.5363325363f * c[1] + 0.0514459929f * c[2]);
    const float m = cbrtf(0.2119034982f * c[0] + 0.6806995451f * c[1] + 0.1073969566f * c[2]);
    const float s = cbrtf(0.0883024619f * c[0] + 0.2817188376f * c[1] + 0.6299787005f * c[2]);
    out[0] = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
    out[1] = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    out[2] = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
}

static float d2(const float *a, const float *b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return x * x + y * y + z * z;
}

static void colours_init(void) {
    for (int i = 1; i < 16; i++) oklab(arc_tms_rgb[i], tms_lab[i]);
    for (int c = 1; c < 16; c++)
        for (int a = 1; a < 16; a++)
            for (int b = 1; b < 16; b++)
                if (d2(tms_lab[c], tms_lab[a]) <= d2(tms_lab[c], tms_lab[b])) nearer[c][a] |= (uint16_t)(1u << b);
    colours_ready = true;
}

bool arc_nearer(int c, int a, int b) {
    if (!colours_ready) colours_init();
    return (nearer[c & 15][a & 15] >> (b & 15)) & 1;
}

uint8_t arc_nearest(uint32_t rgb, int avoid) {
    if (!colours_ready) colours_init();
    float lab[3];
    oklab(rgb, lab);
    const bool grey = lab[1] * lab[1] + lab[2] * lab[2] < 0.03f * 0.03f;
    uint8_t best = ARC_BLACK;
    float bd2 = 1e9f;
    for (int t = 1; t < 16; t++) {
        if (t == avoid || (grey && t != 1 && t != 14 && t != 15)) continue;
        const float d = d2(lab, tms_lab[t]);
        if (d < bd2) {
            bd2 = d;
            best = (uint8_t)t;
        }
    }
    return best;
}

// ---- the picture ---------------------------------------------------------------------
void arc_screen_init(arc_screen_t *s) {
    memset(s, 0, sizeof *s);
    if (!colours_ready) colours_init();
    s->dirty = true;
    s->bands = (1u << (ARC_BYTES / 256)) - 1;
}

// 8 pixels as a pattern byte and a colour byte, the colour byte kept as
// the console has it where it will do
static inline void span_want(arc_screen_t *s, unsigned a, const uint8_t *c) {
    const uint8_t vc = s->vram_col[a], vp = s->vram_pat[a];
    const uint8_t c0 = c[0];
    if (c[1] == c0 && c[2] == c0 && c[3] == c0 && c[4] == c0 && c[5] == c0 && c[6] == c0 && c[7] == c0) {
        const uint8_t vf = vc >> 4, vb = vc & 15;
        if (vf == c0 || vb == c0) {
            s->want_col[a] = vc;
            s->want_pat[a] = vf == vb ? vp : vf == c0 ? 0xFF : 0x00;
        } else {
            s->want_col[a] = (uint8_t)(c0 << 4 | c0);
            s->want_pat[a] = vp;
        }
        return;
    }
    {                                   // two colours
        uint8_t d = 0;
        unsigned m0 = 0;
        int i = 0;
        for (; i < 8; i++) {
            const uint8_t x = c[i];
            if (x == c0) m0 |= 0x80u >> i;
            else if (d && x != d) break;
            else d = x;
        }
        if (i == 8) {
            static const uint8_t pop4[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};
            const int n0 = pop4[m0 & 15] + pop4[m0 >> 4];
            const uint8_t a1 = n0 > 4 ? c0 : n0 < 4 ? d : (c0 < d ? c0 : d), a2 = a1 == c0 ? d : c0;
            const uint8_t vf = vc >> 4, vb = vc & 15;
            uint8_t fg, bg;
            if (vf == a1 && vb == a2) { fg = a1; bg = a2; }
            else { fg = a2; bg = a1; }
            s->want_pat[a] = (uint8_t)(fg == c0 ? m0 : ~m0 & 0xFF);
            s->want_col[a] = (uint8_t)(fg << 4 | bg);
            return;
        }
    }
    uint8_t cnt[16] = {0};
    for (int i = 0; i < 8; i++) cnt[c[i] & 15]++;
    // the two most used (ties: the lower colour)
    uint8_t a1 = 0, a2 = 0;
    for (int k = 1; k < 16; k++)
        if (cnt[k] > cnt[a1] || (!a1 && cnt[k])) a1 = (uint8_t)k;
    for (int k = 1; k < 16; k++)
        if (k != a1 && cnt[k] && (!a2 || cnt[k] > cnt[a2])) a2 = (uint8_t)k;
    uint8_t fg, bg;
    const uint8_t vf = vc >> 4, vb = vc & 15;
    if (vf == a1 && vb == a2) { fg = a1; bg = a2; }
    else if (vf == a2 && vb == a1) { fg = a2; bg = a1; }
    else { fg = a2; bg = a1; }
    uint8_t pat = 0;
    for (int i = 0; i < 8; i++) {
        const uint8_t x = c[i];
        const bool on = x == fg || (x != bg && ((nearer[x & 15][fg] >> bg) & 1));
        pat = (uint8_t)(pat << 1 | on);
    }
    s->want_pat[a] = pat;
    s->want_col[a] = (uint8_t)(fg << 4 | bg);
}

// A byte the console's copy has as wanted is on the console. One still to
// go (its copy a byte the heal forgot, ~what was wanted, or one the
// console had before) that comes to be wanted as its copy has it goes
// anyway: the copy may not be what the console has.
ARC_HOT __attribute__((noinline)) void arc_screen_span(arc_screen_t *s, unsigned a, const uint8_t c[8]) {
    const uint8_t was = s->want_pat[a], vp = s->vram_pat[a];
    span_want(s, a, c);
    if (was != vp && s->want_pat[a] == vp) s->vram_pat[a] = (uint8_t)~vp;
}

// Nothing known of the console's tables: each byte's copy made one no
// picture wants (as the heal forgets a byte), and the names to go again.
void arc_screen_unknown(arc_screen_t *s) {
    for (unsigned i = 0; i < ARC_BYTES; i++) {
        if (!s->want_col[i]) s->want_col[i] = ARC_BLACK << 4 | ARC_BLACK;      // (never drawn: black)
        s->vram_col[i] = 0;
        s->vram_pat[i] = (uint8_t)~s->want_pat[i];
    }
    s->names_done = false;
    s->names_at = 0;
    s->dirty = true;
    s->bands = (1u << (ARC_BYTES / 256)) - 1;
}

// the same 8 pixels from two pattern and colour bytes?
static inline bool same_pixels(uint8_t p1, uint8_t c1, uint8_t p2, uint8_t c2) {
    const uint8_t f1 = c1 >> 4, b1 = c1 & 15, f2 = c2 >> 4, b2 = c2 & 15;
    return (!(p1 & p2) || f1 == f2) && (!(p1 & ~p2 & 0xFF) || f1 == b2) &&
           (!(~p1 & p2 & 0xFF) || b1 == f2) && (!(~p1 & ~p2 & 0xFF) || b1 == b2);
}

ARC_HOT __attribute__((noinline)) void arc_screen_span_bytes(arc_screen_t *s, unsigned a, uint8_t pat, uint8_t col) {
    const uint8_t was = s->want_pat[a], vp = s->vram_pat[a], vc = s->vram_col[a];
    if (same_pixels(pat, col, vp, vc)) { pat = vp; col = vc; }
    s->want_pat[a] = pat;
    s->want_col[a] = col;
    if (was != vp && pat == vp) s->vram_pat[a] = (uint8_t)~vp;
}

void arc_screen_canvas(arc_screen_t *s, const uint8_t *px) {
    uint8_t c[8];
    for (int y = 0; y < ARC_H; y++)
        for (int cx = 0; cx < 32; cx++) {
            for (int i = 0; i < 8; i++) {
                const uint8_t v = px[y * ARC_W + cx * 8 + i] & 15;
                c[i] = v ? v : ARC_BLACK;
            }
            arc_screen_span(s, (unsigned)((y >> 3) * 256 + cx * 8 + (y & 7)), c);
        }
    s->bands = (1u << (ARC_BYTES / 256)) - 1;
    s->dirty = true;
    s->stats.pictures++;
}

// the sprites over a picture, as the TMS9918 shows 16x16 ones (test/host's
// tms9918.c): the first 4 on a line, a lower number in front
static void sprites_of(const uint8_t *sat, const uint8_t (*pat)[32], uint8_t *px) {
    for (int y = 0; y < ARC_H; y++) {
        bool shown[ARC_W] = {false};
        int on_line = 0;
        for (int k = 0; k < ARC_SPR_MAX && sat[4 * k] != 0xD0; k++) {
            const uint8_t *a = sat + 4 * k;
            int top = a[0];
            if (top > 0xE0) top -= 256;
            top++;
            if (y < top || y >= top + 16) continue;
            if (++on_line > 4) break;
            const int x0 = a[1] - (a[3] & 0x80 ? 32 : 0), r = y - top;
            const uint8_t *p = pat[(a[2] >> 2) & (ARC_SPR_SLOTS - 1)];
            const unsigned bits = (unsigned)p[r] << 8 | p[16 + r];
            for (int i = 0; i < 16; i++) {
                const int x = x0 + i;
                if (x < 0 || x >= ARC_W || !(bits >> (15 - i) & 1) || shown[x]) continue;
                if (a[3] & 15) {
                    shown[x] = true;
                    px[y * ARC_W + x] = a[3] & 15;
                }
            }
        }
    }
}

static void screen_of(const uint8_t *pat, const uint8_t *col, uint8_t *px) {
    for (int y = 0; y < ARC_H; y++)
        for (int x = 0; x < ARC_W; x++) {
            const unsigned a = (unsigned)(((y >> 3) * 32 + (x >> 3)) * 8 + (y & 7));
            uint8_t c = col[a];
            c = (pat[a] & (0x80 >> (x & 7))) ? c >> 4 : c & 15;
            px[y * ARC_W + x] = c ? c : ARC_BLACK;
        }
}

// (the console's patterns: those its attributes show are always the wanted
// ones, sent before the attributes that show them)
void arc_screen_shown(const arc_screen_t *s, uint8_t *px) {
    screen_of(s->vram_pat, s->vram_col, px);
    if (s->spr) sprites_of(s->spr->vram_sat, (const uint8_t(*)[32])s->spr->want_pat, px);
}
void arc_screen_wanted(const arc_screen_t *s, uint8_t *px) {
    screen_of(s->want_pat, s->want_col, px);
    if (s->spr) sprites_of(s->spr->want_sat, (const uint8_t(*)[32])s->spr->want_pat, px);
}

// ---- the sprites (arcscreen.h) ----------------------------------------------------------
int arc_sat_len(const uint8_t *sat) {
    int n = 0;
    while (n < ARC_SPR_MAX && sat[4 * n] != 0xD0) n++;
    return n < ARC_SPR_MAX ? 4 * n + 1 : 4 * ARC_SPR_MAX;
}

// the slots an attribute table's sprites show
static uint64_t sat_slots(const uint8_t *sat) {
    uint64_t m = 0;
    for (int k = 0; k < ARC_SPR_MAX && sat[4 * k] != 0xD0; k++) m |= 1ull << ((sat[4 * k + 2] >> 2) & (ARC_SPR_SLOTS - 1));
    return m;
}

void arc_screen_sprites(arc_screen_t *s, arc_sprites_t *spr) {
    memset(spr, 0, sizeof *spr);
    spr->want_sat[0] = spr->vram_sat[0] = 0xD0;     // the kernel's: none
    s->spr = spr;
}

// The slot for a pattern: one that has it (or is being sent it), or one
// neither the console's attributes nor this picture's so far show, from
// where the last search stopped, so the slot let go longest ago goes
// first. Its pattern goes before any attribute that shows it.
ARC_SMALL static int pattern_slot(arc_sprites_t *p, const uint8_t *pat, uint64_t avoid) {
    const uint64_t have = p->pat_known | p->pat_dirty;
    for (int t = 0; t < ARC_SPR_SLOTS; t++)
        if ((have >> t & 1) && !memcmp(p->want_pat[t], pat, 32)) return t;
    for (int t = 0; t < ARC_SPR_SLOTS; t++) {
        const int k = (p->next + t) & (ARC_SPR_SLOTS - 1);
        if (avoid >> k & 1) continue;
        p->next = (uint8_t)(k + 1);
        memcpy(p->want_pat[k], pat, 32);
        p->pat_known &= ~(1ull << k);
        p->pat_dirty |= 1ull << k;
        p->pat_sent[k] = 0;
        return k;
    }
    return 0;                           // (32 sprites and the 32 shown can't fill 64 slots: never)
}

ARC_SMALL void arc_sprites_set(arc_screen_t *s, const arc_sprite_t *list, int n) {
    arc_sprites_t *const p = s->spr;
    if (!p) return;
    uint8_t sat[4 * ARC_SPR_MAX];
    uint64_t used = 0;
    const uint64_t shown = sat_slots(p->vram_sat);
    int k = 0;
    for (int i = 0; i < n && k < ARC_SPR_MAX; i++) {
        const arc_sprite_t *a = &list[i];
        if (a->y < -31 || a->y > 191 || a->x < -32 || a->x > 255) continue;
        uint8_t pat[32];
        for (int r = 0; r < 16; r++) {
            pat[r] = (uint8_t)(a->rows[r] >> 8);        // the left half: its two 8x8s, top then bottom
            pat[16 + r] = (uint8_t)a->rows[r];          // the right half
        }
        const int slot = pattern_slot(p, pat, shown | used);
        used |= 1ull << slot;
        sat[4 * k] = (uint8_t)(a->y - 1);               // (the line above its first: -32 to 190, never $D0)
        sat[4 * k + 1] = (uint8_t)(a->x < 0 ? a->x + 32 : a->x);
        sat[4 * k + 2] = (uint8_t)(slot << 2);
        sat[4 * k + 3] = (uint8_t)((a->colour & 15) | (a->x < 0 ? 0x80 : 0));
        k++;
    }
    if (k < ARC_SPR_MAX) sat[4 * k] = 0xD0;
    memcpy(p->want_sat, sat, (size_t)arc_sat_len(sat));
    p->pending = true;
    p->sets++;
}

static inline bool sat_need(const arc_sprites_t *p, int k) {
    return p->want_sat[k] != p->vram_sat[k] || (p->sat_again[k >> 5] >> (k & 31) & 1);
}

// anything of the sprites' left to send
ARC_HOT static bool sprites_pending(arc_sprites_t *p) {
    if (!p || !p->pending) return false;
    if (p->pat_dirty) return true;
    const int len = arc_sat_len(p->want_sat);
    for (int k = 0; k < len; k++)
        if (sat_need(p, k)) return true;
    p->pending = false;
    memset(p->sat_again, 0, sizeof p->sat_again);
    return false;
}

// One run of the sprites' of at most `most` bytes: a pattern's (a dirty
// slot's, from where it got to), else the attributes', from the end back,
// each sprite's 4 bytes in one run. False if none went.
ARC_SMALL static bool sprite_piece(arc_sprites_t *p, arc_list_t *l, int most) {
    if (p->pat_dirty) {
        const int k = __builtin_ctzll(p->pat_dirty);
        const int j = p->pat_sent[k];
        const int n = 32 - j < most ? 32 - j : most;
        if (n < 1) return false;
        arc_list_run_bytes(l, (uint16_t)(ARC_SPATTERNS + 32 * k + j), p->want_pat[k] + j, n);
        p->pat_sent[k] = (uint8_t)(j + n);
        if (j + n == 32) {
            p->pat_dirty &= ~(1ull << k);
            p->pat_known |= 1ull << k;
        }
        p->bytes += (unsigned)n;
        return true;
    }
    const int len = arc_sat_len(p->want_sat);
    int d = len - 1;
    while (d >= 0 && !sat_need(p, d)) d--;
    if (d < 0) return false;
    int a = d / 4 * 4;
    if (d - a + 1 > most) return false;
    while (a >= 4 && d - (a - 4) + 1 <= most &&
           (sat_need(p, a - 4) || sat_need(p, a - 3) || sat_need(p, a - 2) || sat_need(p, a - 1)))
        a -= 4;
    const int n = d - a + 1;
    arc_list_run_bytes(l, (uint16_t)(ARC_SAT + a), p->want_sat + a, n);
    memcpy(p->vram_sat + a, p->want_sat + a, (size_t)n);
    for (int k = a; k <= d; k++) p->sat_again[k >> 5] &= ~(1u << (k & 31));
    p->bytes += (unsigned)n;
    return true;
}

// ---- what the console needs ----------------------------------------------------------
static inline bool need_pat(const arc_screen_t *s, unsigned j) { return s->want_pat[j] != s->vram_pat[j]; }
static inline bool need_col(const arc_screen_t *s, unsigned j) { return s->want_col[j] != s->vram_col[j]; }

uint32_t arc_screen_backlog(const arc_screen_t *s) {
    uint32_t n = 0;
    for (unsigned j = 0; j < ARC_BYTES; j++) n += need_pat(s, j) + need_col(s, j);
    return n;
}

// The next bytes to send, from the cursor on: a run of colour bytes or of
// pattern bytes that differ, up to `most`, with gaps of up to 3 bytes that
// don't. Bands with no change are skipped whole.
ARC_HOT static bool next_run(arc_screen_t *s, bool *colour, unsigned *at, int *m, unsigned most) {
    if (!s->dirty) return false;
    unsigned i = s->cursor;
    int band = -1;
    for (unsigned k = 0; k < ARC_BYTES;) {
        if (!(i & 255)) {
            if (band >= 0) s->bands &= ~(1u << band);
            band = -1;
            if (k + 256 <= ARC_BYTES && !(s->bands >> (i >> 8) & 1)) {
                k += 256;
                i = i + 256 == ARC_BYTES ? 0 : i + 256;
                continue;
            }
            band = (int)(i >> 8);
        }
        if (!(i & 3) && k + 4 <= ARC_BYTES) {
            uint32_t w, v, wc, vc;
            memcpy(&w, s->want_pat + i, 4);
            memcpy(&v, s->vram_pat + i, 4);
            memcpy(&wc, s->want_col + i, 4);
            memcpy(&vc, s->vram_col + i, 4);
            if (w == v && wc == vc) {
                k += 4;
                i = i + 4 == ARC_BYTES ? 0 : i + 4;
                continue;
            }
        }
        const bool nc = need_col(s, i);
        if (!nc && !need_pat(s, i)) {
            k++;
            i = i + 1 == ARC_BYTES ? 0 : i + 1;
            continue;
        }
        s->cursor = (uint16_t)i;
        *colour = nc;
        *at = i;
        unsigned end = i + 1, gap = 0;
        for (unsigned j = i + 1; j < ARC_BYTES && j - i < most; j++) {
            if (nc ? need_col(s, j) : need_pat(s, j)) {
                end = j + 1;
                gap = 0;
            } else if (++gap > 3) {
                break;
            }
        }
        *m = (int)(end - i);
        return true;
    }
    s->dirty = false;
    return false;
}

static void put_run(arc_screen_t *s, arc_list_t *l, bool colour, unsigned at, int n) {
    uint8_t *d = arc_list_run(l, (uint16_t)((colour ? ARC_COLOURS : ARC_PATTERNS) + at), n);
    if (colour) {
        memcpy(d, s->want_col + at, (size_t)n);
        memcpy(s->vram_col + at, d, (size_t)n);
        s->stats.col_bytes += (unsigned)n;
    } else {
        memcpy(d, s->want_pat + at, (size_t)n);
        memcpy(s->vram_pat + at, d, (size_t)n);
        s->stats.pat_bytes += (unsigned)n;
    }
    s->stats.runs++;
}

// what's on screen written again as it is
static void refresh_run(arc_screen_t *s, arc_list_t *l, int n) {
    const unsigned at = s->refresh_at;
    const bool colour = at >= ARC_BYTES;
    const unsigned a = colour ? at - ARC_BYTES : at;
    if (a + (unsigned)n > ARC_BYTES) n = (int)(ARC_BYTES - a);
    arc_list_run_bytes(l, (uint16_t)((colour ? ARC_COLOURS : ARC_PATTERNS) + a), (colour ? s->vram_col : s->vram_pat) + a, n);
    s->refresh_at = (uint16_t)((at + (unsigned)n) % (2 * ARC_BYTES));
    s->stats.refreshed += (unsigned)n;
}

// the name tables: name i at place i in each third (they never change)
static void names_run(arc_screen_t *s, arc_list_t *l, int n) {
    const int left = 768 - s->names_at;
    if (n > left) n = left;
    uint8_t *d = arc_list_run(l, (uint16_t)(ARC_NAMES + s->names_at), n);
    for (int k = 0; k < n; k++) d[k] = (uint8_t)(s->names_at + k);
    s->names_at = (uint16_t)(s->names_at + n);
    if (s->names_at == 768) s->names_done = true;
}

// ---- a plain list ----------------------------------------------------------------------
static void heal_plain(arc_heal_t *h, const arc_screen_t *s, arc_list_t *l, int names);

static size_t plain_list(arc_screen_t *s, arc_heal_t *h, int names, uint8_t *out, const uint8_t *psg, int npsg) {
    arc_list_t l;
    arc_list_plain(&l, out);
    s->stats.plain_lists++;
    if (s->resync) {
        // after lists back to back: the first doesn't start in the blank, so
        // it's its sound and nothing else, and ends soon enough for the
        // console to wait for the next frame; the second keeps its writes
        // out of the blank part too
        arc_list_end_blank(&l);
        if (npsg > 0) arc_list_psg(&l, psg, npsg);
        if (s->resync-- == 2) return arc_list_end(&l);
    } else {
        if (npsg > 0) arc_list_psg(&l, psg, npsg);
        if (s->spr) {                   // 16x16 sprites, every time (a list may run twice)
            arc_list_reg(&l, 1, 0xE2);
            s->spr->r1 = true;
        }
        if (h && s->names_done) heal_plain(h, s, &l, names);
    }
    while (!s->names_done) {
        const int n = arc_list_room(&l);
        if (n < 16 && l.vblank) {
            arc_list_end_blank(&l);
            continue;
        }
        if (n < 1) break;
        names_run(s, &l, n);
    }
    // the sprites' changes, in the blank part as far as they go
    while (s->names_done && sprites_pending(s->spr)) {
        const int n = arc_list_room(&l);
        if (n < 8 && l.vblank) {
            arc_list_end_blank(&l);
            continue;
        }
        if (n < 4 || !sprite_piece(s->spr, &l, n)) break;
    }
    bool colour;
    unsigned at;
    int m;
    while (s->names_done && next_run(s, &colour, &at, &m, 255)) {
        const int n = arc_list_room(&l);
        if (n < m && l.vblank) {
            if (n >= 8) put_run(s, &l, colour, at, n);
            arc_list_end_blank(&l);
            continue;
        }
        if (n < 1) break;
        put_run(s, &l, colour, at, n < m ? n : m);
    }
    for (int k = 0; k < 2 && s->names_done; k++) {
        const int n = arc_list_room(&l);
        if (n < 32) break;
        refresh_run(s, &l, n);
    }
    if (!s->dirty) s->stats.settled++;
    const size_t len = arc_list_end(&l);
    if (l.t > s->stats.t_max) s->stats.t_max = l.t;
    return len;
}

size_t arc_screen_plain_list(arc_screen_t *s, uint8_t *out, const uint8_t *psg, int npsg) {
    return plain_list(s, NULL, 0, out, psg, npsg);
}

// ---- a back-to-back list with samples ----------------------------------------------------
// the time until `until` filled with runs: the changes, or what's there again
ARC_HOT static void fill(arc_screen_t *s, arc_list_t *l, uint32_t until) {
    const int avail = (int)until - (int)l->t;
    if (avail < ARC_RUN_T + ARC_BYTE_T) return;
    int n = (avail - ARC_RUN_T) / ARC_BYTE_T;
    if (n > 255) n = 255;
    if (!s->names_done) {
        names_run(s, l, n);
        return;
    }
    bool colour;
    unsigned at;
    int m;
    if (!next_run(s, &colour, &at, &m, 1)) {
        if (s->refresh_at % ARC_BYTES + (unsigned)n > ARC_BYTES) s->refresh_at = (uint16_t)(s->refresh_at / ARC_BYTES * ARC_BYTES);
        refresh_run(s, l, n);
        return;
    }
    if (at + (unsigned)n > ARC_BYTES) at = ARC_BYTES - (unsigned)n;
    put_run(s, l, colour, at, n);
}

ARC_HOT size_t arc_screen_pcm_list(arc_screen_t *s, uint8_t *out, const arc_pcm_t *p) {
    arc_list_t l = {out, 0, 0, 0, true};
    arc_sprites_t *const sp = s->spr;
    if (sp && !sp->r1) {
        // 16x16 sprites: R1 in the blank part, which a list with samples has
        // empty otherwise (its first sample comes 114 cycles late, this once;
        // the heal sends R1 from then on)
        arc_list_reg(&l, 1, 0xE2);
        sp->r1 = true;
    }
    arc_list_end_blank(&l);
    s->stats.pcm_lists++;
    int taken = 0;
    for (int k = 0; k < ARC_PCM_N; k++) {
        uint8_t b[12];
        int n = arc_pcm_bytes(p, k, b, &taken);
        if (k + 1 == ARC_PCM_N) {
            arc_list_psg(&l, b, n);
            break;
        }
        const uint32_t until = arc_pcm_at(k + 1);
        const int avail = (int)until - (int)l.t - (ARC_PSG_T + ARC_PSG_BYTE_T * n);
        // the sprites' changes first, a run of theirs and one of the
        // picture's to fill the rest; or a short run of changes (up to 2
        // bytes) as a run of its own, if there's room for it and a run to
        // fill the rest
        bool colour = false;
        unsigned at = 0;
        int m = 0;
        const bool spr = s->names_done && avail >= 2 * ARC_RUN_T + ARC_BYTE_T * 5 && sprites_pending(sp);
        const bool two = !spr && s->names_done && next_run(s, &colour, &at, &m, 7) && m <= 2 &&
                         avail >= 2 * ARC_RUN_T + ARC_BYTE_T * (m + 2);
        for (int r = arc_pcm_align(avail, spr || two ? 2 : 1, spr ? 5 : two ? m + 1 : 1); r > 0; r--) b[n++] = p->s[k][p->ns - 1];
        arc_list_psg(&l, b, n);
        if (spr) sprite_piece(sp, &l, ((int)until - (int)l.t - 2 * ARC_RUN_T) / ARC_BYTE_T - 1);
        if (two) put_run(s, &l, colour, at, m);
        fill(s, &l, until);
    }
    s->resync = 2;
    if (!s->dirty) s->stats.settled++;
    return arc_list_end(&l);
}

// ---- putting right what the console misread (arcscreen.h) --------------------------------
void arc_heal_init(arc_heal_t *h) {
    static const uint8_t kernel[8] = {0x02, 0xE0, 0x06, 0xFF, 0x03, 0x36, 0x07, 0x01};   // gbkernel.asm, after its start
    memset(h, 0, sizeof *h);
    memcpy(h->regs, kernel, sizeof kernel);
}

// byte a of the pattern table, the colour table or both: as if unknown,
// so the next lists send it (a colour byte of 0 is one these lists never
// send: their colours are 1-15)
static void forget(arc_heal_t *h, arc_screen_t *s, unsigned a, bool pat, bool col) {
    if (col) s->vram_col[a] = 0;
    if (pat) s->vram_pat[a] = (uint8_t)~s->want_pat[a];
    s->bands |= 1u << (a >> 8);
    h->forgot[0] |= 1u << (a >> 8);
    s->dirty = true;
}

// The sprites' tables a piece at a time (every 4th list): all the
// attributes, then each pattern a sprite shows, in turn; sent again with
// the sprites' changes (the console's copy is kept, so the slots a sprite
// shows stay as they are meanwhile)
ARC_SMALL static void heal_sprites(arc_heal_t *h, arc_sprites_t *p) {
    if (++h->spr_tick < 4) return;
    h->spr_tick = 0;
    if (h->spr_at == 0) {
        const int len = arc_sat_len(p->want_sat);
        for (int k = 0; k < len; k++) p->sat_again[k >> 5] |= 1u << (k & 31);
        p->pending = true;
        h->spr_at = 1;
        return;
    }
    const uint64_t shown = sat_slots(p->vram_sat) & p->pat_known;
    for (int k = h->spr_at - 1; k < ARC_SPR_SLOTS; k++)
        if (shown >> k & 1) {
            p->pat_known &= ~(1ull << k);
            p->pat_dirty |= 1ull << k;
            p->pat_sent[k] = 0;
            p->pending = true;
            h->spr_at = (uint8_t)(k + 2 > ARC_SPR_SLOTS ? 0 : k + 2);
            return;
        }
    h->spr_at = 0;
}

void arc_heal_tables(arc_heal_t *h, arc_screen_t *s, int places) {
    h->forgot[1] = h->forgot[0];
    h->forgot[0] = 0;
    if (s->spr) heal_sprites(h, s->spr);
    if (places <= 0 || s->stats.refreshed - h->refreshed_was >= (uint32_t)places) return;
    for (int b = 0; b < places; b++) {
        const uint8_t c = s->want_col[h->at];   // (one colour: its pattern byte doesn't show)
        forget(h, s, h->at, c >> 4 != (c & 15), true);
        h->at = (uint16_t)(h->at + 1 == ARC_BYTES ? 0 : h->at + 1);
    }
}

// the run at r wasn't sent: its bytes go again with the next lists
static void unsend(arc_heal_t *h, arc_screen_t *s, const uint8_t *r) {
    const unsigned vram = (unsigned)(r[2] & 0x3f) << 8 | r[1];
    for (unsigned k = 0; k < r[3]; k++) {
        const unsigned a = vram + k;
        if (a < ARC_PATTERNS + ARC_BYTES) forget(h, s, a - ARC_PATTERNS, true, false);   // (ARC_PATTERNS is 0)
        else if (a >= ARC_COLOURS && a < ARC_COLOURS + ARC_BYTES) forget(h, s, a - ARC_COLOURS, false, true);
    }
}

// a run of the sprites' tables (the heal leaves them in their place)
static inline bool sprite_run(const uint8_t *r) {
    const unsigned a = (unsigned)(r[2] & 0x3f) << 8 | r[1];
    return (a >= ARC_SAT && a < ARC_SAT + 4 * ARC_SPR_MAX) || a >= ARC_SPATTERNS;
}

// the register the heal sends next, at its value (R1: 16x16 sprites, if on)
static inline uint8_t heal_reg(const arc_heal_t *h, const arc_screen_t *s) {
    return (uint8_t)(h->regs[h->reg] | (h->reg == 1 && s->spr ? 0x02 : 0));
}

// The names ($1800-$1AFF: name i at place i in each third) and, without
// sprites, $1B00 (none): len (1-255) bytes of them into d, from where the
// last run ended. `end`: 769 with $1B00, 768 without.
static void names_bytes(arc_heal_t *h, uint8_t *d, unsigned len, unsigned end) {
    if (h->name + len > end) h->name = (uint16_t)(end - len);
    for (unsigned k = 0; k < len; k++) d[k] = h->name + k < 768 ? (uint8_t)(h->name + k) : 0xD0;
}
static void names_next(arc_heal_t *h, unsigned len, unsigned end) {
    h->name = (uint16_t)(h->name + len);
    if (h->name >= end) h->name = 0;
}

// a run of them at d: its command and len bytes
static void heal_names(arc_heal_t *h, const arc_screen_t *s, uint8_t *d, unsigned len) {
    const unsigned end = s->spr ? 768 : 769;
    names_bytes(h, d + 4, len, end);
    const unsigned to = ARC_NAMES + h->name;
    d[0] = 1;
    d[1] = (uint8_t)to;
    d[2] = (uint8_t)(to >> 8 | 0x40);
    d[3] = (uint8_t)len;
    names_next(h, len, end);
}

// a plain list's: in its blank part, after the sound, one register and a
// run of the names and $1B00 (names_done: the names have gone once)
static void heal_plain(arc_heal_t *h, const arc_screen_t *s, arc_list_t *l, int names) {
    arc_list_reg(l, h->reg, heal_reg(h, s));
    h->reg = (uint8_t)((h->reg + 1) & 7);
    if (names > 255) names = 255;
    if (names > 0) {
        const unsigned len = (unsigned)names, end = s->spr ? 768 : 769;
        uint8_t d[255];
        names_bytes(h, d, len, end);
        arc_list_run_bytes(l, (uint16_t)(ARC_NAMES + h->name), d, names);
        names_next(h, len, end);
    }
    h->healed++;
}

size_t arc_screen_plain_list_heal(arc_screen_t *s, arc_heal_t *h, uint8_t *out, const uint8_t *psg, int npsg, int places, int names) {
    arc_heal_tables(h, s, places);
    const uint32_t before = s->stats.refreshed;
    const size_t n = plain_list(s, h, names, out, psg, npsg);
    h->refreshed_was = before;          // (the next arc_heal_tables: what this list sent again of its own)
    return n;
}

size_t arc_heal_list(arc_heal_t *h, arc_screen_t *s, uint8_t *out, size_t n) {
    enum { RUNS = 2 };
    const uint32_t refreshed = s->stats.refreshed;
    // (a back-to-back list's blank part is empty: its first byte ends it)
    if (n < 2 || out[0] != 0 || !s->names_done) {
        h->refreshed_was = refreshed;
        return n;
    }
    // the first run of 5 bytes or more in the first 3 gaps between samples,
    // and the next of 5 or more a gap or more after it
    size_t at[RUNS], i = 1;
    int found = 0, samples = 0, gap = -1;
    while (i + 3 < n && found < RUNS) {
        if (out[i] == 1) {
            if (out[i + 3] >= 5 && samples > gap && (found || samples <= 3) && !sprite_run(out + i)) {
                at[found++] = i;
                gap = samples;
            }
            i += 4u + out[i + 3];
        } else if (out[i] == 2) {
            samples++;
            i += 2u + out[i + 1];
        } else {
            break;
        }
    }
    h->refreshed_was = refreshed;
    if (!found) return n;
    for (int r = 0; r < found; r++) unsend(h, s, out + at[r]);
    for (int r = 1; r < found; r++) heal_names(h, s, out + at[r], out[at[r] + 3]);   // the same length: the same time
    // the first: the register (3 bytes, 114 cycles) before the blank part's
    // end, and 4 bytes fewer names in the run's place (124 cycles fewer)
    const size_t a = at[0];
    const unsigned m = out[a + 3];
    memmove(out + 3, out, a);
    out[0] = 3;
    out[1] = heal_reg(h, s);
    out[2] = (uint8_t)(0x80 | h->reg);
    h->reg = (uint8_t)((h->reg + 1) & 7);
    heal_names(h, s, out + a + 3, m - 4);
    memmove(out + a + 3 + m, out + a + 4 + m, n - (a + 4 + m));
    h->healed++;
    return n - 1;
}
