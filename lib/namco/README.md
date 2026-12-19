# lib/namco: the custom I/O chips of Namco's three-Z80 boards

Galaga, Dig Dug, Xevious, Bosconian and Pole Position talk to their
inputs, DIP switches and some sounds through Namco's custom chips. Each
"chip" from the 50XX to the 54XX is a Fujitsu MB88xx MCU with Namco's
program in it, and the main Z80 reaches them through the 06XX. This
folder has them as MAME 0.288 runs them, on `lib/mb88` and `lib/sched`:

| Chip | What | MAME | Games |
|---|---|---|---|
| 06XX | the main CPU's bus to the chips: an NMI timer, four chip selects, the R/W line | `namco06.cpp` | all of them (Bosconian has two) |
| 51XX | the inputs and coins (an MB8843) | `namco51.cpp` | all of them |
| 53XX | the DIP switches (an MB8843) | `namco53.cpp` | Dig Dug, Pole Position |
| 54XX | the noise sounds' controller (an MB8844) | `namco54.cpp` | Galaga, Xevious, Bosconian, Pole Position |

Not here: the 50XX (Bosconian's and Xevious's protection and score
maths) and the 52XX (Bosconian's and Pole Position's sample player).
Each is another MB88 with a few ports, so `namco.c`'s pattern adds them.

The chips' programs come from the user's MAME set: `51xx.bin`,
`53xx.bin`, `54xx.bin`, 1K each (`lib/arcade`'s ROM loading). None are
in the kit.

`namco.c` is ordinary C, not a template: build it with the board. It
has a copy of `lib/mb88/mb88.c` for each MCU, so `-O3` matters (as for
the board's other cores). On the cart the three MCU loops go in RAM
(`.time_critical.mb88`, about 15 KB with all three).

## Wiring a board

The board's `.c` file gives each chip a `lib/sched` CPU and
`NAMCO_LINES` (3) of its lines, sends those CPUs to `namco_run` and the
rest from `SCHED_RUN`, and wires the 06XX's channels as MAME's machine
config does. `proof/board.c` is Galaga's and Dig Dug's whole board, and
the place to start; in short:

```c
#include "namco/namco.h"
#include "sched/sched.h"
#include "z80/z80.h"

enum { D_MAIN, D_SUB, D_SUB2, D_51, D_5X, D_N };          // the Z80s first
enum { L_MAIN_IRQ, L_MAIN_NMI, /* ... */ L_51, L_5X = L_51 + NAMCO_LINES, L_N = L_5X + NAMCO_LINES };

#define SCHED_CPUS D_N
#define SCHED_LINES L_N
#define SCHED_RUN(d, n) ((d) < 3 ? z80_run((d), (n)) : namco_run((d), (n)))
#define SCHED_ABORT(d) do { if ((d) < 3) z80_abort(d); else namco_abort(d); } while (0)
#define SCHED_DONE(d) ((d) < 3 ? z80_done(d) : namco_done(d))
#define SCHED_RESET(d) do { if ((d) < 3) z80_reset(d); else namco_reset_cpu(d); } while (0)
#include "sched/sched.c"

// after sched_init, the Z80s and the screen
namco_cfg_t c51 = {.rom = rom51, .cpu = D_51, .line = L_51, .clock = 18432000 / 12, .in = n51_in};
namco51_init(&c51);
namco_cfg_t c53 = {.rom = rom53, .cpu = D_5X, .line = L_5X, .clock = 18432000 / 12, .in = n53_in, .k = n53_k};
namco53_init(&c53);                     // Dig Dug; Galaga: namco54_init with .sound
namco06_init(0, 18432000 / 6 / 64, D_MAIN, L_MAIN_NMI);
namco06_wire(0, 0, &namco51_chan);      // Galaga and Dig Dug: the 51XX on channel 0,
namco06_wire(0, 1, &namco53_chan);      // the 53XX on 1, a 54XX on 3
```

The main CPU's bus: `namco06_data_r`/`_w` at 7000-70ff and
`namco06_ctrl_r`/`_w` at 7100. The board drives the chips' other pins:

- `namco51_reset_w`, `namco53_reset_w`, `namco54_reset_w`: RESET,
  active low, from the board's latch (Galaga's and Dig Dug's misc latch
  bit 3, which also holds the two sub Z80s).
- `namco51_vblank`: the screen's VBLANK (`sched_screen_start`'s
  callback), which the chip sees inverted on its TC pin.

What each chip's `namco_cfg_t` takes:

| Field | 51XX | 53XX | 54XX |
|---|---|---|---|
| `in(n)` | R0-R3: `IN0` low and high nibble, `IN1` low and high | R0-R3: `DSWA` low, high, `DSWB` low, high | |
| `k()` | (its K is the R/W line and O, inside) | K: Dig Dug's misc latch Q7-Q5 as K3-K1 | (the command) |
| `out(d)` | P: coin counters, start lamps (`galaga_state::out`) | P: not wired on Dig Dug | |
| `sound(ch, v)` | | | the three 4-bit outputs to the discrete sound: 0 and 1 the O port's halves, 2 R1 |

The inputs are active low, as MAME's ports: `IN0` and `IN1` are 0xff
with nothing held. Dig Dug's DIP switches default to `DSWA` 0x99 and
`DSWB` 0x24, Galaga's to 0xf7 and 0x97 (Galaga reads its own at
6800-6807, not through a 53XX).

### The machine's reset

In MAME's device order: each CPU (`sched_reset_cpu` and its core's
reset), then the board's latches, then `namco06_reset`. MAME's LS259
latch starts with every output high, so its reset drives each from 1 to
0: the sub CPUs and the chips go into RESET there, and come out when the
main CPU's program sets bit 3. A board that starts the latch at 0 skips
that edge, and its chips run from power on. Galaga's chips leave RESET
at frame 700, Dig Dug's at 309.

### The 51XX's wait

The 51XX spends most of its time in a 5-cycle loop waiting for its
timer (0x182 in its program). `namco.c` takes that loop's turns all at
once up to the timer's next count, when the program is MAME's (it checks
the loop's bytes). The registers, RAM and cycles come out as they would.
In Galaga's 3 minutes of play it took 6.9 million of the chip's turns.
`-DNAMCO_NO_IDLE` builds it without, for a trace: the turns taken
aren't traced.

### Traces and dumps

`namco_mcu(cpu)` is a chip's MB88 (registers and RAM), and
`namco51_port_o`, `namco51_rw_state`, `namco53_port_o` and `namco54_cmd`
are the devices' own latches, all as `tools/mame-compare`'s desc items
name them (`proof/galaga.desc`). Built with `-DNAMCO_TRACE`,
`namco_trace` is called before each of the chips' instructions.

## Timing traps

MAME's timing here is fine-grained, and each of these made a board that
otherwise matched drift from MAME:

- **The serial clock.** The MB88's serial port runs a scheduler timer at
  256 kHz while it's on, and each tick ends a timeslice. The 51XX turns
  it on for about 4 ms after each reset. `namco.c` keeps the timer, so
  the slices come out the same.
- **The 06XX's period.** MAME's period is `attotime::from_hz(clock /
  divisor) / 2`, and attotime's divide rounds to nearest. A truncating
  divide puts the edges 1 attosecond early per period, and Dig Dug's
  53XX was one cycle off after 1516 frames. `namco.c` uses
  `sched_time_div` (`lib/sched`).
- **The first edge.** A control write starts the 06XX timer at the next
  tick of its 48 kHz clock from power on, not at the write.
- **Synchronizes.** The 06XX's control and data writes, the 51XX's O
  port writes and R/W, and the 54XX's command each go through MAME's
  `synchronize`, which runs when every CPU has caught up. `namco.c`
  does the same with `sched_synchronize`.
- **No NMI in RESET.** The 06XX leaves the NMI line alone while the
  main CPU is halted or held in RESET.

`references/porting.md`, "Namco's three-Z80 boards", has the board's
own traps (the timer order, the quantum, the watchdog, the inputs).

## The smoke test

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers -Ilib lib/namco/test.c lib/namco/namco.c -o /tmp/namcotest && /tmp/namcotest
```

With small hand-made programs (no ROM bytes from anywhere) on
`lib/sched`: the 06XX's edges at the times MAME's arithmetic gives,
chip selects on the falling edges, the R/W line, the NMI (cleared at a
read's control write, its first pulse held back, none while the main
CPU is in RESET), reads ANDed across channels, a write dropped in read
mode, and the divider 0 stopping it all. Then each MCU's ports: the
51XX's inputs to O and K to P, its R/W and O through synchronizes, the
53XX's DIP switches and K, the 54XX's command to its three sound
outputs, the IRQ and TC pins, and RESET held and let go. `lib/test.sh`
runs it.

## How it was proven

`proof/prove.sh` builds `proof/board.c`, Galaga's and Dig Dug's boards
(three `lib/z80` CPUs, `lib/sched` with MAME's screen, these chips and
`lib/er2055`), and compares it with MAME 0.288 through
`tools/mame-compare`:

```sh
ROMS=/path/to/sets lib/namco/proof/prove.sh    # galaga.zip and digdug.zip (Dig Dug rev 2)
```

| | Galaga | Dig Dug |
|---|---|---|
| power on, 3600 frames, every frame | same | same |
| `play.txt` (a coin, a start, a game played), 10800 frames | same | same |
| the same with the Z80s' wait loops and LDIRs skipped (`-idle`) | same dump, 14 loops | same dump, 3 loops |
| the 51XX's instructions, the 4 frames it leaves RESET in | 8081, same | 9487, same |
| the 54XX's or 53XX's, the same frames | 54XX 9663, same | 53XX 11758, same |
| the 51XX's, the 4 frames the coin goes in | 13590, same | 13590, same |
| the 54XX's or 53XX's, the same frames | 54XX 16301, same | 53XX 16862, same |

Each frame's dump has the Z80s' RAM and registers, each MCU's registers
and its 64 nibbles of RAM, the 06XX's control, the 51XX's O and R/W
latches, the 54XX's command or the 53XX's O, and on Dig Dug the EAROM.
`--strict` means no difference in any byte of any frame. The traces are
MAME's debugger trace (`tools/mame-compare/mame-trace.sh`) of PA, A, X,
Y, PIO, TH, TL and the PC before each instruction, and they cover the
51XX's serial clock after its reset. The whole run takes about 2 minutes
on a Mac. The ROM sets stay out of the kit; set `ROMS` or `GALAGA_ZIP`
and `DIGDUG_ZIP`.
