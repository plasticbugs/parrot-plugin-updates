// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// tms.c -- the emulated machine's TMS9918A, as its program sees it (tms.h).
#include "tms.h"

#include <string.h>

void tms_reset(tms_t *t) {
    memset(t, 0, sizeof *t);
    memset(t->dirty, 0xFF, sizeof t->dirty);      // the console's copy isn't known yet: all of it
    t->fifth = 31;
    t->spr_stale = true;
}

static inline void mark(tms_t *t, uint16_t a) { t->dirty[a >> 11] |= 1u << (a >> 6 & 31); }

// the lines the beam has passed, worked out before something they saw changes
static inline void catch_up(tms_t *t) {
    if (t->beam) tms_lines(t, t->beam(t->beam_ctx));
}

static inline void write_byte(tms_t *t, uint8_t v) {
    const uint16_t a = t->addr;
    t->second = false;
    t->vram[a] = v;
    mark(t, a);
    t->ahead = v;                               // (the TMS9918A's read-ahead takes what's written)
    t->addr = (a + 1) & 0x3FFF;
}

// with the beam: a byte of the sprite table or the sprites' patterns that
// changes is a change the lines before it didn't see
static void __attribute__((noinline)) write_watched(tms_t *t, uint8_t v) {
    const uint16_t a = t->addr;
    if (t->vram[a] != v) {
        const bool sat = ((a - ((t->reg[5] & 0x7Fu) << 7)) & 0x3FFF) < 128;
        if (sat || (a >> 11) == (t->reg[6] & 7u)) {
            catch_up(t);
            if (sat && !(a & 3)) t->spr_stale = true;   // a Y: which lines the sprite is on
        }
    }
    write_byte(t, v);
}

void tms_write_data(tms_t *t, uint8_t v) {
    if (t->beam) {
        write_watched(t, v);
        return;
    }
    write_byte(t, v);
}

uint8_t tms_read_data(tms_t *t) {
    t->second = false;
    const uint8_t r = t->ahead;
    t->ahead = t->vram[t->addr];
    t->addr = (t->addr + 1) & 0x3FFF;
    return r;
}

void tms_write_ctrl(tms_t *t, uint8_t v) {
    if (!t->second) {
        t->latch = v;
        t->second = true;
        t->addr = (t->addr & 0x3F00) | v;      // the TMS99x8 takes the low byte at once
        return;
    }
    t->second = false;
    if (v & 0x80) {                             // a register: 3 bits of its number on the TMS9918A
        static const uint8_t MASK[8] = {0x03, 0xFB, 0x0F, 0xFF, 0x07, 0x7F, 0x07, 0xFF};
        const int r = v & 7;
        const uint8_t val = t->latch & MASK[r];
        if ((r == 1 || r == 5 || r == 6) && val != t->reg[r]) {   // what the sprites look like from here on
            catch_up(t);
            if (r != 6) t->spr_stale = true;
        }
        t->reg[r] = val;
        t->reg_writes++;
        if (r == 1 && !(t->latch & 0x40)) t->blanked = true;
        return;
    }
    t->addr = (uint16_t)((v & 0x3F) << 8 | t->latch);
    if (!(v & 0x40)) {                          // set up for reading: the first byte read ahead
        t->ahead = t->vram[t->addr];
        t->addr = (t->addr + 1) & 0x3FFF;
    }
}

uint8_t tms_read_status(tms_t *t) {
    catch_up(t);
    t->second = false;
    const uint8_t r = t->status;
    t->status = t->fifth;                       // F, 5S and C clear, and the last line's number (tms9928a.cpp's register_read)
    return r;
}

void tms_take_dirty(tms_t *t, uint32_t out[8]) {
    for (int i = 0; i < 8; i++) {
        out[i] |= t->dirty[i];
        t->dirty[i] = 0;
    }
}

// a sprite's pixels on one of its rows, as 32 bits from its left (bit 31)
static uint32_t sprite_row(const tms_t *t, const uint8_t *s, int row, bool big, bool mag) {
    const uint16_t spt = (uint16_t)((t->reg[6] & 7) << 11);
    if (mag) row >>= 1;
    uint32_t bits;
    if (big) {
        const uint16_t base = (uint16_t)(spt + (s[2] & 0xFC) * 8);
        bits = (uint32_t)t->vram[(base + row) & 0x3FFF] << 8 | t->vram[(base + 16 + row) & 0x3FFF];
        bits <<= 16;
    } else {
        bits = (uint32_t)t->vram[(spt + s[2] * 8 + row) & 0x3FFF] << 24;
    }
    if (mag) {                                  // each pixel twice
        uint32_t m = 0;
        for (int i = 0; i < 16; i++)
            if (bits & 0x80000000u >> i) m |= 0xC0000000u >> (2 * i);
        bits = m;
    }
    return bits;
}

// which sprites are on each line: the first four, the fifth, and the end mark
static void find_sprites(tms_t *t) {
    memset(t->spr_cnt, 0, sizeof t->spr_cnt);
    memset(t->spr_five, 0xFF, sizeof t->spr_five);
    const uint8_t r1 = t->reg[1];
    const int h = ((r1 & 2) ? 16 : 8) << (r1 & 1);
    const uint8_t *sat = &t->vram[(t->reg[5] & 0x7F) << 7];
    t->spr_end = 31;
    for (int i = 0; i < 32; i++) {
        const uint8_t sy = sat[4 * i];
        if (sy == 0xD0) {
            t->spr_end = (uint8_t)i;
            break;
        }
        const int y = sy > 0xE0 ? sy - 255 : sy + 1;    // drawn from the line after its Y
        for (int line = y < 0 ? 0 : y; line < y + h && line < 192; line++) {
            const uint8_t c = t->spr_cnt[line];
            if (c < 4) t->spr_on[line][c] = (uint8_t)i;
            else if (c == 4) t->spr_five[line] = (uint8_t)i;
            if (c < 5) t->spr_cnt[line] = (uint8_t)(c + 1);
        }
    }
    t->spr_stale = false;
}

// two of the first four sprites on line y with a pixel at the same place on the screen
static bool collides(const tms_t *t, int y) {
    const uint8_t r1 = t->reg[1];
    const bool big = r1 & 2, mag = r1 & 1;
    const uint8_t *sat = &t->vram[(t->reg[5] & 0x7F) << 7];
    const int n = t->spr_cnt[y] < 4 ? t->spr_cnt[y] : 4;
    int x[4];
    uint32_t m[4];
    for (int k = 0; k < n; k++) {
        const uint8_t *s = sat + 4 * t->spr_on[y][k];
        const int top = s[0] > 0xE0 ? s[0] - 255 : s[0] + 1;
        x[k] = s[1] - (s[3] & 0x80 ? 32 : 0);
        m[k] = sprite_row(t, s, y - top, big, mag);
        if (x[k] <= -32) m[k] = 0;                            // off the left: no collisions there
        else if (x[k] < 0) m[k] &= 0xFFFFFFFFu >> -x[k];
        if (x[k] > 224) m[k] &= ~(0xFFFFFFFFu >> (256 - x[k]));   // nor off the right
    }
    for (int a = 0; a < n; a++)
        for (int b = a + 1; b < n; b++) {
            const int d = x[b] - x[a];
            if (d >= 32 || d <= -32 || !m[a] || !m[b]) continue;
            if (d >= 0 ? (m[a] << d & m[b]) != 0 : (m[b] << -d & m[a]) != 0) return true;
        }
    return false;
}

void tms_lines(tms_t *t, int n) {
    if (n > 192) n = 192;
    if (n <= t->line) return;
    const uint8_t r1 = t->reg[1];
    if (r1 & 0x40) {                            // (the screen off: the lines go by, and nothing changes)
        if (r1 & 0x10) {
            t->fifth = 31;                      // text mode: no sprites
        } else {
            if (t->spr_stale || !t->beam) find_sprites(t);   // (without the beam, writes aren't watched)
            // Only a line with 2 sprites or more can set C, and only one with
            // 5 can set 5S; the others just put the end mark's number in the
            // status while 5S is clear, so the last line's number goes in after.
            uint8_t st = t->status;
            for (int y = t->line; y < n; y++) {
                const uint8_t c = t->spr_cnt[y];
                if (c < 2) continue;
                if (!(st & 0x20) && collides(t, y)) st |= 0x20;
                if (c == 5 && !(st & 0xC0))     // a fifth sprite sets 5S only while F is clear, and then its number stays
                    st = (uint8_t)((st & 0xE0) | 0x40 | t->spr_five[y]);
                if ((st & 0x20) && (st & 0xC0)) break;   // nothing more for the lines after to change but the number
            }
            const uint8_t five = t->spr_five[n - 1];
            t->fifth = five != 0xFF ? five : t->spr_end;
            if (!(st & 0x40)) st = (uint8_t)((st & 0xE0) | t->fifth);
            t->status = st;
        }
    }
    t->line = (uint8_t)n;
}

void tms_vblank(tms_t *t) {
    tms_lines(t, 192);
    t->status |= 0x80;                          // F, at the start of line 193
    t->line = 0;
}
