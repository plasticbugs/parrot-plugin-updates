// license:BSD-3-Clause
// copyright-holders:Olivier Galibert
//
// test.c -- a smoke test for lib/m6502: hand-assembled instructions in a 64K
// RAM. It checks every documented opcode's cycles against the 6502's table
// (with the page-crossing and branch cycles), decimal mode, interrupt
// entry and its timing (CLI, NMI at a stop inside an instruction), that a
// program cut into timeslices of every size runs the same bus cycles as in
// one, the wait-loop skip, and the build without the undocumented opcodes.
// No ROM. Exits 1 on the first failure. README.md has the command.
#include <stdio.h>
#include <stdlib.h>
#include "m6502/m6502.h"

static unsigned char mem[0x10000];
static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; exit(1); } } while (0)

// the bus: every cycle logged (address, value, write, cycle)
typedef struct { uint16_t a; uint8_t v, w; uint64_t at; } cyc_t;
static cyc_t blog[1 << 16];
static int nb, logging;
static uint64_t now_of(void *cpu);
static inline uint8_t rd(void *cpu, uint16_t a) {
    if (logging && nb < (1 << 16)) blog[nb++] = (cyc_t){ a, mem[a], 0, now_of(cpu) };
    return mem[a];
}
static inline void wr(void *cpu, uint16_t a, uint8_t v) {
    if (logging && nb < (1 << 16)) blog[nb++] = (cyc_t){ a, v, 1, now_of(cpu) };
    mem[a] = v;
}

// the instructions' starts (the trace hook)
static uint64_t starts[64];
static uint16_t start_pc[64];
static int ns, stop_after = 1 << 30;
static int iacks;
static void trace(m6502_t *c);
#define M6502_RD(a) rd(c, a)
#define M6502_WR(a, v) wr(c, a, v)
#define M6502_TRACE(c) trace(c)
#define M6502_IACK(line) (iacks++)
#include "m6502/m6502.c"

static uint64_t now_of(void *cpu) { return m6502_now((m6502_t *)cpu); }
static void trace(m6502_t *c) {
    if (ns < 64) { starts[ns] = m6502_now(c); start_pc[ns] = c->npc; }
    ns++;
    if (ns > stop_after) m6502_abort(c);
}

// a second copy: no undocumented opcodes, and a wait-loop hook
static int undocs;
static m6502_wait_t wl;
static int wl_turn;
#define M6502_NAME(x) nu_##x
#define M6502_RD(a) mem[a]
#define M6502_WR(a, v) (mem[a] = (v))
#define M6502_NO_UNDOC 1
#define M6502_UNDOC(c) (undocs++)
static int idle_skips;
#define M6502_IDLE(c) do { if (wl_turn && (c)->npc == 0x0300 && m6502_wait_taken(&wl, c, mem[wl.addr])) { idle_skips++; m6502_idle_skip(c, wl_turn); } } while (0)
#define M6502_NO_TRACE
#include "m6502/m6502.c"

// a CPU at an instruction's start: opcode at pc read already, as after a prefetch
static void at(m6502_t *c, uint16_t pc) {
    c->ir = mem[pc];
    c->pc = (uint16_t)(pc + 1);
    c->npc = pc;
    c->inst_state = -1;
    c->inst_substate = 0;
}

// the cycles of the instruction at $0200 (the next one starts after it)
static int cycles_of(m6502_t *c) {
    ns = 0;
    stop_after = 1;
    at(c, 0x0200);
    m6502_run(c, 100);
    stop_after = 1 << 30;
    CHECK(ns == 2, "opcode %02X: %d starts", mem[0x200], ns);
    return (int)(starts[1] - starts[0]);
}

static const struct { uint8_t op; uint8_t cyc; uint8_t page; } table[] = {
    // page: 1 one more when an index crosses a page
    {0x69,2,0},{0x65,3,0},{0x75,4,0},{0x6D,4,0},{0x7D,4,1},{0x79,4,1},{0x61,6,0},{0x71,5,1},
    {0x29,2,0},{0x25,3,0},{0x35,4,0},{0x2D,4,0},{0x3D,4,1},{0x39,4,1},{0x21,6,0},{0x31,5,1},
    {0x0A,2,0},{0x06,5,0},{0x16,6,0},{0x0E,6,0},{0x1E,7,0},{0x24,3,0},{0x2C,4,0},{0x00,7,0},
    {0x18,2,0},{0xD8,2,0},{0x58,2,0},{0xB8,2,0},
    {0xC9,2,0},{0xC5,3,0},{0xD5,4,0},{0xCD,4,0},{0xDD,4,1},{0xD9,4,1},{0xC1,6,0},{0xD1,5,1},
    {0xE0,2,0},{0xE4,3,0},{0xEC,4,0},{0xC0,2,0},{0xC4,3,0},{0xCC,4,0},
    {0xC6,5,0},{0xD6,6,0},{0xCE,6,0},{0xDE,7,0},{0xCA,2,0},{0x88,2,0},
    {0x49,2,0},{0x45,3,0},{0x55,4,0},{0x4D,4,0},{0x5D,4,1},{0x59,4,1},{0x41,6,0},{0x51,5,1},
    {0xE6,5,0},{0xF6,6,0},{0xEE,6,0},{0xFE,7,0},{0xE8,2,0},{0xC8,2,0},
    {0x4C,3,0},{0x6C,5,0},{0x20,6,0},
    {0xA9,2,0},{0xA5,3,0},{0xB5,4,0},{0xAD,4,0},{0xBD,4,1},{0xB9,4,1},{0xA1,6,0},{0xB1,5,1},
    {0xA2,2,0},{0xA6,3,0},{0xB6,4,0},{0xAE,4,0},{0xBE,4,1},
    {0xA0,2,0},{0xA4,3,0},{0xB4,4,0},{0xAC,4,0},{0xBC,4,1},
    {0x4A,2,0},{0x46,5,0},{0x56,6,0},{0x4E,6,0},{0x5E,7,0},{0xEA,2,0},
    {0x09,2,0},{0x05,3,0},{0x15,4,0},{0x0D,4,0},{0x1D,4,1},{0x19,4,1},{0x01,6,0},{0x11,5,1},
    {0x48,3,0},{0x08,3,0},{0x68,4,0},{0x28,4,0},
    {0x2A,2,0},{0x26,5,0},{0x36,6,0},{0x2E,6,0},{0x3E,7,0},
    {0x6A,2,0},{0x66,5,0},{0x76,6,0},{0x6E,6,0},{0x7E,7,0},{0x40,6,0},{0x60,6,0},
    {0xE9,2,0},{0xE5,3,0},{0xF5,4,0},{0xED,4,0},{0xFD,4,1},{0xF9,4,1},{0xE1,6,0},{0xF1,5,1},
    {0x38,2,0},{0xF8,2,0},{0x78,2,0},
    {0x85,3,0},{0x95,4,0},{0x8D,4,0},{0x9D,5,0},{0x99,5,0},{0x81,6,0},{0x91,6,0},
    {0x86,3,0},{0x96,4,0},{0x8E,4,0},{0x84,3,0},{0x94,4,0},{0x8C,4,0},
    {0xAA,2,0},{0xA8,2,0},{0xBA,2,0},{0x8A,2,0},{0x9A,2,0},{0x98,2,0},
};

static void test_cycles(m6502_t *c) {
    int n = (int)(sizeof table / sizeof table[0]);
    CHECK(n == 151 - 8, "the table has %d", n);         // (the 8 branches below)
    for (int i = 0; i < n; i++) {
        for (int cross = 0; cross <= table[i].page; cross++) {
            memset(mem, 0xEA, sizeof mem);
            mem[0x200] = table[i].op;
            mem[0x201] = 0x10;                          // zp $10, abs $1010, (zp) -> $1010
            mem[0x202] = 0x10;
            mem[0x10] = 0x10;
            mem[0x11] = 0x10;
            c->x = c->y = cross ? 0xFF : 0;
            c->sp = 0x01F0;
            c->p = 0x34;
            int got = cycles_of(c), want = table[i].cyc + cross;
            CHECK(got == want, "opcode %02X%s: %d cycles, the 6502 takes %d", table[i].op, cross ? " (page crossed)" : "", got, want);
        }
    }
    // branches: not taken 2, taken 3, taken across a page 4
    static const uint8_t br[8] = { 0x10, 0x30, 0x50, 0x70, 0x90, 0xB0, 0xD0, 0xF0 };
    static const uint8_t flag[4] = { M6502_F_N, M6502_F_V, M6502_F_C, M6502_F_Z };
    for (int i = 0; i < 8; i++) {
        for (int taken = 0; taken < 2; taken++) {
            for (int cross = 0; cross <= taken; cross++) {
                memset(mem, 0xEA, sizeof mem);
                mem[0x200] = br[i];
                mem[0x201] = cross ? 0x80 : 0x10;
                bool want_set = (br[i] & 0x20) != 0;
                c->p = (uint8_t)(0x34 | ((want_set == (taken != 0)) ? flag[i >> 1] : 0));
                int got = cycles_of(c), want = 2 + taken + cross;
                CHECK(got == want, "branch %02X taken %d cross %d: %d cycles, want %d", br[i], taken, cross, got, want);
                uint16_t to = (uint16_t)(0x202 + (taken ? (int8_t)mem[0x201] : 0));
                CHECK(start_pc[1] == to, "branch %02X went to %04X, not %04X", br[i], start_pc[1], to);
            }
        }
    }
}

// runs the instructions at $0200 until the one at `until` starts
static void run_to(m6502_t *c, uint16_t until) {
    at(c, 0x0200);
    for (int guard = 0; guard < 1000; guard++) {
        ns = 0;
        stop_after = 1;
        m6502_run(c, 1000);
        stop_after = 1 << 30;
        if (start_pc[1] == until) {
            at(c, until);
            return;
        }
        at(c, start_pc[1]);
    }
    CHECK(0, "never got to %04X", until);
}

static void test_decimal(m6502_t *c) {
    static const struct { uint8_t a, v, cin, sub, res, cout; } t[] = {
        { 0x58, 0x46, 0, 0, 0x04, 1 }, { 0x58, 0x46, 1, 0, 0x05, 1 }, { 0x12, 0x34, 0, 0, 0x46, 0 },
        { 0x81, 0x92, 0, 0, 0x73, 1 }, { 0x99, 0x01, 0, 0, 0x00, 1 },
        { 0x46, 0x12, 1, 1, 0x34, 1 }, { 0x40, 0x13, 1, 1, 0x27, 1 }, { 0x12, 0x21, 1, 1, 0x91, 0 },
        { 0x32, 0x02, 0, 1, 0x29, 1 },
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        memset(mem, 0xEA, sizeof mem);
        uint8_t prog[] = { 0xF8, (uint8_t)(t[i].cin ? 0x38 : 0x18), 0xA9, t[i].a, (uint8_t)(t[i].sub ? 0xE9 : 0x69), t[i].v, 0xD8 };
        memcpy(&mem[0x200], prog, sizeof prog);
        run_to(c, 0x0206);
        CHECK(c->a == t[i].res && (c->p & M6502_F_C) == t[i].cout,
              "decimal %02X %c %02X (C %d): A %02X C %d, want %02X C %d", t[i].a, t[i].sub ? '-' : '+', t[i].v,
              t[i].cin, c->a, c->p & 1, t[i].res, t[i].cout);
    }
    // NMOS flags in decimal: Z from the binary sum, N from the high digit
    memset(mem, 0xEA, sizeof mem);
    uint8_t prog[] = { 0xF8, 0x18, 0xA9, 0x99, 0x69, 0x01, 0xD8 };
    memcpy(&mem[0x200], prog, sizeof prog);
    run_to(c, 0x0206);
    CHECK(c->a == 0 && !(c->p & M6502_F_Z) && (c->p & M6502_F_N), "99+01 decimal: A %02X P %02X", c->a, c->p);
}

static void test_interrupts(m6502_t *c) {
    // reset: 8 bus cycles from the reset to the first instruction's start, vector at $FFFC
    memset(mem, 0xEA, sizeof mem);
    mem[0xFFFC] = 0x00; mem[0xFFFD] = 0x02;
    m6502_init(c);
    m6502_reset(c);
    ns = 0;
    nb = 0; logging = 1;
    m6502_run(c, 20);
    logging = 0;
    CHECK(ns >= 1 && start_pc[0] == 0x0200 && starts[0] == 8, "reset: first instruction at %04X cycle %llu", start_pc[0], (unsigned long long)starts[0]);
    CHECK(blog[5].a == 0xFFFC && blog[6].a == 0xFFFD && blog[7].a == 0x0200, "reset: vector read at %04X %04X", blog[5].a, blog[6].a);
    CHECK((c->p & M6502_F_I) && c->sp == 0x01FD, "reset: P %02X S %04X", c->p, c->sp);

    // BRK: 7 cycles, PC+2 and P with B pushed, I set, to $FFFE
    memset(mem, 0xEA, sizeof mem);
    mem[0xFFFE] = 0x00; mem[0xFFFF] = 0x04;
    mem[0x200] = 0x00;
    c->sp = 0x01FF; c->p = 0x30;             // (MAME keeps B and bit 5 set in P)
    run_to(c, 0x0400);
    CHECK(mem[0x1FF] == 0x02 && mem[0x1FE] == 0x02 && mem[0x1FD] == 0x30 && (c->p & M6502_F_I),
          "BRK pushed %02X %02X %02X, P %02X", mem[0x1FF], mem[0x1FE], mem[0x1FD], c->p);

    // NMI between runs: taken at the next instruction's start, B clear, vector $FFFA, then RTI
    memset(mem, 0xEA, sizeof mem);
    mem[0xFFFA] = 0x00; mem[0xFFFB] = 0x05;
    mem[0x500] = 0x40;                                  // RTI
    c->sp = 0x01FF; c->p = 0x34;
    c->reset_at = 0;
    at(c, 0x0200);
    ns = 0; stop_after = 1;
    m6502_run(c, 1000);                                 // NOP at $0200, then stops in the next
    stop_after = 1 << 30;
    m6502_set_nmi(c, 1);
    m6502_set_nmi(c, 0);
    CHECK(c->nmi_pending, "NMI edge not latched");
    ns = 0; iacks = 0;
    m6502_run(c, 30);
    CHECK(start_pc[1] == 0x0500 && mem[0x1FD] == 0x24 && mem[0x1FE] == 0x02 && mem[0x1FF] == 0x02 && iacks == 1,
          "NMI: at %04X, pushed %02X %02X %02X", start_pc[1], mem[0x1FF], mem[0x1FE], mem[0x1FD]);
    CHECK(start_pc[2] == 0x0202, "RTI back to %04X", start_pc[2]);

    // IRQ held with I set: none. CLI: the next instruction still runs, then the IRQ
    memset(mem, 0xEA, sizeof mem);
    mem[0xFFFE] = 0x00; mem[0xFFFF] = 0x06;
    mem[0x200] = 0x58;                                  // CLI, then NOPs
    c->sp = 0x01FF; c->p = 0x34;
    m6502_set_irq(c, 1);
    at(c, 0x0200);
    ns = 0;
    m6502_run(c, 40);
    m6502_set_irq(c, 0);
    CHECK(start_pc[0] == 0x0200 && start_pc[1] == 0x0201 && start_pc[2] == 0x0202 && start_pc[3] == 0x0600,
          "CLI then IRQ: %04X %04X %04X %04X", start_pc[0], start_pc[1], start_pc[2], start_pc[3]);
    CHECK(starts[3] - starts[2] == 7, "IRQ entry took %d cycles", (int)(starts[3] - starts[2]));

    // a slice that ends on an opcode read: the interrupt look waits for the
    // next run, so an NMI set in between is taken at once
    memset(mem, 0xEA, sizeof mem);
    mem[0xFFFA] = 0x00; mem[0xFFFB] = 0x05;
    c->sp = 0x01FF; c->p = 0x34;
    at(c, 0x0200);
    ns = 0;
    m6502_run(c, 2);                                    // NOP: its dummy read, then the next opcode's read
    CHECK(c->inst_substate != 0 && c->pc == 0x0201, "stopped at substate %d pc %04X", c->inst_substate, c->pc);
    m6502_set_nmi(c, 1);
    m6502_set_nmi(c, 0);
    ns = 0;
    m6502_run(c, 30);
    CHECK(start_pc[0] == 0x0201 && start_pc[1] == 0x0500 && mem[0x1FE] == 0x01,
          "NMI after a stop on the opcode read: %04X %04X, pushed %02X", start_pc[0], start_pc[1], mem[0x1FE]);
}

// a program cut into timeslices runs the same bus cycles as in one
static void test_slices(m6502_t *c) {
    static const uint8_t prog[] = {
        0xA2, 0x00,             // 0200 LDX #0
        0xBD, 0x00, 0x10,       // 0202 LDA $1000,X
        0x7D, 0xF0, 0x10,       // 0205 ADC $10F0,X  (crosses a page for X >= $10)
        0x9D, 0x00, 0x30,       // 0208 STA $3000,X
        0x48,                   // 020B PHA
        0xF8,                   // 020C SED
        0x71, 0x20,             // 020D ADC ($20),Y
        0xD8,                   // 020F CLD
        0x68,                   // 0210 PLA
        0x3E, 0x00, 0x30,       // 0211 ROL $3000,X
        0x20, 0x40, 0x02,       // 0214 JSR $0240
        0xE8,                   // 0217 INX
        0xD0, 0xE8,             // 0218 BNE $0202
        0x4C, 0x00, 0x02,       // 021A JMP $0200
    };
    static const uint8_t sub[] = { 0xE6, 0x30, 0x6C, 0x50, 0x00 };   // 0240 INC $30; JMP ($0050) -> 0245
    uint64_t cyc = 0;
    for (int pass = 0; pass < 3; pass++) {
        memset(mem, 0, sizeof mem);
        for (int i = 0; i < 0x100; i++) mem[0x1000 + i] = (uint8_t)(i * 37 + 11), mem[0x10F0 + i] = (uint8_t)(i * 91 + 3);
        memcpy(&mem[0x200], prog, sizeof prog);
        memcpy(&mem[0x240], sub, sizeof sub);
        mem[0x245] = 0x60;                              // RTS
        mem[0x50] = 0x45; mem[0x51] = 0x02;
        mem[0x20] = 0x80; mem[0x21] = 0x10;
        mem[0xFFFC] = 0x00; mem[0xFFFD] = 0x02;
        m6502_init(c);
        m6502_reset(c);
        c->y = 0x95;
        nb = 0; logging = 1;
        srand(1234 + pass);
        int total = 0;
        while (total < 50000) {
            int n = pass == 0 ? 50000 : pass == 1 ? 1 : 1 + rand() % 9;
            total += m6502_run(c, n);
        }
        logging = 0;
        static cyc_t first[1 << 16];
        static int nfirst;
        if (pass == 0) { memcpy(first, blog, sizeof blog); nfirst = nb; cyc = m6502_now(c); continue; }
        int n = nb < nfirst ? nb : nfirst;
        for (int i = 0; i < n; i++)
            CHECK(blog[i].a == first[i].a && blog[i].v == first[i].v && blog[i].w == first[i].w && blog[i].at == first[i].at,
                  "slices (pass %d): bus cycle %d at %04X/%llu, in one slice %04X/%llu", pass, i, blog[i].a,
                  (unsigned long long)blog[i].at, first[i].a, (unsigned long long)first[i].at);
        CHECK(n > 40000, "only %d bus cycles", n);
        (void)cyc;
    }
}

static void test_idle_and_undoc(void) {
    m6502_t c[2];
    // LDA $10; BEQ back; with and without the skip: the same state at every slice's end
    for (int k = 0; k < 2; k++) {
        memset(mem, 0xEA, sizeof mem);
        mem[0x300] = 0xA5; mem[0x301] = 0x10; mem[0x302] = 0xF0; mem[0x303] = 0xFC;
        mem[0x10] = 0;
        memset(&c[k], 0, sizeof c[k]);
        m6502_init(&c[k]);
        c[k].p = 0x24;
        at(&c[k], 0x0300);
    }
    wl_turn = m6502_wait_loop(&mem[0x300], 0x300, &wl);
    CHECK(wl_turn == 6 && wl.addr == 0x10, "wait loop: turn %d addr %04X", wl_turn, wl.addr);
    for (int s = 1; s < 200; s += 7) {
        int t = wl_turn;
        wl_turn = 0;
        int r0 = nu_run(&c[0], s * 13);
        wl_turn = t;
        int r1 = nu_run(&c[1], s * 13);
        CHECK(r0 == r1 && c[0].pc == c[1].pc && c[0].inst_substate == c[1].inst_substate && c[0].icount == c[1].icount &&
              m6502_now(&c[0]) == m6502_now(&c[1]),
              "idle skip, slice %d: pc %04X/%04X substate %d/%d", s * 13, c[0].pc, c[1].pc, c[0].inst_substate, c[1].inst_substate);
    }
    // LDA $10; BEQ and LSR $10; BCC with an NMI coming in that sets $10, at
    // each of 24 slices (so on each of the loop's instructions): with and
    // without the skip, the same at every slice's end, and the same memory
    // (the NMI's writes and its stack) after
    static uint8_t mems[2][0x10000];
    for (int kind = 0; kind < 2; kind++)
        for (int nmi_at = 20; nmi_at < 44; nmi_at++) {
            memset(mem, 0xEA, sizeof mem);
            mem[0x300] = kind ? 0x46 : 0xA5; mem[0x301] = 0x10; mem[0x302] = kind ? 0x90 : 0xF0; mem[0x303] = 0xFC;
            mem[0x10] = 0;
            mem[0x400] = 0xA9; mem[0x401] = 0x01; mem[0x402] = 0x85; mem[0x403] = 0x10; mem[0x404] = 0x40;  // LDA #1 STA $10 RTI
            mem[0xFFFA] = 0x00; mem[0xFFFB] = 0x04;
            for (int k = 0; k < 2; k++) {
                memcpy(mems[k], mem, sizeof mem);
                memset(&c[k], 0, sizeof c[k]);
                m6502_init(&c[k]);
                c[k].p = 0x24;
                c[k].sp = 0x1ff;
                at(&c[k], 0x0300);
            }
            int turn = m6502_wait_loop(&mem[0x300], 0x300, &wl), skips = idle_skips, bad = 0;
            CHECK(turn == (kind ? 8 : 6), "wait loop %d: turn %d", kind, turn);
            for (int s = 1; s < nmi_at + 8 && !bad; s++) {
                int n = 7 + (s * 37) % 151, r[2];
                for (int k = 0; k < 2; k++) {
                    memcpy(mem, mems[k], sizeof mem);
                    if (s == nmi_at) m6502_set_nmi(&c[k], 1);
                    if (s == nmi_at + 1) m6502_set_nmi(&c[k], 0);
                    wl_turn = k ? turn : 0;
                    r[k] = nu_run(&c[k], n);
                    memcpy(mems[k], mem, sizeof mem);
                }
                bad = !(r[0] == r[1] && c[0].pc == c[1].pc && c[0].inst_substate == c[1].inst_substate &&
                        m6502_now(&c[0]) == m6502_now(&c[1]) && c[0].p == c[1].p && c[0].sp == c[1].sp);
                CHECK(!bad, "idle skip %d with an NMI at slice %d, slice %d: pc %04X/%04X substate %d/%d", kind, nmi_at,
                      s, c[0].pc, c[1].pc, c[0].inst_substate, c[1].inst_substate);
            }
            CHECK(bad || (!memcmp(mems[0], mems[1], sizeof mem) && c[0].npc > 0x303),
                  "idle skip %d with an NMI at slice %d: memory differs or the loop didn't end (pc %04X)", kind, nmi_at,
                  c[0].npc);
            CHECK(idle_skips - skips > 10, "idle skip %d: only %d skips", kind, idle_skips - skips);
        }
    wl_turn = 0;

    // an undocumented opcode in the copy without them: the hook, then a 2-cycle NOP
    memset(mem, 0xEA, sizeof mem);
    mem[0x200] = 0xA7;                                  // LAX $10
    mem[0x201] = 0x10;
    mem[0x10] = 0x5A;
    m6502_init(&c[0]);
    at(&c[0], 0x0200);
    undocs = 0;
    nu_run(&c[0], 2);
    CHECK(undocs == 1 && c[0].a == 0 && c[0].pc == 0x0201, "no undoc: hook %d A %02X pc %04X", undocs, c[0].a, c[0].pc);
}

static void test_undoc_full(m6502_t *c) {
    memset(mem, 0xEA, sizeof mem);
    mem[0x200] = 0xA7; mem[0x201] = 0x10;              // LAX $10
    mem[0x202] = 0xC7; mem[0x203] = 0x11;              // DCP $11
    mem[0x10] = 0x5A; mem[0x11] = 0x5B;
    c->p = 0x34;
    run_to(c, 0x0204);
    CHECK(c->a == 0x5A && c->x == 0x5A && mem[0x11] == 0x5A && (c->p & M6502_F_Z) && (c->p & M6502_F_C),
          "LAX/DCP: A %02X X %02X [11] %02X P %02X", c->a, c->x, mem[0x11], c->p);
}

int main(void) {
    static m6502_t c;
    m6502_init(&c);
    m6502_reset(&c);
    test_cycles(&c);
    test_decimal(&c);
    test_interrupts(&c);
    test_slices(&c);
    test_idle_and_undoc();
    test_undoc_full(&c);
    printf("m6502: all passed\n");
    return fails != 0;
}
