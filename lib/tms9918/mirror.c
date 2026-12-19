// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// mirror.c -- the emulated machine's video RAM and registers on the console
// (mirror.h).
#include "mirror.h"

#include <string.h>

// what each command costs in Z80 cycles (gbkernel.asm's header), and the
// limits the template keeps to
#define FRAME_T     (262 * 228)
#define BLANK_T     (70 * 228)
#define BLANK_LIMIT (BLANK_T - 2000)    // the first part ends inside the vertical blank
#define LIST_LIMIT  (FRAME_T - 4000)    // and the list well inside the frame
#define RUN_T       106
#define VB_BYTE_T   23
#define ACT_BYTE_T  31
#define PSG_T       75
#define PSG_BYTE_T  52
#define REG_T       114
#define END_VB_T    54
#define END_T       52
#define CATCH_UP    1400                // bytes a list surely carries: less than that to go needs no hold
#define REG_WAIT    4                   // frames a base register waits for its table at most
#define REFRESH_T   (FRAME_T / 2)       // what is sent again stops the list here (a heavy frame's list stays as it was)

typedef struct {
    uint8_t *b;
    size_t n;
    uint32_t t;
    uint32_t bytes;
    bool vblank;
} list_t;

// What the console should hold: the machine's video RAM, but for the sprite
// table in its turned order while the sprites take turns (mirror.h). The
// table is 128 bytes on a 128-byte boundary, so a 64-byte block is all in
// it or all out of it.
typedef struct {
    const uint8_t *vram;
    const uint8_t *sat;                 // NULL: the machine's own table
    uint32_t sat_base;
} view_t;

static inline uint8_t vb(const view_t *v, uint32_t a) {
    return v->sat && a - v->sat_base < 128 ? v->sat[a - v->sat_base] : v->vram[a];
}
static inline const uint8_t *vblock(const view_t *v, uint32_t blk) {
    const uint32_t a = blk * 64;
    return v->sat && a - v->sat_base < 128 ? v->sat + (a - v->sat_base) : v->vram + a;
}

static inline bool is_pending(const mirror_t *m, uint32_t blk) { return m->pending[blk >> 5] >> (blk & 31) & 1; }
static inline void clear_pending(mirror_t *m, uint32_t blk) { m->pending[blk >> 5] &= ~(1u << (blk & 31)); }

void mirror_reset(mirror_t *m) {
    memset(m, 0, sizeof *m);
    m->vram[0x1B00] = 0xD0;             // gbkernel.asm's vdp_init: all 0 but this
    static const uint8_t R[8] = {0x02, 0xE0, 0x06, 0xFF, 0x03, 0x36, 0x07, 0x01};
    memcpy(m->reg, R, sizeof R);
    memset(m->pending, 0xFF, sizeof m->pending);
    m->start_t = MIRROR_START_T;
}

static void l_end_vblank(list_t *l) {
    if (!l->vblank) return;
    l->b[l->n++] = 0;
    l->t += END_VB_T;
    l->vblank = false;
}

// how many bytes a run can carry now, the whole list ending by limit (0: none)
static int room_to(const list_t *l, int32_t limit) {
    int32_t left;
    if (l->vblank) {
        left = BLANK_LIMIT - (int32_t)l->t - RUN_T - END_VB_T;
        return left < VB_BYTE_T ? 0 : left / VB_BYTE_T;
    }
    left = limit - (int32_t)l->t - RUN_T - END_T;
    return left < ACT_BYTE_T ? 0 : left / ACT_BYTE_T;
}

static int room(const list_t *l) { return room_to(l, LIST_LIMIT); }

static void l_run(list_t *l, mirror_t *m, const view_t *v, uint32_t a, uint32_t n) {
    l->b[l->n++] = 1;
    l->b[l->n++] = (uint8_t)a;
    l->b[l->n++] = (uint8_t)((a >> 8 & 0x3F) | 0x40);
    l->b[l->n++] = (uint8_t)n;
    uint8_t *d = l->b + l->n;
    if (!v->sat) memcpy(d, v->vram + a, n);
    else for (uint32_t i = 0; i < n; i++) d[i] = vb(v, a + i);
    memcpy(m->vram + a, d, n);          // so it will be, once the list has run
    l->n += n;
    l->t += RUN_T + n * (l->vblank ? VB_BYTE_T : ACT_BYTE_T);
    l->bytes += n;
}

// a run of what the console should hold already, sent again (mirror.h, 5)
static void l_resend(list_t *l, const mirror_t *m, uint32_t a, uint32_t n) {
    l->b[l->n++] = 1;
    l->b[l->n++] = (uint8_t)a;
    l->b[l->n++] = (uint8_t)((a >> 8 & 0x3F) | 0x40);
    l->b[l->n++] = (uint8_t)n;
    memcpy(l->b + l->n, m->vram + a, n);
    l->n += n;
    l->t += RUN_T + n * (l->vblank ? VB_BYTE_T : ACT_BYTE_T);
}

// The bytes in [a0, a1) that differ, as runs, while the list has time;
// false when it has run out. A run takes a few right bytes in its way
// rather than pay for a new run.
static bool send(list_t *l, mirror_t *m, const view_t *v, uint32_t a0, uint32_t a1) {
    uint32_t a = a0;
    bool ok = true;
    while (a < a1) {
        const uint32_t blk = a >> 6;
        if (!is_pending(m, blk)) {
            a = (blk + 1) << 6;
            continue;
        }
        if (vb(v, a) == m->vram[a]) {
            a++;
            continue;
        }
        const uint32_t gap = l->vblank ? 4 : 3;
        uint32_t end = a + 1, p = a + 1;
        while (p < a1 && p - a < 255) {
            if (vb(v, p) != m->vram[p]) end = ++p;
            else if (++p - end > gap) break;
        }
        uint32_t n = end - a;
        int fit = room(l);
        if (!fit && l->vblank) {
            l_end_vblank(l);
            fit = room(l);
        }
        if (!fit) {
            ok = false;
            break;
        }
        if (n > (uint32_t)fit) n = (uint32_t)fit;
        l_run(l, m, v, a, n);
        a += n;
    }
    // the blocks gone through that now match are done
    const uint32_t last = (a < a1 ? a : a1 - 1) >> 6;
    for (uint32_t blk = a0 >> 6; blk <= last && blk < 256; blk++)
        if (is_pending(m, blk) && !memcmp(vblock(v, blk), m->vram + blk * 64, 64)) clear_pending(m, blk);
    return ok;
}

// where table r (2-6) is for the registers g, and its size (0: not used)
static void table(const uint8_t g[8], int r, uint32_t *base, uint32_t *size) {
    const bool text = g[1] & 0x10, multi = g[1] & 0x08, g2 = g[0] & 0x02;
    *base = 0;
    *size = 0;
    switch (r) {
    case 2: *base = (uint32_t)(g[2] & 0x0F) << 10; *size = text ? 960 : 768; break;
    case 3:
        if (g2) *base = (uint32_t)(g[3] & 0x80) << 6, *size = 0x1800;
        else if (!text && !multi) *base = (uint32_t)g[3] << 6, *size = 32;
        break;
    case 4:
        if (g2) *base = (uint32_t)(g[4] & 0x04) << 11, *size = 0x1800;
        else *base = (uint32_t)(g[4] & 7) << 11, *size = 0x800;
        break;
    case 5: *base = (uint32_t)(g[5] & 0x7F) << 7; *size = text ? 0 : 128; break;
    case 6: *base = (uint32_t)(g[6] & 7) << 11; *size = text ? 0 : 0x800; break;
    default: break;
    }
}

static bool region_pending(const mirror_t *m, uint32_t base, uint32_t size) {
    for (uint32_t blk = base >> 6; blk < (base + size + 63) >> 6 && blk < 256; blk++)
        if (is_pending(m, blk)) return true;
    return false;
}

// ---- more than 4 sprites on a line: turns (mirror.h) ------------------------------------
static inline int top_of(uint8_t y) { return y > 0xE0 ? y - 255 : y + 1; }   // drawn from the line after its Y

// the first sprite with a colour the console leaves out of the n in sat
// (h lines high) with the table turned round to start at sprite turn; n:
// none. Every sprite takes its place on a line, colour 0 too, as on the chip.
static int first_left_out(const uint8_t *sat, int n, int h, int turn) {
    uint8_t cnt[192];
    memset(cnt, 0, sizeof cnt);
    for (int k = 0; k < n; k++) {
        const int i = (turn + k) % n;
        const int y = top_of(sat[4 * i]);
        bool out = false;
        for (int line = y < 0 ? 0 : y; line < y + h && line < 192; line++) {
            if (cnt[line] < 4) cnt[line]++;
            else out = true;
        }
        if (out && (sat[4 * i + 3] & 15)) return i;
    }
    return n;
}

// two sprites drawn at the same place (one over the other, for more colours)
static bool same_place(const uint8_t *sat, int a, int b) {
    const uint8_t *p = sat + 4 * a, *q = sat + 4 * b;
    return p[0] == q[0] && p[1] == q[1] && (p[3] & 0x80) == (q[3] & 0x80);
}

// the same sprite a list later: its pattern and colour, within 8 pixels of where it was
static bool same_sprite(const uint8_t *a, const uint8_t *b) {
    const uint8_t dy8 = (uint8_t)(a[0] - b[0]);
    const int dy = dy8 < 128 ? dy8 : 256 - dy8;
    const int dx = a[1] > b[1] ? a[1] - b[1] : b[1] - a[1];
    return a[2] == b[2] && (a[3] & 15) == (b[3] & 15) && dy <= 8 && dx <= 8;
}

// Is a sprite with a colour kept off a line (mirror.h)? The table in the
// program's own order leaves one out, it left the same one out the list
// before, and the program hasn't changed its table's order for
// MIRROR_TURN_CALM lists. Once a list, with the table as it is (n 0 for no
// sprites drawn). *first: the first with a colour left out (n: none).
static bool kept_out(mirror_t *m, const uint8_t *sat, int n, int h, int *first) {
    uint8_t left[32][4];
    int nleft = 0;
    uint8_t cnt[192];
    memset(cnt, 0, sizeof cnt);
    for (int i = 0; i < n; i++) {
        const int y = top_of(sat[4 * i]);
        bool out = false;
        for (int line = y < 0 ? 0 : y; line < y + h && line < 192; line++) {
            if (cnt[line] < 4) cnt[line]++;
            else out = true;
        }
        if (out && (sat[4 * i + 3] & 15)) memcpy(left[nleft++], sat + 4 * i, 4);
        if (out && (sat[4 * i + 3] & 15) && nleft == 1) *first = i;
    }
    if (!nleft) *first = n;
    // sprites with a colour at another place in the table than the list
    // before: the program changes its order, flickering its sprites itself
    uint32_t pats[8] = {0};                     // (the patterns the table had: most sprites need no search)
    for (int k = 0; k < m->nsat_prev; k++) pats[m->sat_prev[k][2] >> 5] |= 1u << (m->sat_prev[k][2] & 31);
    int moved = 0;
    for (int i = 0; i < n && i < m->nsat_prev && moved < 2; i++) {
        const uint8_t *s = sat + 4 * i;
        if (!(s[3] & 15) || !(pats[s[2] >> 5] >> (s[2] & 31) & 1) || same_sprite(s, m->sat_prev[i])) continue;
        for (int k = 0; k < m->nsat_prev; k++)
            if (k != i && same_sprite(s, m->sat_prev[k])) {
                moved++;
                break;
            }
    }
    if (moved >= 2) m->calm = 0;
    else if (m->calm < 0xFFFF) m->calm++;
    bool again = false;
    for (int i = 0; i < nleft && !again; i++)
        for (int k = 0; k < m->nleft_prev && !again; k++) again = same_sprite(left[i], m->left_prev[k]);
    memcpy(m->left_prev, left, (size_t)nleft * 4);
    m->nleft_prev = (uint8_t)nleft;
    memcpy(m->sat_prev, sat, (size_t)n * 4);
    m->nsat_prev = (uint8_t)n;
    return again && m->calm > MIRROR_TURN_CALM;
}

// The sprite this list's table starts at (0: the table as it is). Turn 0
// is the table's own order; each turn after it starts at the first sprite
// with a colour the one before left out (moved back over sprites at its
// place), until that comes round to a start the round has had, or a turn
// leaves none out, and the round begins again. Worked out from the table
// as it is now, so sprites that move between lists are followed. first:
// the first with a colour that turn 0 leaves out.
static int pick_turn(mirror_t *m, const uint8_t *sat, int n, int h, int first) {
    if (first == n) {                   // none with a colour left out
        m->turn_step = 0;
        return 0;
    }
    uint32_t been = 1;
    int turn = 0;
    for (int step = 0; step < m->turn_step; step++) {
        int next = first;
        for (int k = 0; k < n - 1 && next != turn && same_place(sat, (next + n - 1) % n, next); k++) next = (next + n - 1) % n;
        if (next == turn) next = first;
        if (first == n || (been >> next & 1)) {   // the round is done
            m->turn_step = 1;
            return 0;
        }
        been |= 1u << next;
        turn = next;
        first = first_left_out(sat, n, h, turn);
    }
    m->turn_step++;
    return turn;
}

// the sprite table the console gets this list, into v
static void turns(mirror_t *m, const tms_t *t, view_t *v) {
    const uint8_t r1 = t->reg[1];
    const uint32_t base = (uint32_t)(t->reg[5] & 0x7F) << 7;
    const uint8_t *sat = t->vram + base;
    const int h = ((r1 & 2) ? 16 : 8) << (r1 & 1);
    const bool shown = (r1 & 0x40) && !(r1 & 0x10);     // (blanked, or text mode: no sprites)
    int n = 0;
    if (shown)
        while (n < 32 && sat[4 * n] != 0xD0) n++;
    int first = 0;  // kept_out() sets it; 0 keeps -Wmaybe-uninitialized quiet
    const bool kept = kept_out(m, sat, n, h, &first);
    if (!shown) {
        m->turn_step = 0;
        return;
    }
    m->pending[base >> 11] |= 3u << (base >> 6 & 31);   // its two blocks are looked at every list
    if (!kept) {
        m->turn_step = 0;
        return;
    }
    const int turn = pick_turn(m, sat, n, h, first);
    if (!turn) return;
    for (int k = 0; k < n; k++) memcpy(m->sat + 4 * k, sat + 4 * ((turn + k) % n), 4);
    memcpy(m->sat + 4 * n, sat + 4 * n, (size_t)(128 - 4 * n));
    m->sat_on = true;
    m->sat_base = (uint16_t)base;
    v->sat = m->sat;
    v->sat_base = base;
    m->turned++;
}

size_t mirror_frame(mirror_t *m, tms_t *t, const uint8_t *psg, int npsg, uint8_t list[MIRROR_LIST_MAX]) {
    list_t l = {list, 0, m->start_t, 0, true};
    if (npsg > 0) {
        l.b[l.n++] = 2;
        l.b[l.n++] = (uint8_t)npsg;
        memcpy(l.b + l.n, psg, (size_t)npsg);
        l.n += (size_t)npsg;
        l.t += PSG_T + PSG_BYTE_T * (uint32_t)npsg;
    }

    // what changed, and how much of it there is
    uint32_t dirty[8] = {0};
    tms_take_dirty(t, dirty);
    uint32_t backlog = 0;
    for (int i = 0; i < 8; i++) m->pending[i] |= dirty[i];
    view_t v = {t->vram, NULL, 0};
    if (m->sat_on) m->pending[m->sat_base >> 11] |= 3u << (m->sat_base >> 6 & 31);   // the last list's turned table: put back if it's not wanted now
    m->sat_on = false;
    if (m->sprite_turns) {
        turns(m, t, &v);
    } else {                            // switched on again, it starts from nothing
        m->turn_step = 0;
        m->nleft_prev = m->nsat_prev = 0;
        m->calm = 0;
    }
    for (uint32_t blk = 0; blk < 256; blk++) {
        if (!is_pending(m, blk)) continue;
        const uint8_t *w = vblock(&v, blk), *c = m->vram + blk * 64;
        uint32_t d = 0;
        for (int i = 0; i < 64; i++) d += w[i] != c[i];
        if (!d) clear_pending(m, blk);
        backlog += d;
    }

    // the registers the console should have
    const uint8_t *r = t->reg;
    uint8_t want[8] = {(uint8_t)(r[0] & 0x02), (uint8_t)((r[1] & 0x5B) | 0xA0), (uint8_t)(r[2] & 0x0F), r[3],
                       (uint8_t)(r[4] & 0x07), (uint8_t)(r[5] & 0x7F), (uint8_t)(r[6] & 0x07), r[7]};
    const bool on = r[1] & 0x40;
    if (!on || t->blanked) m->was_off = true;
    t->blanked = false;
    bool hold = false;
    if (!on) {
        m->held = 0;
    } else if (m->was_off) {
        if (backlog > CATCH_UP && m->held < MIRROR_HOLD_FRAMES) {
            hold = true;                // the screen stays off until the console has the picture
            m->held++;
        } else {
            m->was_off = false;
            m->held = 0;
        }
    }
    if (hold) want[1] &= (uint8_t)~0x40;
    for (int k = 2; k <= 6; k++) {      // a table that moves waits for its new place to arrive
        if (want[k] == m->reg[k] || hold || !(want[1] & 0x40)) {
            m->reg_wait[k] = 0;
            continue;
        }
        uint32_t base, size;
        table(want, k, &base, &size);
        if (size && region_pending(m, base, size) && m->reg_wait[k] < REG_WAIT) {
            m->reg_wait[k]++;
            want[k] = m->reg[k];
        } else {
            m->reg_wait[k] = 0;
        }
    }
    uint8_t sent = 0;
    for (int k = 0; k < 8; k++) {
        if (want[k] == m->reg[k]) continue;
        l.b[l.n++] = 3;
        l.b[l.n++] = want[k];
        l.b[l.n++] = (uint8_t)(0x80 | k);
        l.t += REG_T;
        m->reg[k] = want[k];
        sent |= (uint8_t)(1 << k);
    }
    // and one register again, in turn: one the console read wrong is put right
    const int rr = m->refresh_reg;
    m->refresh_reg = (uint8_t)((rr + 1) & 7);
    if (!(sent >> rr & 1)) {
        l.b[l.n++] = 3;
        l.b[l.n++] = m->reg[rr];
        l.b[l.n++] = (uint8_t)(0x80 | rr);
        l.t += REG_T;
    }

    // video RAM, most visible first: the sprite attributes and the names, then
    // the tables the picture is drawn from, then the rest
    uint8_t g[8];
    memcpy(g, r, 8);
    static const int ORDER[5] = {5, 2, 4, 3, 6};
    uint8_t seen[256 / 8] = {0};
    bool ok = true;
    for (int i = 0; i < 5 && ok; i++) {
        uint32_t base, size;
        table(g, ORDER[i], &base, &size);
        if (!size) continue;
        ok = send(&l, m, &v, base, base + size);
        // only the blocks the table fills: the rest of a block it shares (a
        // Graphics I colour table is half of one) goes with the rest below
        for (uint32_t blk = (base + 63) >> 6; blk < (base + size) >> 6 && blk < 256; blk++) seen[blk >> 3] |= (uint8_t)(1 << (blk & 7));
    }
    for (uint32_t k = 0; k < 256 && ok; k++) {
        const uint32_t blk = (m->cursor + k) & 255;
        if (seen[blk >> 3] >> (blk & 7) & 1 || !is_pending(m, blk)) continue;
        ok = send(&l, m, &v, blk * 64, blk * 64 + 64);
        if (!ok) m->cursor = blk;
    }

    // With everything sent and room to spare, a slice of what the console
    // should hold already, sent again, from where the last slice ended: a
    // byte it read wrong off the cart's bus lasts about half a second (the
    // console can't be asked what it has). Only in the first half of the
    // frame, so a list that was long already stays as long as it was.
    m->resent = 0;
    for (uint32_t left = MIRROR_REFRESH_BYTES; ok && left;) {
        const uint32_t a = m->refresh;
        uint32_t n = left < 255 ? left : 255;
        if (n > 0x4000 - a) n = 0x4000 - a;
        int fit = room_to(&l, REFRESH_T);
        if (!fit && l.vblank) {
            l_end_vblank(&l);
            fit = room_to(&l, REFRESH_T);
        }
        if (!fit) break;
        if (n > (uint32_t)fit) n = (uint32_t)fit;
        l_resend(&l, m, a, n);
        m->resent += n;
        m->refresh = (uint16_t)((a + n) & 0x3FFF);
        left -= n;
    }

    l_end_vblank(&l);
    l.b[l.n++] = 0;
    l.t += END_T;

    backlog = 0;                        // what is still to go
    for (uint32_t blk = 0; blk < 256; blk++) {
        if (!is_pending(m, blk)) continue;
        const uint8_t *w = vblock(&v, blk), *c = m->vram + blk * 64;
        for (int i = 0; i < 64; i++) backlog += w[i] != c[i];
    }
    m->bytes = l.bytes;
    m->cost = l.t;
    m->backlog = backlog;
    if (l.t > m->max_cost) m->max_cost = l.t;
    if (m->backlog > m->max_backlog) m->max_backlog = m->backlog;
    if (m->backlog) m->frames_behind++;
    return l.n;
}
