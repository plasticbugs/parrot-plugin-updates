// license:BSD-3-Clause
// copyright-holders:Olivier Galibert
//
// m6502.h -- the NMOS 6502 as MAME 0.288's m6502 (src/devices/cpu/m6502)
// runs it: the same instructions (the undocumented ones too, unless left
// out), decimal mode, flags, bus cycles (the dummy ones too), interrupt
// entry and the same timeslice behaviour. Like MAME's, it stops inside an
// instruction, after the bus cycle where the timeslice runs out, and the
// next run carries on from there, so a board built with it can be checked
// against MAME instruction by instruction and cycle by cycle. README.md
// says where it came from and how it was proven; m6502.c has the license
// in full.
//
// The CPU's state is an m6502_t, so a board can have several. The
// instructions are a template, m6502.c: a plugin's .c file says how the CPU
// reaches its memory and includes it (m6502.c has the whole list):
//
//   #define M6502_RD(a)     main_rd(a)        // a byte read (a: uint16_t)
//   #define M6502_WR(a, v)  main_wr(a, v)     // a byte write
//   #include "m6502/m6502.c"                  // m6502_run(), m6502_reset()
//
// For two CPUs wired differently, include it twice, each after its own
// connections and a name:
//   #define M6502_NAME(x) snd6502_##x   ->  snd6502_run(), snd6502_reset()
// CPUs wired alike can share one copy: the macros see the CPU as `c` (an
// m6502_t *), and c->user is the plugin's own.
//
// What a scheduler calls, with MAME's execute_run semantics (lib/sched):
//
//   <name>_run(c, cycles)     run a timeslice: bus cycles while cycles are
//                             left; it stops after the one that uses the
//                             last (or after an access whose handler called
//                             m6502_abort). Returns the cycles run
//   m6502_abort(c)            abort_timeslice: the run stops after the bus
//                             cycle now going on
//   m6502_adjust_icount(c,d)  add d to the cycles left
//   m6502_done(c)             cycles run so far in the running timeslice
//   m6502_now(c)              cycles since power on, to the start of the bus
//                             cycle now going on (in a handler: the cycle
//                             of its access)
//   m6502_total(c)            MAME's total_cycles(): the same, since the
//                             last <name>_reset
//   m6502_set_irq(c, state)   the IRQ, NMI and SO lines (execute_set_input):
//   m6502_set_nmi(c, state)   1 asserted, 0 clear. NMI and SO act on a
//   m6502_set_so(c, state)    rising edge
//   <name>_reset(c)           the RESET pin (device_reset): the reset's own
//                             bus cycles run at the start of the next run
//   m6502_init(c)             power on, as MAME's device_start (A 0, X $80,
//                             Y 0, P $36, S $100), then <name>_reset
//   m6502_idle_skip(c, turn)  a wait loop's turns at once (M6502_IDLE), with
//                             m6502_wait_loop to find the loop (README.md
//                             "Wait loops")
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum {
    M6502_F_C = 0x01, M6502_F_Z = 0x02, M6502_F_I = 0x04, M6502_F_D = 0x08,
    M6502_F_B = 0x10, M6502_F_E = 0x20, M6502_F_V = 0x40, M6502_F_N = 0x80
};

// the input lines (MAME's M6502_IRQ_LINE, M6502_SET_OVERFLOW, INPUT_LINE_NMI)
enum { M6502_LINE_IRQ = 0, M6502_LINE_SO = 3, M6502_LINE_NMI = 32 };

// c->inst_state: the opcode running, or the reset's microcode
#define M6502_STATE_RESET 0xff00

typedef struct m6502 {
    uint16_t pc;                    // MAME's m_PC: where the next byte is read
    uint16_t npc;                   // the instruction's own address (the debugger's PC)
    uint16_t ppc;                   // the one before it
    uint16_t sp;                    // $0100-$01FF
    uint16_t tmp;
    uint8_t tmp2, a, x, y, p, ir;
    bool nmi_state, irq_state, v_state;     // the lines' levels
    bool nmi_pending, irq_taken, sync, inhibit;
    int inst_state;                 // the opcode running, M6502_STATE_RESET, or -1 between
    int inst_substate;              // the step it stopped after (0: none)
    int32_t icount;                 // cycles left in this timeslice
    int32_t slice;                  // the timeslice's length (less any abort)
    uint64_t end;                   // the cycle count it ends at
    uint64_t reset_at;              // the cycle count at the last reset
    void *user;                     // the plugin's
} m6502_t;

// cycles since power on, to the start of the bus cycle going on now
static inline uint64_t m6502_now(const m6502_t *c) { return c->end - (uint64_t)(int64_t)c->icount; }
// MAME's total_cycles(): since the last reset
static inline uint64_t m6502_total(const m6502_t *c) { return m6502_now(c) - c->reset_at; }
// cycles run so far in the running timeslice
static inline int m6502_done(const m6502_t *c) { return c->slice - c->icount; }

// abort_timeslice: the cycles left are given back. The bus cycle going on
// finishes and the run stops after it, inside the instruction if that is
// where it is, as MAME's does. (Between runs icount is 0 or less: nothing.)
static inline void m6502_abort(m6502_t *c) {
    if (c->icount > 0) {
        c->end -= (uint64_t)(int64_t)c->icount;
        c->slice -= c->icount;
        c->icount = 0;
    }
}

// cycles taken (negative) or given back: MAME's adjust_icount
static inline void m6502_adjust_icount(m6502_t *c, int delta) { c->icount += delta; }

// power on: MAME's m6502_device::init. Call <name>_reset after.
static inline void m6502_init(m6502_t *c) {
    void *user = c->user;
    memset(c, 0, sizeof *c);
    c->user = user;
    c->x = 0x80;
    c->p = 0x36;
    c->sp = 0x0100;
    c->inst_state = M6502_STATE_RESET;
}

// The lines, MAME's execute_set_input. A board on lib/sched sets them
// through sched_set_input (MAME's event queue and its synchronize), or from
// a timer callback, so the change lands between timeslices as MAME's does.
// One that a handler sets while this CPU runs ends the run after the bus
// cycle going on, as MAME's synchronised set_input_line would.
static inline void m6502_set_irq(m6502_t *c, int state) {
    if (state && !c->irq_state) m6502_abort(c);
    c->irq_state = state != 0;
}
// NMI on the line's rising edge, but not at the very cycle RESET was let go
static inline void m6502_set_nmi(m6502_t *c, int state) {
    if (!c->nmi_state && state && m6502_total(c)) {
        c->nmi_pending = true;
        m6502_abort(c);
    }
    c->nmi_state = state != 0;
}
// SO: V set on the rising edge (not at the cycle RESET was let go)
static inline void m6502_set_so(m6502_t *c, int state) {
    if (!c->v_state && state && m6502_total(c)) c->p |= M6502_F_V;
    c->v_state = state != 0;
}
static inline void m6502_set_input(m6502_t *c, int line, int state) {
    if (line == M6502_LINE_IRQ) m6502_set_irq(c, state);
    else if (line == M6502_LINE_NMI) m6502_set_nmi(c, state);
    else if (line == M6502_LINE_SO) m6502_set_so(c, state);
}

// ---- wait loops ---------------------------------------------------------------
// Inside a timeslice nothing but the CPU changes memory, and the lines are
// looked at only between bus cycles the CPU itself runs, so a loop that
// reads RAM until an interrupt changes it goes round the same way every
// turn. m6502_idle_skip, called at the loop's first instruction (from
// M6502_IDLE), takes all but the last turn or two at once: the turn that
// runs out the slice still runs, and stops on the same bus cycle MAME's
// does. Only for a loop whose reads have no side effects and whose byte
// only a timer or an interrupt changes (see m6502_wait_taken), and left out
// of a trace build: the turns it skips aren't traced.
static inline void m6502_idle_skip(m6502_t *c, int turn) {
    if (turn > 0 && c->icount > turn) c->icount -= (c->icount - 1) / turn * turn;
}

// The loops m6502_wait_loop knows, from the program's bytes at the loop's
// first instruction (pc):
//   LDA/LDX/LDY/BIT zp or abs, then a branch back to it    (a turn: 6 or 7 cycles)
//   LSR/ASL zp or abs, then a branch back to it            (8 or 9: a byte the
//                                                           NMI sets, shifted till then)
// It returns the cycles a turn (0: not one of these), and fills w: the
// address the loop reads. The branch must go back to the loop's start
// without crossing a page. m6502_wait_taken says whether, with v the byte
// at w->addr, the loop goes round again and the CPU is already as a turn
// leaves it (the register loaded, the byte shifted to 0, and the flags:
// from the second turn on), with no interrupt coming first: skip only
// then. The read must have no side effects and keep its value inside a
// timeslice (RAM, ROM, or a port nothing changes but a timer: not a clock
// bit the CPU's own cycles move), and a shift's write must go to RAM.
typedef struct { uint16_t addr; uint8_t op, br; } m6502_wait_t;
static inline int m6502_wait_loop(const uint8_t *p, uint16_t pc, m6502_wait_t *w) {
    int n, cyc;
    switch (p[0]) {
    case 0xA5: case 0xA6: case 0xA4: case 0x24: n = 2; cyc = 3; w->addr = p[1]; break;
    case 0xAD: case 0xAE: case 0xAC: case 0x2C: n = 3; cyc = 4; w->addr = (uint16_t)(p[1] | p[2] << 8); break;
    case 0x46: case 0x06: n = 2; cyc = 5; w->addr = p[1]; break;
    case 0x4E: case 0x0E: n = 3; cyc = 6; w->addr = (uint16_t)(p[1] | p[2] << 8); break;
    default: return 0;
    }
    if ((p[n] & 0x1f) != 0x10) return 0;                // a branch
    uint16_t after = (uint16_t)(pc + n + 2);
    if ((uint16_t)(after + (int8_t)p[n + 1]) != pc || ((after ^ pc) & 0xff00)) return 0;
    w->op = p[0];
    w->br = p[n];
    return cyc + 3;
}
static inline bool m6502_wait_taken(const m6502_wait_t *w, const m6502_t *c, uint8_t v) {
    static const uint8_t flag[4] = { M6502_F_N, M6502_F_V, M6502_F_C, M6502_F_Z };
    if (c->irq_taken || c->nmi_pending || (c->irq_state && !(c->p & M6502_F_I))) return false;   // it goes first
    uint8_t p = c->p;
    switch (w->op) {
    case 0x24: case 0x2C:                               // BIT: N V from v, Z from A & v
        p = (uint8_t)((p & ~(M6502_F_N | M6502_F_V | M6502_F_Z)) | (v & 0xc0) | ((c->a & v) ? 0 : M6502_F_Z));
        break;
    case 0x46: case 0x06: case 0x4E: case 0x0E:         // a shift of 0: 0 again, C and N clear, Z set
        if (v) return false;
        p = (uint8_t)((p & ~(M6502_F_N | M6502_F_C)) | M6502_F_Z);
        break;
    default:                                            // a load: N Z from v, and the register v
        if ((w->op & 3) == 1 ? c->a != v : (w->op & 3) == 2 ? c->x != v : c->y != v) return false;
        p = (uint8_t)((p & ~(M6502_F_N | M6502_F_Z)) | (v & 0x80) | (v ? 0 : M6502_F_Z));
        break;
    }
    return p == c->p && ((p & flag[w->br >> 6]) != 0) == ((w->br & 0x20) != 0);
}

// What M6502_NAME(x) makes, for another file that calls them:
//   M6502_DECLARE(snd6502)  ->  int snd6502_run(m6502_t *, int); ...
#define M6502_DECLARE(p)                        \
    void p##_reset(m6502_t *c);                 \
    int p##_run(m6502_t *c, int cycles);
