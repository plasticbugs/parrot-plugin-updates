// test.c -- lib/z80's smoke test: hand-assembled code on two Z80s sharing
// the core, checked instruction by instruction (each one's address and the
// total cycles as it starts, as MAME's trace shows them) and by registers.
// It checks the board's connections too: a handler that takes cycles
// (z80_adjust_icount) and one that ends the timeslice (z80_abort), the
// interrupt acknowledge (Z80_IRQACK, then Z80_IRQ_VECTOR), NMI, M1 and
// memory wait states, Z80_OPCODE and Z80_WR_PAGED; a handler of one CPU
// resetting the other; and that a CPU run in slices of a few cycles,
// stopping inside instructions and swapped with the other, runs exactly as
// in one long slice.
//
// Built with -DZ80_TEST_REFRESH, it checks Z80_REFRESH too (MAME's
// refresh_cb): the address and cycle of each opcode fetch's refresh,
// through prefixes, LD I,A and LD R,A, R's bit 7, HALT and an interrupt.
//
// Built with -DZ80_TEST_IDLE, it checks Z80_IDLE too, with the trace on:
// the loops z80_wait_loop knows (and bytes it doesn't take), and that each
// one, run with z80_idle_wait taking its turns, ends every slice (of 1 to
// 3000 cycles, with interrupts, an NMI and the bytes it waits on changed
// between slices) with the same registers, memory and cycles as when it
// runs turn by turn; z80_idle_skip's turns, cycles left, max and R.
//
//   cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers lib/z80/test.c -o z80test && ./z80test
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "z80.h"

static uint8_t mem[2][0x10000];
static int fails;

#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- the board -----------------------------------------------------------------------------
typedef struct { uint16_t pc; uint64_t total; } step_t;
static step_t steps[2][256];
static int nsteps[2];
static int fetches[2];                  // opcode fetches (Z80_OPCODE)
static int abort_on_out;                // OUT (0x20) ends the timeslice
static int reset_on_out;                // OUT (0x20) resets CPU 1
static int done_at_out = -1;
static int irq_log[8], nirq_log;        // 1 IRQACK, 2 the vector
static int wr_hooked;                   // CPU 0's writes to 0x8000 (sent to the handler)

static void trace(int cpu) {
	z80_regs_t r;
	z80_regs(cpu, &r);
	if (nsteps[cpu] < 256) steps[cpu][nsteps[cpu]++] = (step_t){r.pc, z80_total(cpu)};
}
static uint8_t board_in(int cpu, uint16_t port) {
	if (cpu == 0 && (port & 0xff) == 0x10) {
		z80_adjust_icount(cpu, -5);     // a slow port: 5 more cycles
		return 0x5a;
	}
	return 0xff;
}
static void board_out(int cpu, uint16_t port, uint8_t d) {
	(void)d;
	if (cpu == 0 && (port & 0xff) == 0x20 && abort_on_out) {
		done_at_out = z80_done(cpu);
		z80_abort(cpu);
	}
	if (cpu == 0 && (port & 0xff) == 0x20 && reset_on_out) z80_reset(1);
}
static void board_wr(int cpu, uint16_t a, uint8_t d) {
	if (cpu == 0 && a == 0x8000) wr_hooked++;
	mem[cpu][a] = d;
}
static void irqack(int cpu) { (void)cpu; if (nirq_log < 8) irq_log[nirq_log++] = 1; }
static int irq_vector(int cpu) {
	if (nirq_log < 8) irq_log[nirq_log++] = 2;
	z80_set_irq(cpu, 0);                // as MAME's HOLD_LINE: let go at the acknowledge
	return 0xff;
}

#define Z80_CPUS 2
#define Z80_WR(cpu, a, d) board_wr(cpu, a, d)
#define Z80_IN(cpu, port) board_in(cpu, port)
#define Z80_OUT(cpu, port, d) board_out(cpu, port, d)
#define Z80_IRQACK(cpu) irqack(cpu)
#define Z80_IRQ_VECTOR(cpu) irq_vector(cpu)
#define Z80_TRACE(cpu) trace(cpu)
// CPU 1's bus: 1 wait in each M1, 2 in each access at 0x8000 and up
#define Z80_M1_WAIT(cpu, a) ((cpu) == 1)
#define Z80_RD_WAIT(cpu, a) ((cpu) == 1 && (a) >= 0x8000 ? 2 : 0)
#define Z80_WR_WAIT(cpu, a) ((cpu) == 1 && (a) >= 0x8000 ? 2 : 0)
#define Z80_OPCODE(cpu, a, op) (fetches[cpu]++)
#define Z80_WR_PAGED(cpu, a) ((cpu) != 0 || (a) != 0x8000)
#ifdef Z80_TEST_REFRESH
// each refresh: its address and the CPU's total cycles at it (synced)
typedef struct { uint16_t a; uint64_t at; } refresh_t;
static refresh_t refs[2][64];
static int nrefs[2];
static int abort_at_refresh = -1;       // this refresh address ends the timeslice
static void on_refresh(int cpu, uint16_t a) {
	if (nrefs[cpu] < 64) refs[cpu][nrefs[cpu]++] = (refresh_t){a, z80_total(cpu)};
	if (a == abort_at_refresh) z80_abort(cpu);
}
#define Z80_REFRESH(cpu, a) on_refresh(cpu, a)
static int refresh_only_i = -1;         // Z80_REFRESH_IF passes only this I
#define Z80_REFRESH_IF(cpu, a) (refresh_only_i < 0 || (a) >> 8 == refresh_only_i)
#endif
#ifdef Z80_TEST_IDLE
static int idle_armed;                  // the hook is on
static int idle_on;                     // and takes turns (0: it only counts the calls)
static int idle_bare;                   // z80_idle_skip(idle_bare_turn, idle_bare_r, idle_bare_max), no lap
static int idle_bare_turn, idle_bare_r, idle_bare_max, idle_bare_left;
static uint16_t idle_top[2];
static int idle_calls, idle_taken, idle_skips, idle_most;
static void idle_hook(int cpu, uint16_t pc);
#define Z80_IDLE_IF(cpu, pc) (idle_armed && (pc) == idle_top[cpu])
#define Z80_IDLE(cpu, pc) idle_hook(cpu, pc)
#endif
#include "z80.c"

// ---- the programs --------------------------------------------------------------------------
static const uint8_t prog0[] = {
	0x31, 0x00, 0xf0,       // 0000 LD SP,F000h     10
	0x3e, 0x12,             // 0003 LD A,12h         7
	0x06, 0x34,             // 0005 LD B,34h         7
	0x80,                   // 0007 ADD A,B          4
	0x21, 0x00, 0x80,       // 0008 LD HL,8000h     10
	0x77,                   // 000B LD (HL),A        7
	0xdb, 0x10,             // 000C IN A,(10h)      11, +5 by the port
	0xd3, 0x20,             // 000E OUT (20h),A     11
	0x0e, 0x03,             // 0010 LD C,3           7
	0x0d,                   // 0012 DEC C            4
	0x20, 0xfd,             // 0013 JR NZ,0012h     12 / 7
	0xed, 0x56,             // 0015 IM 1             8
	0xfb,                   // 0017 EI               4
	0x00,                   // 0018 NOP              4
	0x18, 0xfe,             // 0019 JR 0019h        12
};
static const uint8_t isr0[] = {0x3c, 0xed, 0x4d};      // 0038 INC A 4; RETI 14 (no EI: IFF1 stays 0)
static const uint8_t nmi0[] = {0xed, 0x45};            // 0066 RETN 14

static const uint8_t prog1[] = {
	0x21, 0x00, 0x80,       // 0000 LD HL,8000h     10 + 1
	0x7e,                   // 0003 LD A,(HL)        7 + 1 + 2
	0x3c,                   // 0004 INC A            4 + 1
	0x77,                   // 0005 LD (HL),A        7 + 1 + 2
	0xdd, 0x21, 0x34, 0x12, // 0006 LD IX,1234h     14 + 2
	0xcb, 0x27,             // 000A SLA A            8 + 2
	0x18, 0xfe,             // 000C JR 000Ch        12 + 1
};
static const step_t want1[] = {
	{0x0000, 0}, {0x0003, 11}, {0x0004, 21}, {0x0005, 26}, {0x0006, 36}, {0x000a, 52}, {0x000c, 62}, {0x000c, 75}, {0x000c, 88},
};

static void setup(void) {
	memset(mem, 0, sizeof mem);
	memcpy(mem[0], prog0, sizeof prog0);
	memcpy(mem[0] + 0x38, isr0, sizeof isr0);
	memcpy(mem[0] + 0x66, nmi0, sizeof nmi0);
	memcpy(mem[1], prog1, sizeof prog1);
	mem[1][0x8000] = 0x40;
	for (int c = 0; c < 2; c++) {
		for (int p = 0; p < 256; p++) {
			z80_rd_page[c][p] = mem[c] + (p << 8);
			z80_wr_page[c][p] = mem[c] + (p << 8);
		}
		z80_start(c);
		z80_reset(c);
	}
	memset(nsteps, 0, sizeof nsteps);
	memset(fetches, 0, sizeof fetches);
	nirq_log = 0;
	wr_hooked = 0;
	abort_on_out = 0;
	reset_on_out = 0;
	done_at_out = -1;
}

static void check_steps(int cpu, const step_t *want, int n, const char *what) {
	CHECK(nsteps[cpu] >= n, "%s: %d instructions traced, want %d", what, nsteps[cpu], n);
	for (int i = 0; i < n && i < nsteps[cpu]; i++)
		CHECK(steps[cpu][i].pc == want[i].pc && steps[cpu][i].total == want[i].total,
		      "%s: instruction %d at %04X, %llu cycles; want %04X, %llu", what, i, steps[cpu][i].pc,
		      (unsigned long long)steps[cpu][i].total, want[i].pc, (unsigned long long)want[i].total);
}

#ifdef Z80_TEST_REFRESH
// MAME's refresh_cb (z80.lst's rop): in each opcode fetch, M1 - 2 cycles
// in (after the M1's wait), the address (I << 8) | (R2 & 0x80) | (R & 0x7f)
// with R not yet counted for this fetch. Prefixes are fetches; DD CB's
// offset and operation bytes aren't. HALT fetches again every 4 cycles.
// The interrupt acknowledge counts R but calls nothing.
static const uint8_t prog_r[] = {
	0x31, 0x00, 0xf0,       // 0000 LD SP,F000h     10
	0x3e, 0x81,             // 0003 LD A,81h         7
	0xed, 0x47,             // 0005 LD I,A           9
	0x3e, 0xfe,             // 0007 LD A,FEh         7
	0xed, 0x4f,             // 0009 LD R,A           9   R = FE, its bit 7 kept apart
	0x00,                   // 000B NOP              4
	0x00,                   // 000C NOP              4   R counts past 7F: bit 7 stays 1
	0xdd, 0x21, 0x34, 0x12, // 000D LD IX,1234h     14
	0xdd, 0xcb, 0x05, 0x06, // 0011 RLC (IX+5)      23
	0xcb, 0x00,             // 0015 RLC B            8
	0xed, 0x56,             // 0017 IM 1             8
	0xfb,                   // 0019 EI               4
	0x76,                   // 001A HALT             4, then a fetch every 4
};
static const refresh_t want_r[] = {
	{0x0000, 2}, {0x0001, 12}, {0x0002, 19}, {0x0003, 23},  // LD SP; LD A; LD I,A's ED and 47 (I still 00)
	{0x8104, 28}, {0x8105, 35}, {0x8106, 39},                // LD A; LD R,A's ED and 47
	{0x81fe, 44}, {0x81ff, 48},                               // the NOPs: R = FE, FF
	{0x8180, 52}, {0x8181, 56},                               // DD 21: R's count is 00, its bit 7 still 1
	{0x8182, 66}, {0x8183, 70},                               // DD CB: two fetches, the d and op bytes none
	{0x8184, 89}, {0x8185, 93},                               // CB 00
	{0x8186, 97}, {0x8187, 101},                              // ED 56
	{0x8188, 105}, {0x8189, 109},                             // EI; HALT
	{0x818a, 113}, {0x818b, 117},                             // halted: a fetch every 4 cycles
	{0x818d, 134},                                            // the interrupt at 119 counts R (0C) with no
	                                                          // refresh; IM 1's 13 cycles; INC A at 0038
};
#define WANT_R ((int)(sizeof want_r / sizeof want_r[0]))

static void setup_refresh(void) {
	setup();
	memset(mem[0], 0, 0x100);
	memcpy(mem[0], prog_r, sizeof prog_r);
	memcpy(mem[0] + 0x38, isr0, sizeof isr0);
	memset(nrefs, 0, sizeof nrefs);
}

// from want_r[from]
static void check_refresh_from(const char *what, int from) {
	const int n = WANT_R - from;
	CHECK(nrefs[0] == n, "%s: %d refreshes, want %d", what, nrefs[0], n);
	for (int i = 0; i < n && i < nrefs[0]; i++) {
		const refresh_t *w = &want_r[from + i];
		CHECK(refs[0][i].a == w->a && refs[0][i].at == w->at, "%s: refresh %d at %04X, %llu cycles; want %04X, %llu", what, i,
		      refs[0][i].a, (unsigned long long)refs[0][i].at, w->a, (unsigned long long)w->at);
	}
}
static void check_refresh(const char *what) { check_refresh_from(what, 0); }

static void test_refresh(void) {
	int ran;
	// into the second halted fetch (115-119), then the interrupt, taken as
	// that fetch ends
	setup_refresh();
	z80_run(0, 117);
	z80_set_irq(0, 1);
	z80_run(0, 135 - 117);
	check_refresh("refresh");
	z80_regs_t r;
	z80_regs(0, &r);
	CHECK(r.i == 0x81, "I %02X, want 81", r.i);

	// the same in slices of 1 to 5 cycles, stopping inside fetches: each
	// refresh once, at its cycle
	setup_refresh();
	int k = 0;
	while (z80_total(0) <= 115) z80_run(0, 1 + k++ % 5);
	CHECK(z80_total(0) <= 119, "slices: %llu cycles, past the halted fetch", (unsigned long long)z80_total(0));
	z80_set_irq(0, 1);
	while (z80_total(0) < 135) {
		int n = 1 + k++ % 5;
		if (z80_total(0) + (uint64_t)n > 135) n = (int)(135 - z80_total(0));
		z80_run(0, n);
	}
	check_refresh("refresh, slices of 1-5");

	// a refresh handler that ends the timeslice: the slice ends with the
	// fetch's last 2 cycles, and the next one carries on from there
	setup_refresh();
	abort_at_refresh = 0x8180;          // DD at 50, its refresh at 52
	ran = z80_run(0, 1000);
	abort_at_refresh = -1;
	CHECK(ran == 54, "a refresh's abort: ran %d, want 54", ran);
	z80_run(0, 117 - 54);
	z80_set_irq(0, 1);
	z80_run(0, 135 - 117);
	check_refresh("refresh, ended by its handler");

	// Z80_REFRESH_IF: only the refreshes it passes reach the handler (here
	// those with I = 81: all but the first 4), at the same cycles
	setup_refresh();
	refresh_only_i = 0x81;
	z80_run(0, 117);
	z80_set_irq(0, 1);
	z80_run(0, 135 - 117);
	refresh_only_i = -1;
	check_refresh_from("refresh, Z80_REFRESH_IF", 4);

	// CPU 1's M1 wait comes before the refresh: LD HL's fetch at 0, refresh at 1 + 2
	setup();
	memset(nrefs, 0, sizeof nrefs);
	z80_run(1, 11);
	CHECK(nrefs[1] == 1 && refs[1][0].a == 0x0000 && refs[1][0].at == 3, "CPU 1's refresh: %d, at %llu", nrefs[1],
	      nrefs[1] ? (unsigned long long)refs[1][0].at : 0ull);
}
#endif

#ifdef Z80_TEST_IDLE
static z80_wait_t idle_w[2];
static void idle_hook(int cpu, uint16_t pc) {
	(void)pc;
	idle_calls++;
	if (!idle_on) return;
	int k;
	if (idle_bare) {                    // (from its second time at the loop: one turn has made WZ)
		k = idle_calls > 1 ? z80_idle_skip(cpu, idle_bare_turn, idle_bare_r, idle_bare_max) : 0;
		idle_bare_left = z80_icount(cpu);
	} else
		k = z80_idle_wait(cpu, &idle_w[cpu]);
	idle_taken += k;
	idle_skips += k > 0;
	if (k > idle_most) idle_most = k;
}

// the loops z80_wait_loop knows, and some it doesn't
static void test_wait_loop(void) {
	static const struct {
		uint8_t b[8];
		int turn, r, count, keep, reads, into_a, mask, cmp, round_if_z, addr;
	} loops[] = {
		{{0x18, 0xfe}, 12, 1},                                          // JR $
		{{0x00, 0x00, 0x00, 0x18, 0xfb}, 24, 4},                        // NOP NOP NOP JR (Jungle King's)
		{{0x10, 0xfe}, 13, 1, Z80_WAIT_B},                              // DJNZ $
		{{0x3d, 0x20, 0xfd}, 16, 2, Z80_WAIT_A, 1},                     // DEC A, JR NZ
		{{0x1d, 0x20, 0xfd}, 16, 2, Z80_WAIT_E, 1},                     // DEC E, JR NZ
		{{0x0b, 0x78, 0xb1, 0x20, 0xfb}, 26, 4, Z80_WAIT_BC, 1},        // DEC BC, LD A,B, OR C, JR NZ
		{{0x2b, 0x7d, 0xb4, 0x20, 0xfb}, 26, 4, Z80_WAIT_HL, 1},        // DEC HL, LD A,L, OR H, JR NZ
		{{0x3a, 0x34, 0x12, 0xa7, 0x28, 0xfa}, 29, 3, 0, 0, Z80_WAIT_READS_NN, 1, 0xff, 0, 1, 0x1234},
		{{0x7e, 0xb7, 0x20, 0xfc}, 23, 3, 0, 0, Z80_WAIT_READS_HL, 1, 0xff, 0, 0},
		{{0x3a, 0x00, 0x90, 0xfe, 0x05, 0x20, 0xf9}, 32, 3, 0, 0, Z80_WAIT_READS_NN, 1, 0xff, 5, 0, 0x9000},
		{{0xcb, 0x5e, 0x28, 0xfc}, 24, 3, 0, 0, Z80_WAIT_READS_HL, 0, 0x08, 0, 1},
		{{0x1a, 0xa7, 0x20, 0xfc}, 23, 3, 0, 0, Z80_WAIT_READS_DE, 1, 0xff, 0, 0},       // LD A,(DE) (Galaga's sub CPUs)
		{{0x0a, 0xb7, 0x28, 0xfc}, 23, 3, 0, 0, Z80_WAIT_READS_BC, 1, 0xff, 0, 1},       // LD A,(BC)
		{{0x3a, 0x01, 0x92, 0x3d, 0x28, 0xfa}, 29, 3, 0, 0, Z80_WAIT_READS_NN, 2, 0xff, 1, 1, 0x9201},  // DEC A (Galaga's main)
		{{0x31, 0x80, 0x8b, 0x18, 0xfb}, 22, 2},                        // LD SP,nn, JR (Dig Dug's sound CPU)
		{{0xed, 0xb0}, 21, 2},                                          // LDIR (a byte a turn; copy below)
		// not loops it knows
		{{0x31, 0x00, 0x91, 0xc3, 0xb1, 0x05}},                         // JP back: z80_wait_loop_at's (below)
		{{0x31, 0x00, 0x91, 0x18, 0xfc}},                               // LD SP, JR into it
		{{0x00, 0x00, 0x18, 0xfd}},                                     // JR to the second NOP
		{{0x35, 0x20, 0xfd}},                                           // DEC (HL)
		{{0x3b, 0x7a, 0xb3, 0x20, 0xfb}},                               // DEC SP
		{{0x0b, 0x7a, 0xb3, 0x20, 0xfb}},                               // DEC BC, but D and E
		{{0x3a, 0x00, 0x90, 0x3c, 0x28, 0xfa}},                         // INC A
		{{0x7e, 0xb7, 0x18, 0xfc}},                                     // JR, not on Z
		{{0xdb, 0x10, 0xa7, 0x28, 0xfb}},                               // IN A,(10h)
	};
	for (int i = 0; i < (int)(sizeof loops / sizeof loops[0]); i++) {
		z80_wait_t w;
		const int t = z80_wait_loop(loops[i].b, 8, &w);
		CHECK(t == loops[i].turn && w.turn == loops[i].turn && w.r == loops[i].r && w.count == loops[i].count &&
		          w.keep == loops[i].keep && w.reads == loops[i].reads && w.into_a == loops[i].into_a &&
		          w.mask == loops[i].mask && w.cmp == loops[i].cmp && w.round_if_z == loops[i].round_if_z &&
		          w.addr == loops[i].addr,
		      "z80_wait_loop %d: turn %d r %d count %d keep %d reads %d a %d mask %02X cmp %02X z %d addr %04X", i, t, w.r,
		      w.count, w.keep, w.reads, w.into_a, w.mask, w.cmp, w.round_if_z, w.addr);
	}
	z80_wait_t w;
	CHECK(z80_wait_loop(loops[1].b, 4, &w) == 0, "z80_wait_loop: the JR's offset past the end");
	static const uint8_t jp_sp[] = {0x31, 0x00, 0x91, 0xc3, 0xb1, 0x05}, jp_nop[] = {0x00, 0xc3, 0x00, 0x10};
	CHECK(z80_wait_loop_at(jp_sp, 6, 0x05b1, &w) == 20 && w.r == 2, "z80_wait_loop_at: LD SP,nn, JP (Galaga's sub CPU) %d", w.turn);
	CHECK(z80_wait_loop_at(jp_sp, 6, 0x05b0, &w) == 0, "z80_wait_loop_at: a JP elsewhere");
	CHECK(z80_wait_loop_at(jp_nop, 4, 0x1000, &w) == 14 && w.r == 2, "z80_wait_loop_at: NOP, JP %d", w.turn);
}

// a program for test_idle, from 0000 (0038 and 0066 left free): the loop
// at top; 0038 counts the interrupts in 9010h
typedef struct {
	const char *name;
	uint8_t code[32];
	uint16_t top;
	int cpu;
	uint16_t poke_at;                   // between slices, this byte takes the next of pokes
	uint8_t pokes[6];
	int irq_held;                       // the IRQ line held from the start (with DI: never taken)
	int null_page;                      // page 90 read through the handler (0)
	int want_skips;
} idle_prog_t;

#define IDLE_START 0x31, 0x00, 0xf0, 0xed, 0x56, 0xfb     // LD SP,F000h; IM 1; EI
static const idle_prog_t idle_progs[] = {
	{"NOPs, JR", {IDLE_START, 0x00, 0x00, 0x00, 0x18, 0xfb}, 6, 0, 0, {0}, 0, 0, 1},
	{"JR $", {IDLE_START, 0x18, 0xfe}, 6, 0, 0, {0}, 0, 0, 1},
	// LD B,C8h; DJNZ $; then from B = 0 (256 turns) and 3, by turns
	{"DJNZ", {IDLE_START, 0x06, 0xc8, 0x10, 0xfe, 0x14, 0x7a, 0xe6, 0x01, 0x06, 0x00, 0x28, 0xf6, 0x06, 0x03, 0x18, 0xf2}, 8, 0, 0, {0}, 0, 0, 1},
	// LD A,90h; DEC A, JR NZ (S, H and PV change); then from D = 1, 2, 3 ..
	{"DEC A", {IDLE_START, 0x3e, 0x90, 0x3d, 0x20, 0xfd, 0x14, 0x7a, 0x18, 0xf9}, 8, 0, 0, {0}, 0, 0, 1},
	// LD BC,300; DEC BC, LD A,B, OR C, JR NZ; then from D * 257
	{"DEC BC", {IDLE_START, 0x01, 0x2c, 0x01, 0x0b, 0x78, 0xb1, 0x20, 0xfb, 0x14, 0x42, 0x4a, 0x18, 0xf6}, 9, 0, 0, {0}, 0, 0, 1},
	// LD A,(9000h), AND A, JR Z: until it's set; then 0 again, D counted
	{"LD A,(nn)", {IDLE_START, 0x3a, 0x00, 0x90, 0xa7, 0x28, 0xfa, 0xaf, 0x32, 0x00, 0x90, 0x14, 0x18, 0xf3}, 6, 0, 0x9000,
	 {0x00, 0x01, 0x00, 0x80, 0x00, 0x00}, 0, 0, 1},
	// LD HL,9001h; LD A,(HL), OR A, JR NZ: while it's set; then 5 again (7: it still goes round, A not as the turn left it)
	{"LD A,(HL)", {IDLE_START, 0x21, 0x01, 0x90, 0x7e, 0xb7, 0x20, 0xfc, 0x36, 0x05, 0x14, 0x18, 0xf7}, 9, 0, 0x9001,
	 {0x05, 0x07, 0x07, 0x00, 0x05, 0x05}, 0, 0, 1},
	// LD HL,9002h; BIT 3,(HL), JR Z: while bit 3 is clear (01 too); then 0 again
	{"BIT 3,(HL)", {IDLE_START, 0x21, 0x02, 0x90, 0xcb, 0x5e, 0x28, 0xfc, 0x36, 0x00, 0x14, 0x18, 0xf7}, 9, 0, 0x9002,
	 {0x00, 0x01, 0x08, 0x00, 0x00, 0x09}, 0, 0, 1},
	// LD A,(9003h), CP 5, JR NZ: until it's 5; then 1 again
	{"CP n", {IDLE_START, 0x3a, 0x03, 0x90, 0xfe, 0x05, 0x20, 0xf9, 0x3e, 0x01, 0x32, 0x03, 0x90, 0x14, 0x18, 0xf1}, 6, 0, 0x9003,
	 {0x01, 0x02, 0x05, 0x01, 0x01, 0x05}, 0, 0, 1},
	// none taken: the byte through the handler, the IRQ line held with
	// interrupts off, CPU 1's wait states (its turns longer than the loop's)
	// LD DE,9004h; LD A,(DE), AND A, JR NZ: while it's set; then 5 again, B counted
	{"LD A,(DE)", {IDLE_START, 0x11, 0x04, 0x90, 0x1a, 0xa7, 0x20, 0xfc, 0x3e, 0x05, 0x12, 0x04, 0x18, 0xf6}, 9, 0, 0x9004,
	 {0x00, 0x05, 0x00, 0x00, 0x03, 0x00}, 0, 0, 1},
	// LD A,(9005h), DEC A, JR Z: while it's 1; then 1 again
	{"DEC A after", {IDLE_START, 0x3a, 0x05, 0x90, 0x3d, 0x28, 0xfa, 0x3e, 0x01, 0x32, 0x05, 0x90, 0x04, 0x18, 0xf2}, 6, 0, 0x9005,
	 {0x01, 0x02, 0x01, 0x00, 0x01, 0x03}, 0, 0, 1},
	{"LD SP,nn, JR", {IDLE_START, 0x31, 0x00, 0xf0, 0x18, 0xfb}, 6, 0, 0, {0}, 0, 0, 1},
	{"LD SP,nn, JP", {IDLE_START, 0x31, 0x00, 0xf0, 0xc3, 0x06, 0x00}, 6, 0, 0, {0}, 0, 0, 1},
	// LD HL,0080h; LD DE,9000h; LD BC,16; LDIR; then (0080h) counted, and again
	{"LDIR", {IDLE_START, 0x21, 0x80, 0x00, 0x11, 0x00, 0x90, 0x01, 0x10, 0x00, 0xed, 0xb0, 0x3c, 0x32, 0x80, 0x00, 0x18, 0xef}, 15,
	 0, 0, {0}, 0, 0, 1},
	{"LDDR", {IDLE_START, 0x21, 0x8f, 0x00, 0x11, 0x0f, 0x90, 0x01, 0x10, 0x00, 0xed, 0xb8, 0x3c, 0x32, 0x8f, 0x00, 0x18, 0xef}, 15,
	 0, 0, {0}, 0, 0, 1},
	// to 7FF8h-8007h: 8000h is the handler's (Z80_WR_PAGED), so each pass is taken up to it
	{"LDIR to a handler", {IDLE_START, 0x21, 0x80, 0x00, 0x11, 0xf8, 0x7f, 0x01, 0x10, 0x00, 0xed, 0xb0, 0x3c, 0x32, 0x80, 0x00, 0x18,
	 0xef}, 15, 0, 0, {0}, 0, 0, 1},
	{"LDIR from the handler's page", {IDLE_START, 0x21, 0x00, 0x90, 0x11, 0x00, 0xa0, 0x01, 0x10, 0x00, 0xed, 0xb0, 0x18, 0xf3}, 15, 0, 0,
	 {0}, 0, 1, 0},
	{"LDIR on CPU 1", {IDLE_START, 0x21, 0x80, 0x00, 0x11, 0x00, 0x90, 0x01, 0x10, 0x00, 0xed, 0xb0, 0x3c, 0x32, 0x80, 0x00, 0x18, 0xef},
	 15, 1, 0, {0}, 0, 0, 0},
	{"the handler's byte", {IDLE_START, 0x3a, 0x00, 0x90, 0xa7, 0x28, 0xfa, 0x18, 0xfe}, 6, 0, 0, {0}, 0, 1, 0},
	{"IRQ held, DI", {0x31, 0x00, 0xf0, 0xed, 0x56, 0xf3, 0x00, 0x00, 0x00, 0x18, 0xfb}, 6, 0, 0, {0}, 1, 0, 0},
	{"CPU 1's wait states", {IDLE_START, 0x00, 0x00, 0x00, 0x18, 0xfb}, 6, 1, 0, {0}, 0, 0, 0},
};

typedef struct {
	z80_regs_t r;
	uint64_t total;
	uint8_t data[0x20];                 // 9000-901F
} idle_snap_t;
#define IDLE_SLICES 700
static idle_snap_t idle_snaps[IDLE_SLICES];

static void idle_setup(const idle_prog_t *p) {
	static const uint8_t isr[] = {0xf5, 0x3a, 0x10, 0x90, 0x3c, 0x32, 0x10, 0x90, 0xf1, 0xfb, 0xed, 0x4d};  // PUSH AF; (9010h)++; POP AF; EI; RETI
	setup();
	uint8_t *m = mem[p->cpu];
	memset(m, 0, 0x100);
	memcpy(m, p->code, sizeof p->code);
	memcpy(m + 0x38, isr, sizeof isr);
	m[0x66] = 0xed, m[0x67] = 0x45;     // RETN
	m[0x9001] = 0x05;
	if (p->null_page) z80_rd_page[p->cpu][0x90] = NULL;
	if (p->irq_held) z80_set_irq(p->cpu, 1);
	idle_top[p->cpu] = p->top;
	z80_wait_loop_at(m + p->top, 16, p->top, &idle_w[p->cpu]);
	idle_armed = 1;
	idle_bare = 0;
	idle_calls = idle_taken = idle_skips = 0;
}

// slice i's events, the same in both runs, then its cycles: 1 to 40, 50
// to 450 or 1 to 3000
static int idle_slice(const idle_prog_t *p, int i, uint32_t *seed) {
	if (p->poke_at && i % 23 == 5) mem[p->cpu][p->poke_at] = p->pokes[(i / 23) % 6];
	if (!p->irq_held && i % 61 == 30) z80_set_irq(p->cpu, 1);      // (let go at the acknowledge)
	if (i == 400) z80_set_nmi(p->cpu, 1);
	if (i == 401) z80_set_nmi(p->cpu, 0);
	*seed = *seed * 1103515245u + 12345u;
	const unsigned v = *seed >> 16;
	return v % 4 == 0 ? 1 + (int)(v >> 2) % 3000 : v % 4 == 1 ? 50 + (int)(v >> 2) % 400 : 1 + (int)(v >> 2) % 40;
}

static void idle_snap(const idle_prog_t *p, idle_snap_t *s) {
	memset(s, 0, sizeof *s);
	z80_regs(p->cpu, &s->r);
	s->total = z80_total(p->cpu);
	memcpy(s->data, mem[p->cpu] + 0x9000, sizeof s->data);
}

static void test_idle(void) {
	test_wait_loop();
	for (int n = 0; n < (int)(sizeof idle_progs / sizeof idle_progs[0]); n++) {
		const idle_prog_t *p = &idle_progs[n];
		// turn by turn (the hook called, nothing taken)
		uint32_t seed = 1;
		idle_setup(p);
		CHECK(idle_w[p->cpu].turn, "%s: z80_wait_loop doesn't know it", p->name);
		idle_on = 0;
		for (int i = 0; i < IDLE_SLICES; i++) {
			z80_run(p->cpu, idle_slice(p, i, &seed));
			idle_snap(p, &idle_snaps[i]);
		}
		const int calls = idle_calls;
		// with the turns taken: each slice ends the same
		seed = 1;
		idle_setup(p);
		idle_on = 1;
		int bad = 0;
		for (int i = 0; i < IDLE_SLICES && bad < 3; i++) {
			z80_run(p->cpu, idle_slice(p, i, &seed));
			idle_snap_t s;
			idle_snap(p, &s);
			const idle_snap_t *w = &idle_snaps[i];
			if (memcmp(&s.r, &w->r, sizeof s.r) || s.total != w->total || memcmp(s.data, w->data, sizeof s.data)) {
				bad++;
				CHECK(0, "%s, slice %d: PC %04X / %04X AF %04X / %04X BC %04X / %04X DE %04X / %04X HL %04X / %04X R %02X / %02X "
				      "WZ %04X / %04X, %llu / %llu cycles, [9000] %02X / %02X, [9010] %02X / %02X", p->name, i, s.r.pc, w->r.pc,
				      s.r.af, w->r.af, s.r.bc, w->r.bc, s.r.de, w->r.de, s.r.hl, w->r.hl, s.r.r, w->r.r, s.r.wz, w->r.wz,
				      (unsigned long long)s.total, (unsigned long long)w->total, s.data[0], w->data[0], s.data[0x10], w->data[0x10]);
			}
		}
		CHECK(calls > 0 && idle_calls > 0, "%s: %d / %d calls", p->name, calls, idle_calls);
		CHECK(p->want_skips ? idle_skips >= 20 && idle_taken > idle_skips : idle_taken == 0, "%s: %d turns taken in %d skips", p->name,
		      idle_taken, idle_skips);
		CHECK(idle_snaps[IDLE_SLICES - 1].data[0x10] > 0 || p->irq_held, "%s: no interrupts", p->name);
	}

	// z80_idle_skip alone, at JR $ (a turn 12 cycles, 1 fetch), no lap:
	// the turns the slice has room for, 1 to 12 cycles left, at most max;
	// R's 7 bits counted from 7Eh, past 7Fh, its bit 7 kept. Each slice
	// ends as without it. (From the second time at the JR: the first turn
	// sets WZ, so before it the turns don't leave the registers as they
	// found them.)
	static const idle_prog_t bare = {"bare", {0x31, 0x00, 0xf0, 0x3e, 0xfe, 0xed, 0x4f, 0x18, 0xfe}, 7};  // LD SP; LD A,FEh; LD R,A; JR $
	static const int bare_slices[] = {26, 1000, 1000, 1000, 1000};
	static const int bare_max[] = {1 << 30, 1 << 30, 5, 5, 1 << 30};
	z80_regs_t want[5], r;
	idle_setup(&bare);
	idle_on = 0;
	for (int i = 0; i < 5; i++) {
		if (i == 4) z80_set_irq(0, 1);  // (interrupts off: never taken, but nothing skipped)
		z80_run(0, bare_slices[i]);
		z80_regs(0, &want[i]);
	}
	idle_setup(&bare);
	idle_on = 1;
	idle_bare = 1;
	idle_bare_turn = 12, idle_bare_r = 1;
	for (int i = 0; i < 5; i++) {
		if (i == 4) z80_set_irq(0, 1);
		idle_bare_max = bare_max[i];
		idle_taken = idle_skips = idle_most = 0;
		idle_bare_left = -1;
		z80_run(0, bare_slices[i]);
		z80_regs(0, &r);
		CHECK(!memcmp(&r, &want[i], sizeof r), "z80_idle_skip, slice %d: PC %04X / %04X R %02X / %02X WZ %04X / %04X", i, r.pc, want[i].pc,
		      r.r, want[i].r, r.wz, want[i].wz);
		if (i == 1)
			CHECK(idle_skips == 1 && idle_taken >= 80 && idle_bare_left >= 1 && idle_bare_left <= 12 && (r.r & 0x80) && r.r != 0xfe,
			      "z80_idle_skip: %d turns in %d skips, %d cycles left, R %02X", idle_taken, idle_skips, idle_bare_left, r.r);
		if (i == 2)
			CHECK(idle_skips > 1 && idle_most == 5, "z80_idle_skip, max 5: %d turns in %d skips, at most %d", idle_taken, idle_skips,
			      idle_most);
		if (i == 4) CHECK(idle_taken == 0, "z80_idle_skip with the IRQ line held: %d turns", idle_taken);
	}
	CHECK(z80_total(0) == 26 + 4000, "z80_idle_skip: %llu cycles", (unsigned long long)z80_total(0));
	idle_armed = 0;
}
#endif

int main(void) {
	// CPU 0: the handlers, an interrupt and an NMI
	setup();
	abort_on_out = 1;
	int ran = z80_run(0, 1000);
	CHECK(ran == 72, "the OUT's abort: ran %d, want 72 (to the OUT's end)", ran);
	CHECK(done_at_out == 68, "z80_done in the OUT's handler: %d, want 68", done_at_out);
	abort_on_out = 0;
	ran = z80_run(0, 138 - 72);         // to the NOP's end
	CHECK(ran == 66, "ran %d, want 66", ran);
	CHECK(z80_total(0) == 138, "total %llu, want 138", (unsigned long long)z80_total(0));
	z80_set_irq(0, 1);
	ran = z80_run(0, 169 + 12 - 138);   // the interrupt, INC A, RETI, one JR
	z80_set_nmi(0, 1);
	ran = z80_run(0, 40);               // the NMI, RETN, JRs
	z80_set_nmi(0, 0);
	static const step_t want0[] = {
		{0x0000, 0}, {0x0003, 10}, {0x0005, 17}, {0x0007, 24}, {0x0008, 28}, {0x000b, 38}, {0x000c, 45},
		{0x000e, 61}, {0x0010, 72}, {0x0012, 79}, {0x0013, 83}, {0x0012, 95}, {0x0013, 99}, {0x0012, 111},
		{0x0013, 115}, {0x0015, 122}, {0x0017, 130}, {0x0018, 134},
		{0x0038, 151}, {0x0039, 155}, {0x0019, 169},            // IM 1: 13 cycles; INC A; RETI
		{0x0066, 192}, {0x001b - 2, 206},                       // NMI after the JR at 169..181: 11 cycles; RETN
	};
	check_steps(0, want0, (int)(sizeof want0 / sizeof want0[0]), "CPU 0");
	CHECK(nirq_log == 2 && irq_log[0] == 1 && irq_log[1] == 2, "the acknowledge: IRQACK then the vector (%d calls)", nirq_log);
	CHECK(wr_hooked == 1 && mem[0][0x8000] == 0x46, "Z80_WR_PAGED: %d writes to the handler, [8000] %02X", wr_hooked, mem[0][0x8000]);
	z80_regs_t r;
	z80_regs(0, &r);
	CHECK(r.af >> 8 == 0x5b && r.bc == 0x3400 && r.hl == 0x8000 && r.sp == 0xf000 && r.im == 1 && r.iff1 == 0,
	      "CPU 0's registers: AF %04X BC %04X HL %04X SP %04X IM %d IFF1 %d", r.af, r.bc, r.hl, r.sp, r.im, r.iff1);

	// CPU 0's OUT resets CPU 1 (part way through its program) while CPU 0 runs
	setup();
	z80_run(1, 40);
	reset_on_out = 1;
	ran = z80_run(0, 138);
	CHECK(ran == 138, "CPU 0 resetting CPU 1: ran %d, want 138", ran);
	check_steps(0, want0, 18, "CPU 0, resetting CPU 1");
	z80_regs(0, &r);
	CHECK(r.af >> 8 == 0x5a && r.bc == 0x3400 && r.hl == 0x8000 && r.sp == 0xf000 && r.im == 1 && r.iff1 == 1,
	      "CPU 0 after resetting CPU 1: AF %04X BC %04X HL %04X SP %04X IM %d IFF1 %d", r.af, r.bc, r.hl, r.sp, r.im, r.iff1);
	z80_regs(1, &r);
	CHECK(r.pc == 0 && z80_total(1) == 0, "CPU 1 reset by CPU 0: PC %04X, total %llu", r.pc, (unsigned long long)z80_total(1));
	nsteps[1] = 0;
	z80_run(1, 90);
	check_steps(1, want1, (int)(sizeof want1 / sizeof want1[0]), "CPU 1 after its reset");

	// CPU 1: wait states, in one long slice
	setup();
	ran = z80_run(1, 90);
	check_steps(1, want1, (int)(sizeof want1 / sizeof want1[0]), "CPU 1, one slice");
	z80_regs(1, &r);
	CHECK(r.af >> 8 == 0x82 && r.hl == 0x8000 && r.ix == 0x1234 && mem[1][0x8000] == 0x41,
	      "CPU 1's registers: AF %04X HL %04X IX %04X [8000] %02X", r.af, r.hl, r.ix, mem[1][0x8000]);
	const uint16_t af_long = r.af;
	const uint64_t total_long = z80_total(1);
	const int fetches_long = fetches[1];

	// the same in slices of 1 to 5 cycles, swapped with CPU 0 at each
	setup();
	uint64_t want_total = total_long;
	for (int k = 0; z80_total(1) < want_total; k++) {
		int n = 1 + k % 5;
		if (z80_total(1) + (uint64_t)n > want_total) n = (int)(want_total - z80_total(1));
		z80_run(1, n);
		z80_run(0, 3);
	}
	check_steps(1, want1, (int)(sizeof want1 / sizeof want1[0]), "CPU 1, slices of 1-5");
	z80_regs(1, &r);
	CHECK(r.af == af_long && r.ix == 0x1234 && mem[1][0x8000] == 0x41, "CPU 1 in slices: AF %04X (want %04X) IX %04X", r.af,
	      af_long, r.ix);
	CHECK(z80_total(1) == total_long, "CPU 1 in slices: total %llu, want %llu", (unsigned long long)z80_total(1),
	      (unsigned long long)total_long);
	CHECK(fetches[1] == fetches_long, "CPU 1 in slices: %d opcode fetches, want %d", fetches[1], fetches_long);

#ifdef Z80_TEST_REFRESH
	test_refresh();
#endif
#ifdef Z80_TEST_IDLE
	test_idle();
#endif
	if (fails) {
		printf("lib/z80: %d failed\n", fails);
		return 1;
	}
	printf("lib/z80: ok\n");
	return 0;
}
