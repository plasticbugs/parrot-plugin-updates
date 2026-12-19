// license:BSD-3-Clause
// copyright-holders:Ernesto Corvi
//
// mb88.h -- the Fujitsu MB88xx 4-bit MCUs (MB8841 to MB8844, MB88201,
// MB88202) as MAME 0.288's mb88_cpu_device (src/devices/cpu/mb88xx/
// mb88xx.cpp) runs them: the same instructions, cycles, timer, interrupts,
// serial port and ports, and the same timeslices, so a board built on it
// can match MAME frame by frame. Namco's 50XX to 54XX are MB884x chips
// running Namco's programs (lib/namco).
//
// The state is an mb88_t, so a board can have any number. The instructions
// are a template, mb88.c: the board's .c file defines the CPU's connections
// as macros and includes it, once for each wiring, with its own MB88_NAME
// (README.md):
//
//   #define MB88_NAME(x)   n51_##x            // n51_run()
//   #define MB88_ROM       rom51              // program memory
//   #define MB88_K_R()     ...                // the K port, 4 bits
//   #define MB88_R_R(p)    ...                // R port p (0-3), 4 bits
//   #define MB88_O_W(d, mask) ...             // the O port
//   #include "mb88/mb88.c"
//
// What a scheduler calls (lib/sched's CPU interface):
//   <name>_run(m, cycles)  a timeslice: the cycles it ran
//   mb88_abort(m), mb88_done(m), mb88_total(m), mb88_adjust_icount(m, d)
//   mb88_set_irq(m, state) the IRQ pin (a rising edge with PIO bit 2 interrupts)
//   mb88_set_tc(m, state)  the TC pin (a falling edge with PIO bit 6 counts the timer)
//   mb88_reset(m)          device_reset (and the total back to 0)
//
// The serial port's clock is a timer of the board's (MAME's is a
// scheduler timer at clock / 6, which ends every timeslice while it runs):
// mb88.c says when the program starts or stops it (MB88_SERIAL), and the
// board's timer calls mb88_serial_tick().
//
// Ported from MAME 0.288 by the Parrot Cart contributors, from the Galaga
// plugin's copy. MAME's license is BSD-3-Clause (LICENSE).
#ifndef MB88_H
#define MB88_H
#include <stdbool.h>
#include <stdint.h>

typedef struct mb88 {
    uint8_t PC;                 // 6 bits
    uint8_t PA;                 // the page
    uint16_t SP[4];             // returns (11 bits); bits 13-15 keep ST, ZF, CF in an interrupt
    uint8_t SI;                 // 2 bits
    uint8_t A, X, Y;            // 4 bits each
    uint8_t st, zf, cf, vf, sf, if_;
    uint8_t pio;                // the peripheral enables
    uint8_t TH, TL, TP;         // the timer: high, low, prescaler
    uint8_t ctr;                // the TC pin's last level
    uint8_t SB;                 // the serial register
    uint16_t SBcount;
    uint8_t o_output;           // the O port's latch
    uint8_t pending_irq;
    bool in_irq;
    uint8_t ram[128];           // the data RAM, a nibble a byte (MB88_RAM_MASK of it used)
    // the timeslice
    int icount, cycles_running, cycles_stolen;
    bool executing;
    uint64_t total;             // cycles since the reset, the slice's before it ends
    void *user;                 // the board's (mb88_init keeps it)
} mb88_t;

static inline void mb88_abort(mb88_t *m) {
    if (!m->executing || m->icount <= 0) return;
    m->cycles_stolen += m->icount;
    m->cycles_running -= m->icount;
    m->icount = 0;
}
static inline void mb88_adjust_icount(mb88_t *m, int delta) { m->icount += delta; }
static inline int mb88_done(const mb88_t *m) { return m->cycles_running - m->icount; }
static inline uint64_t mb88_total(const mb88_t *m) {
    return m->total + (m->executing ? (uint64_t)(int64_t)(m->cycles_running - m->icount) : 0u);
}

#define MB88_INT_SERIAL   0x01
#define MB88_INT_TIMER    0x02
#define MB88_INT_EXTERNAL 0x04

// execute_set_input(MB88XX_IRQ_LINE): on a rising edge, an interrupt if enabled
static inline void mb88_set_irq(mb88_t *m, int state) {
    state = state ? 1 : 0;
    if (!m->if_ && state && (m->pio & MB88_INT_EXTERNAL)) m->pending_irq |= MB88_INT_EXTERNAL;
    m->if_ = (uint8_t)state;
}

static inline void mb88_increment_timer(mb88_t *m) {
    m->TL = (m->TL + 1) & 0x0f;
    if (m->TL == 0) {
        m->TH = (m->TH + 1) & 0x0f;
        if (m->TH == 0) {
            m->vf = 1;
            m->pending_irq |= MB88_INT_TIMER;
        }
    }
}

// execute_set_input(MB88XX_TC_LINE): a falling edge counts the timer, if enabled
static inline void mb88_set_tc(mb88_t *m, int state) {
    state = state ? 1 : 0;
    if (m->ctr && !state && (m->pio & 0x40)) mb88_increment_timer(m);
    m->ctr = (uint8_t)state;
}

// device_start: everything 0 before the first reset (user kept)
static inline void mb88_init(mb88_t *m) {
    void *u = m->user;
    *m = (mb88_t){0};
    m->user = u;
}

// device_reset (and MAME's total_cycles back to 0). The RAM, the O latch,
// IF and the TC pin's level stay as they were.
static inline void mb88_reset(mb88_t *m) {
    m->PC = 0;
    m->PA = 0;
    m->SP[0] = m->SP[1] = m->SP[2] = m->SP[3] = 0;
    m->SI = 0;
    m->A = m->X = m->Y = 0;
    m->st = 1;
    m->zf = m->cf = m->vf = m->sf = 0;
    m->pio = 0;
    m->TH = m->TL = m->TP = 0;
    m->SB = 0;
    m->SBcount = 0;
    m->pending_irq = 0;
    m->in_irq = false;
    m->total = 0;
}

// the PC as MAME's debugger shows it (PA << 6 | PC)
static inline uint16_t mb88_pc(const mb88_t *m) { return (uint16_t)(((unsigned)m->PA << 6) + m->PC); }
// the flags as MAME's GENFLAGS: ST ZF CF VF SF IF in bits 0-5
static inline uint8_t mb88_flags(const mb88_t *m) {
    return (uint8_t)((m->st & 1) | (m->zf & 1) << 1 | (m->cf & 1) << 2 | (m->vf & 1) << 3 | (m->sf & 1) << 4 | (m->if_ & 1) << 5);
}

// MAME's serial_timer: one tick of the serial port's clock, si the SI
// pin (0 or 1). Returns false when it gives up (MB88_SERIAL_GIVE_UP ticks
// since the program last found the register full): the board stops its
// timer then, and MB88_SERIAL_REARM starts it again.
#define MB88_SERIAL_GIVE_UP 1000        // SERIAL_DISABLE_THRESH
#define MB88_SERIAL_DIVIDER 6           // SERIAL_PRESCALE: the timer runs at clock / 6
static inline bool mb88_serial_tick(mb88_t *m, int si) {
    m->SBcount++;
    const bool go_on = m->SBcount < MB88_SERIAL_GIVE_UP;
    if (!m->sf) {
        m->SB = (uint8_t)((m->SB >> 1) | (si ? 8 : 0));
        if (m->SBcount >= 4) {
            m->sf = 1;
            m->pending_irq |= MB88_INT_SERIAL;
        }
    }
    return go_on;
}

#endif
