// bench.c -- what lib/wsg costs the cart (prove.sh bench builds it for
// tools/armcount): a game's WSG writes as MAME made them (mkbench.py packs
// them into bench_data), made into the cart's samples a list at a time:
// each list's writes, then its 100 samples (Mappy's lists: 100 samples in
// 60,236 console cycles, 3,231 ticks of the chip).
#include <stdint.h>

#include "wsg/wsg.h"

uint8_t bench_data[440 * 1024];         // mkbench.py's: 8 words, the PROM, the writes
typedef struct { uint32_t tick; uint8_t kind, reg, val, pad; } ev_t;
static wsg_t w;
static wsg_pcm_t p;
static int16_t pcm[100];
volatile int32_t bench_sink;

// armcount.py stops at each call: the cycles since the last are one list's
void __attribute__((noinline)) bench_mark(void) { __asm volatile("" ::: "memory"); }

int main(void) {
	const uint32_t *h = (const uint32_t *)(const void *)bench_data;
	const uint32_t n = h[0];
	const ev_t *ev = (const ev_t *)(const void *)(bench_data + 32 + 256);
	wsg_init(&w, (int)h[1], h[2], h[6] ? bench_data + 32 : 0);
	if (h[3]) wsg_enable(&w, false);    // a 74LS259's reset
	const uint64_t num = 192000ull * 60236, den = 100ull * 3579545;
	wsg_pcm_init(&p, num, den, (float)100 * 3579545u / 60236, 15.0f);
	uint32_t i = 0;
	uint64_t next50 = 3840;
	for (uint64_t list = 1;; list++) {
		const uint64_t end = list * 100 * num / den;   // the list's last tick + 1
		for (; i < n && ev[i].tick < end; i++) {
			for (; next50 <= ev[i].tick; next50 += 3840) wsg_update(&w, next50);
			if (ev[i].kind == 0) wsg_write(&w, ev[i].tick, ev[i].reg, ev[i].val);
			else if (ev[i].kind == 1) wsg_wave_write(&w, ev[i].reg, ev[i].val);
			else wsg_enable(&w, ev[i].val != 0);
		}
		for (; next50 < end; next50 += 3840) wsg_update(&w, next50);
		wsg_pcm(&w, &p, 2000.0f * 64.0f, pcm, 100);
		bench_sink = pcm[99];
		bench_mark();
	}
}

extern uint32_t __stack_top;
void __attribute__((naked, noreturn)) _start(void) { __asm volatile("ldr sp, =__stack_top\n bl main\n b ."); }
void *_sbrk(int n) { (void)n; return (void *)-1; }
