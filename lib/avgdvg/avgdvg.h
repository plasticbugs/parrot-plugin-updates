// license:BSD-3-Clause
// copyright-holders:Mathis Rosenhauer
//
// avgdvg.h -- Atari's vector generators as MAME 0.288's avgdvg devices
// (src/devices/video/avgdvg.cpp) run them: the DVG (Asteroids, Asteroids
// Deluxe, Lunar Lander) and the AVG with its variants (Battlezone, Red
// Baron, Tempest, Major Havoc, Star Wars, Quantum). The state machine
// steps through its PROM as MAME's does, a slice of 10,000 cycles of
// 12.096 MHz at a time on a timer, so the halt flag the CPU reads
// (done_r) rises on the same cycle. The vectors come out as MAME's
// vector device gets them (add_point, with vg_flush's clipping), for the
// board to draw (vgdraw.h). README.md says how it was proven.
//
// A board on lib/sched gives it two timers and its memory:
//
//   static avgdvg_t vg;
//   avgdvg_init(&vg, AVGDVG_DVG, prom);          // the PROM: 256 bytes, from the set
//   vg.rd = vec_rd;                              // a byte of the CPU's memory
//   vg.membase = 0x4000;
//   vg.timer = vg_timer;                         // which 0: run, 1: halt; adjust(attos, param)
//   vg.add_point = vg_point; vg.clear_list = vg_clear;
//   avgdvg_screen(&vg, 522, 1566, 394, 1182);    // the screen's visible area (MAME's visarea)
//   // the timers' callbacks: avgdvg_run_timer(&vg), avgdvg_halt_timer(&vg, param)
//   // the CPU's: avgdvg_go(&vg) ($3000 in Asteroids), avgdvg_reset(&vg), avgdvg_done(&vg)
//
// Times are attoseconds (lib/sched's sched_time_t): a cycle is
// AVGDVG_ATTOS cycles' worth, MAME's attotime::from_hz(12096000).
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { AVGDVG_DVG, AVGDVG_AVG, AVGDVG_TEMPEST, AVGDVG_MHAVOC, AVGDVG_STARWARS, AVGDVG_QUANTUM, AVGDVG_BZONE };
enum { AVGDVG_TIMER_RUN, AVGDVG_TIMER_HALT };

#define AVGDVG_ATTOS 82671957671LL      // attoseconds a cycle of the 12.096 MHz clock (from_hz, whole)
#define AVGDVG_SLICE 10000              // MAME's VGSLICE: cycles a run of the state machine
// MAME's MAXVECT: points kept between flushes (20 bytes each). A plugin
// can make it smaller (-DAVGDVG_MAXVECT=2048): MAME drops the points past
// it, and so does this, so keep it above the most a game's frame makes
#ifndef AVGDVG_MAXVECT
#define AVGDVG_MAXVECT 10000
#endif

typedef struct {
    int32_t x, y;
    union {
        struct { uint32_t color; int32_t intensity; };  // a point: MAME's rgb_t (0xAARRGGBB), its intensity
        struct { int32_t arg1, arg2; };                 // a clip: its other corner
    };
    uint8_t status;                     // 0 a point, 1 a clip
} avgdvg_vec_t;

typedef struct avgdvg avgdvg_t;
struct avgdvg {
    int type;
    // the board's
    uint8_t (*rd)(avgdvg_t *v, uint32_t addr);          // read_byte of the CPU's space
    uint16_t (*rd16)(avgdvg_t *v, uint32_t addr);       // read_word (Quantum)
    void (*timer)(avgdvg_t *v, int which, int64_t delay, int param);   // emu_timer::adjust
    void (*add_point)(avgdvg_t *v, int x, int y, uint32_t color, int intensity);
    void (*clear_list)(avgdvg_t *v);
    uint32_t (*rand)(avgdvg_t *v);                      // machine().rand() (Major Havoc's sparkle)
    const uint8_t *prom;                // the state machine's PROM, 256 bytes
    const uint8_t *colorram;            // Tempest, Major Havoc
    const uint16_t *colorram16;         // Quantum
    const uint8_t *bank_region;         // Major Havoc's vector ROM banks
    uint32_t membase;
    bool flip_x, flip_y;
    void *user;

    // the screen (device_start)
    int xmin, ymin, xmax, ymax, xcenter, ycenter;
    // the state
    int nvect;
    uint16_t pc;
    uint8_t sp;
    uint16_t dvx, dvy;
    uint16_t stack[4];
    uint16_t data;
    uint8_t state_latch, scale, intensity, op, halt, sync_halt;
    int32_t xpos, ypos;
    // the AVG's
    uint8_t dvy12, int_latch, bin_scale, color;
    uint16_t timer_, xdac_xor, ydac_xor;
    // Major Havoc's, Battlezone's
    uint8_t enspkl, spkl_shift, map;
    uint16_t lst, hst, izblank;
    int32_t clipx_min, clipy_min, clipx_max, clipy_max;
    bool exact;                         // the DVG's vectors a step at a time, as MAME (else at once where nothing clips)
    avgdvg_vec_t vectbuf[AVGDVG_MAXVECT];
};

// power on: the type, the PROM. Everything else 0 (set the callbacks after).
void avgdvg_init(avgdvg_t *v, int type, const uint8_t *prom);
// the screen's visible area, as MAME's device_start takes it
void avgdvg_screen(avgdvg_t *v, int min_x, int max_x, int min_y, int max_y);

// the CPU's side
void avgdvg_go(avgdvg_t *v);            // go_w
void avgdvg_reset(avgdvg_t *v);         // reset_w
static inline int avgdvg_done(const avgdvg_t *v) { return v->sync_halt ? 1 : 0; }   // done_r

// the timers' callbacks
void avgdvg_run_timer(avgdvg_t *v);             // run_state_machine
void avgdvg_halt_timer(avgdvg_t *v, int param); // vg_set_halt_callback

// MAME's rgb_t for a 3-bit colour (vector_device::color111)
static inline uint32_t avgdvg_color111(int c) {
    return 0xff000000u | ((c & 4) ? 0xff0000u : 0) | ((c & 2) ? 0xff00u : 0) | ((c & 1) ? 0xffu : 0);
}
