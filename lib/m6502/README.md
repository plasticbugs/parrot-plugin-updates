# lib/m6502: the NMOS 6502

MAME 0.288's 6502 in C, built for the cart: the same instructions
(the undocumented ones too, unless left out), decimal mode, flags, bus
cycles with the dummy ones, interrupt entry, and MAME's timeslices. Like
MAME's, it stops inside an instruction, after the bus cycle where the
timeslice runs out, and carries on there next time. So a board built on
it can be checked against MAME instruction by instruction and cycle by
cycle. It is a template the plugin's .c file includes, so the memory map
is inlined into its run loop. A board can have several.

The 65C02 and the other variants MAME derives from the 6502 (the 6510's
port, the 2A03's missing decimal mode) aren't here.

## Where it came from

MAME's `src/devices/cpu/m6502` (`m6502.cpp`, `m6502.h`, `om6502.lst`,
`dm6502.lst`; copyright-holders Olivier Galibert, BSD-3-Clause). MAME
describes each instruction as a list of steps and builds its core from
the lists with `m6502make.py`. `m6502gen.py` does the same in C: each
step with a read or a write is a bus cycle, with a label after it, and a
stopped instruction carries on from there. It made `m6502_ops.h` from the
lists of MAME 0.288 (their sha256 are in its docstring):

```sh
MAME_SRC=... tools/mame-src.sh get src/devices/cpu/m6502/
python3 lib/m6502/m6502gen.py $MAME_SRC/src/devices/cpu/m6502/om6502.lst \
    $MAME_SRC/src/devices/cpu/m6502/dm6502.lst lib/m6502/m6502_ops.h
```

## MAME's ways, which a board has to keep to match it

- An interrupt is looked at in the cycle an opcode is read, after the
  read. Taken, the opcode is dropped and BRK's steps run instead. CLI,
  SEI and PLP change I after that look, so the old I decides for one
  more instruction.
- NMI acts on the line's rising edge, but not on the very cycle RESET is
  let go. IRQ is a level.
- Every cycle is a bus cycle. The dummy reads of indexed and
  read-modify-write instructions and of the stack go to the bus
  (`M6502_DUMMY`), as MAME's do. A dummy read of a POKEY or a watchdog
  has side effects, so define `M6502_DUMMY(a)` as `((void)0)` only where
  no dummy read can reach I/O.
- `m6502_total(c)` is MAME's `total_cycles()`, counted from the last
  reset. A board that reads a clock bit from it (Asteroids' 3 kHz bit is
  `total_cycles() & 0x100`) has to use it, not its own count.
- A set_input_line from another device lands between timeslices
  (`lib/sched`'s `sched_set_input`). One from a handler while the CPU
  runs ends the run after the bus cycle going on.

## Using it

```c
#include "m6502/m6502.h"

static m6502_t cpu;

#define M6502_RD(a)     main_rd(a)        // a byte read (a is a uint16_t)
#define M6502_WR(a, v)  main_wr(a, v)     // a byte write
#define M6502_NO_UNDOC  1                 // optional: without the undocumented opcodes
#include "m6502/m6502.c"                  // m6502_run(), m6502_reset()

m6502_init(&cpu);                         // power on: A 0, X $80, Y 0, P $36, S $100, then the reset
int ran = m6502_run(&cpu, 500);           // a timeslice: the cycles it ran
m6502_set_nmi(&cpu, 1);                   // the lines: 1 asserted, 0 clear
```

`m6502.h` has the API and `m6502.c`'s top comment has every macro:
`M6502_RD_ARG` and `M6502_RD_SYNC` for operand and opcode reads,
`M6502_DUMMY`, `M6502_IACK`, `M6502_SYNC_W`, `M6502_TRACE`, `M6502_IDLE`
and `M6502_HOT`. The macros see the CPU as `c`, so CPUs wired alike can
share one copy through `c->user`. For two wired differently, include it
twice, each after its own macros and `#define M6502_NAME(x) snd6502_##x`.

| call | what it does (MAME's execute_run semantics) |
|---|---|
| `<name>_run(c, n)` | a timeslice of n cycles; returns the cycles run |
| `m6502_abort(c)` | ends the running timeslice after this bus cycle (abort_timeslice) |
| `m6502_adjust_icount(c, d)` | adds d to the cycles left |
| `m6502_done(c)` | the cycles run so far in this timeslice |
| `m6502_now(c)`, `m6502_total(c)` | cycles since power on, and since the last reset, to the bus cycle going on |
| `m6502_set_irq`, `_nmi`, `_so` | the lines; a rise during a run ends that run |
| `<name>_reset(c)` | the RESET pin; its own bus cycles run at the start of the next run |

These are the calls `lib/sched` expects of a CPU: `SCHED_RUN(d, n)` is
`m6502_run(&cpu, n)`, `SCHED_ABORT(d)` is `m6502_abort(&cpu)` and
`SCHED_DONE(d)` is `m6502_done(&cpu)`, with `sched_cpu(d, hz, 1, 1)`: a
6502 runs at its clock. `sched_line(d, line, ...)` with a setter that
calls `m6502_set_nmi` or `m6502_set_irq` gives it MAME's input lines.

## Wait loops

A game that waits for an interrupt or a chip in a loop spends much of
its time there. `m6502_wait_loop()` finds such a loop from its bytes, and
`m6502_idle_skip()`, called from `M6502_IDLE` at the loop's first
instruction, runs all but the last turn or two the timeslice allows at
once. The CPU stops on the same bus cycle as running every turn. It knows
two kinds:

- `LDA`, `LDX`, `LDY` or `BIT` (zero page or absolute), then a branch back
  to it: a turn is 6 or 7 cycles
- `LSR` or `ASL` of a byte that an interrupt sets (zero page or absolute),
  then a branch back: 8 or 9 cycles, and only while the byte is 0

`m6502_wait_taken(w, c, v)`, with v the byte the loop reads, says whether
the next turn goes round the same way: the register and flags already as
a turn leaves them, and no interrupt about to be taken. Skip only then.
The byte has to read without side effects and keep its value inside a
timeslice: RAM, ROM, or a port that only a timer changes. A clock bit the
CPU's own cycles move (Asteroids' 3 kHz bit) can't be skipped this way.

```c
static m6502_wait_t wl;
static int wl_turn;                       // wl_turn = m6502_wait_loop(&rom[0x601C], 0x601C, &wl) at power on
#define M6502_IDLE(c) do { if ((c)->npc == 0x601C && m6502_wait_taken(&wl, c, ram[0x75])) \
                               m6502_idle_skip(c, wl_turn); } while (0)
```

Find the loops by counting instructions by PC over a run on the Mac.
Asteroids Deluxe spends a third of its instructions in two of them:
`BIT $2002; BMI` at $6014 (the DVG's done bit, which only its halt timer
changes) and `LSR $75; BCC` at $601C (waiting for the NMI).
`proof/astdelux.c` skips both with `-idle`. Leave the skip out of a trace
build, since the turns it skips aren't traced.

## The undocumented opcodes

By default every opcode runs as MAME runs it. With `M6502_NO_UNDOC` set
to 1, the 105 the 6502 doesn't document are left out, which takes a
third off the code. One met anyway calls `M6502_UNDOC(c)` (`c->npc` its
address, `c->ir` the opcode) and runs as a 2-cycle NOP, which isn't what
MAME does. Count them over a long run on the Mac before leaving them
out: Asteroids Deluxe runs none in 6,000 frames.

## What it costs on the cart

58 KB of Thumb code a copy at `-O2` (`arm-none-eabi-gcc
-mcpu=cortex-m33 -mthumb`) and 62 KB at `-O3`, or 36 KB and 39 KB with
`M6502_NO_UNDOC`. The core keeps one switch for all of an instruction's
bus cycles, so it is bigger than lib/m6800.

Asteroids Deluxe's 1.512 MHz 6502 costs 4.5 ms of each 16.77 ms list at
150 MHz on average while the game plays, with its two wait loops skipped
and its ROM and zero page read inline (`proof/bench.c`, through
`tools/armcount`): about 26 M33 cycles for each of the 25,500 6502
cycles in a list's time.

## How it was proven

The smoke test, hand-assembled instructions with no ROM, checks every
documented opcode's cycles against the 6502's table (with page crossings
and branches), decimal mode, interrupt entry and its timing, that a
program cut into timeslices of every size runs the same bus cycles as in
one, the wait-loop skip with and without an NMI coming in, and the build
without the undocumented opcodes:

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers \
    -I lib -o /tmp/m6502-test lib/m6502/test.c && /tmp/m6502-test
```

`proof/` is Asteroids Deluxe (MAME's `astdelux`, rev 3) on this core,
lib/sched, lib/pokey, lib/avgdvg and lib/discrete, for the Mac. It has
every timer of MAME's machine that ends a timeslice (the NMI, the
watchdog, the screen's VBLANK and scanline 0, the sound manager's 50 Hz
update, the DVG's two, the POKEY's synchronizes), so the POKEY is where
MAME's is when the game reads RANDOM. `prove.sh` runs it beside MAME,
headless:

```sh
MAME_SRC=... tools/mame-src.sh get 'src/devices/video/avgdvg*'
MAME_SRC=... lib/m6502/proof/prove.sh astdelux.zip 6000
```

1. MAME's debugger traces every instruction (A, X, Y, P, S and
   `totalcycles`) and marks each frame's end, through a FIFO, and the
   board compares as the lines come. It runs MAME's own `avgdvg.cpp`
   beside lib/avgdvg too (`-mamevg`).
2. The frames' RAM, vector RAM and registers, every write to the POKEY,
   the DVG, the EAROM and the sound latches with its time
   (`tools/mame-compare/compare.py --strict`), the POKEY's samples and
   the discrete sound's, sample for sample (`sound.lua` hooks MAME's
   streams). Then the same again with the wait loops skipped (`-idle`).
3. The cart's samples, from the board built as the cart has it (the
   discrete graph in floats), against MAME's two streams mixed and
   against MAME's `-wavwrite`, through `tools/samplecmp.py`.

`script.txt` plays the game: a coin, a start, then turns, thrust, fire
and the shield button (MAME calls it Hyperspace) for the rest of the
run. Over 6,000 frames (97.5 s of play) all 43,047,267 instructions come out the same as MAME's, with
their registers and cycle counts, and so does everything in part 2:
147,450,241 POKEY samples and 4,680,961 discrete ones. In part 3 the
cart's samples have a correlation of 0.9988 with MAME's mix (the
difference 26.3 dB under it), and 0.9940 with MAME's `-wavwrite` (19.2
dB), which also has MAME's resampler and clips 1.4% of its samples. The
whole run takes about 11 minutes on a Mac.

`bench.c` and `bench.sh` are the same board for the cart's M33, with what
a plugin adds (the picture and the samples), for `tools/armcount`.
