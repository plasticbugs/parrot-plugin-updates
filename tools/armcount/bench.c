// SPDX-License-Identifier: MIT
// tools/armcount/bench.c -- a bench for tools/armcount/armcount.py. Copy
// it next to your plugin's tests and put your plugin's work for one list
// in bench_list().
//
// The bench is your plugin's code without the cart: no SDK start, no
// console, no card, no USB. It runs on the M33 model in Unicorn, which
// counts the cycles from one bench_mark() call to the next, so call
// bench_mark() once after each list's work and nothing else between. Data
// from outside (a ROM set the user owns, a script of inputs) goes in a
// global that armcount.py fills before the start: --load SYMBOL=FILE. A
// plugin that keeps its ROM in the PSRAM reads it through the SDK's
// cvpsram.h, which a bench includes too (CVPSRAM_CACHED is 0x11000000), and
// --load 0x11000000=FILE puts it there; the PSRAM's cache misses are
// counted too.
//
// This one is a working example: each "list" draws a moving picture of
// 224 x 256 pens and scales it by 3/4 with the SDK's cvscale34(), as an
// arcade plugin does every frame.
//
//   tools/armcount/build.sh /tmp/bench.elf tools/armcount/bench.c sdk/firmware/revc/sdk/cvscale.c
//   ARM_PY=~/armcount-venv/bin/python3
//   $ARM_PY tools/armcount/armcount.py /tmp/bench.elf --lists 120
//
// An emulator's files go after --hot, so they're built as the plugin's
// CMakeLists.txt builds them (-O3 -fno-data-sections), and a ROM set
// after --load:
//
//   tools/armcount/build.sh /tmp/bench.elf test/bench.c src/roms.c lib/arcade/arc*.c
//       sdk/firmware/revc/sdk/swzip.c --hot src/board.c -- -Isrc
//
// (one command, on two lines here)
//   $ARM_PY tools/armcount/armcount.py /tmp/bench.elf --load bench_data=$HOME/roms/game.zip
//
// The same bench builds for the computer too, with tools/armcount/host.sh
// and the same files, to print each list's own numbers (BENCH_HOST below)
// as fast as the computer goes:
//
//   tools/armcount/host.sh /tmp/bench tools/armcount/bench.c sdk/firmware/revc/sdk/cvscale.c
//   BENCH_LISTS=120 /tmp/bench
//
// There BENCH_DATA=FILE does what --load bench_data=FILE does (benchclock.h's
// bench_load, at the start of main()).
//
// A plugin that times its own work reads the cart's clock in the bench
// with bench_us() or bench_cycles() (benchclock.h).
#include <stdint.h>
#include <string.h>

#include "benchclock.h"
#include "cvscale.h"

// What armcount.py may fill from a file before the start (--load
// bench_data=FILE): here, nothing needs it. A plugin puts its ROMs here:
// make it as big as the user's zip (or bigger), and in main() read the
// ROMs from it as the plugin reads them from the card (lib/arcade's
// arcroms.h; build lib/arcade/arcroms.c and the SDK's swzip.c too):
//
//   uint32_t size = arc_zip_size(bench_data, sizeof bench_data);   // where the zip ends
//   arc_roms_take_mem(bench_data, size, roms, n, 0, buf, sizeof buf);
uint8_t bench_data[4];

static uint8_t pens[256][224];          // the board's picture, a pen a pixel
static uint8_t scaled[192][168];
static uint32_t frame;

// one list's work: YOUR CODE (run the board for a frame, make the list)
static void bench_list(void) {
    frame++;
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 224; x++)
            pens[y][x] = (uint8_t)(((x + frame) >> 3 ^ y >> 3) & 1 ? 7 : (x + y + frame) % 31 == 0 ? 15 : 0);
    cvscale34(&pens[0][0], 224, 224, 256, 0, 224, &scaled[0][0], 168);
}

#ifdef BENCH_HOST
// on the computer: BENCH_LISTS lists (600), then the time they took. Print
// a list's own numbers here to see them a list at a time.
#include <stdio.h>
#include <stdlib.h>
void bench_mark(void) {
    static uint32_t lists, limit, t0;
    if (!limit) {
        const char *n = getenv("BENCH_LISTS");
        limit = n && atoi(n) > 0 ? (uint32_t)atoi(n) : 600;
        t0 = bench_us();
    }
    if (++lists >= limit) {
        printf("%u lists in %u ms on this computer\n", (unsigned)lists, (unsigned)((bench_us() - t0) / 1000));
        exit(0);
    }
}
#else
// armcount.py stops at each call: the cycles since the last are one list's
void __attribute__((noinline)) bench_mark(void) { __asm volatile("" ::: "memory"); }
#endif

int main(void) {
    bench_load(bench_data, sizeof bench_data);   // (on the computer, from BENCH_DATA)
    // YOUR CODE: the plugin's start (decode the ROMs from bench_data, reset the board)
    for (;;) {
        bench_list();
        bench_mark();
    }
}

#ifndef BENCH_HOST
extern uint32_t __stack_top;
void __attribute__((naked, noreturn)) _start(void) {
    __asm volatile("ldr sp, =__stack_top\n bl main\n b .");
}
// what newlib asks of a system without one
void *_sbrk(int n) { (void)n; return (void *)-1; }
#endif
