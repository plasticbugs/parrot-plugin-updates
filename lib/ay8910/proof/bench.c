// license:BSD-3-Clause
// copyright-holders:Couriersud
//
// bench.c -- what lib/ay8910 costs the cart, for tools/armcount: the
// writes a game's AYs got in MAME (replay.c -dump) made into the cart's
// sound a list at a time, as a plugin would: 100 samples a list, 2 runs a
// sample (11,925 a second), each chip's sums through a one-pole filter
// and into the mix. Built three ways (README.md has the commands):
//   -DBENCH_TP     Time Pilot: two AYs at 223,721 ticks a second
//   -DBENCH_JK     Jungle King's board: four AYs at 187,500, three of them
//                  single output, fed Time Pilot's music twice over (the
//                  ticks scaled), as a busy Jungle King would be
//   -DBENCH_TPAY   (with Time Pilot's src/tpay.c) the plugin's own code on
//                  the same writes as BENCH_TP
// and with BENCH_JK:
//   -DBENCH_JK_DUMP  the writes are Jungle King's own (replay.c -dump of
//                  proof/compare.sh junglek): its four chips, its ticks
//   -DBENCH_SMALL  the single-output chips with the small table
#include <stdint.h>
#include <string.h>

#ifdef BENCH_TPAY
#include "tpay.h"
void tp_ay_write(uint64_t tick, int chip, int reg, uint8_t value);
#define RATE 223721u
#define CHIPS 2
#else
#ifdef BENCH_SMALL
#define AY8910_SMALL_3D 1
#endif
#include "ay8910/ay8910.c"
#ifdef BENCH_JK
#define RATE 187500u
#define CHIPS 4
#ifdef BENCH_SMALL
static float tab3d[AY8910_TABLE3D_SMALL_N];
#else
static float tab3d[AY8910_TABLE3D_N];
#endif
#else
#define RATE 223721u
#define CHIPS 2
#endif
static ay8910_t ay[CHIPS];
#endif

uint8_t bench_data[262144];             // replay.c -dump of Time Pilot (--load bench_data=FILE)
#define BENCH_WRITES (sizeof bench_data / 8)

#define LIST_T 60036u                   // a list in the console's T
#define CONSOLE_HZ 3579545u
#define PCM_N 100u
#define OVER 2u

static uint32_t pos;                    // the next write
static uint64_t list_end;               // the ticks made by the end of this list
static uint64_t ticks_num, bin_rem;
static float fy[CHIPS * 3], mix[PCM_N];

static inline uint32_t w_tick(uint32_t i) {
    const uint8_t *b = &bench_data[8 * i];
    uint32_t t = (uint32_t)(b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24);
#if defined(BENCH_JK) && !defined(BENCH_JK_DUMP)
    t = (uint32_t)((uint64_t)t * RATE / 223721u);
#endif
    return t;
}

static void bench_list(void) {
    ticks_num += (uint64_t)RATE * LIST_T;
    list_end = ticks_num / CONSOLE_HZ;
    // the board's writes for the list, queued
    while (pos < BENCH_WRITES && (pos == 0 || w_tick(pos) != 0) && w_tick(pos) < list_end) {     // (zeros: the end)
        const uint8_t *b = &bench_data[8 * pos];
#ifdef BENCH_TPAY
        tp_ay_write(w_tick(pos), b[4], b[5], b[6]);
#elif defined(BENCH_JK_DUMP)
        if (b[4] < CHIPS) ay8910_write(&ay[b[4]], w_tick(pos), b[5], b[6]);
#else
        for (int c = b[4]; c < CHIPS; c += 2) ay8910_write(&ay[c], w_tick(pos), b[5], b[6]);
#endif
        pos++;
    }
    // the samples: bins of RATE / 11,925 ticks, kept whole with a remainder
    const uint64_t den = (uint64_t)PCM_N * CONSOLE_HZ * OVER, num = (uint64_t)RATE * LIST_T;
    for (uint32_t k = 0; k < PCM_N; k++) {
        float s = 0;
        for (uint32_t b = 0; b < OVER; b++) {
            int n = (int)(num / den);
            bin_rem += num % den;
            if (bin_rem >= den) { bin_rem -= den; n++; }
#ifdef BENCH_TPAY
            float o[6];
            tpay_mean(n, o);
            for (int i = 0; i < 6; i++) { fy[i] += (o[i] * 0.6f - fy[i]) * 0.3f; s += fy[i]; }
#else
            float inv = 1.0f / (float)n;
            for (int c = 0; c < CHIPS; c++) {
                float o[3] = {0, 0, 0};
                ay8910_run(&ay[c], n, o);
                for (int i = 0; i < ay8910_outputs(&ay[c]); i++) {
                    fy[3 * c + i] += (o[i] * inv * 0.6f - fy[3 * c + i]) * 0.3f;
                    s += fy[3 * c + i];
                }
            }
#endif
        }
        mix[k] = s;
    }
}

void __attribute__((noinline)) bench_mark(void) { __asm volatile("" ::: "memory"); }

int main(void) {
#ifdef BENCH_TPAY
    tpay_reset();
#else
    for (int c = 0; c < CHIPS; c++) {
        ay8910_config_t cfg;
        memset(&cfg, 0, sizeof cfg);
        cfg.clock = RATE * 8;
        cfg.flags = AY8910_LEGACY_OUTPUT;
#ifdef BENCH_JK
#ifdef BENCH_SMALL
        if (c) cfg.flags = AY8910_SINGLE_OUTPUT, cfg.table3d_small = tab3d;
#else
        if (c) cfg.flags = AY8910_SINGLE_OUTPUT, cfg.table3d = tab3d;
#endif
#endif
        ay8910_init(&ay[c], &cfg);
    }
#endif
    for (;;) {
        bench_list();
        bench_mark();
    }
}

extern uint32_t __stack_top;
void __attribute__((naked, noreturn)) _start(void) {
    __asm volatile("ldr sp, =__stack_top\n bl main\n b .");
}
void *_sbrk(int n) { (void)n; return (void *)-1; }
