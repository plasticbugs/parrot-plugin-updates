// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// test.c -- lib/tms9918's smoke test, run by lib/test.sh. No ROM:
//
//   ports     the address, the read-ahead, register masks, the control
//             pair reset by a status read, INT
//   status    crafted sprite tables give the right F, 5S, C and fifth
//             sprite number; then random tables against a model of MAME
//             0.288's tms9928a.cpp, which works the status out line by line
//   mirror    random video RAM and register traffic through tms.c, each
//             frame's list checked by gbkernel.asm's rules and costs and
//             run on a model of the console's video RAM and registers:
//             the mirror's copy must be the console's every frame, the
//             console the machine's whenever the backlog is 0, and both
//             the same once the traffic stops; the screen held off while a
//             picture arrives, and a moved table waited for
//   heal      the same with bytes the console reads wrong (data bytes and
//             register values): with no new traffic every one is put right
//             within 32 lists of the backlog going, the registers within 8
//   turns     more than 4 sprites on a line with m.sprite_turns: each list
//             draws 4 on the line, every sprite within a round, the others
//             always, sprites at one place kept together and in order, the
//             machine's table and status as they were; 4 or fewer, or the
//             switch off, and the console has the machine's table; and the
//             traffic run again with it on
//   lines     the status with the beam (t.beam): sprites moved and the
//             status read mid-picture, made by hand, then random changes at
//             random lines through the ports against tms9928a.cpp's
//             update_line run a line at a time
//
// From the kit's folder (lib/test.sh builds it the same way):
//   cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -I lib
//       lib/tms9918/test.c lib/tms9918/tms.c lib/tms9918/mirror.c -o /tmp/tms-test
//   (one command, on two lines here)
//   /tmp/tms-test                  # 4,000 frames of traffic each way, seed 1
//   /tmp/tms-test 100000 7         # 100,000 frames, seed 7
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tms9918/mirror.h"
#include "tms9918/tms.h"

static int fails;
#define CHECK(c, ...)                                       \
    do {                                                    \
        if (!(c)) {                                         \
            printf("lib/tms9918: FAIL line %d: ", __LINE__); \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
            if (++fails > 20) exit(1);                      \
        }                                                   \
    } while (0)

static uint32_t rng = 1;
static uint32_t rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
static uint32_t below(uint32_t n) { return rnd() % n; }

static tms_t t;
static void out_ctrl(uint8_t v) { tms_write_ctrl(&t, v); }
static void set_write(uint16_t a) { out_ctrl((uint8_t)a); out_ctrl((uint8_t)(0x40 | (a >> 8 & 0x3F))); }
static void set_read(uint16_t a) { out_ctrl((uint8_t)a); out_ctrl((uint8_t)(a >> 8 & 0x3F)); }
static void set_reg(int r, uint8_t v) { out_ctrl(v); out_ctrl((uint8_t)(0x80 | r)); }

// ---- the ports --------------------------------------------------------------------------
static void test_ports(void) {
    tms_reset(&t);
    for (int i = 0; i < 8; i++) CHECK(t.dirty[i] == 0xFFFFFFFFu, "reset marks all of video RAM");
    set_write(0x3FFE);
    tms_write_data(&t, 0x11);
    tms_write_data(&t, 0x22);
    tms_write_data(&t, 0x33);                   // wraps to 0
    CHECK(t.vram[0x3FFE] == 0x11 && t.vram[0x3FFF] == 0x22 && t.vram[0] == 0x33, "writes and the wrap");
    set_read(0x3FFE);                           // the first byte is read ahead at once
    t.vram[0x3FFE] = 0x44;                      // (too late: it was read ahead)
    CHECK(tms_read_data(&t) == 0x11, "read-ahead");
    CHECK(tms_read_data(&t) == 0x22, "read-ahead, second");
    CHECK(tms_read_data(&t) == 0x33, "read wraps");
    set_write(0x1000);
    tms_write_data(&t, 0x55);
    CHECK(tms_read_data(&t) == 0x55, "a write leaves its byte in the read-ahead");
    // register masks, 3 bits of the number
    static const uint8_t MASK[8] = {0x03, 0xFB, 0x0F, 0xFF, 0x07, 0x7F, 0x07, 0xFF};
    for (int r = 0; r < 8; r++) {
        out_ctrl(0xFF);
        out_ctrl((uint8_t)(0x80 | 0x08 | r));
        CHECK(t.reg[r] == MASK[r], "register %d's mask: %02X", r, t.reg[r]);
    }
    // a status read between the two control bytes starts the pair again
    set_reg(1, 0x40);
    out_ctrl(0x12);
    (void)tms_read_status(&t);
    out_ctrl(0x42);
    out_ctrl(0x81);
    CHECK(t.reg[1] == 0x42, "a status read resets the control pair: R1 %02X", t.reg[1]);
    // the first byte of a pair goes to the address's low byte at once
    set_write(0x2345);
    out_ctrl(0x67);
    tms_write_data(&t, 0x99);                   // (a data access resets the pair too)
    CHECK(t.vram[0x2367] == 0x99, "the low byte taken at once");
    // the screen turned off is noted for the mirror
    t.blanked = false;
    set_reg(1, 0x00);
    CHECK(t.blanked, "R1 written with the screen off");
    // INT: F and R1's bit 5
    tms_reset(&t);
    tms_vblank(&t);
    CHECK(!tms_irq(&t), "no INT with R1's interrupt bit off");
    set_reg(1, 0x20);
    CHECK(tms_irq(&t), "INT as the interrupt bit turns on with F set (an NMI's edge on a ColecoVision)");
    CHECK(tms_read_status(&t) & 0x80, "F read");
    CHECK(!tms_irq(&t), "INT gone once F is read");
    CHECK(!(tms_read_status(&t) & 0x80), "F cleared by the read");
    tms_vblank(&t);
    CHECK(tms_irq(&t), "INT at the next vblank");
}

// ---- the status: crafted tables ---------------------------------------------------------
static void scene(uint8_t r1) {
    tms_reset(&t);
    set_reg(0, 0x00);
    set_reg(1, r1);
    set_reg(5, 0x36);                           // sprite attributes at $1B00
    set_reg(6, 0x07);                           // sprite patterns at $3800
    memset(t.vram + 0x1B00, 0xC0, 128);         // every sprite below the screen
    memset(t.vram + 0x3800, 0x00, 0x800);
}
static void sprite(int n, int y, int x, int name, int colour) {
    uint8_t *s = t.vram + 0x1B00 + 4 * n;
    s[0] = (uint8_t)y;
    s[1] = (uint8_t)x;
    s[2] = (uint8_t)name;
    s[3] = (uint8_t)colour;
    t.spr_stale = true;                         // (written straight into video RAM, not through the ports)
}
static uint8_t status_now(void) {
    t.status = 0;
    tms_vblank(&t);
    return t.status;
}

static void test_status(void) {
    // five 8x8 sprites on line 50, far apart: 5S with the fifth's number
    scene(0x40);
    memset(t.vram + 0x3800 + 8, 0xFF, 8);       // pattern 1 solid
    for (int i = 0; i < 5; i++) sprite(i, 49, 40 * i, 1, 15);
    CHECK(status_now() == (0x80 | 0x40 | 4), "five on a line: %02X", t.status);
    // the fifth on another line: no 5S, and the number is the last sprite looked at
    sprite(4, 100, 0, 1, 15);
    sprite(5, 0xD0, 0, 0, 0);
    CHECK(status_now() == (0x80 | 5), "four on a line, $D0 at 5: %02X", t.status);
    sprite(5, 0xC0, 0, 0, 0);
    CHECK(status_now() == (0x80 | 31), "no $D0: number 31: %02X", t.status);
    // $D0 before the fifth: it doesn't count
    sprite(4, 49, 200, 1, 15);
    sprite(3, 0xD0, 0, 0, 0);
    CHECK(status_now() == (0x80 | 3), "$D0 at 3 hides the rest: %02X", t.status);
    // the first line with five wins: sprites 0-4 on line 120, then 5-9 on line 60
    scene(0x40);
    memset(t.vram + 0x3800 + 8, 0xFF, 8);
    for (int i = 0; i < 5; i++) sprite(i, 119, 40 * i, 1, 15);
    for (int i = 5; i < 10; i++) sprite(i, 59, 40 * (i - 5), 1, 15);
    CHECK(status_now() == (0x80 | 0x40 | 9), "the top line's fifth: %02X", t.status);
    // above the top: Y $F8 is line -7, so an 8x8 sprite there shows on line 0
    scene(0x40);
    memset(t.vram + 0x3800 + 8, 0xFF, 8);
    for (int i = 0; i < 5; i++) sprite(i, 0xF8, 40 * i, 1, 15);
    CHECK(status_now() == (0x80 | 0x40 | 4), "five on line 0 from above: %02X", t.status);
    sprite(4, 0xF7, 160, 1, 15);                // line -8: not shown
    CHECK(status_now() == (0x80 | 31), "Y $F7 is off the top: %02X", t.status);

    // collisions: one pixel each, touching or not
    scene(0x40);
    t.vram[0x3800 + 8] = 0x01;                  // pattern 1: its rightmost pixel, row 0
    t.vram[0x3800 + 16] = 0x80;                 // pattern 2: its leftmost
    sprite(0, 99, 100, 1, 15);
    sprite(1, 99, 107, 2, 0);                   // (a transparent sprite collides too)
    CHECK(status_now() == (0x80 | 0x20 | 31), "touching at x 107: %02X", t.status);
    sprite(1, 99, 108, 2, 15);
    CHECK(status_now() == (0x80 | 31), "apart: %02X", t.status);
    sprite(1, 100, 107, 2, 15);                 // a line lower: rows differ
    CHECK(status_now() == (0x80 | 31), "a line apart: %02X", t.status);
    // only the first four on a line are drawn: a fifth over one doesn't collide
    scene(0x40);
    memset(t.vram + 0x3800 + 8, 0xFF, 8);
    for (int i = 0; i < 4; i++) sprite(i, 49, 50 * i, 1, 15);
    sprite(4, 49, 0, 1, 15);                    // over sprite 0, but fifth
    CHECK(status_now() == (0x80 | 0x40 | 4), "the fifth doesn't collide: %02X", t.status);
    // the early clock: X - 32, and nothing off the left collides
    scene(0x40);
    memset(t.vram + 0x3800 + 8, 0xFF, 8);
    sprite(0, 49, 10, 1, 0x8F);                 // pixels -22..-15
    sprite(1, 49, 12, 1, 0x8F);                 // -20..-13: they overlap off the screen only
    CHECK(status_now() == (0x80 | 31), "off the left: %02X", t.status);
    sprite(0, 49, 0, 1, 0x8F);                  // -32: wholly off
    sprite(1, 49, 0, 1, 0x8F);
    CHECK(status_now() == (0x80 | 31), "both at -32: %02X", t.status);
    sprite(1, 49, 28, 1, 0x8F);                 // -4..3 against a sprite at 0..7
    sprite(0, 49, 0, 1, 15);
    CHECK(status_now() == (0x80 | 0x20 | 31), "early clock onto the screen: %02X", t.status);
    // and nothing off the right
    scene(0x40);
    t.vram[0x3800 + 8] = 0x03;                  // offsets 6, 7
    t.vram[0x3800 + 16] = 0x0C;                 // offsets 4, 5
    sprite(0, 49, 250, 1, 15);                  // 256, 257
    sprite(1, 49, 252, 2, 15);                  // 256, 257
    CHECK(status_now() == (0x80 | 31), "off the right: %02X", t.status);
    t.vram[0x3800 + 8] = 0x04;                  // 255
    t.vram[0x3800 + 16] = 0x10;                 // 255
    CHECK(status_now() == (0x80 | 0x20 | 31), "at x 255: %02X", t.status);
    // 16x16 magnified: 32 pixels wide and 32 lines high
    scene(0x43);
    t.vram[0x3800 + 4 * 8 + 16] = 0x01;         // pattern 4's right half, its last pixel: x 30, 31
    t.vram[0x3800 + 8 * 8 + 15] = 0x80;         // pattern 8, row 15 (lines 30, 31): its first pixel
    sprite(0, 9, 0, 4, 15);                     // row 0 on lines 10, 11; pixel at 30, 31
    sprite(1, 9 - 30, 31, 8, 15);               // row 15 on lines 10, 11 (Y -21 + 1 + 30); pixel at 31, 32
    CHECK(status_now() == (0x80 | 0x20 | 31), "16x16 magnified touching: %02X", t.status);
    sprite(1, 9 - 30, 32, 8, 15);
    CHECK(status_now() == (0x80 | 31), "16x16 magnified apart: %02X", t.status);
    // blanked, or text mode: F alone, the number left as it was
    scene(0x00);
    for (int i = 0; i < 5; i++) sprite(i, 49, 40 * i, 1, 15);
    t.status = 7;
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 7), "blanked: %02X", t.status);
    scene(0x50);
    for (int i = 0; i < 5; i++) sprite(i, 49, 40 * i, 1, 15);
    t.status = 7;
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 7), "text mode: %02X", t.status);
    // 5S not yet read: the number stays; a read clears F, 5S and C, not the number
    scene(0x40);
    memset(t.vram + 0x3800 + 8, 0xFF, 8);
    for (int i = 0; i < 5; i++) sprite(i, 49, 40 * i, 1, 15);
    status_now();
    for (int i = 0; i < 5; i++) sprite(i + 5, 59, 40 * i, 1, 15);
    sprite(4, 0xC0, 0, 0, 0);
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 0x40 | 4), "5S unread keeps its number: %02X", t.status);
    // a read leaves the last line's number (MAME's m_FifthSprite): line 191 looked at all 32, no end mark
    CHECK(tms_read_status(&t) == (0x80 | 0x40 | 4) && t.status == 31, "a read leaves the last line's number: %02X", t.status);
}

// ---- the status: random tables against MAME's way -----------------------------------------
// tms9928a.cpp's device_timer, the sprite part, for each of the 192 lines,
// keeping only the status: m_FifthSprite, 5S, C
static uint8_t mame_status(const uint8_t *vram, const uint8_t reg[8], uint8_t status) {
    const uint16_t sat = (uint16_t)((reg[5] & 0x7F) << 7), spt = (uint16_t)((reg[6] & 7) << 11);
    uint8_t fifth_sprite = 0;
    for (int y = 0; y < 192; y++) {
        if ((reg[1] & 0x50) != 0x40) {
            fifth_sprite = 31;
            continue;
        }
        const int size = reg[1] & 2 ? 16 : 8, mag = reg[1] & 1, height = size * (mag + 1);
        uint8_t drawn[32 + 256 + 32] = {0};
        int num = 0;
        int fifth = 0;
        for (int a = 0; a < 128; a += 4) {
            int sy = vram[sat + a];
            fifth_sprite = (uint8_t)(a / 4);
            if (sy == 208) break;
            if (sy > 0xE0) sy -= 256;
            sy++;
            if (sy <= y && y < sy + height) {
                int sx = vram[sat + a + 1];
                const uint8_t code = vram[sat + a + 2], col = vram[sat + a + 3];
                uint16_t pat = (uint16_t)(spt + (size == 16 ? code & ~3 : code) * 8);
                if (++num == 5) {
                    fifth = 1;
                    break;
                }
                pat = (uint16_t)(pat + (mag ? ((y - sy) & 0x1F) >> 1 : (y - sy) & 0x0F));
                uint8_t p = vram[pat & 0x3FFF];
                if (col & 0x80) sx -= 32;
                for (int s = 0; s < size; s += 8) {
                    for (int i = 0; i < 8; p = (uint8_t)(p << 1), i++) {
                        int ci = sx + (mag ? i * 2 : i) + 32;
                        for (int z = 0; z <= mag; ci++, z++)
                            if ((p & 0x80) && ci >= 32 && ci < 32 + 256) {
                                if (drawn[ci]) status |= 0x20;
                                drawn[ci] = 1;
                            }
                    }
                    p = vram[(pat + 16) & 0x3FFF];
                    sx += mag ? 16 : 8;
                }
            }
        }
        if (!(status & 0x40)) {
            status = (uint8_t)((status & 0xE0) | fifth_sprite);
            if (fifth && !(status & 0x80)) status |= 0x40;
        }
    }
    return (uint8_t)(status | 0x80);            // and F, at the line after
}

static void test_status_random(int trials) {
    int five = 0, coll = 0;
    for (int k = 0; k < trials; k++) {
        tms_reset(&t);
        t.reg[1] = (uint8_t)(0x40 | (rnd() & 3) | (below(16) == 0 ? 0x10 : 0));
        if (below(32) == 0) t.reg[1] &= (uint8_t)~0x40;
        t.reg[5] = (uint8_t)(rnd() & 0x7F);
        t.reg[6] = (uint8_t)(rnd() & 7);
        const int used = (int)below(33), crowd = (int)below(120) + 1;   // sprites in play, over this many lines
        uint8_t *sat = t.vram + ((t.reg[5] & 0x7F) << 7);
        for (int i = 0; i < 32; i++) {
            uint8_t *s = sat + 4 * i;
            s[0] = (uint8_t)(i >= used ? (i == used && below(2) ? 0xD0 : 0xC0) : below(8) ? 60 + below(crowd) : rnd());
            if (i < used && s[0] == 0xD0 && below(4)) s[0] = 0xD1;
            s[1] = (uint8_t)(below(8) ? 100 + below(48) : rnd());
            s[2] = (uint8_t)rnd();
            s[3] = (uint8_t)(rnd() & 0x8F);
        }
        uint8_t *spt = t.vram + ((t.reg[6] & 7) << 11);
        for (int i = 0; i < 0x800; i++) spt[i] = (uint8_t)(below(3) ? 0 : rnd() & rnd());
        const uint8_t before = (uint8_t)(below(4) ? 0 : (rnd() & 0x7F));   // F read before (README.md: when it isn't)
        const uint8_t want = mame_status(t.vram, t.reg, before);
        t.status = before;
        tms_vblank(&t);
        CHECK(t.status == want, "random sprites %d: tms.c %02X, MAME's way %02X (R1 %02X, before %02X)", k, t.status, want,
              t.reg[1], before);
        five += (want & 0x40) != 0;
        coll += (want & 0x20) != 0;
    }
    printf("lib/tms9918: %d random sprite tables, the status as MAME works it out (%d with 5S, %d with C)\n", trials, five,
           coll);
}

// ---- the console: a list as the frame kernel runs it --------------------------------------
static uint8_t con_vram[0x4000], con_reg[8];
static uint32_t hit_odds;                       // 1 in this many bytes reaches the console wrong (0: none)
static bool lenient;                            // bytes went wrong: the console may differ from the mirror's copy
static uint32_t hits;

static uint8_t arrive(uint8_t v) {
    if (!hit_odds || below(hit_odds)) return v;
    hits++;
    return (uint8_t)(v ^ (1 + below(255)));
}

// false if the list breaks a rule; its costs by gbkernel.asm's header
static bool play(const uint8_t *b, size_t n, uint32_t start, uint32_t *blank_t, uint32_t *all_t) {
    size_t i = 0;
    int part = 0;
    uint32_t c = start;
    while (i < n) {
        const uint8_t op = b[i++];
        if (op == 0) {
            c += part == 0 ? 54 : 52;
            if (part == 0) *blank_t = c;
            if (++part == 2) {
                *all_t = c;
                return i == n;
            }
            continue;
        }
        if (op == 1) {
            if (i + 3 > n || !(b[i + 1] & 0x40) || (b[i + 1] & 0x80) || !b[i + 2]) return false;
            const uint16_t a = (uint16_t)(b[i] | (b[i + 1] & 0x3F) << 8);
            const uint8_t k = b[i + 2];
            if (i + 3 + k > n) return false;
            for (int j = 0; j < k; j++) con_vram[(a + j) & 0x3FFF] = arrive(b[i + 3 + j]);
            i += 3u + k;
            c += 106 + (uint32_t)k * (part == 0 ? 23 : 31);
        } else if (op == 2) {
            if (i + 1 > n || !b[i] || i + 1 + b[i] > n) return false;
            c += 75 + 52u * b[i];
            i += 1u + b[i];
        } else if (op == 3 && part == 0) {
            if (i + 2 > n || !(b[i + 1] & 0x80)) return false;
            con_reg[b[i + 1] & 7] = arrive(b[i]);
            i += 2;
            c += 114;
        } else {
            return false;
        }
    }
    return false;
}

static void want_regs(const tms_t *x, uint8_t w[8]) {
    const uint8_t *r = x->reg;
    const uint8_t v[8] = {(uint8_t)(r[0] & 0x02), (uint8_t)((r[1] & 0x5B) | 0xA0), (uint8_t)(r[2] & 0x0F), r[3],
                          (uint8_t)(r[4] & 0x07), (uint8_t)(r[5] & 0x7F), (uint8_t)(r[6] & 0x07), r[7]};
    memcpy(w, v, 8);
}

// ---- the program: random traffic, as a game makes it ---------------------------------------
static int frame_no, scene_end;
static uint16_t name_a, name_b;                 // two name tables to flip between

static void fill(uint16_t a, uint32_t n, int kind) {
    set_write(a);
    for (uint32_t i = 0; i < n; i++)
        tms_write_data(&t, (uint8_t)(kind == 0 ? 0 : kind == 1 ? rnd() : kind == 2 ? (i & 0xFF) : (rnd() & 0x0F)));
}

static void new_scene(void) {
    set_reg(1, (uint8_t)(0x80 | (rnd() & 3)));  // the screen off while it's filled
    const int mode = (int)below(4);
    if (mode == 0) {                            // Graphics II
        set_reg(0, 0x02);
        set_reg(3, below(2) ? 0xFF : 0x9F);
        set_reg(4, below(2) ? 0x03 : 0x00);
    } else {
        set_reg(0, 0x00);
        set_reg(3, (uint8_t)rnd());
        set_reg(4, (uint8_t)(rnd() & 7));
    }
    name_a = (uint16_t)((below(16)) << 10);
    name_b = (uint16_t)((below(16)) << 10);
    set_reg(2, (uint8_t)(name_a >> 10));
    set_reg(5, (uint8_t)(rnd() & 0x7F));
    set_reg(6, (uint8_t)(rnd() & 7));
    set_reg(7, (uint8_t)rnd());
    const int fills = (int)below(5);
    for (int k = 0; k < fills; k++) fill((uint16_t)(rnd() & 0x3FFF), below(4) ? below(0x1000) : below(0x4000), (int)below(4));
    if (below(8)) set_reg(1, (uint8_t)(0xE0 | (mode == 3 ? 0x10 : mode == 2 ? 0x08 : 0) | (rnd() & 3)));
    scene_end = frame_no + 60 + (int)below(400);
}

static void traffic(void) {
    if (frame_no >= scene_end) new_scene();
    const int bursts = (int)below(6);
    for (int k = 0; k < bursts; k++) {
        switch (below(10)) {
        case 0: case 1: case 2:                 // the sprite table
            fill((uint16_t)((t.reg[5] & 0x7F) << 7), 1 + below(128), 1);
            break;
        case 3: case 4:                         // some names
            fill((uint16_t)(((t.reg[2] & 0x0F) << 10) + below(768)), 1 + below(64), 1);
            break;
        case 5:                                 // a few patterns anywhere
            fill((uint16_t)(rnd() & 0x3FFF), 1 + below(256), (int)below(4));
            break;
        case 6:                                 // a name table drawn off screen, then shown
            fill(name_b, 768, 1);
            set_reg(2, (uint8_t)(name_b >> 10));
            { const uint16_t x = name_a; name_a = name_b; name_b = x; }
            break;
        case 7:                                 // a register now and then
            if (below(4) == 0) set_reg((int)below(8), (uint8_t)rnd());
            else set_reg(7, (uint8_t)rnd());
            break;
        case 8:                                 // reads: the status, video RAM back
            (void)tms_read_status(&t);
            set_read((uint16_t)(rnd() & 0x3FFF));
            for (int j = (int)below(20); j > 0; j--) (void)tms_read_data(&t);
            break;
        default:                                // a big change with the screen on (a scene change some games make)
            if (below(8) == 0) fill((uint16_t)(rnd() & 0x3FFF), below(0x2000), 1);
            break;
        }
    }
}

// ---- the mirror ------------------------------------------------------------------------
static mirror_t m;
static uint8_t list[MIRROR_LIST_MAX];
static uint8_t snd[16];
static int nsnd;

typedef struct {
    int frames, behind, run, longest_behind, held, caught_up, max_backlog, worst_blank, worst_all;
} stats_t;

// what the console should hold: the machine's video RAM, with the sprite
// table in the order the mirror sent it
static const uint8_t *wanted(void) {
    static uint8_t w[0x4000];
    memcpy(w, t.vram, sizeof w);
    if (m.sat_on) memcpy(w + m.sat_base, m.sat, 128);
    return w;
}

static bool one_frame(stats_t *st, bool with_traffic) {
    if (with_traffic) traffic();
    tms_vblank(&t);
    if (tms_irq(&t) && below(2)) (void)tms_read_status(&t);
    nsnd = (int)below(12);                      // sound bytes, as a board's sound code gives them
    for (int i = 0; i < nsnd; i++) snd[i] = (uint8_t)rnd();
    const size_t n = mirror_frame(&m, &t, snd, nsnd, list);
    uint32_t blank_t = 0, all_t = 0;
    const bool ok = play(list, n, m.start_t, &blank_t, &all_t);
    CHECK(ok, "frame %d: a list the kernel can't run", frame_no);
    if (!ok) return false;
    CHECK(nsnd == 0 || (list[0] == 2 && list[1] == nsnd && !memcmp(list + 2, snd, (size_t)nsnd)), "frame %d: the sound bytes first",
          frame_no);
    CHECK(all_t == m.cost, "frame %d: cost %u by the header, the mirror says %u", frame_no, all_t, m.cost);
    CHECK(blank_t <= 70 * 228 - 2000, "frame %d: the blank part runs to %u", frame_no, blank_t);
    CHECK(all_t <= 262 * 228 - 4000, "frame %d: the list runs to %u", frame_no, all_t);
    if ((int)blank_t > st->worst_blank) st->worst_blank = (int)blank_t;
    if ((int)all_t > st->worst_all) st->worst_all = (int)all_t;
    if (!hit_odds && !lenient) {
        CHECK(!memcmp(con_vram, m.vram, sizeof con_vram), "frame %d: the mirror's copy isn't the console's video RAM", frame_no);
        CHECK(!memcmp(con_reg, m.reg, 8), "frame %d: the mirror's registers aren't the console's", frame_no);
        if (!m.backlog) {
            CHECK(!memcmp(con_vram, wanted(), sizeof con_vram), "frame %d: no backlog, but the console isn't the machine",
                  frame_no);
            st->caught_up++;
        }
    }
    st->frames++;
    if (m.backlog) {
        st->behind++;
        if (++st->run > st->longest_behind) st->longest_behind = st->run;
    } else {
        st->run = 0;
    }
    if ((int)m.backlog > st->max_backlog) st->max_backlog = (int)m.backlog;
    if ((t.reg[1] & 0x40) && !(con_reg[1] & 0x40)) st->held++;
    frame_no++;
    return true;
}

static void start_mirror(uint16_t start_t) {
    tms_reset(&t);
    mirror_reset(&m);
    if (start_t) m.start_t = start_t;
    memcpy(con_vram, m.vram, sizeof con_vram);
    memcpy(con_reg, m.reg, 8);
    frame_no = 0;
    scene_end = 0;
}

static bool same_as_machine(void) {
    uint8_t w[8];
    want_regs(&t, w);
    return !memcmp(con_vram, wanted(), sizeof con_vram) && !memcmp(con_reg, w, 8);
}

static void test_mirror(int frames, uint16_t start_t, bool turns) {
    start_mirror(start_t);
    m.sprite_turns = turns;
    stats_t st = {0};
    for (int f = 0; f < frames; f++)
        if (!one_frame(&st, true)) return;
    int quiet = 0;
    while (!same_as_machine() && quiet < 100) {
        one_frame(&st, false);
        quiet++;
    }
    CHECK(same_as_machine(), "the console isn't the machine 100 frames after the traffic stopped");
    CHECK(quiet <= 20, "the console took %d frames to catch up once the traffic stopped", quiet);
    printf("lib/tms9918: %d frames of traffic (lists from %u%s): behind in %d, %d in a row at most, %d bytes at most; "
           "screen held off %d; longest list %d (blank part %d); the same as the machine %d frames after it stopped",
           frames, m.start_t, turns ? ", sprites taking turns" : "", st.behind, st.longest_behind, st.max_backlog, st.held,
           st.worst_all, st.worst_blank, quiet);
    if (turns) printf("; %u lists with the sprites turned", m.turned);
    printf("\n");
}

// the screen turned on before the picture has arrived stays off; a moved table is waited for
static void test_hold(void) {
    start_mirror(0);
    stats_t st = {0};
    set_reg(0, 0x02);
    set_reg(1, 0xE2);
    set_reg(2, 0x06);
    set_reg(3, 0xFF);
    set_reg(4, 0x03);
    set_reg(5, 0x36);
    set_reg(6, 0x07);
    for (int f = 0; f < 30; f++) one_frame(&st, false);
    CHECK(same_as_machine(), "a still screen is on the console");
    set_reg(1, 0xA2);                           // off
    fill(0x0000, 0x4000, 1);                    // all of it new
    set_reg(1, 0xE2);                           // and on again at once
    int off = 0;
    for (int f = 0; f < 40; f++) {
        one_frame(&st, false);
        if (!(con_reg[1] & 0x40)) {
            off++;
        } else if (off) {
            CHECK(m.backlog <= 1400, "the screen came on with %u bytes to go", m.backlog);
            break;
        }
    }
    CHECK(off >= 2 && off <= MIRROR_HOLD_FRAMES, "the screen held off %d frames while 16K arrived", off);
    const int off1 = off;
    // the hold's limit: the console's screen comes on after MIRROR_HOLD_FRAMES even if behind
    for (int f = 0; f < 30; f++) one_frame(&st, false);
    set_reg(1, 0xA2);
    fill(0x0000, 0x4000, 1);
    set_reg(1, 0xE2);
    off = 0;
    for (int f = 0; f < 40; f++) {
        fill((uint16_t)(rnd() & 0x3FFF), 0x1000, 1);   // more than a list carries, every frame
        one_frame(&st, false);
        if (!(con_reg[1] & 0x40)) off++;
        else break;
    }
    CHECK(off == MIRROR_HOLD_FRAMES, "behind for good, the screen held off %d frames", off);
    // a name table moved to where nothing has arrived yet: R2 waits for it
    start_mirror(0);
    set_reg(0, 0x00);
    set_reg(1, 0xE0);
    set_reg(2, 0x06);
    set_reg(4, 0x00);
    set_reg(5, 0x36);
    set_reg(6, 0x07);
    for (int f = 0; f < 30; f++) one_frame(&st, false);
    fill(0x0800, 0x0800, 1);                    // patterns, sent in the picture
    fill(0x3000, 768, 1);                       // the new names
    fill(0x2000, 0x0800, 1);                    // and more
    set_reg(2, 0x0C);                           // names at $3000
    int waited = 0;
    for (int f = 0; f < 10; f++) {
        one_frame(&st, false);
        if (con_reg[2] != 0x0C) {
            waited++;
        } else {
            CHECK(!memcmp(con_vram + 0x3000, t.vram + 0x3000, 768) || waited == 4, "R2 moved before its names arrived");
            break;
        }
    }
    CHECK(waited <= 4, "R2 waited %d frames", waited);
    printf("lib/tms9918: 16K new with the screen off and on again: the console's held off %d frames (%d when it can't "
           "catch up); a moved name table waited %d frames\n",
           off1, off, waited);
}

// ---- the heal ----------------------------------------------------------------------------
static void test_heal(int frames, uint32_t odds) {
    start_mirror(0);
    stats_t st = {0};
    static int32_t wrong_since[0x4000];
    memset(wrong_since, 0xFF, sizeof wrong_since);
    int32_t reg_since[8];
    memset(reg_since, 0xFF, sizeof reg_since);
    int longest = 0, longest_reg = 0;
    hit_odds = odds;
    hits = 0;
    for (int f = 0; f < frames; f++) {
        one_frame(&st, true);
        for (int a = 0; a < 0x4000; a++) {
            if (con_vram[a] != m.vram[a]) {
                if (wrong_since[a] < 0) wrong_since[a] = f;
                if (f - wrong_since[a] + 1 > longest) longest = f - wrong_since[a] + 1;
            } else {
                wrong_since[a] = -1;
            }
        }
        for (int r = 0; r < 8; r++) {
            if (con_reg[r] != m.reg[r]) {
                if (reg_since[r] < 0) reg_since[r] = f;
                if (f - reg_since[r] + 1 > longest_reg) longest_reg = f - reg_since[r] + 1;
            } else {
                reg_since[r] = -1;
            }
        }
    }
    hit_odds = 0;
    lenient = true;
    // no more traffic: from the first list with no backlog, all of it right within 32 lists
    int to_go = 0;
    while (m.backlog || to_go == 0) {
        one_frame(&st, false);
        if (++to_go > 50) break;
    }
    int regs_at = -1, vram_at = -1;
    for (int f = 0; f < 40 && (regs_at < 0 || vram_at < 0); f++) {
        one_frame(&st, false);
        if (regs_at < 0 && !memcmp(con_reg, m.reg, 8)) regs_at = f + 1;
        if (vram_at < 0 && !memcmp(con_vram, m.vram, sizeof con_vram)) vram_at = f + 1;
    }
    CHECK(regs_at > 0 && regs_at <= 8, "the registers right %d lists after the backlog went", regs_at);
    CHECK(vram_at > 0 && vram_at <= 32, "video RAM right %d lists after the backlog went", vram_at);
    CHECK(same_as_machine(), "healed, the console is the machine");
    lenient = false;
    CHECK(longest <= 200, "with traffic, a wrong byte lasted %d frames", longest);
    printf("lib/tms9918: %u bytes misread over %d frames of traffic (1 in %u): a wrong byte lasted %d frames at most, "
           "a register %d; with the traffic stopped, video RAM right in %d lists, the registers in %d\n",
           hits, frames, odds, longest, longest_reg, vram_at, regs_at);
}

// ---- more than 4 sprites on a line: turns ----------------------------------------------------
static void put_sprite(int n, int y, int x, int colour) {    // through the ports; its name is its number
    set_write((uint16_t)(0x1B00 + 4 * n));
    tms_write_data(&t, (uint8_t)y);
    tms_write_data(&t, (uint8_t)x);
    tms_write_data(&t, (uint8_t)n);
    tms_write_data(&t, (uint8_t)colour);
}
static void end_sprites(int n) { set_write((uint16_t)(0x1B00 + 4 * n)); tms_write_data(&t, 0xD0); }

static void settle(int k) {
    stats_t st = {0};
    for (int i = 0; i < k; i++) one_frame(&st, false);
}

// the machine's sprites (by name) the console draws on a line, as its chip
// does: the first 4 there in its table's order
static uint32_t drawn_on(int line) {
    const uint8_t r1 = con_reg[1];
    const int h = ((r1 & 2) ? 16 : 8) << (r1 & 1);
    const uint8_t *sat = con_vram + ((con_reg[5] & 0x7F) << 7);
    uint32_t got = 0;
    int cnt = 0;
    for (int i = 0; i < 32 && sat[4 * i] != 0xD0; i++) {
        const int y = sat[4 * i] > 0xE0 ? sat[4 * i] - 255 : sat[4 * i] + 1;
        if (line < y || line >= y + h) continue;
        if (cnt++ == 4) break;
        got |= 1u << sat[4 * i + 2];
    }
    return got;
}
static int bits(uint32_t v) { int n = 0; for (; v; v &= v - 1) n++; return n; }
// where sprite (name) k is in the console's table
static int con_place(int k) {
    const uint8_t *sat = con_vram + ((con_reg[5] & 0x7F) << 7);
    for (int i = 0; i < 32; i++) if (sat[4 * i + 2] == k && sat[4 * i] != 0xD0) return i;
    return -1;
}
// the console's table is the machine's, in some order, with the end where it was
static bool same_sprites(int n) {
    const uint8_t *a = t.vram + 0x1B00, *b = con_vram + ((con_reg[5] & 0x7F) << 7);
    for (int i = 0; i < n; i++) {
        bool found = false;
        for (int j = 0; j < n && !found; j++) found = !memcmp(a + 4 * i, b + 4 * j, 4);
        if (!found) return false;
    }
    return !memcmp(a + 4 * n, b + 4 * n, (size_t)(128 - 4 * n));
}

// n sprites on line 100 (0 to n-1), two on line 21 after them: each list
// draws 4 on line 100, the two always, and every one within `round` lists
static void crowd(uint8_t r1, int n, int round) {
    start_mirror(0);
    m.sprite_turns = true;
    scene(r1);
    for (int i = 0; i < n; i++) put_sprite(i, 99, i * 24, 15);
    put_sprite(n, 20, 0, 15);
    put_sprite(n + 1, 20, 40, 15);
    end_sprites(n + 2);
    settle(60);
    const uint32_t all = (1u << n) - 1, two = 3u << n;
    uint32_t seen = 0;
    for (int f = 0; f < 3 * round; f++) {
        settle(1);
        const uint32_t d = drawn_on(100);
        CHECK(bits(d) == 4 && !(d & ~all), "%d on a line (R1 %02X), list %d: drew %08X", n, r1, f, d);
        CHECK((drawn_on(21) & two) == two, "%d on a line (R1 %02X), list %d: the sprites on another line left out", n, r1, f);
        CHECK(same_sprites(n + 2), "%d on a line (R1 %02X), list %d: the console's table isn't the machine's turned", n, r1, f);
        seen |= d;
        if (f == round - 1) CHECK(seen == all, "%d on a line (R1 %02X): seen %08X in %d lists", n, r1, seen, round);
    }
    CHECK(m.turned > 0, "%d on a line: never turned", n);
    CHECK((status_now() & 0x5F) == 0x44, "%d on a line: the machine's status isn't 5S with sprite 4", n);
}

static void test_turns(void) {
    crowd(0xC0, 8, 2);                          // 8x8: two turns of 4
    crowd(0xC0, 6, 3);                          // 6: three turns, each sprite in two of them
    crowd(0xC0, 5, 2);
    crowd(0xC3, 8, 2);                          // 16x16 magnified, 32 lines high
    crowd(0xC0, 12, 3);                         // 12 on a line: three turns of 4

    // sprites in pairs at one place (more colours): a turn keeps each pair whole and in order
    start_mirror(0);
    m.sprite_turns = true;
    scene(0xC0);
    put_sprite(0, 99, 0, 15);
    for (int p = 0; p < 3; p++) {
        put_sprite(1 + 2 * p, 99, 40 + 40 * p, 15);
        put_sprite(2 + 2 * p, 99, 40 + 40 * p, 6);
    }
    end_sprites(7);
    settle(60);
    uint32_t seen = 0;
    int turned = 0;
    for (int f = 0; f < 6; f++) {
        settle(1);
        const uint32_t d = drawn_on(100);
        seen |= d;
        if (!m.sat_on) continue;
        turned++;
        for (int p = 0; p < 3; p++) {
            const uint32_t pair = 3u << (1 + 2 * p);
            CHECK((d & pair) == 0 || (d & pair) == pair, "pairs, list %d: pair %d split (%08X)", f, p, d);
            CHECK(con_place(1 + 2 * p) < con_place(2 + 2 * p), "pairs, list %d: pair %d in the wrong order", f, p);
        }
    }
    CHECK(seen == 0x7F, "pairs: seen %08X", seen);
    CHECK(turned >= 2, "pairs: turned in %d lists of 6", turned);

    // 4 on a line at most: the table goes as it is
    start_mirror(0);
    m.sprite_turns = true;
    scene(0xC0);
    for (int i = 0; i < 8; i++) put_sprite(i, i < 4 ? 99 : 140, i * 24, 15);
    end_sprites(8);
    settle(60);
    for (int f = 0; f < 10; f++) {
        settle(1);
        CHECK(!m.sat_on && !memcmp(con_vram + 0x1B00, t.vram + 0x1B00, 128), "4 on a line, list %d: the table turned", f);
    }
    CHECK(m.turned == 0, "4 on a line: %u lists turned", m.turned);

    // turned off with the sprites turned: the console gets the machine's order back
    start_mirror(0);
    m.sprite_turns = true;
    scene(0xC0);
    for (int i = 0; i < 8; i++) put_sprite(i, 99, i * 24, 15);
    end_sprites(8);
    settle(61);
    if (!m.sat_on) settle(1);
    CHECK(m.sat_on, "off: never turned");
    m.sprite_turns = false;
    settle(1);
    CHECK(!memcmp(con_vram + 0x1B00, t.vram + 0x1B00, 128), "off: the console kept the turned table");
    printf("lib/tms9918: sprites taking turns: 5 to 12 on a line drawn 4 a list, all within a round; pairs kept; "
           "4 or fewer and off as the machine\n");
}

// ---- the status a line at a time, with the beam ---------------------------------------------
// tms9928a.cpp's update_line for picture line y, the sprite part: what it
// does to the status and m_FifthSprite, from video RAM and the registers
// as they are when the beam is at that line
static void mame_line(const uint8_t *vram, const uint8_t reg[8], int y, uint8_t *status, uint8_t *fifth_sprite) {
    if (!(reg[1] & 0x40)) return;               // the screen off: the backdrop, nothing else
    if ((reg[1] & 0x50) != 0x40) {
        *fifth_sprite = 31;
        return;
    }
    const uint16_t sat = (uint16_t)((reg[5] & 0x7F) << 7), spt = (uint16_t)((reg[6] & 7) << 11);
    const int size = reg[1] & 2 ? 16 : 8, mag = reg[1] & 1, height = size * (mag + 1);
    uint8_t drawn[32 + 256 + 32] = {0};
    int num = 0, fifth = 0;
    for (int a = 0; a < 128; a += 4) {
        int sy = vram[sat + a];
        *fifth_sprite = (uint8_t)(a / 4);
        if (sy == 208) break;
        if (sy > 0xE0) sy -= 256;
        sy++;
        if (sy <= y && y < sy + height) {
            int sx = vram[sat + a + 1];
            const uint8_t code = vram[sat + a + 2], col = vram[sat + a + 3];
            uint16_t pat = (uint16_t)(spt + (size == 16 ? code & ~3 : code) * 8);
            if (++num == 5) {
                fifth = 1;
                break;
            }
            pat = (uint16_t)(pat + (mag ? ((y - sy) & 0x1F) >> 1 : (y - sy) & 0x0F));
            uint8_t p = vram[pat & 0x3FFF];
            if (col & 0x80) sx -= 32;
            for (int s = 0; s < size; s += 8) {
                for (int i = 0; i < 8; p = (uint8_t)(p << 1), i++) {
                    int ci = sx + (mag ? i * 2 : i) + 32;
                    for (int z = 0; z <= mag; ci++, z++)
                        if ((p & 0x80) && ci >= 32 && ci < 32 + 256) {
                            if (drawn[ci]) *status |= 0x20;
                            drawn[ci] = 1;
                        }
                }
                p = vram[(pat + 16) & 0x3FFF];
                sx += mag ? 16 : 8;
            }
        }
    }
    if (!(*status & 0x40)) {
        *status = (uint8_t)((*status & 0xE0) | *fifth_sprite);
        if (fifth && !(*status & 0x80)) *status |= 0x40;
    }
}

static int beam_at;                             // the lines the test's beam has passed
static int test_beam(void *ctx) {
    (void)ctx;
    return beam_at;
}

// a still picture with sprites put through the ports, the beam on
static void beam_scene(uint8_t r1) {
    scene(r1);
    t.beam = test_beam;
    beam_at = 0;
    t.status = 0;
}
static void move_x(int n, int x) { set_write((uint16_t)(0x1B00 + 4 * n + 1)); tms_write_data(&t, (uint8_t)x); }

static void test_status_lines(void) {
    // the beam's lines by the cycle: a ColecoVision's first F at 57,252, line 0 at 13,248
    CHECK(tms_lines_by(13247, 57252) == 0 && tms_lines_by(13248, 57252) == 1 && tms_lines_by(13248 + 191 * 228, 57252) == 192 &&
              tms_lines_by(57252, 57252) == 192 && tms_lines_by(0, 57252) == 0 && tms_lines_by(5, 100) == 192,
          "tms_lines_by");

    // two sprites touching on lines 100-107, one moved away once the beam is at line 104: C, as the lines saw it
    beam_scene(0x40);
    memset(t.vram + 0x3800, 0x80, 8);           // pattern 0: its left column
    memset(t.vram + 0x3808, 0x01, 8);           // pattern 1: its right column
    put_sprite(0, 99, 107, 15);                 // (put_sprite gives sprite n pattern n)
    put_sprite(1, 99, 100, 15);                 // its right column at 107 too
    end_sprites(2);
    beam_at = 104;
    move_x(1, 120);
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 0x20 | 2), "touching until line 104, then apart: %02X", t.status);
    // the same frame without the beam: the frame's end, apart
    t.beam = NULL;
    t.status = 0;
    move_x(1, 100);
    move_x(1, 120);
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 2), "without the beam, the sprites as they are at the end: %02X", t.status);
    // moved into each other below line 108's start: no C this frame, C the next
    t.beam = test_beam;
    t.status = 0;
    beam_at = 120;
    move_x(1, 100);
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 2), "touching from line 120 on, after they were drawn: %02X", t.status);
    beam_at = 0;                                // (the next frame: the beam at its top)
    (void)tms_read_status(&t);
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 0x20 | 2), "touching, the frame after: %02X", t.status);

    // a fifth sprite sets 5S only while F is clear; the number goes on changing
    beam_scene(0x40);
    memset(t.vram + 0x3800, 0xFF, 8 * 8);
    for (int i = 0; i < 5; i++) put_sprite(i, 49, 40 * i, 15);
    end_sprites(5);
    t.status = 0x80;                            // F not read since the last vblank
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 5), "F set: no 5S, the last line's number: %02X", t.status);
    CHECK(tms_read_status(&t) == (0x80 | 5) && t.status == 5, "the read: %02X", t.status);
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 0x40 | 4), "F read: 5S with sprite 4: %02X", t.status);

    // a read mid-picture sees the lines so far, and the lines after it set 5S again
    beam_scene(0x40);
    memset(t.vram + 0x3800, 0xFF, 32 * 8);
    for (int i = 0; i < 5; i++) put_sprite(i, 49, 40 * i, 15);
    for (int i = 5; i < 10; i++) put_sprite(i, 149, 40 * (i - 5), 15);
    end_sprites(10);
    beam_at = 40;
    CHECK(tms_read_status(&t) == 10 && t.status == 10, "read at line 40: the end mark's number: %02X", t.status);
    beam_at = 100;
    CHECK(tms_read_status(&t) == (0x40 | 4) && t.status == 10, "read at line 100: 5S with sprite 4, then 10: %02X", t.status);
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 0x40 | 9), "line 150's fifth after the read: %02X", t.status);
    // the screen turned off at line 100: the lines after it change nothing
    beam_at = 0;
    (void)tms_read_status(&t);
    beam_at = 100;
    set_reg(1, 0x00);
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 0x40 | 4), "off at line 100: only line 50's fifth: %02X", t.status);
    // text mode from line 100: the lines after it have the number 31, and no 5S
    beam_scene(0x40);
    memset(t.vram + 0x3800, 0xFF, 32 * 8);
    for (int i = 0; i < 5; i++) put_sprite(i, 149, 40 * i, 15);
    end_sprites(5);
    beam_at = 100;
    set_reg(1, 0x50);
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 5) && t.fifth == 31, "text mode from line 100: %02X, number %d", t.status, t.fifth);
    // the sprite table moved (R5) at line 100: the lines after it look at the new one
    beam_scene(0x40);
    memset(t.vram + 0x3800, 0xFF, 32 * 8);
    for (int i = 0; i < 5; i++) put_sprite(i, 149, 40 * i, 15);
    end_sprites(5);
    set_write(0x1B80);
    tms_write_data(&t, 0xD0);                   // the table at $1B80 is empty
    beam_at = 100;
    set_reg(5, 0x37);
    tms_vblank(&t);
    CHECK(t.status == (0x80 | 0), "R5 to an empty table at line 100: %02X", t.status);
}

// random sprite tables with random changes mid-picture, through the ports,
// against MAME's way a line at a time: every status read and every frame
static void test_status_lines_random(int frames) {
    static uint8_t rv[0x4000];
    uint8_t rr[8], rst = 0, rfifth = 31;
    int reads = 0, five = 0, coll = 0, changes = 0;
    for (int k = 0; k < frames; k++) {
        if (k % 4 == 0) {                       // a new table every 4 frames
            tms_reset(&t);
            t.beam = test_beam;
            beam_at = 0;
            set_reg(1, (uint8_t)(0x40 | (rnd() & 3) | (below(16) == 0 ? 0x10 : 0)));
            set_reg(5, (uint8_t)(rnd() & 0x7F));
            set_reg(6, (uint8_t)(rnd() & 7));
            const int used = (int)below(33), crowd = (int)below(120) + 1;
            set_write((uint16_t)((t.reg[5] & 0x7F) << 7));
            for (int i = 0; i < 32; i++) {
                const uint8_t y = (uint8_t)(i >= used ? (i == used && below(2) ? 0xD0 : 0xC0) : below(8) ? 60 + below(crowd) : rnd());
                tms_write_data(&t, y == 0xD0 && i < used ? 0xD1 : y);
                tms_write_data(&t, (uint8_t)(below(8) ? 100 + below(48) : rnd()));
                tms_write_data(&t, (uint8_t)rnd());
                tms_write_data(&t, (uint8_t)(rnd() & 0x8F));
            }
            set_write((uint16_t)((t.reg[6] & 7) << 11));
            for (int i = 0; i < 0x800; i++) tms_write_data(&t, (uint8_t)(below(3) ? 0 : rnd() & rnd()));
            t.status = (uint8_t)(below(4) ? 0 : rnd());          // F set now and then: not read since the last vblank
            memcpy(rv, t.vram, sizeof rv);
            memcpy(rr, t.reg, 8);
            rst = t.status;
            rfifth = 31;
        }
        // the changes this frame, at lines in order
        int at[8];
        const int n = (int)below(9);
        for (int i = 0; i < n; i++) at[i] = (int)below(193);
        for (int i = 1; i < n; i++)
            for (int j = i; j > 0 && at[j - 1] > at[j]; j--) { const int x = at[j]; at[j] = at[j - 1]; at[j - 1] = x; }
        int y = 0;
        for (int i = 0; i < n; i++) {
            for (; y < at[i]; y++) mame_line(rv, rr, y, &rst, &rfifth);
            beam_at = at[i];
            const uint16_t sat = (uint16_t)((t.reg[5] & 0x7F) << 7), spt = (uint16_t)((t.reg[6] & 7) << 11);
            switch (below(8)) {
            case 0: case 1: case 2: {            // a sprite's byte: its Y now and then
                const uint16_t a = (uint16_t)(sat + below(128));
                const uint8_t v = (a & 3) == 0 && below(2) ? (uint8_t)(below(6) ? 40 + below(150) : 0xD0) : (uint8_t)rnd();
                set_write(a);
                tms_write_data(&t, v);
                rv[a] = v;
                break;
            }
            case 3: {                            // a sprite pattern's byte
                const uint16_t a = (uint16_t)(spt + below(0x800));
                const uint8_t v = (uint8_t)rnd();
                set_write(a);
                tms_write_data(&t, v);
                rv[a] = v;
                break;
            }
            case 4: {                            // R1: off, on, text, sizes
                static const uint8_t R1[6] = {0x40, 0x41, 0x42, 0x43, 0x00, 0x50};
                set_reg(1, R1[below(6)]);
                rr[1] = t.reg[1];
                break;
            }
            case 5: set_reg(5, (uint8_t)(rnd() & 0x7F)); rr[5] = t.reg[5]; break;
            case 6: set_reg(6, (uint8_t)(rnd() & 7)); rr[6] = t.reg[6]; break;
            default: {                           // a status read
                const uint8_t got = tms_read_status(&t);
                CHECK(got == rst, "frame %d: a read at line %d: tms.c %02X, MAME's way %02X", k, at[i], got, rst);
                rst = rfifth;
                reads++;
                break;
            }
            }
            changes++;
        }
        for (; y < 192; y++) mame_line(rv, rr, y, &rst, &rfifth);
        rst |= 0x80;
        tms_vblank(&t);
        CHECK(t.status == rst && t.fifth == rfifth, "frame %d: tms.c %02X (number %d), MAME's way %02X (%d)", k, t.status, t.fifth,
              rst, rfifth);
        five += (rst & 0x40) != 0;
        coll += (rst & 0x20) != 0;
        if (below(4)) {                         // the program's read in its interrupt, as most do
            beam_at = 0;
            const uint8_t got = tms_read_status(&t);
            CHECK(got == rst, "frame %d: the read after F: %02X, MAME's way %02X", k, got, rst);
            rst = rfifth;
        }
        beam_at = 0;
    }
    printf("lib/tms9918: %d frames with %d changes mid-picture through the ports, the status as MAME works it out a line at a "
           "time (%d reads mid-picture; %d frames with 5S, %d with C)\n",
           frames, changes, reads, five, coll);
}

// ---- turns, and games that don't need them ---------------------------------------------------
// sprite `name` in table slot n, through the ports
static void put_at(int n, int name, int y, int x, int colour) {
    set_write((uint16_t)(0x1B00 + 4 * n));
    tms_write_data(&t, (uint8_t)y);
    tms_write_data(&t, (uint8_t)x);
    tms_write_data(&t, (uint8_t)name);
    tms_write_data(&t, (uint8_t)colour);
}
// the sprites (by name) with a colour the machine's own table draws on a line
static uint32_t machine_drawn_on(int line) {
    const uint8_t r1 = t.reg[1];
    const int h = ((r1 & 2) ? 16 : 8) << (r1 & 1);
    const uint8_t *sat = t.vram + ((t.reg[5] & 0x7F) << 7);
    uint32_t got = 0;
    int cnt = 0;
    for (int i = 0; i < 32 && sat[4 * i] != 0xD0; i++) {
        const int y = sat[4 * i] > 0xE0 ? sat[4 * i] - 255 : sat[4 * i] + 1;
        if (line < y || line >= y + h) continue;
        if (cnt++ == 4) break;
        if (sat[4 * i + 3] & 15) got |= 1u << sat[4 * i + 2];
    }
    return got;
}
// the same on the console, as the lists left it
static uint32_t console_drawn_on(int line) {
    const uint8_t *sat = con_vram + ((con_reg[5] & 0x7F) << 7);
    uint32_t got = drawn_on(line), col = 0;
    for (int i = 0; i < 32 && sat[4 * i] != 0xD0; i++)
        if (sat[4 * i + 3] & 15) col |= 1u << sat[4 * i + 2];
    return got & col;
}

// the longest any of the sprites in `want` went unseen on line 100, on the
// machine and on the console, over the lists run by step(f)
typedef struct {
    int run_m[32], run_c[32], worst_m, worst_c, first_turn;
} unseen_t;
static void unseen_add(unseen_t *u, uint32_t want, int f) {
    const uint32_t mach = machine_drawn_on(100), con = console_drawn_on(100);
    for (int k = 0; k < 32; k++) {
        if (!(want >> k & 1)) continue;
        u->run_m[k] = mach >> k & 1 ? 0 : u->run_m[k] + 1;
        u->run_c[k] = con >> k & 1 ? 0 : u->run_c[k] + 1;
        if (u->run_m[k] > u->worst_m) u->worst_m = u->run_m[k];
        if (u->run_c[k] > u->worst_c) u->worst_c = u->run_c[k];
    }
    if (m.sat_on && u->first_turn < 0) u->first_turn = f;
}

static void test_turns_games(void) {
    // A game that flickers its own sprites: 6 on a line, its table turned
    // by 2 every frame, as Burgertime's two-frame flicker. The console's
    // table stays the machine's: each sprite unseen 1 list at most, as the
    // game has it. Then it stops (the same order every frame): the sprites
    // it leaves out take turns, but not before MIRROR_TURN_CALM lists.
    start_mirror(0);
    m.sprite_turns = true;
    scene(0xC0);
    unseen_t u = {.first_turn = -1};
    for (int f = 0; f < 300; f++) {
        for (int k = 0; k < 6; k++) {
            const int name = (k + 2 * (f & 1)) % 6;
            put_at(k, name, 99, name * 24, 15);
        }
        end_sprites(6);
        settle(1);
        unseen_add(&u, 0x3F, f);
        CHECK(!m.sat_on, "a game flickering its own sprites, list %d: turned", f);
    }
    CHECK(m.turned == 0 && u.worst_c == 1 && u.worst_m == 1, "a game flickering its own sprites: %u turned, unseen %d lists (%d by the game)",
          m.turned, u.worst_c, u.worst_m);
    u = (unseen_t){.first_turn = -1};
    for (int f = 0; f < 200; f++) {
        settle(1);
        unseen_add(&u, 0x3F, f);
    }
    // (the gate opens after MIRROR_TURN_CALM calm lists, and its first list is turn 0, the table's own order)
    CHECK(u.first_turn == MIRROR_TURN_CALM + 1, "the flicker stopped: the first turn %d lists on", u.first_turn);
    CHECK(u.worst_m == 200 && u.worst_c <= MIRROR_TURN_CALM + 1, "the flicker stopped: unseen %d lists on the console (%d by the game)",
          u.worst_c, u.worst_m);

    // shmup's way, the table turned by one every frame: never turned
    start_mirror(0);
    m.sprite_turns = true;
    scene(0xC0);
    u = (unseen_t){.first_turn = -1};
    for (int f = 0; f < 300; f++) {
        for (int k = 0; k < 6; k++) {
            const int name = (k + f) % 6;
            put_at(k, name, 99, name * 24 + (f & 3), 15);   // (and moving a little)
        }
        end_sprites(6);
        settle(1);
        unseen_add(&u, 0x3F, f);
    }
    CHECK(m.turned == 0 && u.worst_c == u.worst_m, "turned by one each frame: %u turned, unseen %d lists (%d by the game)", m.turned,
          u.worst_c, u.worst_m);

    // Super Pac-Man's way: 4 with colours on line 100, then 10 of colour 0
    // parked on it after them. The machine shows all 4, and so must the console.
    start_mirror(0);
    m.sprite_turns = true;
    scene(0xC0);
    for (int i = 0; i < 4; i++) put_at(i, i, 99, i * 40, 15);
    for (int i = 4; i < 14; i++) put_at(i, i, 99, 200, 0);
    end_sprites(14);
    u = (unseen_t){.first_turn = -1};
    for (int f = 0; f < 200; f++) {
        settle(1);
        unseen_add(&u, 0x0F, f);
    }
    CHECK(m.turned == 0 && u.worst_c == 0, "4 with colours before 10 parked: %u turned, one unseen %d lists", m.turned, u.worst_c);

    // Two sprites the game moves onto a full line by turns, itself (its
    // table's order the same), with 3 of colour 0 parked after them: a
    // sprite with a colour is left out every list, but never the same one
    // two lists running, so no turns.
    start_mirror(0);
    m.sprite_turns = true;
    scene(0xC0);
    for (int i = 0; i < 4; i++) put_at(i, i, 99, i * 40, 15);
    for (int i = 6; i < 9; i++) put_at(i, i, 99, 120 + 30 * (i - 6), 0);
    end_sprites(9);
    u = (unseen_t){.first_turn = -1};
    for (int f = 0; f < 200; f++) {
        put_at(4, 4, f & 1 ? 150 : 99, 160, 15);
        put_at(5, 5, f & 1 ? 99 : 150, 200, 15);
        settle(1);
        unseen_add(&u, 0x3F, f);
    }
    CHECK(m.turned == 0 && u.worst_c == u.worst_m, "two moved onto a full line by turns, 3 parked: %u turned, unseen %d lists (%d by the game)",
          m.turned, u.worst_c, u.worst_m);

    // and parked in front of them: 3 of colour 0, then 3 with colours. The
    // machine draws one of the 3; they take turns, each seen within 3 lists
    start_mirror(0);
    m.sprite_turns = true;
    scene(0xC0);
    for (int i = 0; i < 3; i++) put_at(i, i, 99, 120 + 30 * i, 0);
    for (int i = 3; i < 6; i++) put_at(i, i, 99, (i - 3) * 40, 15);
    end_sprites(6);
    settle(MIRROR_TURN_CALM + 1);
    u = (unseen_t){.first_turn = -1};
    for (int f = 0; f < 60; f++) {
        settle(1);
        unseen_add(&u, 0x38, f);
    }
    CHECK(m.turned > 0 && u.worst_c <= 2 && u.worst_m == 60, "3 with colours behind 3 parked: %u turned, unseen %d lists (%d by the game)",
          m.turned, u.worst_c, u.worst_m);
    // a turn starts at a sprite with a colour, never at a parked one
    for (int f = 0; f < 6; f++) {
        settle(1);
        if (!m.sat_on) continue;
        const uint8_t *sat = con_vram + 0x1B00;
        CHECK(sat[3] & 15, "3 behind 3 parked, list %d: the turn starts at sprite %d, of colour 0", f, sat[2]);
    }
    printf("lib/tms9918: sprite turns: none for a game flickering its own (by 2 or by 1 a frame), with sprites of colour 0 "
           "parked after its 4, or moving two onto a full line by turns; %d lists after its flicker stops; 3 behind 3 parked take turns, "
           "each seen within 3 lists\n",
           MIRROR_TURN_CALM + 1);
}

int main(int argc, char **argv) {
    const int frames = argc > 1 ? atoi(argv[1]) : 4000;
    rng = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) : 1;
    if (!rng) rng = 1;
    test_ports();
    test_status();
    test_status_random(frames * 10);
    test_mirror(frames, 0, false);
    test_mirror(frames / 4, 660, false);
    test_hold();
    test_heal(frames, 2000);
    test_mirror(frames / 2, 0, true);
    test_turns();
    test_status_lines();
    test_status_lines_random(frames * 5);
    test_turns_games();
    if (fails) {
        printf("lib/tms9918: %d FAILED\n", fails);
        return 1;
    }
    printf("lib/tms9918: ok\n");
    return 0;
}
