// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// bench.c -- what lib/tms9918 and lib/ay2sn cost the cart, for
// tools/armcount (README.md has the commands). Each list is a frame of a
// game made up of the usual writes: the sprite table, some names, now and
// then some patterns, the AY's registers; and every 300 frames a scene
// change: the screen off, all 16K written over 6 frames (as fast as a Z80's
// OTIR goes, 21 cycles a byte), the screen on. Then the frame's status,
// sound bytes and list, as a plugin makes them.
//
// -DBENCH_TURNS turns m.sprite_turns on: the random tables crowd lines, but
// they change every frame, so they hardly ever take turns, and it's the cost
// of watching for a sprite kept out. -DBENCH_TURNS=2 makes the sprite table
// a crowd that does: 32 sprites drifting through 56 lines in the same order.
#include <stdint.h>
#include <string.h>

#include "ay2sn/ay2sn.h"
#include "benchclock.h"
#include "tms9918/mirror.h"
#include "tms9918/tms.h"

uint8_t bench_data[4];

static tms_t t;
static mirror_t m;
static ay2sn_t snd;
static uint8_t list[MIRROR_LIST_MAX];
static uint8_t ay[16];
static uint32_t rng = 1, frame;

static uint32_t rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
static void ctrl(uint8_t a, uint8_t b) {
    tms_write_ctrl(&t, a);
    tms_write_ctrl(&t, b);
}
static void fill(uint16_t a, int n) {
    ctrl((uint8_t)a, (uint8_t)(0x40 | a >> 8));
    for (int i = 0; i < n; i++) tms_write_data(&t, (uint8_t)rnd());
}

#if defined(BENCH_TURNS) && BENCH_TURNS == 2
static void crowd(void) {
    ctrl(0x00, 0x40 | 0x1B);
    for (int i = 0; i < 32; i++) {
        tms_write_data(&t, (uint8_t)(72 + (i * 7) % 40 + (frame / 8 + i) % 3));
        tms_write_data(&t, (uint8_t)(i * 8 + frame / 4));
        tms_write_data(&t, (uint8_t)i);
        tms_write_data(&t, (uint8_t)(1 + i % 15));
    }
}
#endif

static void bench_list(void) {
    frame++;
    const uint32_t scene = frame % 300;
    if (scene >= 1 && scene <= 6) {             // a scene change
        if (scene == 1) ctrl(0xA2, 0x81);
        fill((uint16_t)((scene - 1) * 0x0AAB), scene < 6 ? 0x0AAB : 0x4000 - 5 * 0x0AAB);
        if (scene == 6) ctrl(0xE2, 0x81);
    } else {
#if defined(BENCH_TURNS) && BENCH_TURNS == 2
        crowd();                                // the sprites
#else
        fill(0x1B00, 128);                      // the sprites
#endif
        fill((uint16_t)(0x1800 + (rnd() & 0x1FF)), 32);   // some names
        if (frame % 8 == 0) fill((uint16_t)(rnd() & 0x17FF), 256);   // some patterns
    }
    for (int i = 0; i < 4; i++) ay[rnd() & 15] = (uint8_t)rnd();
    tms_vblank(&t);
    (void)tms_read_status(&t);
    const ay2sn_in_t in = {ay, frame / 16, NULL, 0, NULL};
    uint8_t psg[AY2SN_OUT_MAX];
    const int n = ay2sn_frame(&snd, &in, psg);
    (void)mirror_frame(&m, &t, psg, n, list);
}

#ifdef BENCH_HOST
#include <stdio.h>
#include <stdlib.h>
void bench_mark(void) {
    static uint32_t lists, limit, t0;
    if (!limit) {
        const char *s = getenv("BENCH_LISTS");
        limit = s && atoi(s) > 0 ? (uint32_t)atoi(s) : 600;
        t0 = bench_us();
    }
    if (++lists >= limit) {
        printf("%u lists in %u ms on this computer\n", (unsigned)lists, (unsigned)((bench_us() - t0) / 1000));
        exit(0);
    }
}
#else
void __attribute__((noinline)) bench_mark(void) { __asm volatile("" ::: "memory"); }
#endif

int main(void) {
    bench_load(bench_data, sizeof bench_data);
    tms_reset(&t);
    mirror_reset(&m);
#ifdef BENCH_TURNS
    m.sprite_turns = true;                      // -DBENCH_TURNS: more than 4 on a line take turns (above)
#endif
    ay2sn_reset(&snd);
    ay[7] = 0xB8;
    ctrl(0x02, 0x80);                           // Graphics II, as most games
    ctrl(0xE2, 0x81);
    ctrl(0x06, 0x82);
    ctrl(0xFF, 0x83);
    ctrl(0x03, 0x84);
    ctrl(0x36, 0x85);
    ctrl(0x07, 0x86);
    for (;;) {
        bench_list();
        bench_mark();
    }
}

#ifndef BENCH_HOST
extern uint32_t __stack_top;
void __attribute__((naked, noreturn)) _start(void) { __asm volatile("ldr sp, =__stack_top\n bl main\n b ."); }
void *_sbrk(int n) {
    (void)n;
    return (void *)-1;
}
#endif
