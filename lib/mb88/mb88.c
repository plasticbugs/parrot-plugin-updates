// license:BSD-3-Clause
// copyright-holders:Ernesto Corvi
//
// mb88.c -- the MB88xx's instructions, a template (mb88.h). A board's .c
// file defines the CPU's connections and includes it; each may use `m`,
// the mb88_t * of the CPU running. Only MB88_ROM is required:
//
//   MB88_ROM            program memory, a const uint8_t * (MB88_ROM_MASK + 1 bytes)
//   MB88_ROM_MASK       its address mask (default 0x3ff: the MB8843's and
//                       MB8844's 1K; 0x7ff the MB8841's and MB8842's 2K,
//                       0x1ff the MB88201's)
//   MB88_RAM_MASK       the data RAM's (default 0x3f: 64 nibbles; 0x7f the
//                       MB8841's and MB8842's 128, 0x0f the MB88201's)
//   MB88_K_R()          the K port (default 0)
//   MB88_R_R(p)         R port p, 0-3 (default 0)
//   MB88_R_W(p, d)      R port p written (default nothing)
//   MB88_O_W(d, mask)   the O port: 8 bits, and the half written (0x0f or
//                       0xf0; 0xff with a 4-bit PLA) (default nothing)
//   MB88_PLA(i)         a 4-bit PLA: OUTO puts MB88_PLA(i) on the O port, i
//                       CF << 4 | A (MAME's set_pla_bits(4), with
//                       set_pla_data's table or, without one, (i)).
//                       Undefined: the 8-bit PLA, which writes A to the half
//                       CF picks
//   MB88_P_W(d)         the P port (default nothing)
//   MB88_SERIAL(m, p)   the serial port's enables (PIO bits 4-5) change to
//                       p's: the board starts its serial timer (p & 0x30 ==
//                       0x20: mb88_serial_tick() at clock / 6), stops it (0),
//                       or MAME stops with a fatal error (anything else)
//                       (default nothing: no serial clock)
//   MB88_SERIAL_REARM(m) TSTS found the register full after the timer gave
//                       up (SBcount at MB88_SERIAL_GIVE_UP): start it again
//   MB88_TRACE(m)       before each instruction, with *m up to date (the PC
//                       and registers as MAME's debugger sees them)
//   MB88_IDLE_IF(pc), MB88_IDLE(m)   before each instruction, pc PA << 6 |
//                       PC: where the first is true, the second may take
//                       whole turns of a wait loop at once (icount, the
//                       timer's prescaler and the registers as the turns
//                       would leave them), always leaving at least 1 cycle
//                       (default: none). The first is looked at before
//                       every instruction, so it must be cheap.
//   MB88_NAME(x)        the functions' names (default mb88_##x: mb88_run)
//   MB88_API            their storage class (default extern; `static` keeps
//                       them in the file)
//
// The connections are called with m->icount current, so one can read the
// time (mb88_total) or end the slice (mb88_abort). An instruction's cycles
// are taken after it acts, as MAME's burn_cycles takes them, and the timer
// and the interrupts are looked at then.
//
// Ported from MAME 0.288's mb88xx.cpp by the Parrot Cart contributors,
// from the Galaga plugin's copy. MAME's license is BSD-3-Clause (LICENSE).
#include "mb88.h"

#ifndef MB88_ROM
#error "mb88.c: define MB88_ROM (the program memory) before including it"
#endif
#ifndef MB88_NAME
#define MB88_NAME(x) mb88_##x
#endif
#ifndef MB88_ROM_MASK
#define MB88_ROM_MASK 0x3ff
#endif
#ifndef MB88_RAM_MASK
#define MB88_RAM_MASK 0x3f
#endif
#ifndef MB88_K_R
#define MB88_K_R() 0
#endif
#ifndef MB88_R_R
#define MB88_R_R(p) 0
#endif
#ifndef MB88_R_W
#define MB88_R_W(p, d) ((void)(p), (void)(d))
#endif
#ifndef MB88_O_W
#define MB88_O_W(d, mask) ((void)(d), (void)(mask))
#endif
#ifndef MB88_P_W
#define MB88_P_W(d) ((void)(d))
#endif
#ifdef MB88_TRACE
#define MB88_TRACE_ON_ 1
#else
#define MB88_TRACE_ON_ 0
#define MB88_TRACE(m) ((void)(m))
#endif
#ifndef MB88_SERIAL
#define MB88_SERIAL(m, p) ((void)(m), (void)(p))
#endif
#ifndef MB88_IDLE_IF
#define MB88_IDLE_IF(pc) 0
#define MB88_IDLE(m) ((void)(m))
#endif
#ifndef MB88_SERIAL_REARM
#define MB88_SERIAL_REARM(m) ((void)(m))
#endif
#ifndef MB88_API
#define MB88_API
#endif
_Static_assert(MB88_RAM_MASK <= 0x7f, "mb88.c: MB88_RAM_MASK is at most 0x7f (128 nibbles)");
#ifndef MB88_HOT_
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#define MB88_HOT_ __attribute__((section(".time_critical.mb88")))
#else
#define MB88_HOT_
#endif
#endif

#define MB88_TIMER_PRESCALE_ 32

#define READOP_(a) (MB88_ROM[(a) & MB88_ROM_MASK])
#define RDMEM_(a) (m->ram[(a) & MB88_RAM_MASK] & 0x0f)
#define WRMEM_(a, v) (m->ram[(a) & MB88_RAM_MASK] = (uint8_t)((v) & 0x0f))
#define GETPC_() (((int)m->PA << 6) + m->PC)
#define GETEA_() ((m->X << 4) + m->Y)
#define INCPC_() do { m->PC++; if (m->PC >= 0x40) { m->PC = 0; m->PA++; } } while (0)
#define UPDATE_ST_C_(v) m->st = ((v) & 0x10) ? 0 : 1
#define UPDATE_ST_Z_(v) m->st = ((v) == 0) ? 0 : 1
#define UPDATE_CF_(v) m->cf = (((v) & 0x10) == 0) ? 0 : 1
#define UPDATE_ZF_(v) m->zf = ((v) != 0) ? 0 : 1

static inline void MB88_NAME(pio_enable_)(mb88_t *m, uint8_t newpio) {
    if ((m->pio ^ newpio) & 0x30) MB88_SERIAL(m, newpio);    // the serial port's timer
    m->pio = newpio;
}

static inline void MB88_NAME(write_pla_)(mb88_t *m, uint8_t index) {
#ifdef MB88_PLA
    m->o_output = (uint8_t)(MB88_PLA(index));
    MB88_O_W(m->o_output, 0xff);
#else
    const uint8_t shift = (index & 0x10) ? 4 : 0;
    const uint8_t mask = (uint8_t)(0xf << shift);
    m->o_output = (uint8_t)((m->o_output & ~mask) | ((index << shift) & mask));
    MB88_O_W(m->o_output, mask);
#endif
}

// The registers the instructions use most are locals here (the compiler
// keeps them in the M33's registers): the cycles left, PA:PC as one
// number, A, X, Y and the flags. They go back to *m before a connection
// is called (it may read the time, or end the slice) and come back after.
static MB88_HOT_ void MB88_NAME(execute_)(mb88_t *m) {
    int ic;
    unsigned pc;                        // PA << 6 | PC: PA 8 bits, as INCPC_ carries into it
    uint8_t A, X, Y, st, zf, cf;
#define SAVE_() (m->icount = ic, m->PC = (uint8_t)(pc & 0x3f), m->PA = (uint8_t)(pc >> 6), m->A = A, m->X = X, \
                 m->Y = Y, m->st = st, m->zf = zf, m->cf = cf)
#define LOAD_() (ic = m->icount, pc = (unsigned)GETPC_(), A = m->A, X = m->X, Y = m->Y, st = m->st, zf = m->zf, \
                 cf = m->cf)
#define LOAD_A_() do { const uint8_t a_ = A; LOAD_(); A = a_; } while (0)
#define GETEAL_() ((X << 4) + Y)
#define INCPCL_() (pc = (pc + 1) & 0x3fff)
#define UPDATE_ST_CL_(v) st = ((v) & 0x10) ? 0 : 1
#define UPDATE_ST_ZL_(v) st = ((v) == 0) ? 0 : 1
#define UPDATE_CFL_(v) cf = (((v) & 0x10) == 0) ? 0 : 1
#define UPDATE_ZFL_(v) zf = ((v) != 0) ? 0 : 1
    LOAD_();
    while (ic > 0) {
        uint8_t arg;
#if MB88_TRACE_ON_
        SAVE_();
        MB88_TRACE(m);
#endif
        if (MB88_IDLE_IF(pc)) {
            SAVE_();
            MB88_IDLE(m);
            LOAD_();
        }
        const uint8_t opcode = READOP_(pc);
        INCPCL_();
        int oc = 1;
        switch (opcode) {
        case 0x00: st = 1; break;                                               // nop
        case 0x01: SAVE_(); MB88_NAME(write_pla_)(m, (uint8_t)((cf & 1) << 4 | A)); LOAD_(); st = 1; break; // outO
        case 0x02: SAVE_(); MB88_P_W(A); LOAD_(); st = 1; break;                // outP
        case 0x03: SAVE_(); MB88_R_W(Y & 3, A); LOAD_(); st = 1; break;         // outR
        case 0x04: Y = A; st = 1; break;                                        // tay
        case 0x05: m->TH = A; st = 1; break;                                    // tath
        case 0x06: m->TL = A; st = 1; break;                                    // tatl
        case 0x07: m->SB = A; st = 1; break;                                    // tas
        case 0x08: Y++; UPDATE_ST_CL_(Y); Y &= 0x0f; UPDATE_ZFL_(Y); break;     // icy
        case 0x09:                                                              // icm
            arg = (uint8_t)(RDMEM_(GETEAL_()) + 1);
            UPDATE_ST_CL_(arg);
            arg &= 0x0f;
            UPDATE_ZFL_(arg);
            WRMEM_(GETEAL_(), arg);
            break;
        case 0x0a:                                                              // stic
            WRMEM_(GETEAL_(), A);
            Y++;
            UPDATE_ST_CL_(Y);
            Y &= 0x0f;
            UPDATE_ZFL_(Y);
            break;
        case 0x0b:                                                              // x
            arg = RDMEM_(GETEAL_());
            WRMEM_(GETEAL_(), A);
            A = arg;
            UPDATE_ZFL_(A);
            st = 1;
            break;
        case 0x0c:                                                              // rol
            A = (uint8_t)(A << 1);
            A |= cf & 1;
            UPDATE_ST_CL_(A);
            cf = st ^ 1;
            A &= 0x0f;
            UPDATE_ZFL_(A);
            break;
        case 0x0d: A = RDMEM_(GETEAL_()); UPDATE_ZFL_(A); st = 1; break;        // l
        case 0x0e:                                                              // adc
            arg = (uint8_t)(RDMEM_(GETEAL_()) + A + (cf & 1));
            UPDATE_ST_CL_(arg);
            cf = st ^ 1;
            A = arg & 0x0f;
            UPDATE_ZFL_(A);
            break;
        case 0x0f: A &= RDMEM_(GETEAL_()); UPDATE_ZFL_(A); st = zf ^ 1; break;  // and
        case 0x10:                                                              // daa
            if ((cf & 1) || A > 9) A += 6;
            UPDATE_ST_CL_(A);
            cf = st ^ 1;
            A &= 0x0f;
            break;
        case 0x11:                                                              // das
            if ((cf & 1) || A > 9) A += 10;
            UPDATE_ST_CL_(A);
            cf = st ^ 1;
            A &= 0x0f;
            break;
        case 0x12: SAVE_(); A = (uint8_t)(MB88_K_R() & 0x0f); LOAD_A_(); UPDATE_ZFL_(A); st = 1; break; // inK
        case 0x13: SAVE_(); A = (uint8_t)(MB88_R_R(Y & 3) & 0x0f); LOAD_A_(); UPDATE_ZFL_(A); st = 1; break; // inR
        case 0x14: A = Y; UPDATE_ZFL_(A); st = 1; break;                        // tya
        case 0x15: A = m->TH; UPDATE_ZFL_(A); st = 1; break;                    // ttha
        case 0x16: A = m->TL; UPDATE_ZFL_(A); st = 1; break;                    // ttla
        case 0x17: A = m->SB; UPDATE_ZFL_(A); st = 1; break;                    // tsa
        case 0x18: Y--; UPDATE_ST_CL_(Y); Y &= 0x0f; break;                     // dcy
        case 0x19:                                                              // dcm
            arg = (uint8_t)(RDMEM_(GETEAL_()) - 1);
            UPDATE_ST_CL_(arg);
            arg &= 0x0f;
            UPDATE_ZFL_(arg);
            WRMEM_(GETEAL_(), arg);
            break;
        case 0x1a:                                                              // stdc
            WRMEM_(GETEAL_(), A);
            Y--;
            UPDATE_ST_CL_(Y);
            Y &= 0x0f;
            UPDATE_ZFL_(Y);
            break;
        case 0x1b: arg = X; X = A; A = arg; UPDATE_ZFL_(A); st = 1; break;      // xx
        case 0x1c:                                                              // ror
            A |= (uint8_t)((cf & 1) << 4);
            UPDATE_ST_CL_(A << 4);
            cf = st ^ 1;
            A >>= 1;
            A &= 0x0f;
            UPDATE_ZFL_(A);
            break;
        case 0x1d: WRMEM_(GETEAL_(), A); st = 1; break;                         // st
        case 0x1e:                                                              // sbc
            arg = (uint8_t)(RDMEM_(GETEAL_()) - A - (cf & 1));
            UPDATE_ST_CL_(arg);
            cf = st ^ 1;
            A = arg & 0x0f;
            UPDATE_ZFL_(A);
            break;
        case 0x1f: A |= RDMEM_(GETEAL_()); UPDATE_ZFL_(A); st = zf ^ 1; break;  // or
        case 0x20:                                                              // setR
            SAVE_();
            arg = (uint8_t)(MB88_R_R(Y >> 2) & 0x0f);
            MB88_R_W(Y >> 2, (uint8_t)(arg | (1 << (Y & 3))));
            LOAD_();
            st = 1;
            break;
        case 0x21: cf = 1; st = 1; break;                                       // setc
        case 0x22:                                                              // rstR
            SAVE_();
            arg = (uint8_t)(MB88_R_R(Y >> 2) & 0x0f);
            MB88_R_W(Y >> 2, (uint8_t)(arg & ~(1 << (Y & 3))));
            LOAD_();
            st = 1;
            break;
        case 0x23: cf = 0; st = 1; break;                                       // rstc
        case 0x24:                                                              // tstr
            SAVE_();
            arg = (uint8_t)(MB88_R_R(Y >> 2) & 0x0f);
            LOAD_();
            st = (arg & (1 << (Y & 3))) ? 0 : 1;
            break;
        case 0x25: st = m->if_ ^ 1; break;                                      // tsti
        case 0x26: st = m->vf ^ 1; m->vf = 0; break;                            // tstv
        case 0x27:                                                              // tsts
            st = m->sf ^ 1;
            if (m->sf) {
                if (m->SBcount >= MB88_SERIAL_GIVE_UP) { SAVE_(); MB88_SERIAL_REARM(m); LOAD_(); }
                m->SBcount = 0;
            }
            m->sf = 0;
            break;
        case 0x28: st = cf ^ 1; break;                                          // tstc
        case 0x29: st = zf ^ 1; break;                                          // tstz
        case 0x2a: WRMEM_(GETEAL_(), m->SB); UPDATE_ZFL_(m->SB); st = 1; break; // sts
        case 0x2b: m->SB = RDMEM_(GETEAL_()); UPDATE_ZFL_(m->SB); st = 1; break; // ls
        case 0x2c:                                                              // rts
            m->SI = (m->SI - 1) & 3;
            pc = m->SP[m->SI] & 0x7ff;
            st = 1;
            break;
        case 0x2d: A = (uint8_t)((~A) + 1); A &= 0x0f; UPDATE_ST_ZL_(A); break; // neg
        case 0x2e:                                                              // c
            arg = (uint8_t)(RDMEM_(GETEAL_()) - A);
            UPDATE_CFL_(arg);
            arg &= 0x0f;
            UPDATE_ST_ZL_(arg);
            zf = st ^ 1;
            break;
        case 0x2f: A ^= RDMEM_(GETEAL_()); UPDATE_ST_ZL_(A); zf = st ^ 1; break; // eor
        case 0x30: case 0x31: case 0x32: case 0x33:                             // sbit
            arg = RDMEM_(GETEAL_());
            WRMEM_(GETEAL_(), arg | (1 << (opcode & 3)));
            st = 1;
            break;
        case 0x34: case 0x35: case 0x36: case 0x37:                             // rbit
            arg = RDMEM_(GETEAL_());
            WRMEM_(GETEAL_(), arg & ~(1 << (opcode & 3)));
            st = 1;
            break;
        case 0x38: case 0x39: case 0x3a: case 0x3b:                             // tbit
            arg = RDMEM_(GETEAL_());
            st = (arg & (1 << (opcode & 3))) ? 0 : 1;
            break;
        case 0x3c:                                                              // rti
            m->in_irq = false;
            m->SI = (m->SI - 1) & 3;
            pc = m->SP[m->SI] & 0x7ff;
            st = (m->SP[m->SI] >> 13) & 1;
            zf = (m->SP[m->SI] >> 14) & 1;
            cf = (m->SP[m->SI] >> 15) & 1;
            break;
        case 0x3d:                                                              // jpa imm
            pc = (unsigned)(READOP_(pc) & 0x1f) << 6 | (unsigned)(A * 4);
            oc++;
            st = 1;
            break;
        case 0x3e:                                                              // en imm
            SAVE_();
            MB88_NAME(pio_enable_)(m, (uint8_t)(m->pio | READOP_(pc)));
            LOAD_();
            INCPCL_();
            oc++;
            st = 1;
            break;
        case 0x3f:                                                              // dis imm
            SAVE_();
            MB88_NAME(pio_enable_)(m, (uint8_t)(m->pio & ~READOP_(pc)));
            LOAD_();
            INCPCL_();
            oc++;
            st = 1;
            break;
        case 0x40: case 0x41: case 0x42: case 0x43:                             // setD
            SAVE_();
            arg = (uint8_t)(MB88_R_R(0) & 0x0f);
            arg |= (uint8_t)(1 << (opcode & 3));
            MB88_R_W(0, arg);
            LOAD_();
            st = 1;
            break;
        case 0x44: case 0x45: case 0x46: case 0x47:                             // rstD
            SAVE_();
            arg = (uint8_t)(MB88_R_R(0) & 0x0f);
            arg &= (uint8_t)~(1 << (opcode & 3));
            MB88_R_W(0, arg);
            LOAD_();
            st = 1;
            break;
        case 0x48: case 0x49: case 0x4a: case 0x4b:                             // tstD
            SAVE_();
            arg = (uint8_t)(MB88_R_R(2) & 0x0f);
            LOAD_();
            st = (arg & (1 << (opcode & 3))) ? 0 : 1;
            break;
        case 0x4c: case 0x4d: case 0x4e: case 0x4f:                             // tba
            st = (A & (1 << (opcode & 3))) ? 0 : 1;
            break;
        case 0x50: case 0x51: case 0x52: case 0x53:                             // xd
            arg = RDMEM_(opcode & 3);
            WRMEM_((opcode & 3), A);
            A = arg;
            UPDATE_ZFL_(A);
            st = 1;
            break;
        case 0x54: case 0x55: case 0x56: case 0x57:                             // xyd
            arg = RDMEM_((opcode & 3) + 4);
            WRMEM_((opcode & 3) + 4, Y);
            Y = arg;
            UPDATE_ZFL_(Y);
            st = 1;
            break;
        case 0x58: case 0x59: case 0x5a: case 0x5b:
        case 0x5c: case 0x5d: case 0x5e: case 0x5f:                             // lxi
            X = opcode & 7;
            UPDATE_ZFL_(X);
            st = 1;
            break;
        case 0x60: case 0x61: case 0x62: case 0x63:
        case 0x64: case 0x65: case 0x66: case 0x67:                             // call imm
            arg = READOP_(pc);
            INCPCL_();
            oc++;
            if (st & 1) {
                m->SP[m->SI] = (uint16_t)pc;
                m->SI = (m->SI + 1) & 3;
                pc = (unsigned)((opcode & 7) << 2 | arg >> 6) << 6 | (arg & 0x3fu);
            }
            st = 1;
            break;
        case 0x68: case 0x69: case 0x6a: case 0x6b:
        case 0x6c: case 0x6d: case 0x6e: case 0x6f:                             // jpl imm
            arg = READOP_(pc);
            INCPCL_();
            oc++;
            if (st & 1) pc = (unsigned)((opcode & 7) << 2 | arg >> 6) << 6 | (arg & 0x3fu);
            st = 1;
            break;
        case 0x70: case 0x71: case 0x72: case 0x73:
        case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7a: case 0x7b:
        case 0x7c: case 0x7d: case 0x7e: case 0x7f:                             // ai
            arg = (uint8_t)((opcode & 0x0f) + A);
            UPDATE_ST_CL_(arg);
            cf = st ^ 1;
            A = arg & 0x0f;
            UPDATE_ZFL_(A);
            break;
        case 0x80: case 0x81: case 0x82: case 0x83:
        case 0x84: case 0x85: case 0x86: case 0x87:
        case 0x88: case 0x89: case 0x8a: case 0x8b:
        case 0x8c: case 0x8d: case 0x8e: case 0x8f:                             // lyi
            Y = opcode & 0x0f;
            UPDATE_ZFL_(Y);
            st = 1;
            break;
        case 0x90: case 0x91: case 0x92: case 0x93:
        case 0x94: case 0x95: case 0x96: case 0x97:
        case 0x98: case 0x99: case 0x9a: case 0x9b:
        case 0x9c: case 0x9d: case 0x9e: case 0x9f:                             // li
            A = opcode & 0x0f;
            UPDATE_ZFL_(A);
            st = 1;
            break;
        case 0xa0: case 0xa1: case 0xa2: case 0xa3:
        case 0xa4: case 0xa5: case 0xa6: case 0xa7:
        case 0xa8: case 0xa9: case 0xaa: case 0xab:
        case 0xac: case 0xad: case 0xae: case 0xaf:                             // cyi
            arg = (uint8_t)((opcode & 0x0f) - Y);
            UPDATE_CFL_(arg);
            arg &= 0x0f;
            UPDATE_ST_ZL_(arg);
            zf = st ^ 1;
            break;
        case 0xb0: case 0xb1: case 0xb2: case 0xb3:
        case 0xb4: case 0xb5: case 0xb6: case 0xb7:
        case 0xb8: case 0xb9: case 0xba: case 0xbb:
        case 0xbc: case 0xbd: case 0xbe: case 0xbf:                             // ci
            arg = (uint8_t)((opcode & 0x0f) - A);
            UPDATE_CFL_(arg);
            arg &= 0x0f;
            UPDATE_ST_ZL_(arg);
            zf = st ^ 1;
            break;
        default:                                                                // jmp
            if (st & 1) pc = (pc & ~0x3fu) | (opcode & 0x3fu);
            st = 1;
            break;
        }
        // burn_cycles: the timer on the internal clock, then an interrupt
        ic -= oc;
        if (m->pio & 0x80) {
            m->TP = (uint8_t)(m->TP + oc);
            while (m->TP >= MB88_TIMER_PRESCALE_) {
                m->TP -= MB88_TIMER_PRESCALE_;
                mb88_increment_timer(m);
            }
        }
        if (!m->in_irq && (m->pending_irq & m->pio)) {
            m->in_irq = true;
            m->SP[m->SI] = (uint16_t)(pc | (unsigned)(cf & 1) << 15 | (unsigned)(zf & 1) << 14 | (unsigned)(st & 1) << 13);
            m->SI = (m->SI + 1) & 3;
            unsigned to = pc & 0x3f;        // PA 0, and PC the vector's
            if (m->pending_irq & m->pio & MB88_INT_EXTERNAL) to = 0x02;
            else if (m->pending_irq & m->pio & MB88_INT_TIMER) to = 0x04;
            else if (m->pending_irq & m->pio & MB88_INT_SERIAL) to = 0x06;
            pc = to;
            st = 1;
            m->pending_irq = 0;
            ic -= 3;                        // burn_cycles(3): the timer, and no interrupt inside one
            if (m->pio & 0x80) {
                m->TP = (uint8_t)(m->TP + 3);
                while (m->TP >= MB88_TIMER_PRESCALE_) {
                    m->TP -= MB88_TIMER_PRESCALE_;
                    mb88_increment_timer(m);
                }
            }
        }
    }
    SAVE_();
#undef SAVE_
#undef LOAD_
#undef LOAD_A_
#undef GETEAL_
#undef INCPCL_
#undef UPDATE_ST_CL_
#undef UPDATE_ST_ZL_
#undef UPDATE_CFL_
#undef UPDATE_ZFL_
}

// execute_run, for a timeslice of `cycles`: the cycles it ran
MB88_API MB88_HOT_ int MB88_NAME(run)(mb88_t *m, int cycles) {
    if (cycles <= 0) return 0;
    m->cycles_running = cycles;
    m->cycles_stolen = 0;
    m->icount = cycles;
    m->executing = true;
    MB88_NAME(execute_)(m);
    m->executing = false;
    const int ran = cycles - m->icount - m->cycles_stolen;
    m->total += (uint64_t)(int64_t)ran;
    return ran;
}

#undef READOP_
#undef RDMEM_
#undef WRMEM_
#undef GETPC_
#undef GETEA_
#undef INCPC_
#undef UPDATE_ST_C_
#undef UPDATE_ST_Z_
#undef UPDATE_CF_
#undef UPDATE_ZF_
#undef MB88_TIMER_PRESCALE_
#undef MB88_NAME
#undef MB88_ROM
#undef MB88_ROM_MASK
#undef MB88_RAM_MASK
#undef MB88_K_R
#undef MB88_R_R
#undef MB88_R_W
#undef MB88_O_W
#undef MB88_P_W
#undef MB88_PLA
#undef MB88_TRACE
#undef MB88_TRACE_ON_
#undef MB88_SERIAL
#undef MB88_SERIAL_REARM
#undef MB88_IDLE_IF
#undef MB88_IDLE
#undef MB88_API
