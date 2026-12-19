# lib/z80

The Zilog Z80 as MAME 0.288 runs it, in C. One copy of the code runs one
Z80 or several. When a timeslice runs out, an instruction stops at the
same step MAME's would and carries on from there in the next slice. So a
board built on it matches MAME cycle for cycle, and `lib/sched` can run it
next to other CPUs as MAME does.

| File | What |
|---|---|
| `z80.h` | the API |
| `z80.c` | the core, a template the board's .c file includes |
| `z80_ops.h` | the instructions, made from MAME's `z80.lst` by `z80gen.py` |
| `z80gen.py` | the generator |
| `test.c` | the smoke test |

## Where it came from

- MAME 0.288, `src/devices/cpu/z80`: `z80.cpp` and `z80.h` by Juergen
  Buchmueller, and `z80.lst` by Juergen Buchmueller and Andrei I. Holub.
  BSD-3-Clause. Every file here keeps MAME's license and copyright-holders
  lines.
- The C version came from the Time Pilot plugin (`parrot-plugin-timeplt`,
  `src/z80.c` and `tools/tp/z80gen.py`), which had it from the Donkey Kong
  plugin. The Star Trek plugin (`parrot-plugin-startrek`) changed its copy
  for the Sega G80 bus.

What changed on the way here:

- Every opcode fetch goes through the opcode read, including the fast
  path at an instruction's start, so M1 wait states (`Z80_M1_WAIT`) apply
  to every fetch. Star Trek found that the fast path read opcodes with no
  M1 wait, which loses the G80's extra cycles on each fetch.
- The interrupt acknowledge calls `Z80_IRQACK` (MAME's `irqack_cb`) and
  then `Z80_IRQ_VECTOR`, both with the cycle count synced.
- Every handler sees the cycle count as it is at the access, and a change
  it makes (`z80_adjust_icount`, `z80_abort`) holds.
- Wait states for memory reads, writes, IN and OUT, and `Z80_OPCODE` and
  `Z80_WR_PAGED` for boards that watch fetches or catch some writes.
- `z80_start`, `z80_reset` and `z80_set_regs` work on a CPU while another
  one is running, so one Z80's handler can reset another.
- Per-CPU total cycles (`z80_total`), so `z80_set_nmi` needs no extra
  argument.

Left out: the NSC800, R800, Z80N and T6A84 variants, the WAIT line, the
no-MREQ callback, and the daisy chain. A board can build a daisy chain
from `Z80_IRQ_VECTOR` and `Z80_RETI`. The refresh callback is there when
the board asks for it (`Z80_REFRESH`, below). Added: `Z80_IDLE`, for a
board to skip the turns of its wait loops ("Wait loops", below).

## Using it

The board's .c file defines how the CPU reaches its bus, then includes
`z80.c`. Every access inlines into the core.

```c
#include "z80/z80.h"

#define Z80_CPUS 1
#define Z80_RD(cpu, a)        board_rd(a)       // a read from a NULL page
#define Z80_WR(cpu, a, d)     board_wr(a, d)    // a write to a NULL page
#define Z80_IN(cpu, port)     board_in(port)
#define Z80_OUT(cpu, port, d) board_out(port, d)
#include "z80/z80.c"

void board_start(void) {
    for (int p = 0; p < 0x80; p++) z80_rd_page[0][p] = rom + (p << 8);   // ROM: read only
    for (int p = 0x80; p < 0x88; p++) z80_rd_page[0][p] = z80_wr_page[0][p] = ram + ((p - 0x80) << 8);
    z80_start(0);
    z80_reset(0);
}

void board_frame(void) {
    z80_run(0, CYCLES_PER_FRAME);   // or let lib/sched run it
}
```

Each CPU has its own page tables, `z80_rd_page[cpu]` and `z80_wr_page[cpu]`:
256 pointers to 256-byte pages. An access to a page that is set goes
straight to memory. A NULL page calls the board's `Z80_RD` or `Z80_WR`.
Only one file includes `z80.c`.

### The board's connections

All are optional except `Z80_CPUS`. `cpu` is 0 to `Z80_CPUS - 1`.

Handlers. These are called with the cycle count synced, so they may call
`z80_done`, `z80_total`, `z80_abort` and `z80_adjust_icount`:

| Macro | Default | When |
|---|---|---|
| `Z80_RD(cpu, a)` | 0 | a read from a NULL page |
| `Z80_WR(cpu, a, d)` | nothing | a write to a NULL page, or one `Z80_WR_PAGED` sends here |
| `Z80_RD_OP(cpu, a)` | `Z80_RD` | an opcode fetch from a NULL page of `z80_op_page` (with `Z80_OPCODES`) |
| `Z80_IN(cpu, port)` | 0 | IN (the 16-bit port, as the Z80 puts it out) |
| `Z80_OUT(cpu, port, d)` | nothing | OUT |
| `Z80_IRQ_VECTOR(cpu)` | 0xff | the acknowledge's vector (`standard_irq_callback`); IM 0 may return a 3-byte CALL as 0xcdXXXX |
| `Z80_IRQACK(cpu)` | none | `irqack_cb`, before the vector |
| `Z80_RETI(cpu)` | none | RETI (`daisy_call_reti_device`) |
| `Z80_BUSACK(cpu, state)` | none | `busack_cb` |
| `Z80_TRACE(cpu)` | none | before each instruction (`debugger_instruction_hook`); `z80_regs` and `z80_total` read as MAME's trace shows them |
| `Z80_REFRESH(cpu, a)` | none | each opcode fetch's refresh cycle (`refresh_cb`), with the refresh address ("The refresh callback") |
| `Z80_REFRESH_IF(cpu, a)` | 1 | not synced: whether `Z80_REFRESH` has anything to do this time |
| `Z80_IDLE(cpu, pc)` | none | before each instruction, after `Z80_TRACE`: a wait loop's turns skipped ("Wait loops") |
| `Z80_IDLE_IF(cpu, pc)` | 1 | not synced: whether `pc` is the first instruction of a loop `Z80_IDLE` knows |

Inline, with no sync. These must not call the cycle functions:

| Macro | Default | What |
|---|---|---|
| `Z80_HALT(cpu, state)` | none | `halt_cb` |
| `Z80_M1_WAIT(cpu, a)` | 0 | extra cycles for an opcode fetch at `a` |
| `Z80_RD_WAIT(cpu, a)`, `Z80_WR_WAIT(cpu, a)` | 0 | extra cycles for any other memory access |
| `Z80_IN_WAIT(cpu, port)`, `Z80_OUT_WAIT(cpu, port)` | 0 | extra cycles for I/O |
| `Z80_OPCODE(cpu, a, op)` | nothing | after each opcode fetch, with its byte |
| `Z80_WR_PAGED(cpu, a)` | 1 | 0 sends this write to `Z80_WR` though its page is set |
| `Z80_M1_CYCLES`, `Z80_MREQ_CYCLES`, `Z80_IORQ_CYCLES` | 4, 3, 4 | `z80_set_m1_cycles` and the rest |
| `Z80_OPCODES` | off | opcode fetches read `z80_op_page` (MAME's `AS_OPCODES`, for decrypted opcodes) |
| `Z80_COMPACT` | 0 | 1 or 2: a smaller, slower core ("Cost on the cart") |

The waits work like MAME's taps that call `adjust_icount(-n)`: they are
taken after the access. A wait that is 0 at compile time costs nothing.

A wait is on top of the access's own cycles. MAME's ColecoVision holds
the Z80 for 32 cycles from each write to the SN76489 (its READY), and the
OUT's 4-cycle I/O access is part of those, so the wait is 28. With it,
the core gives MAME 0.288's traces cycle for cycle:

```c
#define Z80_M1_CYCLES 5                                                  // coleco.cpp: z80_set_m1_cycles(4+1)
#define Z80_OUT_WAIT(cpu, port) (((port) & 0xE0) == 0xE0 ? 28 : 0)      // the SN76489 at E0-FF
```

### The refresh callback

Some boards take a signal from the Z80's refresh cycle. Popeye's takes
the NMI's and the watchdog's enables from the address bus while the
refresh puts I there. MAME's driver does it in `refresh_cb`, and
`Z80_REFRESH(cpu, a)` is the same callback:

```c
// MAME's tnx1_state::refresh_w and tpp2_state::refresh_w
static uint8_t last_i;
static void board_refresh(uint16_t a) {
    last_i = (uint8_t)(a >> 8);
    const bool nmi = a >> 8 & 1;
    if (nmi != nmi_enabled) {
        nmi_enabled = nmi;
        if (!nmi) z80_set_nmi(0, 0);
    }
    watchdog_enabled = a >> 9 & 1;
}
#define Z80_REFRESH_IF(cpu, a) ((uint8_t)((a) >> 8) != last_i)   // only I matters here
#define Z80_REFRESH(cpu, a) board_refresh(a)
#include "z80/z80.c"
```

It is called where MAME calls it, in z80.lst's opcode fetch:

- In every opcode fetch: each instruction's first byte, each prefix
  (CB, DD, ED, FD and the byte after it), and each of HALT's fetches,
  every 4 cycles while halted. DD CB's offset and operation bytes aren't
  opcode fetches, so DD CB d op makes two calls, as R counts two.
- Not in the interrupt or NMI acknowledge. R counts there with no call.
- `Z80_M1_CYCLES - 2` cycles into the fetch, after its M1 wait. The
  handler is synced, so `z80_total` and `z80_done` give that cycle,
  and `sched_now()` the machine time MAME's callback sees.
- `a` is `I << 8 | (R2 & 0x80) | (R & 0x7f)`: I, bit 7 of R as `LD R,A`
  last set it, and R's count before this fetch counts itself (MAME's
  comment says the real chip puts out the counted value, but MAME puts
  out this one, and this matches MAME). MAME's data argument is always
  0, so it isn't passed.

The handler may do what any synced handler does: set a line, read the
registers, `z80_abort` (the slice ends after the fetch's last 2 cycles,
and the next carries on from there) or `z80_adjust_icount`. The opcode
has been read by then, so it can't change it.

It runs at every fetch, the core's busiest path. `Z80_REFRESH_IF`, when
the board defines it, is asked first, inline and without the sync, and
only a yes calls `Z80_REFRESH`. A board that cares only about some of
the address (Popeye: I) can skip the rest with a compare. On the cart's
M33 (armcount, Popeye's bench, lists 300 to 600), Popeye with its own
stand-in (`Z80_OPCODE` watching I) took 8.82 ms a list, with the
callback at every fetch 9.45 ms, and with the callback behind
`Z80_REFRESH_IF` 8.88 ms.

Without `Z80_REFRESH` the core is the same code as before, byte for
byte: Arm GCC 9.2.1's output at -O2 and -O3, at each `Z80_COMPACT` level,
with and without `Z80_OPCODES` and handlers, didn't change.

### Wait loops

Most games spend much of their time in a loop that waits for an
interrupt or a byte: `NOP`s and a `JR` back, `LD A,(nn)` / `AND A` /
`JR Z` back, a `DJNZ` delay. Running it turn by turn costs the cart
time and changes nothing. `Z80_IDLE(cpu, pc)` is called before each
instruction with its address, after `Z80_TRACE`, so a trace and the skip
can both be on. At a loop's first instruction it can take the turns the
slice still has room for at once. The loop then runs on in the core, and
the slice ends at the same cycle with the same registers and memory as
when every turn runs.

`z80_wait_loop(p, n, &w)` reads the program's bytes at the loop (`n` of
them readable) and fills a `z80_wait_t`. It returns a turn's cycles, or
0 if the bytes aren't a loop it knows. `z80_wait_loop_at(p, n, at, &w)`
is the same for a loop at address `at`, and also knows the loops that
`JP` back to it:

| loop | turn | what each turn does |
|---|---|---|
| up to 8 `NOP`s, `JR` back (`JR $` with none) | 12 + 4 a NOP | nothing |
| `NOP`s, `JP` back (`z80_wait_loop_at`) | 10 + 4 a NOP | nothing |
| `LD SP,nn`, `JR` back; or `JP` back (`_at`) | 22; 20 | nothing (a CPU whose work is all in its interrupts) |
| `DJNZ $` | 13 | B less 1 |
| `DEC r`, `JR NZ` back (A, B, C, D, E, H or L) | 16 | r less 1 |
| `DEC rr`, `LD A,` one half, `OR` the other, `JR NZ` back (BC, DE or HL) | 26 | rr less 1 |
| `LD A,(nn)`, `LD A,(HL)`, `LD A,(DE)` or `LD A,(BC)`, then `AND A`, `OR A`, `CP n` or `DEC A`, then `JR Z` or `JR NZ` back | 29, 23; 32, 26 with `CP n` | reads the byte |
| `BIT b,(HL)`, `JR Z` or `JR NZ` back | 24 | reads the byte |
| `LDIR`, `LDDR` | 21 | copies a byte (below) |

Galaga has most of them: its main CPU's `LD A,(nn)` / `DEC A` / `JR Z`
(waiting for the VBLANK's count to reach 1) and `LD A,(HL)` / `AND A` /
`JR NZ` (its timers), the sub CPU's `LD SP,nn` / `JP` back, the sound
CPU's `JR $`, the two `LD A,(DE)` waits at power on, and six 64-byte
`LDIR`s a frame. `lib/namco/proof/board.c` finds them all with
`z80_wait_loop_at`.

The turns are counted with `Z80_M1_CYCLES` and `Z80_MREQ_CYCLES` and no
wait states. With waits the loop's real turn is longer, and nothing is
taken.

`z80_idle_wait(cpu, &w)`, from `Z80_IDLE` at the loop's first
instruction, takes the turns and returns how many it took:

- Only once the CPU has come round the loop by itself: here again exactly
  a turn's cycles since it was last here. A turn that started elsewhere
  or was broken by an interrupt takes longer (an acknowledge is at least
  11 cycles). After a turn of its own, the registers at the top are as
  every later turn leaves them.
- Not while the core has work at the instruction's start: an interrupt
  line held (with interrupts on or off), an NMI, HALT, an EI's delay, the
  bus asked for. The loops `z80_wait_loop` knows call no handlers, so no
  line can change inside the slice. A loop of the board's own must not
  set one either.
- A loop that counts takes the count down by the turns, and goes round
  while the count isn't 1 (0 counts as 256, or 65536). It leaves the last
  turn, and one more, to the core: those make the flags and A as the
  count leaves them.
- A loop that reads a byte is taken only while the byte is in a page
  (`z80_rd_page`; a handler's read may do something), keeps it going
  round, and is the byte the last turn loaded into A (less 1 with `DEC
  A`). Nothing else runs inside this CPU's slice, so the byte can't
  change until it ends. That holds for a byte another CPU writes, but not
  one a handler of this CPU could change.
- An `LDIR` or `LDDR` comes back to its own address after each byte but
  the last, so a turn is a byte. The bytes the slice has room for are
  copied at once, each read through `z80_rd_page` and written through
  `z80_wr_page` in order, as the core would (an overlapping fill comes
  out the same), with HL, DE, BC, WZ and R as the core leaves them. The
  last byte is the core's: it makes the flags. Only bytes whose pages are
  set (and `Z80_WR_PAGED`) are taken, so a handler never misses a read
  or write; the copy stops before the first that isn't.

A loop of the board's own, one whose turns change nothing but R, can fill
in `turn` (its cycles) and `r` (its opcode fetches, prefixes too) by hand
and leave the rest 0. If its turns write the same values to a port, those
writes aren't made. Jungle King's sound CPU waits for a command at 00bf
in a loop that sets an AY's register, reads (4013) and goes round:

```c
static const uint16_t idle_top[2][2] = {{0x0d14, 0x0d14}, {0x00bf, 0x01a4}};
static void jk_idle_top(int cpu, uint16_t pc);
#define Z80_IDLE_IF(cpu, pc) ((pc) == idle_top[cpu][0] || (pc) == idle_top[cpu][1])
#define Z80_IDLE(cpu, pc) jk_idle_top(cpu, pc)
#include "z80/z80.c"

static z80_wait_t idle_loop[2][2];
void board_start(void) {        // the ROMs loaded
    z80_wait_loop(main_rom + 0x0d14, 8, &idle_loop[0][0]);                // NOP NOP NOP JR: 24, R 4
    idle_loop[0][1] = idle_loop[0][0];
    idle_loop[1][0] = (z80_wait_t){.turn = 91, .r = 8, .at = (uint64_t)1 << 63};   // the board's own
    z80_wait_loop(snd_rom + 0x01a4, 8, &idle_loop[1][1]);                 // DEC A, JR NZ: 16, R 2, counts A
}
static void jk_idle_top(int cpu, uint16_t pc) {
    z80_idle_wait(cpu, &idle_loop[cpu][pc == idle_top[cpu][0] ? 0 : 1]);
}
```

Check the ROM holds the loop: a different ROM set gives `turn` 0, and
nothing is taken. (`at` is the CPU's total cycles when it was last at the
loop. `z80_wait_loop` starts it far away, so the first visit is never a
turn after it.)

`z80_idle_skip(cpu, turn, r, max)` is the bare skip under
`z80_idle_wait`, for a board that proves the loop its own way. It takes
the whole turns the slice has room for, at most `max`, leaving 1 to
`turn` cycles, counts R on by `r` a turn (its 7 bits, bit 7 kept), and
returns the turns taken. It checks only the core's work at the
instruction's start, so the caller must know that each turn leaves the
registers as it found it (it takes down a count itself, by the turns
returned). From the first visit to a loop that isn't so: a `JR` sets WZ.

Skipped turns make no calls: no `Z80_REFRESH`, `Z80_OPCODE` or
`Z80_TRACE`, and no handler's reads or writes.

`Z80_IDLE_IF(cpu, pc)` is looked at before every instruction, so it is
the skip's cost when no loop is near. A chain of compares grows with the
loops: Galaga's 14 loops on three CPUs cost a compare each, every
instruction. Keep it to one table lookup, a byte for each low byte of
the loops' addresses with a bit for each CPU, and let `Z80_IDLE` find
the loop (as `lib/namco/proof/board.c` does):

```c
static uint8_t idle_lo[256];            // bit cpu: a loop of that CPU's starts at xx(pc & 0xff)
#define Z80_IDLE_IF(cpu, pc) (idle_lo[(pc) & 0xff] >> (cpu) & 1)
#define Z80_IDLE(cpu, pc) board_idle(cpu, pc)   // finds the loop by pc; a PC whose low byte only matched does nothing
```

`Z80_IDLE` may change the cycles left, R and the registers a loop
counts, but not PC. `z80_wait_t`, the
`Z80_WAIT_` names and the three calls exist only with `Z80_IDLE`, and only
there may they be called from. Without `Z80_IDLE` the core is the same
code as before: its preprocessed output didn't change.

Jungle King (two Z80s) skips three loops this way: its main CPU's
`NOP NOP NOP JR` and its sound CPU's `DEC A` / `JR NZ` from the ROM's
bytes, and the sound CPU's command loop by hand. Its pictures, sound,
dumps and AY writes are byte for byte those of its earlier skip, done
inside `Z80_TRACE`, over 3600 frames of attract and 7200 of play, and
the same as MAME's. On the cart's M33 (armcount, its bench and play
script, lists 300 to 1500) a list took 11.81 ms against 11.97 ms with the
earlier skip: behind `Z80_IDLE_IF`, only the loops' first instructions
pay for the sync.

### The API

```c
void z80_start(int cpu);                    // device_start: power on
void z80_reset(int cpu);                    // device_reset; total cycles to 0
int  z80_run(int cpu, int cycles);          // a timeslice; returns the cycles run
void z80_abort(int cpu);                    // abort_timeslice
void z80_adjust_icount(int cpu, int delta); // from a handler: < 0 takes cycles
void z80_eat_cycles(int cpu, int cycles);
int  z80_done(int cpu);                     // cycles run so far in this slice
int  z80_icount(int cpu);
uint64_t z80_total(int cpu);                // since its reset, this slice's so far too
void z80_set_irq(int cpu, int state);       // 1 ASSERT_LINE, 0 CLEAR_LINE
void z80_set_nmi(int cpu, int state);       // pending on a rising edge once it has run
void z80_set_busreq(int cpu, int state);
bool z80_busack(int cpu);
bool z80_halted(int cpu);
void z80_regs(int cpu, z80_regs_t *r);      // registers as MAME's state shows them
void z80_set_regs(int cpu, const z80_regs_t *r);
```

`z80_run` returns `cycles - icount left - cycles an abort took back`, as
MAME's `execute_run` does. HOLD_LINE belongs to the board or to
`lib/sched`: clear the line in `Z80_IRQ_VECTOR` (or call `sched_irq_ack`).

### Rules

- The connection macros expand inside `z80.c`, where the registers and
  flags are macros: `A F B C D E H L AF BC DE HL IX IY HX LX HY LY SP PC
  WZ I R R2 Q CF NF PF VF HF ZF SF` and others (`RD`, `WR`, `TDAT`...).
  Don't write those names in a connection macro. Call a function or use a
  variable with another name instead, as the examples below do. `z80.c`
  #undefs all of them at its end.
- `z80_run` doesn't nest. A handler must not run another Z80, but it may
  set another one's lines, read its registers or reset it.
- Several Z80s share the code. The running one's registers sit in a
  static struct, and `z80_run` copies the others in and out (24 words) as
  a slice starts. That costs less than reaching the registers through a
  pointer in every instruction.
- On the cart the core goes in `.time_critical.z80` (RAM). Build the file
  that includes it the way the plugins build their emulation:
  `-O3 -fno-data-sections`, with `Z80_NO_TRACE` defined for the cart and
  `Z80_TRACE` only `#ifndef Z80_NO_TRACE`.
- With several CPUs, call each one's handlers through a table indexed by
  `cpu` (as below). A `cpu ? a() : b()` puts two calls at every access
  site, which made Time Pilot's core 1.9 KB bigger.

### Time Pilot's two Z80s (the glue that passed its tests)

```c
#define Z80_CPUS 2
static const struct {
    uint8_t (*rd)(uint16_t);
    void (*wr)(uint16_t, uint8_t);
    uint8_t (*in)(uint16_t);
    void (*out)(uint16_t, uint8_t);
    uint8_t (*irq_ack)(void);
} tp_hooks[2] = {
    {tpm_hook_rd, tpm_hook_wr, tpm_hook_in, tpm_hook_out, tpm_hook_irq_ack},
    {tps_hook_rd, tps_hook_wr, tps_hook_in, tps_hook_out, tps_hook_irq_ack},
};
#define Z80_RD(cpu, a) tp_hooks[cpu].rd(a)
#define Z80_WR(cpu, a, d) tp_hooks[cpu].wr(a, d)
#define Z80_IN(cpu, port) tp_hooks[cpu].in(port)
#define Z80_OUT(cpu, port, d) tp_hooks[cpu].out(port, d)
#define Z80_IRQ_VECTOR(cpu) tp_hooks[cpu].irq_ack()
#ifndef Z80_NO_TRACE
#define Z80_TRACE(cpu) do { void (*t_)(void) = (cpu) ? tps_trace : tpm_trace; if (t_) t_(); } while (0)
#endif
#include "z80/z80.c"
```

### Star Trek's Z80 on the Sega G80 bus

`segag80v.cpp` puts taps on the program and opcode spaces that each take
2 cycles. The opcode handler reads the program space, so a fetch takes
4 extra and any other access 2. The USB's RAM at 0xd000-0xdfff is
installed after the taps and has no program-space wait. The board also
scrambles the write of each `LD (nn),A`.

```c
#define Z80_CPUS 1
#define G80_WAIT(a) ((((a) & 0xf000) == 0xd000) ? 0 : 2)
#define Z80_M1_WAIT(cpu, a) (2 + G80_WAIT(a))
#define Z80_RD_WAIT(cpu, a) G80_WAIT(a)
#define Z80_WR_WAIT(cpu, a) G80_WAIT(a)
#define Z80_OPCODE(cpu, a, op) (z80_scr_pc = (op) == 0x32 ? (a) : 0xffff)
#define Z80_WR_PAGED(cpu, a) (z80_scr_pc == 0xffff)
#define Z80_RD(cpu, a) stz_hook_rd(a)
#define Z80_WR(cpu, a, d) stz_hook_wr(a, d)
#define Z80_IN(cpu, port) stz_hook_in(port)
#define Z80_OUT(cpu, port, d) stz_hook_out(port, d)
#define Z80_IRQACK(cpu) stz_hook_irqack()     // INTCL; the vector stays 0xff
#include "z80/z80.c"
```

## Regenerating z80_ops.h

`z80_ops.h` is generated. Don't edit it by hand. Get `z80.lst` from MAME's
`mame0288` tag
(`https://raw.githubusercontent.com/mamedev/mame/mame0288/src/devices/cpu/z80/z80.lst`),
check it, and run the generator from this folder:

```sh
shasum -a 256 z80.lst   # b2050f64863dd611b3664bd91e984b7b1dc127c9e8a8ae4d4254643cac949eec
python3 -I z80gen.py z80.lst z80_ops.h
```

The output must match the checked-in file byte for byte. A newer MAME
`z80.lst` needs a look at `z80gen.py`'s replacements first.

## The smoke test

From the kit's top folder:

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers lib/z80/test.c -o z80test && ./z80test
```

It runs hand-assembled code on two Z80s and checks each instruction's
address and start cycle and the registers. It covers handlers that take
cycles or end the slice, IM 1 and NMI timing, the IRQACK-then-vector
order, M1 and memory waits, `Z80_OPCODE` and `Z80_WR_PAGED`, one CPU
resetting the other mid-run, and a CPU run in slices of 1 to 5 cycles
giving the same trace as one long slice. It prints `lib/z80: ok` and
exits 0, or lists what failed and exits 1.

With `-DZ80_TEST_REFRESH` it checks `Z80_REFRESH` too: the address and
cycle of each refresh through `LD I,A`, `LD R,A` with R's bit 7 set and
its count passing 7F, the CB, DD, ED and DD CB prefixes, HALT, and an
interrupt, in one slice, in slices of 1 to 5 cycles, and with a handler
that ends the slice. `lib/test.sh` runs it as `z80-refresh`.

With `-DZ80_TEST_IDLE` it checks `Z80_IDLE` too, with the trace on. It
checks the loops `z80_wait_loop` knows and some it doesn't. Then it runs
each kind of loop 700 slices of 1 to 3000 cycles, with an interrupt
every 61 slices, an NMI, and the byte it waits on changed between
slices. Each slice must end with the same registers, memory and cycles
as when the loop runs turn by turn. The `LDIR` and `LDDR` copy a block
whose first byte changes each pass, and one runs into a handler's write
at 8000h. It also checks a byte read through a handler, an `LDIR` from a
handler's page, the IRQ line held with interrupts off, and CPU 1's wait
states, none of which may skip. Last come `z80_idle_skip`'s turns, cycles left,
`max` and R. `lib/test.sh` runs it as `z80-idle`.

## Cost on the cart

Measured with Time Pilot's and Star Trek's `armcount.sh`: the plugin built
for the Cortex-M33 with its own flags and run on Unicorn, 1200 lists of
play, at 150 MHz.

| Plugin | Plugin's own core | On lib/z80 |
|---|---|---|
| Time Pilot (two Z80s) | 1,818,589 cycles a list: 12.1 ms of 16.77, 99th percentile 15.0 ms | 1,825,505: 12.2 ms, 15.1 ms |
| Star Trek (a Z80 and two 8035s) | 1,820,324: 12.1 ms, 14.0 ms | 1,818,320: 12.1 ms, 14.0 ms |

The Z80's own time (`z80i_execute`) is a little lower than in the
plugins' cores: 889,776 cycles a list against 893,403 in Time Pilot.

The core is about 112 KB of code at -O3, in RAM on the cart. Time Pilot's
own was 110.8 KB, and the extra comes from the synced acknowledge and the
handler table.

### A smaller core

A plugin short of RAM (a Z80 next to a bigger emulator, as in the Neo
Geo Pocket Color) can build the core with `Z80_COMPACT`. The helpers
that every instruction inlines are called instead. It runs the same
instructions in the same cycles, so the smoke test and a board's MAME
comparison still hold; only the cart's time changes.

| Build | The core alone | Time for 60,000 Z80 cycles |
|---|---|---|
| as it is | 104,836 bytes | 3.80 ms |
| `-DZ80_COMPACT` (1): the ALU, shifts, BIT, INC and DEC called | 90,060 bytes | 3.89 ms (2% slower) |
| `-DZ80_COMPACT=2`: the memory and I/O accessors too | 70,616 bytes | 5.09 ms (34% slower) |

The sizes are the core with one CPU and four handlers, at `-O3
-fno-data-sections` for the M33. The times are armcount's
(`tools/armcount`) for a loop of loads, ALU work, CB shifts, OUT, CALL,
RET, DJNZ and LDIR, all in pages, 60 lists. Level 1 is nearly free.
Level 2 costs a third more on every memory access, so try it only when
the RAM can't be found anywhere else.

`lib/test.sh` runs the smoke test at all three levels.

## How it was proven

Both plugins passed their own MAME comparisons when built on this folder.
The tests ran in scratch copies outside the plugin repos and the kit,
with MAME headless (the plugins' `mamerun.sh` and `trace.sh` pass
`-video none -videodriver dummy -window -nomaximize -sound none
-nothrottle -skip_gameinfo -seconds_to_run`, with `SDL_VIDEODRIVER=dummy`).

```sh
export TMPDIR=/tmp/lib-proof KIT=<the kit> TP_ROMS=<your timeplt.zip> ST_ROMS=<your startrek.zip>
rsync -a --exclude 'build*' --exclude .git <parrot-plugin-timeplt>/ $TMPDIR/timeplt/
cd $TMPDIR/timeplt
rm src/z80.c src/z80.h src/z80_ops.h          # tpz80.c becomes the glue above; tpz80.h maps its names to z80_*
sed -i.bak 's|-I"$src"|-I"$src" -I"$KIT/lib"|' test/tp/*.sh
sh test/tp/compare.sh attract
sh test/tp/compare.sh game
sh test/tp/trace.sh 4
```

Star Trek works the same way: `src/stz80.c` becomes the glue above, and
`st.c`'s `stz_hook_irq_ack` becomes `stz_hook_irqack` (INTCL only), then
`test/st/compare.sh attract`, `compare.sh game` and `trace.sh main 4`.

| Plugin | Test | Compared | Result |
|---|---|---|---|
| Time Pilot | `compare.sh attract` | 3600 frames: both CPUs' registers, colour, video, sprite and work RAM, the sound CPU's RAM; 60 pictures | all identical |
| Time Pilot | `compare.sh game` | 7800 frames of play; 130 pictures | all identical |
| Time Pilot | `trace.sh 4` | 1,070,575 main and 710,774 sound CPU instructions, registers and cycle counts | all the same |
| Star Trek | `compare.sh attract` | 4000 frames: RAM, vector RAM, all three CPUs' registers and RAM | all identical |
| Star Trek | `compare.sh game` | 8000 frames of play | all identical |
| Star Trek | `trace.sh main 4` | 898,999 instructions from cycle 0 | all the same |

`Z80_REFRESH` was checked on the Popeye plugin, in a scratch copy with
its `Z80_OPCODE` stand-in (which watched I at each fetch) replaced by the
callback above:

| Test | Compared | Result |
|---|---|---|
| Popeye on `Z80_REFRESH` against MAME 0.288, attract | 3600 frames: RAM, video and colour RAM, the CPU's registers, every AY, background and protection write with its machine time | all identical |
| the same, played | 7200 frames of a game | all identical |
| `Z80_REFRESH`, alone and behind `Z80_REFRESH_IF`, against the plugin's stand-in | the same runs: dumps, pictures and write logs | the same bytes |

The Donkey Kong Jr. plugin has its own core, which runs whole
instructions and has stall and after-instruction hooks. Its board timing
is built around that, so moving it here means reworking that timing, and
it hasn't been tried.
