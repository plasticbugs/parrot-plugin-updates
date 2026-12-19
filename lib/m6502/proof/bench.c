// bench.c -- what the proof board costs on the cart's M33 (tools/armcount):
// Asteroids Deluxe on lib/sched, lib/m6502 (its wait loops skipped),
// lib/pokey (its fast way) and lib/avgdvg, as astdelux.c has it with
// -idle, plus what a plugin adds: the vectors drawn into the TMS9918's
// bitmap (vgdraw) and the cart's samples, 100 a list (the POKEY through
// pokey_rcf, the discrete graph in floats at MAME's 48 kHz). Each list
// runs the board for a list's time (ARC_PCM_PERIOD_T of the console's
// cycles, 16.86 ms: a little more than the game's frame), as lib/arcade's
// loop does. The input is prove.sh's script's pattern of play. bench.sh
// builds and runs it.
#include <stdint.h>
#include <string.h>

#include "benchclock.h"
#define ASTDELUX_BENCH
#define DISCRETE_FLOAT
#include "astdelux.c"
#include "avgdvg/vgdraw.h"

// the ROMs, bench.sh's file: $4800-$57FF, $6000-$7FFF, the DVG's PROM
uint8_t bench_data[0x3100];

static vgdraw_t draw;
static int16_t pcm[128];
static int npcm, pictures;
static void bench_emit(int16_t v) {
    if (npcm < 128) pcm[npcm] = v;
    npcm++;
}
static void bench_point(int x, int y, uint32_t color, int intensity) { vgdraw_point(&draw, x, y, color, intensity); }
static void bench_clear(void) {
    pictures++;
    vgdraw_clear(&draw);
}
// prove.sh's script, worked out a frame at a time
static void bench_frame(uint32_t f) {
    uint8_t i0 = 0, i1 = 0;
    if (f >= 150 && f < 156) i1 |= 0x01;
    if (f >= 240 && f < 246) i1 |= 0x08;
    if (f >= 330) {
        uint32_t k = (f - 330) % 240;
        if (k < 30) i1 |= 0x80;
        else if (k >= 60 && k < 76) i1 |= 0x20;
        else if (k >= 90 && k < 110) i1 |= 0x40;
        else if (k >= 150 && k < 162) i1 |= 0x20 | 0x80;
        if ((f / 3) % 3 == 0 && k < 200) i0 |= 0x10;
        if (k == 220 && ((f - 330) / 240) % 3 == 2) i0 |= 0x08;
    }
    in0 = i0;
    in1 = i1;
}

#ifdef BENCH_HOST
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
        printf("%u lists in %u ms on this computer, %d pictures, %u lines in the last\n", (unsigned)lists,
               (unsigned)((bench_us() - t0) / 1000), pictures, (unsigned)draw.lines);
        exit(0);
    }
}
#else
void __attribute__((noinline)) bench_mark(void) { __asm volatile("" ::: "memory"); }
#endif

int main(void) {
#ifdef BENCH_HOST
    FILE *f = getenv("BENCH_DATA") ? fopen(getenv("BENCH_DATA"), "rb") : NULL;   // (armcount's --load, on the Mac)
    if (!f || fread(bench_data, 1, sizeof bench_data, f) != sizeof bench_data) { fprintf(stderr, "bench: BENCH_DATA\n"); return 2; }
    fclose(f);
#endif
    memcpy(rom + 0x4800, bench_data, 0x1000);
    memcpy(rom + 0x6000, bench_data + 0x1000, 0x2000);
    memcpy(dvgprom, bench_data + 0x3000, 256);
    vgdraw_init(&draw, 1045, 789);
    pokey_rcf_init(&rcf, 10000.0f, 0.015e-6f, 5.0f, CPU_HZ);
    idle_on = 1;
    board_power_on();
    for (uint64_t list = 1;; list++) {      // a list: the board to the list's end, then its samples
        npcm = 0;
        while (sched_ticks(sched_now(), (uint32_t)CART_CONSOLE_HZ) < list * CART_PERIOD_T) sched_timeslice();
        cart_pokey_to(pk.clocks);
        cart_disc_to_now();
        cart_pcm_flush(bench_emit);
        bench_mark();
    }
}

#ifndef BENCH_HOST
extern uint32_t __stack_top;
void __attribute__((naked, noreturn)) _start(void) {
    __asm volatile("ldr sp, =__stack_top\n bl main\n b .");
}
void *_sbrk(int n) { (void)n; return (void *)-1; }
#endif
