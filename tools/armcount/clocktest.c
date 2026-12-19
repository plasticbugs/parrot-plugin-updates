// SPDX-License-Identifier: MIT
// tools/armcount/clocktest.c -- the self-test's bench (selftest.sh): each
// list waits on one of armcount.py's clocks until its time is up, as a
// plugin's budget does, so its count is the time it asked for. Odd lists
// wait 400,000 cycles by bench_cycles(), even ones 3,000 us by bench_us()
// (450,000 cycles at 150 MHz).
#include <stdint.h>

#include "benchclock.h"

void __attribute__((noinline)) bench_mark(void) { __asm volatile("" ::: "memory"); }

int main(void) {
    for (uint32_t list = 1;; list++) {
        if (list & 1) {
            const uint32_t t0 = bench_cycles();
            while (bench_cycles() - t0 < 400000) {}
        } else {
            const uint32_t t0 = bench_us();
            while (bench_us() - t0 < 3000) {}
        }
        bench_mark();
    }
}

extern uint32_t __stack_top;
void __attribute__((naked, noreturn)) _start(void) {
    __asm volatile("ldr sp, =__stack_top\n bl main\n b .");
}
// what newlib asks of a system without one
void *_sbrk(int n) { (void)n; return (void *)-1; }
