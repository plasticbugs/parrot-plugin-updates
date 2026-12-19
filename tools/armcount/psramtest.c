// SPDX-License-Identifier: MIT
// tools/armcount/psramtest.c -- the self-test's PSRAM bench (selftest.sh):
// the SDK's cvpsram.h included as a plugin includes it, and each list
// reads a 64 KB stretch of the PSRAM through CVPSRAM_CACHED, a byte every
// 32, so each read is a line the cache doesn't have: armcount.py counts
// 2,048 lines a list. On the M33 that is 0x11000000; with host.sh, the
// stand-in's memory.
#include <stdint.h>

#include "benchclock.h"
#include "cvpsram.h"

volatile uint32_t psram_sum;
volatile uint32_t psram_lists;          // (selftest.sh reads it with --print)

#ifdef BENCH_HOST
#include <stdio.h>
#include <stdlib.h>
void bench_mark(void) {
    static uint32_t lists;
    const char *s = getenv("BENCH_LISTS");
    if (++lists >= (uint32_t)(s && atoi(s) > 0 ? atoi(s) : 6)) {
        printf("%u lists, the PSRAM at %s\n", (unsigned)lists, (void *)CVPSRAM_CACHED == (void *)0x11000000 ? "0x11000000" : "this computer's memory");
        exit(0);
    }
}
#else
void __attribute__((noinline)) bench_mark(void) { __asm volatile("" ::: "memory"); }
#endif

int main(void) {
    for (uint32_t list = 0;; list++) {
        const uint8_t *p = CVPSRAM_CACHED + (list & 63) * 0x10000u;
        uint32_t sum = 0;
        for (uint32_t i = 0; i < 0x10000u; i += 32) sum += p[i];
        psram_sum = sum;
        psram_lists = list + 1;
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
