# lib/m6809: the Motorola 6809

MAME 0.288's 6809 in C, built for the cart: the same instructions
(the undocumented ones too), flags, cycle counts, bus cycles, interrupt
entry, SYNC and CWAI, with MAME's timeslice behaviour. A board built on it
can be checked against MAME instruction by instruction. It is a template
for the plugin's .c file to include, so the CPU's memory map is inlined
into its run loop. A board can have several (Star Wars has two, its main
CPU and its sound CPU).

## Where it came from

MAME's `src/devices/cpu/m6809` (`m6809.cpp`, `m6809.h`, `m6809inl.h`,
`base6x09.lst`, `m6809.lst`; copyright-holders Nathan Woods, BSD-3-Clause),
by way of the Robotron and Star Wars plugins' `m6809_core.h` (the same
file in both). It moved here with these fixes, all from MAME's source:

- CWAI: 16 cycles, then 4 for the vector when an interrupt comes (was
  20, then the entry's 19 or 10)
- SYNC: 2 cycles, the wait, then 1 (was 4 at once)
- EXG: MAME's order and its 8/16-bit mixing; a 16-bit register read as
  8 bits gives $FF and its low byte
- SEX keeps V
- the undocumented opcodes ($01 NEG, $02 XNC, $0B XDEC, $3E XRES, $4E and
  $5E XCLR, the free-run $14 $15 $CD, $10 $3E XSWI2, $11 $3E XFIRQ, the
  odd page 2 and 3 stores and adds) and the undefined indexed modes
- SWI2 and SWI3's dummy bus cycles; an unknown page 2 or 3 opcode falls
  back to page 1 as MAME's does
- NMI is taken only once S has been loaded since reset (LDS, LEAS or TFR
  to S, as MAME counts it)

The Robotron and Star Wars ROMs never run any of these, so those plugins
come out the same (below).

## Using it

```c
#include "m6809/m6809.h"

static m6809_t cpu;

#define M6809_NAME(x)   maincpu_##x       // maincpu_run, maincpu_reset, maincpu_step
#define M6809_RD(a)     main_rd(a)        // a byte read (a is a uint16_t)
#define M6809_WR(a, v)  main_wr(a, v)     // a byte write
#include "m6809/m6809.c"

m6809_init(&cpu);                         // power on
maincpu_reset(&cpu);                      // the RESET pin: PC from $FFFE
int ran = maincpu_run(&cpu, 1000);        // a timeslice: the cycles it ran
m6809_set_irq(&cpu, 1);                   // the lines: 1 asserted, 0 clear
```

`m6809.h` has the API and `m6809.c`'s top comment has every macro. The
state is a pointer (`m6809_t *`). Each copy of the template gets its own
`M6809_NAME`. The macros see the CPU as `c`, so CPUs wired alike can share
one copy through `c->user`.

| call | what it does (MAME's execute_run semantics) |
|---|---|
| `<name>_run(c, n)` | a timeslice of n cycles; returns the cycles run (more if the last instruction overran, fewer if aborted) |
| `m6809_abort(c)` | ends the running timeslice after this instruction (abort_timeslice) |
| `m6809_adjust_icount(c, d)` | adds d to the cycles left (negative: wait states) |
| `m6809_done(c)` | the cycles run so far in this timeslice |
| `m6809_now(c)`, `m6809_total(c)` | the cycles since power on, to the start of this instruction |
| `m6809_set_irq`, `_set_firq`, `_set_nmi` | the lines; a rise during a run ends that run, so the next instruction sees it |
| `<name>_reset(c)`, `<name>_step(c)` | the RESET pin; one instruction inside the running timeslice |
| `m6809_write_cycles(c)` | in a write handler: the cycles from the instruction's start to the write's end (below) |
| `m6809_idle_skip(c, turn)` | a wait loop's whole turns taken at once (below) |
| `m6809_wait_loop(p, &w)` | is there a wait loop at these ROM bytes, and how long is its turn (below) |

These are the calls `lib/sched` expects of a CPU: `SCHED_RUN(d, n)` is
`maincpu_run(&cpu, n)`, `SCHED_ABORT(d)` is `m6809_abort(&cpu)` and
`SCHED_DONE(d)` is `m6809_done(&cpu)`. For a HOLD_LINE, define
`M6809_IACK(line)` to call `sched_irq_ack`. MAME clocks a 6809E (MC6809E)
at its clock and an MC6809 at a quarter of it, rounded up.

Optional macros: `M6809_FETCH` and `M6809_FETCH_BASE` (opcodes from a
page pointer, worked out once an instruction), `M6809_SLOW_STEP` (an
instruction on a slow page goes to another copy built with the full bus,
such as Star Wars' slapstic), `M6809_DUMMY` and `M6809_DUMMY_VMA` (the
dummy bus cycles, for a bus that watches them), `M6809_IACK`,
`M6809_TRACE`, `M6809_IDLE`, `M6809_RESET_IN_RUN`, `M6809_WRITE_CYCLES`
and `M6809_HOT` (a RAM section for the run loop). Each one is off unless
it is defined, and a copy without them builds the same code as before.

How it differs from MAME: an instruction always runs whole. MAME can stop
a 6809 partway through one at the end of a timeslice. Here the overrun
counts into the next slice, which comes to the same cycle counts.

## Reset

MAME's reset only puts the CPU's state machine at INTERRUPT_VECTOR. The
CPU's next timeslice spends its first 4 cycles there: a dummy cycle at
$FFFF, $FFFE, $FFFF, then another dummy cycle. A slice may end between
them. By default `<name>_reset` reads the vector at once and adds the 4
cycles to `m6809_now`, outside any run. A scheduler then never sees them,
and the CPU starts 4 cycles early against MAME's.

Define `M6809_RESET_IN_RUN` to do it MAME's way. Reset sets `c->rvec` to
4, and the next runs take the 4 cycles first, one bus cycle each, through
`M6809_RD` and `M6809_DUMMY`. `m6809_done` counts them, so `SCHED_DONE`
needs nothing more. Boards with two CPUs that both start at reset (Mappy,
Rolling Thunder) need this to stay in step with MAME. Mappy did it by hand
with a "debt" in front of `SCHED_RUN`. This replaces that.

## Write timing

MAME's 6809 counts each bus cycle as it makes it. A handler's machine
time in MAME is the end of the write's own cycle. Here an instruction is
charged when it ends, so `sched_now()` in a handler is the instruction's
start. A handler that keeps time (a sound chip's register, a latch that
another CPU reads) adds `m6809_write_cycles(c)` cycles to it:

```c
static inline sched_time_t write_delay(void) {
    return sched_executing() < 0 ? 0 : (sched_time_t)m6809_write_cycles(&cpu) * CYCLE;
}
```

`c->wofs` holds the write's cycle in the instruction, 0 for the first,
and `m6809_write_cycles` is `wofs + 1`. STA and STB always set it. With
`M6809_WRITE_CYCLES` every write does, with these cycles from MAME's
microcode (`base6x09.lst`, `m6809.lst`). n is the instruction's cycles,
the indexed mode's extra cycles included, and every address cycle comes
before the writes.

| instruction | its writes, at cycle |
|---|---|
| STA, STB | the last, n-1 (always set) |
| STD, STX, STU, STY, STS | the last two: n-2 the high byte, n-1 the low |
| NEG, COM, LSR, ROR, ASR, ASL, ROL, DEC, INC, CLR on memory, the undocumented ones among them too (TST writes nothing) | the last, n-1 |
| the undocumented stores immediate ($8F, $CF, $10 $8F, $10 $CF) | the last, n-1 |
| BSR (7), LBSR (9), JSR | the last two: n-2 PC low, n-1 PC high |
| PSHS, PSHU (5 and a cycle a byte) | from 5, a byte a cycle |
| SWI (19), XRES $3E (19) | 3 to 14 |
| SWI2, SWI3, XSWI2, XFIRQ (20) | 4 to 15 |
| CWAI (16) | 4 to 15 |
| IRQ and NMI entry (19) | 3 to 14 |
| FIRQ entry (10) | 3 to 5 |

A push writes in this order, each 16-bit register low byte first: PC,
U or S, Y, X, DP, B, A, CC (a PSHS or PSHU only the ones its byte names).
An interrupt in CWAI's wait stacks nothing more, so it writes nothing.
The test checks every row against the bus: with every dummy cycle
counted (`M6809_DUMMY`), each write's `wofs` is the number of bus cycles
before it in the instruction, and each instruction's cycles are its bus
cycles.

## Wait loops

A 6809 game often spends most of its time in a loop like `LDA $1382` /
`BEQ` back, until an interrupt sets the byte. Running it turn by turn
costs the cart time and changes nothing. `M6809_IDLE(c, pc)` is called
before each instruction with its address. At the loop's first
instruction, while the loop will go round, it can call
`m6809_idle_skip(c, turn)`. That takes the whole turns the slice still
has room for off its cycles, leaving 1 to `turn` cycles, and the loop runs
on from there. The slice ends at the same cycle, with the same registers
and memory, as when every turn runs.

The safety rule: inside a CPU's timeslice nothing else runs. MAME's
scheduler runs one CPU at a time, and its timers and interrupts come
between slices. So skip only when nothing inside this CPU's own slice can
change the byte, and when reading it changes nothing (RAM, not a port that
counts reads or a latch that clears). Check the ROM holds the loop before
turning it on, so a different ROM set falls back to running it.

`m6809_wait_loop(p, &w)` reads the ROM's bytes at the loop and returns
one turn's cycles, or 0 when they aren't a loop it knows:

| loop | turn |
|---|---|
| LDA or LDB direct, BEQ or BNE back | 7 |
| TST direct, BEQ or BNE back | 9 |
| LDA or LDB extended, BEQ or BNE back | 8 |
| TST extended, BEQ or BNE back | 10 |
| BRA to itself | 3 |

`m6809_wait_addr(&w, c)` is the byte's address (DP for a direct one) and
`m6809_wait_holds(&w, v)` says whether the loop goes round with the byte
at v. Mappy's main CPU, for example:

```c
static m6809_wait_t main_wait;            // m6809_wait_loop(rom_main + 0x21, &main_wait) at start

#define M6809_IDLE(c, pc) do { \
        if ((pc) == 0xA021 && main_wait.turn && m6809_wait_holds(&main_wait, mp_mem[0x1382])) \
            m6809_idle_skip(c, main_wait.turn); \
    } while (0)
#define M6809_NAME(x) mainc_##x
#include "m6809/m6809.c"                  // (M6809_IDLE is undefined after it: each copy has its own)
```

`M6809_IDLE` is separate from `M6809_TRACE`, so a trace and the skip can
both be on. A trace that must see every instruction just leaves
`M6809_IDLE` out.

## What it costs on the cart

About 24 KB of Thumb code a copy at -O2 (`arm-none-eabi-gcc
-mcpu=cortex-m33 -mthumb -O2`), the same as the plugins' old core. Robotron
built on this core and lib/m6800 takes 10.4 ms of each 16.77 ms list at
150 MHz on average (test/rb/armcount.sh over 300 lists: Unicorn, the
plugin's own flags, the whole board). Its old cores took 11.6 ms.

## How it was proven

The smoke test, hand-assembled instructions with no ROM, checks
registers, flags, cycles, interrupts, SYNC, CWAI and timeslices. A second
copy built with `M6809_RESET_IN_RUN`, `M6809_WRITE_CYCLES`, `M6809_IDLE`
and `M6809_DUMMY` checks the reset's bus cycles, every write's cycle
against the bus, the wait loops `m6809_wait_loop` knows, and that slices
of 1 to 80 cycles end the same with the skip as without it:

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers \
    -I lib -o /tmp/m6809-test lib/m6809/test.c && /tmp/m6809-test
```

The Robotron plugin built against this folder (its `m6809.h` and
`m6809_core.h` gone, `-I` to the kit's `lib`) matches MAME 0.288 on its own
tests (`RB_ROMS` is the robotron.zip; MAME runs headless):

```sh
test/rb/compare.sh        # the RAM, palette and CMOS at every frame, 7200 frames
test/rb/trace.sh          # every main CPU instruction's registers and cycle count, 3 s
```

It also comes out byte for byte the same as the plugin's own core over
those 7200 frames.
