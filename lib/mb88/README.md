# lib/mb88: the Fujitsu MB88xx

Fujitsu's 4-bit MCUs as MAME 0.288 runs them. Namco's custom I/O chips
of the early 1980s are MB88xx parts with Namco's programs in them: the
50XX, 51XX, 52XX, 53XX and 54XX (`lib/namco` wires them). Arabian's and
a few other boards' MCUs are MB88xx parts too. It has the same
instructions, cycle counts, timer (internal clock and the TC pin),
interrupts, serial port and ports as MAME's, and the same timeslice
behaviour, so a board built on it can match MAME frame by frame.

- `mb88.h`: the state (`mb88_t`, one per CPU) and the functions every
  copy shares.
- `mb88.c`: the instructions, a template. Your `.c` file defines the
  CPU's connections and includes it, so the ports read and write inline.
- `test.c`: a smoke test.

| Part | Program | Data RAM | MAME's device | Namco's |
|---|---|---|---|---|
| MB8841, MB8842 | 2K (`MB88_ROM_MASK 0x7ff`) | 128 nibbles (`MB88_RAM_MASK 0x7f`) | `mb8841`, `mb8842` | 50XX (MB8842) |
| MB8843, MB8844 | 1K (the default) | 64 nibbles (the default) | `mb8843`, `mb8844` | 51XX, 53XX (MB8843), 52XX, 54XX (MB8844) |
| MB88201 | 512 bytes (`0x1ff`) | 16 nibbles (`0x0f`) | `mb88201` | |
| MB88202 | 1K | 32 nibbles (`0x1f`) | `mb88202` | |

The parts differ only in their memory sizes here, as in MAME.

## Where it came from

It's a C port of MAME's `src/devices/cpu/mb88xx/mb88xx.cpp` (tag
`mame0288`; copyright holder Ernesto Corvi; BSD-3-Clause). The Galaga
plugin had its own copy (`src/mb88.inc`, its 51XX and 54XX). This is
that copy with these additions:

- RAM up to 128 nibbles and programs up to 2K, for the MB8841 and MB8842;
- the 4-bit PLA (`MB88_PLA`), as MAME's `set_pla_bits(4)` with or
  without `set_pla_data`;
- a default name (`mb88_run`), and a check that `MB88_ROM` is defined.

## Using it

```c
#include "mb88/mb88.h"

static mb88_t mcu;
static uint8_t mcu_rom[0x400], latch, out;

#define MB88_ROM         mcu_rom           // required: the program memory
#define MB88_K_R()       (latch >> 4)      // the K port
#define MB88_R_R(p)      ((p) == 0 ? (latch & 15) : 0)
#define MB88_O_W(d, mask) (out = (d))
#include "mb88/mb88.c"                     // mb88_run()

void board_reset(void) { mb88_init(&mcu); mb88_reset(&mcu); }
```

The connections, all optional except `MB88_ROM`. Each can use `m`, the
`mb88_t *` of the CPU that's running:

| Macro | What | Default |
|---|---|---|
| `MB88_ROM` | program memory, a `const uint8_t *` | required |
| `MB88_ROM_MASK` | its address mask | `0x3ff` (1K) |
| `MB88_RAM_MASK` | the data RAM's, at most `0x7f` | `0x3f` (64 nibbles) |
| `MB88_K_R()` | the K port (`INK`), 4 bits | 0 |
| `MB88_R_R(p)`, `MB88_R_W(p, d)` | the four R ports, 4 bits each (`INR`, `OUTR`, `SETR`, `RSTR`, `TSTR`, and `SETD`, `RSTD`, `TSTD` on R0 and R2) | 0, nothing |
| `MB88_O_W(d, mask)` | the O port, 8 bits, and which half `OUTO` wrote (`0x0f`, `0xf0`; `0xff` with a 4-bit PLA) | nothing |
| `MB88_PLA(i)` | a 4-bit PLA: the O port's byte for index `CF << 4 \| A` (a table, or `(i)` for MAME's "no PLA data") | the 8-bit PLA |
| `MB88_P_W(d)` | the P port (`OUTP`) | nothing |
| `MB88_SERIAL(m, p)`, `MB88_SERIAL_REARM(m)` | the serial port's clock (below) | no clock |
| `MB88_TRACE(m)` | before each instruction, with `*m` up to date | nothing |
| `MB88_IDLE_IF(pc)`, `MB88_IDLE(m)` | a wait-loop skip (below) | none |
| `MB88_NAME(x)` | the functions' names | `mb88_##x` |
| `MB88_API` | their storage class (`static` keeps them in the file) | extern |

A connection is called with the cycle count up to date. It can read the
time (`mb88_total`) or end the slice (`mb88_abort`). Each instruction
takes its cycles after it acts, as MAME's `burn_cycles` does: the timer
counts then, and a pending interrupt is taken then, with 3 cycles of its
own.

### The functions

`m` is a pointer to the CPU's state, so one copy of the code serves any
number of CPUs wired the same way. CPUs wired differently need a copy
each: include `mb88.c` again after their own connections and a
different `MB88_NAME`. A board with a 51XX and a 54XX has two copies.

| Function | What (MAME's name) |
|---|---|
| `int <name>_run(m, cycles)` | `execute_run` for a timeslice: instructions while cycles are left (the last can overrun, and an interrupt adds 3). Returns the cycles run. |
| `mb88_init(m)` | `device_start`: everything 0 (`m->user` kept). Reset after it. |
| `mb88_reset(m)` | `device_reset`, and the total cycles to 0. The RAM, the O latch and the pins' levels stay. |
| `mb88_abort(m)` | `abort_timeslice`: the cycles left are given back, and the slice ends after this instruction |
| `mb88_adjust_icount(m, d)` | `adjust_icount` |
| `mb88_done(m)`, `mb88_total(m)` | cycles run in this slice so far; `total_cycles()` since the reset |
| `mb88_set_irq(m, state)` | the IRQ pin (`MB88XX_IRQ_LINE`): a rising edge interrupts if PIO bit 2 is set (vector 02) |
| `mb88_set_tc(m, state)` | the TC pin (`MB88XX_TC_LINE`): a falling edge counts the timer if PIO bit 6 is set |
| `mb88_serial_tick(m, si)` | MAME's `serial_timer`: one tick of the serial clock, `si` the SI pin; false when it gives up |
| `mb88_pc(m)`, `mb88_flags(m)` | the PC and flags as MAME's debugger shows them |

The registers are fields of `mb88_t` (`PC`, `PA`, `A`, `X`, `Y`,
`pio`, `TH`, `TL`, `ram[]` ...), all current between runs. They have
MAME's state names, so a `regs` line in a `tools/mame-compare`
description reads them: `:51xx:mcu PC:1 PA:1 A:1 X:1 Y:1 PIO:1 TH:1 TL:1`.

### With lib/sched

The MB88xx divides its clock by 6: a 1.536 MHz part runs 256,000 cycles
a second.

```c
#define SCHED_RUN(d, n)  ((d) < 3 ? z80_run((d), (n)) : mb88_run(&mcu, (n)))
...
sched_cpu(D_MCU, 1536000, 6, 1);
static void mcu_irq(int state) { mb88_set_irq(&mcu, state); }
sched_line(L_MCU_IRQ, D_MCU, SCHED_LINE_NORMAL, 0, mcu_irq);
sched_line(L_MCU_RESET, D_MCU, SCHED_LINE_RESET, 0, NULL);
```

### The serial clock

MAME's MB88xx starts a scheduler timer at clock / 6 (256 kHz for a
1.536 MHz part) when the program enables the serial port (PIO bits 4
and 5 to `0x20`), and the timer stops itself 1,000 ticks after the
program last emptied the register. Each tick ends a timeslice, so a
board that leaves it out runs different slices from MAME's while it
ticks. Namco's 51XX turns it on once after each reset, and its 4 ms of
ticks are the busiest 4 ms of the board. The timer is the board's:

```c
static int tm_ser;
static void ser_tick(int param) {
    (void)param;
    if (!mb88_serial_tick(&mcu, 0)) sched_timer_adjust(tm_ser, SCHED_NEVER, 0, SCHED_NEVER);
}
static void mcu_serial(uint8_t pio) {
    if ((pio & 0x30) == 0x20) sched_timer_adjust(tm_ser, SCHED_HZ(1536000 / 6), 0, SCHED_HZ(1536000 / 6));
    else sched_timer_adjust(tm_ser, SCHED_NEVER, 0, SCHED_NEVER);   // 0 (MAME stops on anything else)
}
#define MB88_SERIAL(m, p)    mcu_serial(p)
#define MB88_SERIAL_REARM(m) mcu_serial(0x20)
...
tm_ser = sched_timer_alloc(ser_tick);
```

`lib/namco` does this for its chips.

### A wait-loop skip

`MB88_IDLE_IF(pc)` is looked at before every instruction, with `pc` as
`PA << 6 | PC`, so keep it to a compare. Where it's true, `MB88_IDLE(m)`
is called with `*m` up to date. It may take whole turns of a loop at
once: lower `m->icount` by their cycles, move `m->TP` (and the timer)
as they would, and leave the registers as the last turn would, always
leaving at least 1 cycle for the core. It must stop where anything
outside the loop could change what the loop sees: an interrupt waiting
(`m->pending_irq & m->pio` with `!m->in_irq`), or the timer's next
count. `lib/namco` has one for the 51XX's timer wait.

## The smoke test

From the kit's top folder:

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers -Ilib lib/mb88/test.c -o /tmp/mb88test && /tmp/mb88test
```

It runs small hand-made programs: the arithmetic and flags, the ports
(both halves of the O port, the R ports' bit operations), calls across
pages and `JPA`, the timer on its internal clock to an interrupt, the
IRQ pin, the TC pin, the serial clock to its interrupt, its give-up and
re-arm, and an MB8841's 2K, 128 nibbles and 4-bit PLA. Each runs in one
slice and again in slices of every size from 1 to 40 cycles, and must
give the same writes at the same cycles, registers and totals. The
expected values were worked out by hand from MAME's source. `lib/test.sh`
runs it with the kit's other smoke tests.

## How it was proven

See `lib/namco/README.md`: the Galaga and Dig Dug boards on this core,
with their 51XX, 53XX and 54XX programs from MAME's sets, against MAME
0.288.
