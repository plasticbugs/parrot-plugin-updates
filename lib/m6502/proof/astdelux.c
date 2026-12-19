// license:BSD-3-Clause
// copyright-holders:Brad Oliver, Bernd Wiebelt, Allard van der Bas, Aaron Giles
//
// astdelux.c -- the proof board: Asteroids Deluxe (MAME 0.288's astdelux,
// src/mame/atari/asteroid.cpp, with machine/er2055.cpp's EAROM) on
// lib/sched, lib/m6502, lib/pokey, lib/avgdvg and lib/discrete, for the
// Mac, to run beside MAME and compare (prove.sh). Not a plugin: no
// picture, no cart code, its sound only into files. It has every timer of MAME's machine that ends a
// timeslice (the NMI, the watchdog, the screen's VBLANK and scanline 0, the
// sound manager's 50 Hz update, the DVG's two, the POKEY's synchronizes,
// the input lines'), so the POKEY is where MAME's is when the game reads
// RANDOM, and every instruction can match.
//
//   astdelux -roms astdelux.zip [-frames N] [-script FILE]
//            [-trace FILE]      compare with MAME's trace (trace.lua's lines,
//                               registers A X Y P SP totalcycles), a FIFO or a file
//            [-dump FILE] [-taps FILE]   mame_compare.h's records (astdelux.desc)
//            [-pokey FILE]      compare the POKEY's samples with MAME's (float32,
//                               sound.lua's), sample for sample
//            [-discrete FILE]   the same for the discrete sound (adsnd.h), at 48 kHz
//            [-pcm FILE]        the cart's samples (int16, about 5,930.6 a second)
//            [-mix FILE]        MAME's two streams mixed, unclipped (float32, 48 kHz)
//            [-mamevg]          run MAME's own avgdvg.cpp beside lib/avgdvg
//                               (built with -DWITH_MAMEVG) and compare
//            [-idle]            skip the game's two wait loops (not with -trace)
//            [-speed]           no compare: time the run
//
// The ROMs are read from the zip with unzip, never kept.
//
// bench.c builds the same board for the cart's M33 (ASTDELUX_BENCH: no
// host, no compares) to count what it costs there.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifndef ASTDELUX_BENCH
#include <stdio.h>
#include <time.h>

#include "mame_compare.h"
#endif

#include "avgdvg/avgdvg.h"
#include "m6502/m6502.h"
#include "pokey/pokey.h"
#include "sched/sched.h"

#include "adsnd.h"
#ifdef WITH_MAMEVG
#include "avgdvg/proof/mamevg.h"
#endif

// ---- the board ------------------------------------------------------------------
static uint8_t rom[0x8000];                 // $4800-$57FF vector ROM, $6000-$7FFF program
static uint8_t ram[0x200], sram[2][0x100], vram[0x800];
static uint8_t dvgprom[256];
static uint8_t earom[64], earom_addr, earom_data, earom_ctl;
static uint8_t latch259;                    // the LS259's outputs
static uint8_t in0, in1, dsw1 = 0x00, dsw2 = 0xfd;
static m6502_t cpu;
static pokey_t pk;
static avgdvg_t vg;
static int t_nmi, t_wd, t_vbl, t_scan0, t_snd, t_vgrun, t_vghalt;
static uint32_t frame_no;
static int watchdog_fired;

// the machine's times (MAME's from_hz, as attoseconds)
#define CPU_HZ 1512000u
#define NMI_PERIOD ((sched_time_t)SCHED_HZ(12096000.0 / 4096 / 12))        // 246.09375 Hz
#define WD_PERIOD ((sched_time_t)SCHED_HZ(12096000.0 / 4096 / 256))
#define FRAME_PERIOD ((sched_time_t)SCHED_HZ(12096000.0 / 4096 / 12 / 4))  // the screen's refresh
#define SND_PERIOD (SCHED_SEC / 50)                        // the sound manager's update

static uint8_t bus_rd(uint16_t a);
static void bus_wr(uint16_t a, uint8_t v);
// The game's two wait loops, a third of its instructions (found by
// counting instructions by PC): BIT $2002; BMI at $6014 waits for the DVG
// to halt, LSR $75; BCC at $601C for the NMI to set $75. $2002 is the
// DVG's done bit, which only its halt timer changes, so both can be
// skipped (m6502_wait_loop). On with -idle (the bench has it on); not with
// -trace, whose lines are every instruction.
static int idle_on;
static m6502_wait_t wl_dvg, wl_nmi;
static int wl_dvg_turn, wl_nmi_turn;
static void board_idle(m6502_t *c);

// the program's ROM and the zero page first, inline: most of the reads
static inline uint8_t cpu_rd(uint16_t a) {
    if ((a & 0x7fff) >= 0x6000) return rom[a & 0x7fff];
    if ((a & 0x7fff) < 0x0200) return ram[a & 0x7fff];
    return bus_rd(a);
}
static inline void cpu_wr(uint16_t a, uint8_t v) {
    if ((a & 0x7fff) < 0x0200) ram[a & 0x7fff] = v;
    else bus_wr(a, v);
}
#define M6502_RD(a) cpu_rd(a)
#define M6502_WR(a, v) cpu_wr(a, v)
#define M6502_IDLE(c) do { if (idle_on) board_idle(c); } while (0)
#ifndef ASTDELUX_BENCH
static void trace_insn(m6502_t *c);
static int tracing;
#define M6502_TRACE(c) do { if (tracing) trace_insn(c); } while (0)
#else
#endif
#include "m6502/m6502.c"

static void board_idle(m6502_t *c) {
    if (c->npc == 0x6014) {
        if (m6502_wait_taken(&wl_dvg, c, bus_rd(0x2002))) m6502_idle_skip(c, wl_dvg_turn);
    } else if (c->npc == 0x601C) {
        if (m6502_wait_taken(&wl_nmi, c, ram[0x75])) m6502_idle_skip(c, wl_nmi_turn);
    }
}

#define SCHED_CPUS 2
#define SCHED_RUN(d, n) ((d) == 0 ? m6502_run(&cpu, (n)) : pokey_run(&pk, (n)))
#define SCHED_ABORT(d) ((d) == 0 ? m6502_abort(&cpu) : pokey_abort(&pk))
#define SCHED_DONE(d) ((d) == 0 ? m6502_done(&cpu) : pokey_done(&pk))
#include "sched/sched.c"

// ---- the cart's sound -----------------------------------------------------------------
// lib/arcade's samples, 100 a list (ARC_PCM_N in ARC_PCM_PERIOD_T of the
// console's ARC_CONSOLE_HZ, about 5,930.6 a second): each one the mean of
// the POKEY's RC output over its clocks (pokey_rcf), plus the mean of the
// discrete graph's samples in its time, less the POKEY's resting level
// (the DAC rests at 0). The graph runs at MAME's 48,000 a second
// (CART_DISC_PER 0), or at CART_DISC_PER samples a cart sample. Slower, its
// sample-and-hold catches other bits of the noise, so the explosions are
// other explosions (correlation 0.75 with MAME's at 2). Both builds make them: the
// bench to count their cost, the Mac board for -pcm (samplecmp.py against
// -mix, MAME's two streams mixed, or MAME's -wavwrite).
#define CART_PCM_N 100ull
#define CART_PERIOD_T 60359ull
#define CART_CONSOLE_HZ 3579545ull
#define CART_BIN_D (CART_PCM_N * CART_CONSOLE_HZ)  // a cart sample is CART_PERIOD_T / CART_BIN_D seconds
#ifndef CART_DISC_PER
#define CART_DISC_PER 0
#endif
#ifndef CART_GAIN
#define CART_GAIN 0.75f                     // MAME's mix, less the rest, to int16: about -21 dBFS in play
#endif
#define PCM_RING 512u                       // more than a frame's samples

// the first of a source's ticks in each cart sample: ceil(b * k / CART_BIN_D)
// for b = 0, 1, 2 ..., where the source has k / CART_PERIOD_T ticks a second;
// a step at a time, with no 64-bit division
typedef struct { uint64_t q, kq; uint32_t r, kr; } edge_t;
static void edge_init(edge_t *e, uint64_t k) { e->q = 0; e->r = 0; e->kq = k / CART_BIN_D; e->kr = (uint32_t)(k % CART_BIN_D); }
static uint64_t edge_next(edge_t *e) {     // the next sample's first tick
    e->q += e->kq;
    e->r += e->kr;
    if (e->r >= CART_BIN_D) { e->r -= (uint32_t)CART_BIN_D; e->q++; }
    return e->q + (e->r != 0);
}

static pokey_rcf_t rcf;
static float pk_rest;                       // the POKEY's output with every volume 0
static float pcm_pk[PCM_RING], pcm_ds[PCM_RING];
static uint64_t pk_bin, pk_at, pk_lo, pk_hi, pcm_done;  // the open sample, the clock got to, its clocks, samples out
static float pk_sum;
static edge_t pk_edges;
static void cart_pokey_to(uint64_t c) {     // the POKEY's part, up to clock c
    while (c >= pk_hi) {
        const uint32_t n = (uint32_t)(pk_hi - pk_at);
        if (n) pk_sum += pokey_rcf_mean(&rcf, n) * (float)n;
        pcm_pk[pk_bin % PCM_RING] = pk_sum / (float)(pk_hi - pk_lo) - pk_rest;
        pk_sum = 0;
        pk_bin++;
        pk_at = pk_lo = pk_hi;
        pk_hi = edge_next(&pk_edges);
    }
    if (c > pk_at) {
        const uint32_t n = (uint32_t)(c - pk_at);
        pk_sum += pokey_rcf_mean(&rcf, n) * (float)n;
        pk_at = c;
    }
}
static ad_snd_t dc;                         // the discrete graph at the cart's rate for it
static uint32_t dc_hz;                      // its ticks a second, times CART_PERIOD_T (fits 32 bits)
static uint64_t dc_made, dc_bin, dc_lo, dc_hi;
static float dc_sum;
static edge_t dc_edges;
static void cart_disc_to_now(void) {        // the discrete graph's part, through now (as MAME's stream update)
    const uint64_t idx = sched_ticks(sched_now(), dc_hz) / CART_PERIOD_T;
    while (dc_made <= idx) {
        dc_sum += (float)ad_snd_sample(&dc);
        if (++dc_made == dc_hi) {           // the cart sample's last
            pcm_ds[dc_bin % PCM_RING] = dc_sum / (float)(dc_hi - dc_lo);
            dc_sum = 0;
            dc_bin++;
            dc_lo = dc_hi;
            dc_hi = edge_next(&dc_edges);
        }
    }
}
static void cart_sound_reset(void) {
    pokey_rcf_t r = rcf;
    pokey_rcf_set(&r, 0);
    pk_rest = r.v0;
    pk_bin = pk_at = pk_lo = pcm_done = 0;
    pk_sum = 0;
    edge_init(&pk_edges, (uint64_t)CPU_HZ * CART_PERIOD_T);
    pk_hi = edge_next(&pk_edges);
    dc_hz = CART_DISC_PER ? (uint32_t)(CART_DISC_PER * CART_BIN_D) : 48000u * (uint32_t)CART_PERIOD_T;
    ad_snd_reset(&dc, (double)dc_hz / CART_PERIOD_T);
    dc_made = dc_bin = dc_lo = 0;
    dc_sum = 0;
    edge_init(&dc_edges, dc_hz);
    dc_hi = edge_next(&dc_edges);
}
// the samples both parts have, as int16
static void cart_pcm_flush(void (*emit)(int16_t)) {
    const uint64_t ready = pk_bin < dc_bin ? pk_bin : dc_bin;
    for (; pcm_done < ready; pcm_done++) {
        float v = (pcm_pk[pcm_done % PCM_RING] + pcm_ds[pcm_done % PCM_RING]) * (CART_GAIN * 32767.0f);
        emit((int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int)v));
    }
}

// the discrete graph at MAME's rate (the Mac board's compare with -discrete)
#ifndef ASTDELUX_BENCH
#define DISC_RATE 48000u                    // MAME's machine().sample_rate()
static ad_snd_t dx;
static uint64_t dx_made;
static void disc_check(uint64_t i, float v);
// -mix: MAME's two streams (the POKEY's a clock, the discrete's at 48 kHz,
// both checked against MAME's) mixed at 48 kHz, before MAME's resampler
// and its clipping: what the cart's samples should be
static FILE *mix_out;
#define MIX_RING 4096u
static float mix_pk[MIX_RING], mix_ds[MIX_RING];
static uint64_t mix_pk_bin, mix_ds_n, mix_done;
static double mix_pk_sum;
static uint64_t mix_edge(uint64_t k) { return k * CPU_HZ / DISC_RATE; }   // (31.5 clocks a sample)
static void mix_pokey(uint64_t clock, float v) {      // POKEY sample `clock`
    mix_pk_sum += v;
    if (clock + 1 == mix_edge(mix_pk_bin + 1)) {
        mix_pk[mix_pk_bin % MIX_RING] = (float)(mix_pk_sum / (double)(mix_edge(mix_pk_bin + 1) - mix_edge(mix_pk_bin)));
        mix_pk_sum = 0;
        mix_pk_bin++;
    }
}
static void mix_flush(void) {
    const uint64_t ready = mix_pk_bin < mix_ds_n ? mix_pk_bin : mix_ds_n;
    for (; mix_done < ready; mix_done++) {
        const float v = mix_pk[mix_done % MIX_RING] + mix_ds[mix_done % MIX_RING];
        if (mix_out) fwrite(&v, 4, 1, mix_out);
    }
}
static void mame_disc_to_now(void) {
    const uint64_t idx = sched_ticks(sched_now(), DISC_RATE);
    for (; dx_made <= idx; dx_made++) {
        const float v = (float)ad_snd_sample(&dx);
        mix_ds[dx_made % MIX_RING] = v;
        mix_ds_n = dx_made + 1;
        disc_check(dx_made, v);
    }
}
#else
static void mame_disc_to_now(void) {}
#endif
// the board's writes to the graph: each brings the samples up to now first
// (only if it changes something, as MAME's inputs do)
static void snd_explode(uint8_t v) {
    if (!ad_snd_explode_changes(&dc, v)) return;
    mame_disc_to_now();
    cart_disc_to_now();
#ifndef ASTDELUX_BENCH
    ad_snd_explode(&dx, v);
#endif
    ad_snd_explode(&dc, v);
}
static void snd_noise_reset(void) {
    if (dc.pulse == 0) return;
    mame_disc_to_now();
    cart_disc_to_now();
#ifndef ASTDELUX_BENCH
    ad_snd_noise_reset(&dx);
#endif
    ad_snd_noise_reset(&dc);
}
static void snd_thrust(int on) {
    mame_disc_to_now();
    cart_disc_to_now();
#ifndef ASTDELUX_BENCH
    ad_snd_thrust(&dx, on);
#endif
    ad_snd_thrust(&dc, on);
}

// ---- the compares -----------------------------------------------------------------
#ifndef ASTDELUX_BENCH
static FILE *trace_in, *dump_out, *taps_out, *pokey_in;
static uint64_t insns, frames_marked;
static int failed;

static int mame_line(char *buf, size_t n) {         // MAME's next line that counts
    while (fgets(buf, (int)n, trace_in)) {
        if (buf[0] == '\n' || buf[0] == '\r' || strstr(buf, "(interrupted at") || strstr(buf, "(loops for")) continue;
        return 1;
    }
    return 0;
}
static void trace_check(const char *mine) {
    char theirs[512];
    if (failed) return;
    if (!mame_line(theirs, sizeof theirs)) {
        printf("trace: MAME's trace ended after %llu instructions (mine: %s)\n", (unsigned long long)insns, mine);
        failed = 1;
        return;
    }
    char *colon = theirs[0] == '-' ? NULL : strchr(theirs, ':');
    size_t k = colon ? (size_t)(colon - theirs) : strcspn(theirs, "\r\n");
    if (strlen(mine) != k || memcmp(mine, theirs, k)) {
        printf("trace: instruction %llu, frame %u differs\n  MAME: %s  mine: %s\n", (unsigned long long)insns, frame_no,
               theirs, mine);
        failed = 1;
    }
}
static void trace_insn(m6502_t *c) {
    char s[96];
    snprintf(s, sizeof s, "A=%02X X=%02X Y=%02X P=%02X SP=%04X totalcycles=%08X %04X", c->a, c->x, c->y, c->p, c->sp,
             (unsigned)m6502_total(c), c->npc);
    insns++;
    trace_check(s);
}

// the POKEY's samples: sample s is the output after the POKEY's clock s
static pokey_rc_t rc;
static uint64_t rc_next;                    // the next sample to make
static uint64_t samples_same;
static double worst_diff;
static void pokey_samples_to(uint64_t end) {    // make samples rc_next .. end-1
    while (rc_next < end) {
        float mine = (float)pokey_rc_sample(&rc);
        mix_pokey(rc_next, mine);
        if (pokey_in && !failed) {
            float theirs;
            if (fread(&theirs, 4, 1, pokey_in) != 1) { pokey_in = NULL; }
            else if (memcmp(&mine, &theirs, 4)) {
                double d = (double)mine - (double)theirs;
                if (d < 0) d = -d;
                if (d > worst_diff) worst_diff = d;
                if (samples_same + 1 == rc_next + 1)
                    printf("pokey: sample %llu differs: MAME %.9g, mine %.9g (raw %04X)\n", (unsigned long long)rc_next,
                           theirs, mine, rc.raw);
                failed = 1;
            } else
                samples_same++;
        }
        rc_next++;
    }
}
static void pokey_out(pokey_t *p, uint32_t raw) {
    pokey_samples_to(p->clocks);
    pokey_rc_set(&rc, raw);
    cart_pokey_to(p->clocks);
    pokey_rcf_set(&rcf, raw);
}

// the discrete graph's samples against MAME's :discrete stream (sound.lua)
static FILE *disc_in, *pcm_out;
static uint64_t disc_same;
static void disc_check(uint64_t i, float mine) {
    float theirs;
    if (!disc_in || failed) return;
    if (fread(&theirs, 4, 1, disc_in) != 1) { disc_in = NULL; return; }
    if (memcmp(&mine, &theirs, 4)) {
        printf("discrete: sample %llu differs: MAME %.9g, mine %.9g\n", (unsigned long long)i, theirs, mine);
        failed = 1;
    } else
        disc_same++;
}
static void pcm_emit(int16_t v) { if (pcm_out) fwrite(&v, 2, 1, pcm_out); }
#else
static void pokey_out(pokey_t *p, uint32_t raw) {
    cart_pokey_to(p->clocks);
    pokey_rcf_set(&rcf, raw);
}
static void bench_frame(uint32_t frame);
static void bench_point(int x, int y, uint32_t color, int intensity);
static void bench_clear(void);
#endif

// ---- the DVG ------------------------------------------------------------------------
static uint8_t vec_rd(avgdvg_t *v, uint32_t a) { (void)v; return bus_rd((uint16_t)a); }
static void vg_timer(avgdvg_t *v, int which, int64_t delay, int param);
static uint64_t vg_points;
static int vg_most;                         // the most points the DVG held at a go
static void vg_point(avgdvg_t *v, int x, int y, uint32_t color, int intensity);
static void vg_clear(avgdvg_t *v) { (void)v; }
#ifdef WITH_MAMEVG
// MAME's own avgdvg.cpp beside it: every call the same, in the same order
static mamevg_t *mvg;
static int use_mamevg;
typedef struct { int kind; int64_t a, b, c, d; } vgev_t;
static vgev_t vq[2][20000];
static int vqn[2];
static void vq_put(int s, int kind, int64_t a, int64_t b, int64_t c, int64_t d) {
    if (vqn[s] < 20000) vq[s][vqn[s]++] = (vgev_t){ kind, a, b, c, d };
}
static uint8_t m_rd(void *u, uint32_t a) { (void)u; return bus_rd((uint16_t)a); }
static void m_timer(void *u, int which, int64_t delay, int param) { (void)u; vq_put(1, 0, which, delay, param, 0); }
static void m_point(void *u, int x, int y, uint32_t c, int i) { (void)u; vq_put(1, 1, x, y, c, i); }
static void m_clear(void *u) { (void)u; vq_put(1, 2, 0, 0, 0, 0); }
static uint64_t vg_events_same;
static void vg_compare(const char *what) {
    if (!use_mamevg) return;
    if (vqn[0] != vqn[1] || memcmp(vq[0], vq[1], sizeof(vgev_t) * (size_t)vqn[0]) ||
        avgdvg_done(&vg) != mamevg_done(mvg)) {
        printf("dvg: %s at frame %u: lib/avgdvg and MAME's avgdvg.cpp differ (%d vs %d events)\n", what, frame_no, vqn[0],
               vqn[1]);
        failed = 1;
    }
    vg_events_same += (uint64_t)vqn[0];
    vqn[0] = vqn[1] = 0;
}
#define VQ_PUT(...) vq_put(0, __VA_ARGS__)
#else
#define vg_compare(what) ((void)0)
#define VQ_PUT(...) ((void)0)
#endif
static void vg_timer(avgdvg_t *v, int which, int64_t delay, int param) {
    (void)v;
    VQ_PUT(0, which, delay, param, 0);
    sched_timer_adjust(which ? t_vghalt : t_vgrun, delay, param, SCHED_NEVER);
}
static void vg_point(avgdvg_t *v, int x, int y, uint32_t color, int intensity) {
    (void)v;
    (void)x;
    (void)y;
    (void)color;
    (void)intensity;
    VQ_PUT(1, x, y, color, intensity);
    vg_points++;
#ifdef ASTDELUX_BENCH
    bench_point(x, y, color, intensity);
#endif
}
static void vg_clear_cb(avgdvg_t *v) {
    vg_clear(v);
#ifdef ASTDELUX_BENCH
    bench_clear();
#endif
    VQ_PUT(2, 0, 0, 0, 0);
}
static void vgrun_cb(int param) {
    (void)param;
    avgdvg_run_timer(&vg);
#ifdef WITH_MAMEVG
    if (use_mamevg) mamevg_run_timer(mvg);
#endif
    vg_compare("run");
}
static void vghalt_cb(int param) {
    avgdvg_halt_timer(&vg, param);
#ifdef WITH_MAMEVG
    if (use_mamevg) mamevg_halt_timer(mvg, param);
#endif
    vg_compare("halt");
}

// ---- the EAROM (ER2055), as MAME's er2055.cpp --------------------------------------
enum { ER_CK = 1, ER_C1 = 2, ER_C2 = 4, ER_CS1 = 8, ER_CS2 = 16 };
static void er_update(void) {
    switch (earom_ctl & (ER_C1 | ER_C2)) {
    case 0: earom[earom_addr] &= earom_data; break;
    case ER_C2: earom[earom_addr] = 0xff; break;
    }
}
static void er_set_control(int cs1, int cs2, int c1, int c2) {
    uint8_t old = earom_ctl;
    earom_ctl = (uint8_t)((old & ER_CK) | (c1 ? ER_C1 : 0) | (c2 ? ER_C2 : 0) | (cs1 ? ER_CS1 : 0) | (cs2 ? ER_CS2 : 0));
    if ((earom_ctl & (ER_CS1 | ER_CS2)) != (ER_CS1 | ER_CS2) || earom_ctl == old) return;
    er_update();
}
static void er_set_clk(int state) {
    uint8_t old = earom_ctl;
    if (state) earom_ctl |= ER_CK;
    else earom_ctl &= (uint8_t)~ER_CK;
    if ((earom_ctl & (ER_CS1 | ER_CS2)) == (ER_CS1 | ER_CS2) && earom_ctl != old && !state) {
        if (earom_ctl & ER_C1) earom_data = earom[earom_addr];
        er_update();
    }
}
static void earom_control_w(uint8_t d) {
    // CK = DB0, C1 = /DB2, C2 = DB1, CS1 = DB3, /CS2 = GND
    er_set_control((d >> 3) & 1, 1, !((d >> 2) & 1), (d >> 1) & 1);
    er_set_clk(d & 1);
}

// ---- the bus ---------------------------------------------------------------------------
static void tap(const char *name, uint16_t a, uint8_t v) {
#ifndef ASTDELUX_BENCH
    if (!taps_out) return;
    sched_time_t t = sched_now();
    mc_tap_at(taps_out, name, frame_no, a, v, (int64_t)sched_epoch(), t);
#else
    (void)name;
    (void)a;
    (void)v;
#endif
}
static uint8_t bus_rd(uint16_t a) {
    a &= 0x7fff;
    if (a < 0x0200) return ram[a];
    if (a < 0x0400) return sram[((a >> 8) & 1) ^ ((latch259 >> 4) & 1)][a & 0xff];
    if (a >= 0x4000 && a < 0x4800) return vram[a & 0x7ff];
    if ((a >= 0x4800 && a < 0x5800) || a >= 0x6000) return rom[a];
    if (a >= 0x2000 && a < 0x2008) {
        // IN0: bit 1 the 3 kHz clock (total_cycles & 0x100), bit 2 the DVG's halt (active low)
        uint8_t port = (uint8_t)((in0 & 0xf9) | ((m6502_total(&cpu) & 0x100) ? 0x02 : 0) | (avgdvg_done(&vg) ? 0 : 0x04));
        return (port & (1 << (a & 7))) ? 0x80 : 0x7f;
    }
    if (a >= 0x2400 && a < 0x2408) return (in1 & (1 << (a & 7))) ? 0x80 : 0x7f;
    if (a >= 0x2800 && a < 0x2804) {            // DSW1 through the 74153
        int s = a & 3;
        return (uint8_t)(0xfc | (((dsw1 >> (7 - 2 * s)) & 1) << 1) | ((dsw1 >> (6 - 2 * s)) & 1));
    }
    if (a >= 0x2c00 && a < 0x2c10) return pokey_read(&pk, a & 15);
    if (a >= 0x2c40 && a < 0x2c80) return earom_data;
    return 0;                                   // unmapped
}
static void bus_wr(uint16_t a, uint8_t v) {
    a &= 0x7fff;
    if (a < 0x0200) { ram[a] = v; return; }
    if (a < 0x0400) { sram[((a >> 8) & 1) ^ ((latch259 >> 4) & 1)][a & 0xff] = v; return; }
    if (a >= 0x4000 && a < 0x4800) { vram[a & 0x7ff] = v; return; }
    if (a >= 0x2c00 && a < 0x2c10) { tap("pokey", a, v); pokey_write(&pk, a & 15, v); return; }
    switch (a) {
    case 0x3000:
        tap("dvg", a, v);
        if (vg.nvect > vg_most) vg_most = vg.nvect;
        avgdvg_go(&vg);
#ifdef WITH_MAMEVG
        if (use_mamevg) mamevg_go(mvg);
#endif
        vg_compare("go");
        return;
    case 0x3400: sched_timer_adjust(t_wd, WD_PERIOD, 0, SCHED_NEVER); return;
    case 0x3600: tap("explode", a, v); snd_explode(v); return;
    case 0x3a00: tap("earom", a, v); earom_control_w(v); return;
    case 0x3e00: tap("noise", a, v); snd_noise_reset(); return;
    }
    if (a >= 0x3200 && a < 0x3240) { earom_addr = a & 0x3f; earom_data = v; return; }
    if (a >= 0x3c00 && a < 0x3c08) {
        tap("latch", a, v);
        const uint8_t old = latch259;
        if (v & 0x80) latch259 |= (uint8_t)(1 << (a & 7));
        else latch259 &= (uint8_t)~(1 << (a & 7));
        if ((old ^ latch259) & 0x08) snd_thrust(latch259 >> 3 & 1);   // Q3: THRUST_EN
        return;
    }
}

// ---- the timers --------------------------------------------------------------------------
static void nmi_set(int state) { m6502_set_nmi(&cpu, state); }
static void nmi_cb(int param) {
    (void)param;
    if (!(in0 & 0x80)) {                        // (not with the self-test switch on)
        sched_set_input(0, SCHED_ASSERT_LINE);
        sched_set_input(0, SCHED_CLEAR_LINE);
    }
}
static void wd_cb(int param) {
    (void)param;
    watchdog_fired = 1;
}
static void scan0_cb(int param) { (void)param; }
static void snd_cb(int param) { (void)param; }
static void pokey_sync_cb(int param) { pokey_synced(&pk, param >> 16, param & 0xffff); }
static void pokey_sync(pokey_t *p, int what, int param) {
    (void)p;
    sched_synchronize(pokey_sync_cb, (what << 16) | (param & 0xffff));
}
static uint8_t pokey_allpot(pokey_t *p) { (void)p; return dsw2; }

#ifndef ASTDELUX_BENCH
static mc_script_t script;
static int script_at;

static void dump_frame(void) {
    if (!dump_out) return;
    mc_begin(dump_out, "ADFR", frame_no);
    for (int a = 0; a < 0x400; a++) mc_u8(dump_out, bus_rd((uint16_t)a));
    mc_bytes(dump_out, vram, sizeof vram);
    mc_u16(dump_out, cpu.npc);
    mc_u8(dump_out, cpu.a);
    mc_u8(dump_out, cpu.x);
    mc_u8(dump_out, cpu.y);
    mc_u8(dump_out, cpu.p);
    mc_u16(dump_out, cpu.sp);
}
static void frame_cb(int param) {
    (void)param;
    frame_no++;
    pokey_samples_to(pk.clocks);
    mame_disc_to_now();
    mix_flush();
    cart_pokey_to(pk.clocks);
    cart_disc_to_now();
    cart_pcm_flush(pcm_emit);
    // frame_done: the script's events for this frame, the trace's mark, the record
    for (; script_at < script.n && script.ev[script_at].frame <= frame_no; script_at++) {
        const mc_event_t *e = &script.ev[script_at];
        if (e->frame != frame_no) continue;
        if (!strcmp(e->name, "in0")) in0 = (uint8_t)mc_apply(in0, 0x08 | 0x10, e->value);
        else if (!strcmp(e->name, "in1")) in1 = (uint8_t)mc_apply(in1, 0x01 | 0x08 | 0x20 | 0x40 | 0x80, e->value);
    }
    if (tracing && trace_in) {
        char s[40];
        snprintf(s, sizeof s, "-- frame %u", frame_no);
        trace_check(s);
        frames_marked++;
    }
    dump_frame();
}
#else
static void bench_emit(int16_t v);
static void frame_cb(int param) {
    (void)param;
    frame_no++;
    cart_pokey_to(pk.clocks);
    cart_disc_to_now();
    cart_pcm_flush(bench_emit);
    bench_frame(frame_no);
}
#endif

static void board_reset(void) {
    // the devices' resets in MAME's order, then the driver's machine_reset
    sched_reset_cpu(0);
    m6502_reset(&cpu);
    sched_timer_adjust(t_nmi, NMI_PERIOD, 0, NMI_PERIOD);
    sched_timer_adjust(t_wd, WD_PERIOD, 0, SCHED_NEVER);
    sched_reset_cpu(1);
    pokey_reset(&pk);
    avgdvg_reset(&vg);
#ifdef WITH_MAMEVG
    if (use_mamevg) mamevg_reset(mvg);
#endif
    cart_sound_reset();
#ifndef ASTDELUX_BENCH
    ad_snd_reset(&dx, DISC_RATE);
#endif
    earom_control_w(0);
    latch259 = 0;
}

// power on: MAME's device order (the CPU, then the POKEY), the timers, the reset
static void board_power_on(void) {
    // the wait loops, if this is the ROM they're in
    wl_dvg_turn = m6502_wait_loop(&rom[0x6014], 0x6014, &wl_dvg);
    wl_nmi_turn = m6502_wait_loop(&rom[0x601C], 0x601C, &wl_nmi);
    if (wl_dvg.addr != 0x2002 || wl_nmi.addr != 0x75) wl_dvg_turn = wl_nmi_turn = 0;
    idle_on = idle_on && wl_dvg_turn && wl_nmi_turn;
    sched_init();
    sched_cpu(0, CPU_HZ, 1, 1);
    sched_cpu(1, CPU_HZ, 1, 1);
    sched_line(0, 0, SCHED_LINE_NORMAL, 0, nmi_set);
    m6502_init(&cpu);
    pokey_init(&pk);
    pk.sync = pokey_sync;
    pk.allpot_r = pokey_allpot;
    pk.out = pokey_out;
    avgdvg_init(&vg, AVGDVG_DVG, dvgprom);
    vg.rd = vec_rd;
    vg.membase = 0x4000;
    vg.timer = vg_timer;
    vg.add_point = vg_point;
    vg.clear_list = vg_clear_cb;
    avgdvg_screen(&vg, 522, 1566, 394, 1182);
#ifdef WITH_MAMEVG
    if (use_mamevg) {
        mamevg_io_t io = { m_rd, NULL, m_timer, m_point, m_clear, NULL, NULL };
        mvg = mamevg_new(AVGDVG_DVG, dvgprom, NULL, NULL, NULL, 0x4000, 522, 1566, 394, 1182, &io);
    }
#endif
    // the timers (allocated as MAME's devices allocate theirs)
    t_snd = sched_timer_alloc(snd_cb);
    t_nmi = sched_timer_alloc(nmi_cb);
    t_wd = sched_timer_alloc(wd_cb);
    t_vbl = sched_timer_alloc(frame_cb);
    t_scan0 = sched_timer_alloc(scan0_cb);
    t_vgrun = sched_timer_alloc(vgrun_cb);
    t_vghalt = sched_timer_alloc(vghalt_cb);
    sched_timer_adjust(t_snd, SND_PERIOD, 0, SND_PERIOD);
    // the screen: VBLANK at each frame's start, scanline 0 at 283 scanlines before it
    const sched_time_t scantime = FRAME_PERIOD / 300;
    sched_timer_adjust(t_vbl, FRAME_PERIOD, 0, FRAME_PERIOD);
    sched_timer_adjust(t_scan0, FRAME_PERIOD - 283 * scantime, 0, FRAME_PERIOD);
    board_reset();
}

#ifndef ASTDELUX_BENCH
// ---- the ROMs -------------------------------------------------------------------------------
static int load(const char *zip, const char *name, uint8_t *dst, size_t n) {
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "unzip -p '%s' '%s'", zip, name);
    FILE *f = popen(cmd, "r");
    if (!f) return -1;
    size_t got = fread(dst, 1, n, f);
    pclose(f);
    if (got != n) { fprintf(stderr, "astdelux: %s: %zu bytes of %s, not %zu\n", zip, got, name, n); return -1; }
    return 0;
}

int main(int argc, char **argv) {
    const char *zip = NULL, *script_path = NULL, *trace_path = NULL, *dump_path = NULL, *taps_path = NULL,
               *pokey_path = NULL, *disc_path = NULL, *pcm_path = NULL, *mix_path = NULL;
    uint32_t frames = 600;
    int speed = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-roms") && i + 1 < argc) zip = argv[++i];
        else if (!strcmp(argv[i], "-frames") && i + 1 < argc) frames = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-script") && i + 1 < argc) script_path = argv[++i];
        else if (!strcmp(argv[i], "-trace") && i + 1 < argc) trace_path = argv[++i];
        else if (!strcmp(argv[i], "-dump") && i + 1 < argc) dump_path = argv[++i];
        else if (!strcmp(argv[i], "-taps") && i + 1 < argc) taps_path = argv[++i];
        else if (!strcmp(argv[i], "-pokey") && i + 1 < argc) pokey_path = argv[++i];
        else if (!strcmp(argv[i], "-discrete") && i + 1 < argc) disc_path = argv[++i];
        else if (!strcmp(argv[i], "-pcm") && i + 1 < argc) pcm_path = argv[++i];
        else if (!strcmp(argv[i], "-mix") && i + 1 < argc) mix_path = argv[++i];
#ifdef WITH_MAMEVG
        else if (!strcmp(argv[i], "-mamevg")) use_mamevg = 1;
#endif
        else if (!strcmp(argv[i], "-speed")) speed = 1;
        else if (!strcmp(argv[i], "-idle")) idle_on = 1;
        else { fprintf(stderr, "astdelux: what is %s?\n", argv[i]); return 2; }
    }
    if (!zip) { fprintf(stderr, "usage: astdelux -roms astdelux.zip [options] (see astdelux.c)\n"); return 2; }
    static const struct { const char *name; uint16_t at; } roms[] = {
        { "036430-02.d1", 0x6000 }, { "036431-02.ef1", 0x6800 }, { "036432-02.fh1", 0x7000 },
        { "036433-03.j1", 0x7800 }, { "036800-02.r2", 0x4800 }, { "036799-01.np2", 0x5000 },
    };
    for (size_t i = 0; i < sizeof roms / sizeof roms[0]; i++)
        if (load(zip, roms[i].name, rom + roms[i].at, 0x800)) return 2;
    if (load(zip, "034602-01.c8", dvgprom, 256)) return 2;
    if (mc_script_load(script_path, &script) != 0) { perror(script_path); return 2; }
    if (trace_path && !(trace_in = fopen(trace_path, "r"))) { perror(trace_path); return 2; }
    if (dump_path && !(dump_out = fopen(dump_path, "wb"))) { perror(dump_path); return 2; }
    if (taps_path && !(taps_out = fopen(taps_path, "w"))) { perror(taps_path); return 2; }
    if (pokey_path && !(pokey_in = fopen(pokey_path, "rb"))) { perror(pokey_path); return 2; }
    if (disc_path && !(disc_in = fopen(disc_path, "rb"))) { perror(disc_path); return 2; }
    if (pcm_path && !(pcm_out = fopen(pcm_path, "wb"))) { perror(pcm_path); return 2; }
    if (mix_path && !(mix_out = fopen(mix_path, "wb"))) { perror(mix_path); return 2; }
    tracing = trace_in != NULL;
    if (tracing && idle_on) { fprintf(stderr, "astdelux: -idle skips instructions -trace must see\n"); return 2; }

    pokey_rc_init(&rc, 10000.0, 0.015e-6, 5.0, CPU_HZ);
    pokey_rcf_init(&rcf, 10000.0f, 0.015e-6f, 5.0f, CPU_HZ);
    board_power_on();

    if (tracing) trace_check("-- frame 0");
    clock_t t0 = clock();
    while (frame_no < frames && !failed && !watchdog_fired) sched_timeslice();
    double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
    pokey_samples_to(pk.clocks);
    mame_disc_to_now();
    mix_flush();
    if (mix_out) fclose(mix_out);
    cart_pokey_to(pk.clocks);
    cart_disc_to_now();
    cart_pcm_flush(pcm_emit);
    if (pcm_out) fclose(pcm_out);

    if (watchdog_fired) { printf("astdelux: the watchdog fired at frame %u\n", frame_no); failed = 1; }
    if (tracing && !failed)
        printf("trace: %llu instructions and %llu frame marks the same as MAME's, frames 1-%u\n",
               (unsigned long long)insns, (unsigned long long)frames_marked, frames);
    if (disc_path && !failed)
        printf("discrete: %llu samples the same as MAME's (%.2f s)\n", (unsigned long long)disc_same,
               (double)disc_same / DISC_RATE);
    if (pokey_path && !failed)
        printf("pokey: %llu samples the same as MAME's (%.2f s)\n", (unsigned long long)samples_same,
               (double)samples_same / CPU_HZ);
#ifdef WITH_MAMEVG
    if (use_mamevg && !failed)
        printf("dvg: %llu events (timers, points, clears) the same as MAME's avgdvg.cpp, %llu points\n",
               (unsigned long long)vg_events_same, (unsigned long long)vg_points);
#endif
    if (speed)
        printf("speed: %u frames (%.1f s of the game) in %.2f s on this Mac, %llu points, at most %d held\n", frames,
               frames / 61.5234375, secs, (unsigned long long)vg_points, vg_most);
    if (dump_out) fclose(dump_out);
    if (taps_out) fclose(taps_out);
    // (on a match, drain a FIFO so MAME can finish; on a difference, close it,
    // and MAME stops at its next write)
    if (trace_in) {
        char b[4096];
        if (!failed) while (fread(b, 1, sizeof b, trace_in) > 0) {}
        fclose(trace_in);
    }
    return failed ? 1 : 0;
}
#endif
