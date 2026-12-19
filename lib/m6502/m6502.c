// license:BSD-3-Clause
// copyright-holders:Olivier Galibert
//
// m6502.c -- the 6502's instructions, a template (m6502.h has the API,
// README.md the story). A plugin's .c file defines how the CPU reaches its
// memory, then includes this; it defines <name>_reset and <name>_run, and
// can be included again with other macros for another CPU.
//
//   M6502_NAME(x)        the functions' names (default m6502_##x)
//   M6502_RD(a)          a data read (a is a uint16_t). Required.
//   M6502_WR(a, v)       a byte write. Required.
//   M6502_RD_ARG(a)      optional: a read of the program after the opcode
//                        (operands, and the reset and interrupt vectors;
//                        MAME's read_arg). Default M6502_RD
//   M6502_RD_SYNC(a)     optional: an opcode read (MAME's read_sync, with
//                        SYNC high). Default M6502_RD_ARG
//   M6502_DUMMY(a)       optional: a data read whose value the 6502 throws
//                        away (the extra cycles of indexed and read-modify-
//                        write instructions, and of the stack). Default: a
//                        real read, M6502_RD, as MAME's. Define it as
//                        ((void)0) only where no dummy read can reach I/O:
//                        a POKEY or a watchdog read has side effects, and
//                        MAME's synchronize on a POKEY read moves the
//                        timeslices
//   M6502_DUMMY_ARG(a)   optional: the same for the program (the cycle after
//                        a one-byte opcode, a taken branch). Default
//                        M6502_RD_ARG
//   M6502_IACK(line)     optional: an interrupt is being taken (MAME's
//                        standard_irq_callback, M6502_LINE_IRQ or _NMI),
//                        just before its vector is read
//   M6502_SYNC_W(state)  optional: the SYNC pin, 1 at each opcode read, 0
//                        after it (MAME's sync_w callback)
//   M6502_TRACE(c)       optional: called at each instruction's start
//                        (MAME's debugger_instruction_hook; an interrupt's
//                        entry counts as one, at the address it interrupted),
//                        c->npc its address
//   M6502_NO_TRACE       no M6502_TRACE from this copy
//   M6502_IDLE(c)        optional: called at each instruction's start too,
//                        for m6502_idle_skip (m6502.h)
//   M6502_NO_UNDOC       1: leave out the opcodes the 6502 doesn't document
//                        (about a third of the code); one runs as a 2-cycle
//                        NOP after M6502_UNDOC(c), which is not what MAME
//                        does. Default 0: all of them, as MAME runs them
//   M6502_UNDOC(c)       optional: with M6502_NO_UNDOC, an undocumented
//                        opcode was met (c->npc its address, c->ir it)
//   M6502_HOT            optional: an attribute for the run function (a RAM
//                        section)
//
// The macros see the CPU as `c` (an m6502_t *), so one copy can serve several
// CPUs wired alike (c->user).
//
// Timing is MAME's: every bus cycle is a read or a write, and each costs one
// cycle. After each, if the timeslice has run out (or a handler aborted it)
// the CPU stops there, and the next run carries on after it. An interrupt is
// looked at in the cycle an opcode is read (after the read): taken, the
// opcode is dropped and BRK's microcode runs instead. CLI, SEI and PLP set
// I after that look, so the old I decides. The instructions are MAME's own
// (m6502_ops.h, from MAME's om6502.lst by m6502gen.py).
//
// Copyright (c) Olivier Galibert and the MAME team; the changes for Parrot
// Cart, the Parrot Cart contributors.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice,
//    this list of conditions and the following disclaimer.
// 2. Redistributions in binary form must reproduce the above copyright
//    notice, this list of conditions and the following disclaimer in the
//    documentation and/or other materials provided with the distribution.
// 3. Neither the name of the copyright holder nor the names of its
//    contributors may be used to endorse or promote products derived from
//    this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
#include "m6502.h"

#if !defined(M6502_RD) || !defined(M6502_WR)
#error "m6502.c: define M6502_RD(a) and M6502_WR(a, v) before including it"
#endif
#ifndef M6502_NAME
#define M6502_NAME(x) m6502_##x
#endif
#ifndef M6502_RD_ARG
#define M6502_RD_ARG(a) M6502_RD(a)
#endif
#ifndef M6502_RD_SYNC
#define M6502_RD_SYNC(a) M6502_RD_ARG(a)
#endif
#ifndef M6502_DUMMY
#define M6502_DUMMY(a) ((void)M6502_RD(a))
#endif
#ifndef M6502_DUMMY_ARG
#define M6502_DUMMY_ARG(a) ((void)M6502_RD_ARG(a))
#endif
#ifndef M6502_IACK
#define M6502_IACK(line) ((void)0)
#endif
#ifndef M6502_SYNC_W
#define M6502_SYNC_W(state) ((void)0)
#endif
#ifndef M6502_IDLE
#define M6502_IDLE(c) ((void)0)
#endif
#ifndef M6502_NO_UNDOC
#define M6502_NO_UNDOC 0
#endif
#ifndef M6502_UNDOC
#define M6502_UNDOC(c) ((void)0)
#endif
#ifndef M6502_HOT
#define M6502_HOT
#endif

// MAME's helpers (m6502.h, m6502.cpp), once for every copy
#ifndef M6502_HELPERS_
#define M6502_HELPERS_
static inline bool m6502_page_changing(uint16_t base, int delta) { return ((base + delta) ^ base) & 0xff00; }
static inline uint16_t m6502_set_l(uint16_t base, uint8_t val) { return (uint16_t)((base & 0xff00) | val); }
static inline uint16_t m6502_set_h(uint16_t base, uint8_t val) { return (uint16_t)((base & 0x00ff) | (val << 8)); }
static inline void m6502_dec_sp(m6502_t *c) { c->sp = m6502_set_l(c->sp, (uint8_t)(c->sp - 1)); }
static inline void m6502_inc_sp(m6502_t *c) { c->sp = m6502_set_l(c->sp, (uint8_t)(c->sp + 1)); }
#define F_N M6502_F_N
#define F_V M6502_F_V
#define F_D M6502_F_D
#define F_Z M6502_F_Z
#define F_C M6502_F_C
static inline void m6502_set_nz(m6502_t *c, uint8_t v) {
    c->p &= ~(F_Z | F_N);
    if (v & 0x80) c->p |= F_N;
    if (!v) c->p |= F_Z;
}
static inline void m6502_do_adc_d(m6502_t *c, uint8_t val) {
    uint8_t cy = c->p & F_C ? 1 : 0;
    c->p &= ~(F_N | F_V | F_Z | F_C);
    uint8_t al = (uint8_t)((c->a & 15) + (val & 15) + cy);
    if (al > 9) al += 6;
    uint8_t ah = (uint8_t)((c->a >> 4) + (val >> 4) + (al > 15));
    if (!(uint8_t)(c->a + val + cy)) c->p |= F_Z;
    else if (ah & 8) c->p |= F_N;
    if (~(c->a ^ val) & (c->a ^ (ah << 4)) & 0x80) c->p |= F_V;
    if (ah > 9) ah += 6;
    if (ah > 15) c->p |= F_C;
    c->a = (uint8_t)((ah << 4) | (al & 15));
}
static inline void m6502_do_adc_nd(m6502_t *c, uint8_t val) {
    uint16_t sum = (uint16_t)(c->a + val + (c->p & F_C ? 1 : 0));
    c->p &= ~(F_N | F_V | F_Z | F_C);
    if (!(uint8_t)sum) c->p |= F_Z;
    else if ((int8_t)sum < 0) c->p |= F_N;
    if (~(c->a ^ val) & (c->a ^ sum) & 0x80) c->p |= F_V;
    if (sum & 0xff00) c->p |= F_C;
    c->a = (uint8_t)sum;
}
static inline void m6502_do_adc(m6502_t *c, uint8_t val) {
    if (c->p & F_D) m6502_do_adc_d(c, val);
    else m6502_do_adc_nd(c, val);
}
static inline void m6502_do_arr_nd(m6502_t *c) {
    bool cy = c->p & F_C;
    c->p &= ~(F_N | F_Z | F_C | F_V);
    c->a >>= 1;
    if (cy) c->a |= 0x80;
    if (!c->a) c->p |= F_Z;
    else if ((int8_t)c->a < 0) c->p |= F_N;
    if (c->a & 0x40) c->p |= F_V | F_C;
    if (c->a & 0x20) c->p ^= F_V;
}
static inline void m6502_do_arr_d(m6502_t *c) {
    bool cy = c->p & F_C;           // (the adc/ror interaction gives an extremely weird result)
    c->p &= ~(F_N | F_Z | F_C | F_V);
    uint8_t a = c->a >> 1;
    if (cy) a |= 0x80;
    if (!a) c->p |= F_Z;
    else if ((int8_t)a < 0) c->p |= F_N;
    if ((a ^ c->a) & 0x40) c->p |= F_V;
    if ((c->a & 0x0f) >= 0x05) a = (uint8_t)(((a + 6) & 0x0f) | (a & 0xf0));
    if ((c->a & 0xf0) >= 0x50) {
        a += 0x60;
        c->p |= F_C;
    }
    c->a = a;
}
static inline void m6502_do_arr(m6502_t *c) {
    if (c->p & F_D) m6502_do_arr_d(c);
    else m6502_do_arr_nd(c);
}
static inline void m6502_do_cmp(m6502_t *c, uint8_t val1, uint8_t val2) {
    c->p &= ~(F_N | F_Z | F_C);
    uint16_t r = (uint16_t)(val1 - val2);
    if (!r) c->p |= F_Z;
    else if ((int8_t)r < 0) c->p |= F_N;
    if (!(r & 0xff00)) c->p |= F_C;
}
static inline void m6502_do_sbc_d(m6502_t *c, uint8_t val) {
    uint8_t cy = c->p & F_C ? 0 : 1;
    c->p &= ~(F_N | F_V | F_Z | F_C);
    uint16_t diff = (uint16_t)(c->a - val - cy);
    uint8_t al = (uint8_t)((c->a & 15) - (val & 15) - cy);
    uint8_t ah = (uint8_t)((c->a >> 4) - (val >> 4) - ((int8_t)al < 0));
    if (!(uint8_t)diff) c->p |= F_Z;
    else if (diff & 0x80) c->p |= F_N;
    if ((c->a ^ val) & (c->a ^ diff) & 0x80) c->p |= F_V;
    if (!(diff & 0xff00)) c->p |= F_C;
    if ((int8_t)al < 0) al -= 6;
    if ((int8_t)ah < 0) ah -= 6;
    c->a = (uint8_t)((ah << 4) | (al & 15));
}
static inline void m6502_do_sbc_nd(m6502_t *c, uint8_t val) {
    uint16_t diff = (uint16_t)(c->a - val - (c->p & F_C ? 0 : 1));
    c->p &= ~(F_N | F_V | F_Z | F_C);
    if (!(uint8_t)diff) c->p |= F_Z;
    else if ((int8_t)diff < 0) c->p |= F_N;
    if ((c->a ^ val) & (c->a ^ diff) & 0x80) c->p |= F_V;
    if (!(diff & 0xff00)) c->p |= F_C;
    c->a = (uint8_t)diff;
}
static inline void m6502_do_sbc(m6502_t *c, uint8_t val) {
    if (c->p & F_D) m6502_do_sbc_d(c, val);
    else m6502_do_sbc_nd(c, val);
}
static inline void m6502_do_bit(m6502_t *c, uint8_t val) {
    c->p &= ~(F_N | F_Z | F_V);
    uint8_t r = c->a & val;
    if (!r) c->p |= F_Z;
    if (val & 0x80) c->p |= F_N;
    if (val & 0x40) c->p |= F_V;
}
static inline uint8_t m6502_do_asl(m6502_t *c, uint8_t v) {
    c->p &= ~(F_N | F_Z | F_C);
    uint8_t r = (uint8_t)(v << 1);
    if (!r) c->p |= F_Z;
    else if ((int8_t)r < 0) c->p |= F_N;
    if (v & 0x80) c->p |= F_C;
    return r;
}
static inline uint8_t m6502_do_lsr(m6502_t *c, uint8_t v) {
    c->p &= ~(F_N | F_Z | F_C);
    if (v & 1) c->p |= F_C;
    v >>= 1;
    if (!v) c->p |= F_Z;
    return v;
}
static inline uint8_t m6502_do_ror(m6502_t *c, uint8_t v) {
    bool cy = c->p & F_C;
    c->p &= ~(F_N | F_Z | F_C);
    if (v & 1) c->p |= F_C;
    v >>= 1;
    if (cy) v |= 0x80;
    if (!v) c->p |= F_Z;
    else if ((int8_t)v < 0) c->p |= F_N;
    return v;
}
static inline uint8_t m6502_do_rol(m6502_t *c, uint8_t v) {
    bool cy = c->p & F_C;
    c->p &= ~(F_N | F_Z | F_C);
    if (v & 0x80) c->p |= F_C;
    v = (uint8_t)(v << 1);
    if (cy) v |= 0x01;
    if (!v) c->p |= F_Z;
    else if ((int8_t)v < 0) c->p |= F_N;
    return v;
}
#undef F_N
#undef F_V
#undef F_D
#undef F_Z
#undef F_C
#endif

#define M_FN(n) M6502_NAME(n)

// the device_reset: the reset's microcode runs at the next run
void M_FN(reset)(m6502_t *c) {
    c->inst_state = M6502_STATE_RESET;
    c->inst_substate = 0;
    c->nmi_pending = false;
    c->irq_taken = false;
    c->sync = false;
    M6502_SYNC_W(0);
    c->inhibit = false;
    c->reset_at = m6502_now(c);
}

#define RD(a)        ((uint8_t)M6502_RD((uint16_t)(a)))
#define RD_ARG(a)    ((uint8_t)M6502_RD_ARG((uint16_t)(a)))
#define RD_SYNC(a)   ((uint8_t)M6502_RD_SYNC((uint16_t)(a)))
#define WR(a, v)     M6502_WR((uint16_t)(a), (uint8_t)(v))
#define DUMMY(a)     M6502_DUMMY((uint16_t)(a))
#define DUMMY_ARG(a) M6502_DUMMY_ARG((uint16_t)(a))
#define IACK(line)   M6502_IACK(line)
#define UNDOC()      M6502_UNDOC(c)
// a bus cycle done: stop if the slice has run out, and carry on here next time
#define STEP(k)      if (--c->icount <= 0) { c->inst_substate = (k); goto out_; } s_##k:;
#define PREFETCH_START() do { c->sync = true; M6502_SYNC_W(1); c->npc = c->pc; } while (0)
#define PREFETCH_END() do {                                                     \
        c->sync = false; M6502_SYNC_W(0);                                       \
        if ((c->nmi_pending || (c->irq_state && !(c->p & M6502_F_I))) && !c->inhibit) { \
            c->irq_taken = true;                                                \
            c->ir = 0x00;                                                       \
        } else                                                                  \
            c->pc++;                                                            \
    } while (0)
#define PREFETCH_END_NOIRQ() do { c->sync = false; M6502_SYNC_W(0); c->pc++; } while (0)

// Runs a timeslice: carries on with a stopped instruction, then instructions
// while cycles are left. Returns the cycles run.
int M6502_HOT M_FN(run)(m6502_t *c, int cycles) {
    c->end = m6502_now(c) + (uint64_t)(int64_t)cycles;
    c->icount = cycles;
    c->slice = cycles;
    if (cycles <= 0) return 0;
    if (c->inst_substate) {
#define M6502_OPS_RESUME
#include "m6502_ops.h"
#undef M6502_OPS_RESUME
    }
loop_:
    if (c->icount <= 0) goto out_;
    if (c->inst_state < 0xff00) {
        c->ppc = c->npc;
        c->inst_state = c->ir;
#if defined(M6502_TRACE) && !defined(M6502_NO_TRACE)
        M6502_TRACE(c);
#endif
        M6502_IDLE(c);
    }
#define M6502_OPS_DISPATCH
#include "m6502_ops.h"
#undef M6502_OPS_DISPATCH
#define M6502_OPS_BODY
#include "m6502_ops.h"
#undef M6502_OPS_BODY
next_:
    c->inst_substate = 0;
    goto loop_;
out_:
    return c->slice - c->icount;
}

#undef RD
#undef RD_ARG
#undef RD_SYNC
#undef WR
#undef DUMMY
#undef DUMMY_ARG
#undef IACK
#undef UNDOC
#undef STEP
#undef PREFETCH_START
#undef PREFETCH_END
#undef PREFETCH_END_NOIRQ
#undef M_FN
#undef M6502_NAME
#undef M6502_RD
#undef M6502_WR
#undef M6502_RD_ARG
#undef M6502_RD_SYNC
#undef M6502_DUMMY
#undef M6502_DUMMY_ARG
#undef M6502_IACK
#undef M6502_SYNC_W
#undef M6502_IDLE
#undef M6502_NO_UNDOC
#undef M6502_UNDOC
#undef M6502_HOT
#undef M6502_NO_TRACE
