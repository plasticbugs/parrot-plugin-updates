// license:BSD-3-Clause
// copyright-holders:Nathan Woods
//
// test.c -- a smoke test for lib/m6809: hand-assembled instructions in a 64K
// RAM, each run as a timeslice of one cycle (so exactly one instruction or one
// interrupt's entry), checking the registers, the flags and MAME's cycle
// counts. No ROM. Exits 1 on the first failure. README.md has the command.
#include <stdio.h>
#include <stdlib.h>

static unsigned char mem[0x10000];
static int aborts;                      // a write to $FF00 ends the timeslice

#define M6809_RD(a) mem[a]
#define M6809_WR(a, v) wr(c, a, v)
static void wr(void *cpu, unsigned a, unsigned char v);
#include "m6809/m6809.c"

static void wr(void *cpu, unsigned a, unsigned char v) {
    mem[a & 0xFFFF] = v;
    if (a == 0xFF00) { aborts++; m6809_abort(cpu); }
}

// ---- a second copy, with the options: the reset vector fetched in the run,
// every write's cycle, the wait-loop hook, and every bus cycle counted
// (M6809_DUMMY), so each write's cycle can be checked against the bus cycles
// before it in its instruction
static int bus;                         // bus cycles since it was cleared
static uint16_t bus_at[64];             // their addresses
static struct { uint16_t a; uint8_t v, wofs; int at; } wlog[64];
static int nw;
static inline uint8_t rd2(uint16_t a) {
    if (bus < 64) bus_at[bus] = a;
    bus++;
    return mem[a];
}
static void wr2(m6809_t *c, uint16_t a, uint8_t v);
static void idle_hook(m6809_t *c, uint16_t pc);
#define M6809_NAME(x) mx_##x
#define M6809_RD(a) rd2(a)
#define M6809_WR(a, v) wr2(c, a, v)
#define M6809_DUMMY(a) ((void)rd2(a))
#define M6809_RESET_IN_RUN
#define M6809_WRITE_CYCLES
#define M6809_IDLE(c, pc) idle_hook(c, pc)
#include "m6809/m6809.c"

static void wr2(m6809_t *c, uint16_t a, uint8_t v) {
    if (nw < 64) {
        wlog[nw].a = a;
        wlog[nw].v = v;
        wlog[nw].wofs = c->wofs;
        wlog[nw].at = bus;
        nw++;
    }
    if (bus < 64) bus_at[bus] = a;
    bus++;
    mem[a] = v;
}

static m6809_wait_t idle_w;             // the loop the hook skips (turn 0: none)
static uint16_t idle_pc;
static int idle_calls, idle_skips;
static void idle_hook(m6809_t *c, uint16_t pc) {
    idle_calls++;
    if (idle_w.turn && pc == idle_pc && m6809_wait_holds(&idle_w, mem[m6809_wait_addr(&idle_w, c)])) {
        const int before = c->icount;
        m6809_idle_skip(c, idle_w.turn);
        if (c->icount != before) idle_skips++;
    }
}

static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static m6809_t cpu;

// the program at $1000, the reset vector pointing at it
static void load(const unsigned char *p, unsigned n) {
    for (unsigned i = 0; i < n; i++) mem[0x1000 + i] = p[i];
    mem[0xFFFE] = 0x10; mem[0xFFFF] = 0x00;
    m6809_init(&cpu);
    m6809_reset(&cpu);
}
// one instruction (a one-cycle timeslice); its cycles
static int one(void) { return m6809_run(&cpu, 1); }
static void expect_cycles(const char *what, int want) {
    int got = one();
    CHECK(got == want, "%s: %d cycles, want %d", what, got, want);
}

int main(void) {
    // ---- reset: PC from $FFFE, I and F set, DP 0, the vector's 4 cycles
    {
        static const unsigned char p[] = {0x12};
        load(p, sizeof p);
        CHECK(cpu.pc == 0x1000, "reset PC %04X", cpu.pc);
        CHECK((cpu.cc & (M6809_CC_I | M6809_CC_F)) == (M6809_CC_I | M6809_CC_F), "reset CC %02X", cpu.cc);
        CHECK(m6809_now(&cpu) == 4, "reset cycles %llu", (unsigned long long)m6809_now(&cpu));
        expect_cycles("NOP", 2);
    }
    // ---- loads, adds and their flags
    {
        static const unsigned char p[] = {
            0x86, 0x7F,             // LDA #$7F
            0x8B, 0x01,             // ADDA #$01   -> $80: N V H
            0xC6, 0xFF,             // LDB #$FF
            0xCB, 0x01,             // ADDB #$01   -> $00: Z C H
            0x8E, 0x12, 0x34,       // LDX #$1234
            0x30, 0x05,             // LEAX 5,X    -> $1239
            0xBF, 0x20, 0x00,       // STX $2000
            0x3D,                   // MUL (A=$80, B=$00)
        };
        load(p, sizeof p);
        expect_cycles("LDA #", 2);
        expect_cycles("ADDA #", 2);
        CHECK(cpu.a == 0x80, "ADDA A %02X", cpu.a);
        CHECK((cpu.cc & 0x2F) == (M6809_CC_N | M6809_CC_V | M6809_CC_H), "ADDA CC %02X", cpu.cc);
        expect_cycles("LDB #", 2);
        expect_cycles("ADDB #", 2);
        CHECK(cpu.b == 0 && (cpu.cc & 0x2F) == (M6809_CC_Z | M6809_CC_C | M6809_CC_H), "ADDB B %02X CC %02X", cpu.b, cpu.cc);
        expect_cycles("LDX #", 3);
        expect_cycles("LEAX 5,X", 5);
        CHECK(cpu.x == 0x1239, "LEAX X %04X", cpu.x);
        expect_cycles("STX ext", 6);
        CHECK(mem[0x2000] == 0x12 && mem[0x2001] == 0x39, "STX wrote %02X %02X", mem[0x2000], mem[0x2001]);
        expect_cycles("MUL", 11);
        CHECK(cpu.a == 0 && cpu.b == 0 && (cpu.cc & M6809_CC_Z), "MUL D %02X%02X CC %02X", cpu.a, cpu.b, cpu.cc);
    }
    // ---- the stack, subroutines, branches
    {
        static const unsigned char p[] = {
            0x10, 0xCE, 0x80, 0x00, // LDS #$8000
            0x86, 0x11, 0xC6, 0x22, // LDA #$11, LDB #$22
            0x34, 0x06,             // PSHS A,B
            0x4F, 0x5F,             // CLRA, CLRB
            0x35, 0x06,             // PULS A,B
            0xBD, 0x10, 0x20,       // JSR $1020
            0x27, 0x02,             // BEQ +2 (Z still set from CLRB: taken)
            0x12, 0x12,
            0x10, 0x26, 0x00, 0x00, // LBNE +0 (not taken)
        };
        load(p, sizeof p);
        mem[0x1020] = 0x39;         // RTS
        expect_cycles("LDS #", 4);
        CHECK(cpu.s == 0x8000, "LDS S %04X", cpu.s);
        one(); one();
        expect_cycles("PSHS A,B", 7);
        CHECK(cpu.s == 0x7FFE && mem[0x7FFE] == 0x11 && mem[0x7FFF] == 0x22, "PSHS S %04X", cpu.s);
        one(); one();
        expect_cycles("PULS A,B", 7);
        CHECK(cpu.a == 0x11 && cpu.b == 0x22 && cpu.s == 0x8000, "PULS A %02X B %02X", cpu.a, cpu.b);
        expect_cycles("JSR ext", 8);
        CHECK(cpu.pc == 0x1020 && cpu.s == 0x7FFE, "JSR PC %04X S %04X", cpu.pc, cpu.s);
        expect_cycles("RTS", 5);
        CHECK(cpu.pc == 0x1011, "RTS PC %04X", cpu.pc);
        expect_cycles("BEQ taken", 3);
        CHECK(cpu.pc == 0x1015, "BEQ PC %04X", cpu.pc);
        expect_cycles("LBNE not taken", 5);
    }
    // ---- MAME's own ways: EXG's order, SEX keeps V, XNC, XCLR
    {
        static const unsigned char p[] = {
            0x86, 0x12, 0xC6, 0x34, // LDA #$12, LDB #$34
            0x1E, 0x80,             // EXG A,D: D = $FF12, then A = $34 -> D $3412
            0x1A, 0x02,             // ORCC #V
            0xC6, 0x80,             // LDB #$80 (clears V)
            0x1A, 0x02,             // ORCC #V
            0x1D,                   // SEX -> D $FF80, V stays
            0x1C, 0xFE,             // ANDCC #~C
            0x42,                   // (XNC A: C clear, so NEG) A $FF -> $01
            0x1A, 0x01,             // ORCC #C
            0x4E,                   // (XCLR A: CLR that keeps C)
        };
        load(p, sizeof p);
        one(); one();
        expect_cycles("EXG", 8);
        CHECK(cpu.a == 0x34 && cpu.b == 0x12, "EXG A,D gave A %02X B %02X", cpu.a, cpu.b);
        one(); one(); one();
        expect_cycles("SEX", 2);
        CHECK(cpu.a == 0xFF && cpu.b == 0x80 && (cpu.cc & (M6809_CC_N | M6809_CC_V)) == (M6809_CC_N | M6809_CC_V),
              "SEX D %02X%02X CC %02X", cpu.a, cpu.b, cpu.cc);
        one();
        expect_cycles("XNC A", 2);
        CHECK(cpu.a == 0x01, "XNC A %02X", cpu.a);
        one();
        expect_cycles("XCLR A", 2);
        CHECK(cpu.a == 0 && (cpu.cc & (M6809_CC_Z | M6809_CC_C)) == (M6809_CC_Z | M6809_CC_C), "XCLR CC %02X", cpu.cc);
    }
    // ---- IRQ and FIRQ: their entries' cycles and what they stack
    {
        static const unsigned char p[] = {
            0x10, 0xCE, 0x80, 0x00, // LDS #$8000
            0x1C, 0xAF,             // ANDCC #$AF (I and F clear)
            0x12, 0x12, 0x12,
        };
        load(p, sizeof p);
        mem[0xFFF8] = 0x30; mem[0xFFF9] = 0x00;     // IRQ  -> $3000
        mem[0xFFF6] = 0x40; mem[0xFFF7] = 0x00;     // FIRQ -> $4000
        mem[0x3000] = 0x3B;                         // RTI
        mem[0x4000] = 0x3B;
        one(); one();
        m6809_set_irq(&cpu, 1);
        expect_cycles("IRQ entry", 19);
        CHECK(cpu.pc == 0x3000 && cpu.s == 0x8000 - 12 && (cpu.cc & M6809_CC_I) && (cpu.cc & M6809_CC_E),
              "IRQ PC %04X S %04X CC %02X", cpu.pc, cpu.s, cpu.cc);
        m6809_set_irq(&cpu, 0);
        expect_cycles("RTI (all)", 15);
        CHECK(cpu.pc == 0x1006 && cpu.s == 0x8000 && !(cpu.cc & M6809_CC_I), "RTI PC %04X S %04X", cpu.pc, cpu.s);
        m6809_set_firq(&cpu, 1);
        expect_cycles("FIRQ entry", 10);
        CHECK(cpu.pc == 0x4000 && cpu.s == 0x8000 - 3 && !(cpu.cc & M6809_CC_E), "FIRQ PC %04X S %04X CC %02X", cpu.pc, cpu.s, cpu.cc);
        m6809_set_firq(&cpu, 0);
        expect_cycles("RTI (PC, CC)", 6);
    }
    // ---- NMI: only once S was loaded, on the rising edge
    {
        static const unsigned char p[] = {0x12, 0x10, 0xCE, 0x80, 0x00, 0x12, 0x12};
        load(p, sizeof p);
        mem[0xFFFC] = 0x50; mem[0xFFFD] = 0x00;
        m6809_set_nmi(&cpu, 1);
        expect_cycles("NOP (an NMI before LDS goes unseen)", 2);
        m6809_set_nmi(&cpu, 0);
        expect_cycles("LDS #", 4);
        m6809_set_nmi(&cpu, 1);
        expect_cycles("NMI entry", 19);
        CHECK(cpu.pc == 0x5000 && (cpu.cc & (M6809_CC_I | M6809_CC_F)) == (M6809_CC_I | M6809_CC_F), "NMI PC %04X CC %02X", cpu.pc, cpu.cc);
        mem[0x5000] = 0x12;
        expect_cycles("NOP (the line still high: no second NMI)", 2);
    }
    // ---- CWAI and SYNC
    {
        static const unsigned char p[] = {
            0x10, 0xCE, 0x80, 0x00, // LDS #$8000
            0x3C, 0xEF,             // CWAI #$EF (I clear)
            0x1A, 0x10,             // ORCC #I
            0x13,                   // SYNC (IRQ masked: it ends, and on we go)
            0x12,
        };
        load(p, sizeof p);
        mem[0xFFF8] = 0x30; mem[0xFFF9] = 0x00;
        mem[0x3000] = 0x3B;
        one();
        int n = m6809_run(&cpu, 50);
        CHECK(n == 50 && cpu.wait == 2, "CWAI waits the slice out: %d cycles, wait %d", n, cpu.wait);
        CHECK(cpu.s == 0x8000 - 12, "CWAI stacked: S %04X", cpu.s);
        m6809_set_irq(&cpu, 1);
        expect_cycles("CWAI's IRQ (the vector only)", 4);
        CHECK(cpu.pc == 0x3000, "CWAI IRQ PC %04X", cpu.pc);
        m6809_set_irq(&cpu, 0);
        expect_cycles("RTI", 15);
        expect_cycles("ORCC", 3);
        expect_cycles("SYNC", 2);
        n = m6809_run(&cpu, 20);
        CHECK(n == 20 && cpu.wait == 1, "SYNC waits: %d, wait %d", n, cpu.wait);
        m6809_set_irq(&cpu, 1);
        expect_cycles("SYNC's end (masked IRQ)", 1);
        expect_cycles("NOP after SYNC", 2);
        CHECK(cpu.pc == 0x100A, "after SYNC PC %04X", cpu.pc);
    }
    // ---- timeslices: overrun, abort from a handler, done, adjust_icount
    {
        static const unsigned char p[] = {
            0x12, 0x12, 0x12,       // NOP x3 (6 cycles)
            0xB7, 0xFF, 0x00,       // STA $FF00: the handler aborts
            0x12, 0x12,
        };
        load(p, sizeof p);
        uint64_t t0 = m6809_now(&cpu);
        int n = m6809_run(&cpu, 5);
        CHECK(n == 6 && m6809_now(&cpu) == t0 + 6, "an overrun: %d cycles", n);
        n = m6809_run(&cpu, 100);
        CHECK(aborts == 1 && n == 5 && cpu.pc == 0x1006, "abort: %d cycles, PC %04X", n, cpu.pc);
        CHECK(m6809_now(&cpu) == t0 + 11, "abort: now %llu", (unsigned long long)(m6809_now(&cpu) - t0));
        m6809_adjust_icount(&cpu, 0);
        n = m6809_run(&cpu, 3);
        CHECK(n == 4 && m6809_done(&cpu) == 4, "two NOPs: %d, done %d", n, m6809_done(&cpu));
    }
    // ---- the default copy: STA's write cycle as before
    {
        static const unsigned char p[] = {0xB7, 0x30, 0x00, 0x97, 0x10, 0xA7, 0x05};   // STA $3000, STA <$10, STA 5,X
        load(p, sizeof p);
        one();
        CHECK(cpu.wofs == 4, "STA ext wofs %d", cpu.wofs);
        one();
        CHECK(cpu.wofs == 3, "STA dir wofs %d", cpu.wofs);
        one();
        CHECK(cpu.wofs == 4, "STA 5,X wofs %d", cpu.wofs);
    }
    // ---- M6809_RESET_IN_RUN: the vector's 4 cycles in the next run, as MAME's
    // INTERRUPT_VECTOR state makes them ($FFFF, $FFFE, $FFFF, $FFFF)
    {
        static m6809_t c2;
        mem[0xFFFE] = 0x10; mem[0xFFFF] = 0x00;
        mem[0x1000] = 0x12; mem[0x1001] = 0x12;     // NOP NOP
        m6809_init(&c2);
        c2.pc = 0xABCD;
        mx_reset(&c2);
        CHECK(m6809_now(&c2) == 0 && c2.rvec == 4, "reset in run: now %llu, rvec %d", (unsigned long long)m6809_now(&c2), c2.rvec);
        bus = 0;
        int n = mx_run(&c2, 2);
        CHECK(n == 2 && c2.rvec == 2 && c2.pc == 0x10CD, "reset in run, 2 cycles: ran %d, rvec %d, PC %04X", n, c2.rvec, c2.pc);
        n = mx_run(&c2, 3);
        CHECK(n == 4 && c2.rvec == 0 && c2.pc == 0x1001 && m6809_now(&c2) == 6,
              "reset in run, then a NOP: ran %d, PC %04X, now %llu", n, c2.pc, (unsigned long long)m6809_now(&c2));
        CHECK(bus == 6 && bus_at[0] == 0xFFFF && bus_at[1] == 0xFFFE && bus_at[2] == 0xFFFF && bus_at[3] == 0xFFFF && bus_at[4] == 0x1000,
              "reset in run: bus %d: %04X %04X %04X %04X %04X", bus, bus_at[0], bus_at[1], bus_at[2], bus_at[3], bus_at[4]);   // (then NOP's dummy read)
        mx_reset(&c2);
        n = mx_run(&c2, 1);
        n += mx_run(&c2, 1);
        n += mx_run(&c2, 1);
        n += mx_run(&c2, 1);
        CHECK(n == 4 && c2.rvec == 0 && c2.pc == 0x1000, "reset in run, a cycle a slice: %d, PC %04X", n, c2.pc);
    }
    // ---- M6809_WRITE_CYCLES: each write's cycle is the count of bus cycles
    // before it in its instruction (MAME's order: base6x09.lst, m6809.lst),
    // and each instruction's cycles are its bus cycles
    {
        static const unsigned char p[] = {
            0x10, 0xCE, 0x80, 0x00, // LDS #$8000
            0xCE, 0x90, 0x00,       // LDU #$9000
            0x8E, 0x20, 0x00,       // LDX #$2000
            0xB7, 0x30, 0x00,       // STA $3000        5: 4
            0x97, 0x10,             // STA <$10         4: 3
            0xA7, 0x84,             // STA ,X           4: 3
            0xA7, 0x05,             // STA 5,X          5: 4
            0xFD, 0x30, 0x02,       // STD $3002        6: 4 5
            0xDD, 0x12,             // STD <$12         5: 3 4
            0x10, 0xBF, 0x30, 0x04, // STY $3004        7: 5 6
            0xAF, 0x81,             // STX ,X++         8: 6 7
            0x7C, 0x30, 0x06,       // INC $3006        7: 6
            0x0C, 0x14,             // INC <$14         6: 5
            0x6F, 0x84,             // CLR ,X           6: 5
            0x60, 0x05,             // NEG 5,X          7: 6
            0xED, 0x9F, 0x30, 0x10, // STD [$3010]     10: 8 9
            0x6C, 0x9F, 0x30, 0x10, // INC [$3010]     11: 10
            0xAD, 0x9F, 0x30, 0x12, // JSR [$3012]     12: 10 11 (RTS there)
            0x34, 0x06,             // PSHS A,B         7: 5 6
            0x36, 0x10,             // PSHU X           7: 5 6
            0x34, 0xFF,             // PSHS all        17: 5 .. 16
            0x8D, 0x00,             // BSR +0           7: 5 6
            0x17, 0x00, 0x00,       // LBSR +0          9: 7 8
            0xBD, 0x10, 0x41,       // JSR $1041        8: 6 7 (the next one)
            0x9D, 0x40,             // JSR <$40         7: 5 6  (RTS there)
            0x8E, 0x00, 0x50,       // LDX #$0050
            0xAD, 0x84,             // JSR ,X           7: 5 6  (RTS there)
            0x3F,                   // SWI             19: 3 .. 14 (RTI at $5000)
            0x10, 0x3F,             // SWI2            20: 4 .. 15
            0x11, 0x3F,             // SWI3            20: 4 .. 15
            0x8F, 0x00, 0x00,       // (XST16 X #: 3: 2)
            0x3C, 0xFF,             // CWAI #$FF       16: 4 .. 15
        };
        static const struct { const char *what; int cycles, writes, first; } want[] = {
            {"STA ext", 5, 1, 4}, {"STA dir", 4, 1, 3}, {"STA ,X", 4, 1, 3}, {"STA 5,X", 5, 1, 4},
            {"STD ext", 6, 2, 4}, {"STD dir", 5, 2, 3}, {"STY ext", 7, 2, 5}, {"STX ,X++", 8, 2, 6},
            {"INC ext", 7, 1, 6}, {"INC dir", 6, 1, 5}, {"CLR ,X", 6, 1, 5}, {"NEG 5,X", 7, 1, 6},
            {"STD [ext]", 10, 2, 8}, {"INC [ext]", 11, 1, 10}, {"JSR [ext]", 12, 2, 10}, {"(RTS)", 5, 0, 0},
            {"PSHS A,B", 7, 2, 5}, {"PSHU X", 7, 2, 5}, {"PSHS all", 17, 12, 5},
            {"BSR", 7, 2, 5}, {"LBSR", 9, 2, 7}, {"JSR ext", 8, 2, 6}, {"JSR dir", 7, 2, 5}, {"(RTS)", 5, 0, 0},
            {"LDX #", 3, 0, 0}, {"JSR ,X", 7, 2, 5}, {"(RTS)", 5, 0, 0},
            {"SWI", 19, 12, 3}, {"(RTI)", 15, 0, 0}, {"SWI2", 20, 12, 4}, {"(RTI)", 15, 0, 0},
            {"SWI3", 20, 12, 4}, {"(RTI)", 15, 0, 0}, {"XST16 #", 3, 1, 2}, {"CWAI", 16, 12, 4},
        };
        static m6809_t c2;
        for (unsigned i = 0; i < sizeof p; i++) mem[0x1000 + i] = p[i];
        mem[0xFFFE] = 0x10; mem[0xFFFF] = 0x00;
        mem[0x40] = 0x39; mem[0x50] = 0x39;          // RTS
        mem[0x3010] = 0x30; mem[0x3011] = 0x20;     // [$3010] -> $3020
        mem[0x3012] = 0x00; mem[0x3013] = 0x40;     // [$3012] -> $0040
        mem[0xFFFA] = 0x50; mem[0xFFFB] = 0x00;     // SWI  -> $5000
        mem[0xFFF4] = 0x50; mem[0xFFF5] = 0x00;     // SWI2
        mem[0xFFF2] = 0x50; mem[0xFFF3] = 0x00;     // SWI3
        mem[0x5000] = 0x3B;                         // RTI
        m6809_init(&c2);
        mx_reset(&c2);
        mx_run(&c2, 4);                             // (the vector)
        mx_run(&c2, 1); mx_run(&c2, 1); mx_run(&c2, 1);
        for (unsigned k = 0; k < sizeof want / sizeof want[0]; k++) {
            bus = 0;
            nw = 0;
            const int n = mx_run(&c2, 1);
            CHECK(n == want[k].cycles && bus == n, "%s: %d cycles, %d bus cycles, want %d", want[k].what, n, bus, want[k].cycles);
            CHECK(nw == want[k].writes, "%s: %d writes, want %d", want[k].what, nw, want[k].writes);
            for (int j = 0; j < nw; j++)
                CHECK(wlog[j].wofs == wlog[j].at && wlog[j].at == want[k].first + j && m6809_write_cycles(&c2) >= 1,
                      "%s: write %d at bus cycle %d, wofs %d, want %d", want[k].what, j, wlog[j].at, wlog[j].wofs, want[k].first + j);
        }
        // the interrupts' entries: IRQ and NMI stack from cycle 3, FIRQ too
        mem[0xFFF8] = 0x51; mem[0xFFF9] = 0x00; mem[0x5100] = 0x3B;     // IRQ -> RTI
        mem[0xFFF6] = 0x52; mem[0xFFF7] = 0x00; mem[0x5200] = 0x3B;     // FIRQ
        mem[0xFFFC] = 0x53; mem[0xFFFD] = 0x00; mem[0x5300] = 0x3B;     // NMI
        static const unsigned char q[] = {0x1C, 0xAF, 0x12, 0x12, 0x12};    // ANDCC #$AF, NOPs
        for (unsigned i = 0; i < sizeof q; i++) mem[0x1100 + i] = q[i];
        c2.pc = 0x1100;
        c2.wait = 0;
        mx_run(&c2, 1);
        static const struct { const char *what; int line, cycles, writes; } irq[] = {
            {"IRQ entry", M6809_LINE_IRQ, 19, 12}, {"FIRQ entry", M6809_LINE_FIRQ, 10, 3}, {"NMI entry", M6809_LINE_NMI, 19, 12}};
        for (int k = 0; k < 3; k++) {
            m6809_set_input(&c2, irq[k].line, 1);
            bus = 0;
            nw = 0;
            const int n = mx_run(&c2, 1);
            m6809_set_input(&c2, irq[k].line, 0);
            CHECK(n == irq[k].cycles && bus == n && nw == irq[k].writes, "%s: %d cycles, %d bus, %d writes", irq[k].what, n, bus, nw);
            for (int j = 0; j < nw; j++)
                CHECK(wlog[j].wofs == wlog[j].at && wlog[j].at == 3 + j, "%s: write %d at %d, wofs %d", irq[k].what, j, wlog[j].at, wlog[j].wofs);
            mx_run(&c2, 1);                         // RTI
        }
    }
    // ---- wait loops: m6809_wait_loop knows them, and M6809_IDLE with
    // m6809_idle_skip ends every slice as the full run does
    {
        static const struct { unsigned char b[5]; int turn; uint8_t direct, until_set, forever; uint16_t addr; } loops[] = {
            {{0xB6, 0x20, 0x00, 0x27, 0xFB}, 8, 0, 1, 0, 0x2000},    // LDA $2000 / BEQ
            {{0xF6, 0x13, 0x82, 0x26, 0xFB}, 8, 0, 0, 0, 0x1382},    // LDB $1382 / BNE
            {{0x7D, 0x01, 0x0A, 0x27, 0xFB}, 10, 0, 1, 0, 0x010A},   // TST $010A / BEQ
            {{0x96, 0x10, 0x27, 0xFC, 0x00}, 7, 1, 1, 0, 0x10},      // LDA <$10 / BEQ
            {{0x0D, 0x22, 0x26, 0xFC, 0x00}, 9, 1, 0, 0, 0x22},      // TST <$22 / BNE
            {{0x20, 0xFE, 0x00, 0x00, 0x00}, 3, 0, 0, 1, 0},         // BRA *
            {{0xB6, 0x20, 0x00, 0x27, 0xFA}, 0, 0, 0, 0, 0},         // (a branch elsewhere)
            {{0x86, 0x00, 0x27, 0xFC, 0x00}, 0, 0, 0, 0, 0},         // (LDA #: not a load from memory)
        };
        for (unsigned k = 0; k < sizeof loops / sizeof loops[0]; k++) {
            m6809_wait_t w;
            const int t = m6809_wait_loop(loops[k].b, &w);
            CHECK(t == loops[k].turn && (t ? 1 : !w.turn && !w.direct && !w.addr) && (!t || (w.turn == t && w.direct == loops[k].direct && w.until_set == loops[k].until_set &&
                                                w.forever == loops[k].forever && w.addr == loops[k].addr)),
                  "wait loop %u: turn %d (want %d), addr %04X", k, t, loops[k].turn, w.addr);
        }
        // LDA $2000 / BEQ at $1000, the byte 0: every slice from 1 to 80 cycles
        // ends the same with the skip as without it
        static const unsigned char p[] = {0x86, 0x55, 0xB6, 0x20, 0x00, 0x27, 0xFB, 0x12};   // LDA #$55 first
        for (unsigned i = 0; i < sizeof p; i++) mem[0x1000 + i] = p[i];
        mem[0xFFFE] = 0x10; mem[0xFFFF] = 0x00;
        mem[0x2000] = 0;
        CHECK(m6809_wait_loop(mem + 0x1002, &idle_w) == 8, "the test's loop");
        idle_pc = 0x1002;
        int skipped = 0;
        for (int n = 1; n <= 80; n++) {
            static m6809_t a, b;
            m6809_init(&a);
            m6809_reset(&a);
            m6809_init(&b);
            mx_reset(&b);
            mx_run(&b, 4);
            idle_skips = 0;
            for (int r = 0; r < 3; r++) {           // three slices, the first one into the loop
                const int na = m6809_run(&a, n), nb = mx_run(&b, n);
                CHECK(na == nb && a.pc == b.pc && a.a == b.a && a.cc == b.cc && m6809_now(&a) == m6809_now(&b),
                      "idle skip, slices of %d, %d: ran %d / %d, PC %04X / %04X, A %02X / %02X, now %llu / %llu", n, r, na, nb, a.pc,
                      b.pc, a.a, b.a, (unsigned long long)m6809_now(&a), (unsigned long long)m6809_now(&b));
            }
            skipped += idle_skips;
        }
        CHECK(skipped > 100, "idle skip: %d skips", skipped);
        // the byte set: no skip, the loop ends
        static m6809_t b;
        m6809_init(&b);
        mx_reset(&b);
        mx_run(&b, 4);
        mem[0x2000] = 1;
        idle_skips = 0;
        const int ran = mx_run(&b, 12);            // LDA #, LDA ext, BEQ not taken, NOP
        CHECK(ran == 12 && idle_skips == 0 && b.pc == 0x1008, "the byte set: ran %d, %d skips, PC %04X", ran, idle_skips, b.pc);
        idle_w.turn = 0;
    }
    if (fails) {
        printf("m6809 test: %d failed\n", fails);
        return 1;
    }
    printf("m6809 test: all passed\n");
    return 0;
}
