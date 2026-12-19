# lib/avgdvg: Atari's vector generators

MAME 0.288's `avgdvg` devices in C: the DVG (Asteroids, Asteroids
Deluxe, Lunar Lander) and the AVG with its variants (Battlezone, Red
Baron, Tempest, Major Havoc, Star Wars, Quantum). The state machine
steps through its PROM as MAME's does, a slice of 10,000 cycles of
12.096 MHz at a time on a timer, so the done bit the CPU reads rises on
the same cycle as MAME's. The vectors come out as MAME's vector device
gets them, clipped, for the board to draw. `vgdraw` draws them into the
TMS9918's bitmap.

| File | What |
|---|---|
| `avgdvg.h`, `avgdvg.c` | the vector generators |
| `vgdraw.h`, `vgdraw.c` | the points as lines one pixel wide in the console's Graphics II bitmap |
| `test.c` | the smoke test (`lib/test.sh`) |
| `proof/` | MAME's own `avgdvg.cpp` beside this one (`fuzz.sh`), through a small shim of MAME's framework |

## Where it came from

MAME's `src/devices/video/avgdvg.cpp` and `avgdvg.h` (copyright-holder
Mathis Rosenhauer, with thanks to Eric Smith, Brad Oliver, Bernd
Wiebelt, Aaron Giles and Andrew Caldwell; BSD-3-Clause), line for line:
the state machine, each type's handlers and `vg_flush`'s clipping.
MAME's classes are one struct here, and its virtual handlers a switch on
the type. The Star Wars plugin (parrot-plugin-starwars) has its own C
AVG for Star Wars alone, inside `sw.c`. This one is general, and
`vgdraw.c`'s line code is that plugin's `swcv.c`'s.

One addition: the DVG draws a vector at once (the same counts, worked
out) when nothing on its way can be clipped, and a step at a time as
MAME does otherwise, or always with `v->exact`. The AVG types step as
MAME does.

## Using it

A board on lib/sched gives it two timers, its memory and the screen:

```c
#include "avgdvg/avgdvg.h"

static avgdvg_t vg;
static int t_run, t_halt;                 // sched_timer_alloc(run_cb), (halt_cb)

static uint8_t vec_rd(avgdvg_t *v, uint32_t a) { return bus_rd((uint16_t)a); }
static void vec_timer(avgdvg_t *v, int which, int64_t delay, int param) {
    sched_timer_adjust(which == AVGDVG_TIMER_RUN ? t_run : t_halt, delay, param, SCHED_NEVER);
}
static void run_cb(int param) { avgdvg_run_timer(&vg); }
static void halt_cb(int param) { avgdvg_halt_timer(&vg, param); }

avgdvg_init(&vg, AVGDVG_DVG, prom);       // the state machine's PROM, 256 bytes from the set
vg.rd = vec_rd;
vg.membase = 0x4000;                      // where the vector RAM is in the CPU's space
vg.timer = vec_timer;
vg.add_point = point;                     // each point, MAME's add_point
vg.clear_list = clear;                    // a new picture starts
avgdvg_screen(&vg, 522, 1566, 394, 1182); // the screen's visible area (the driver's set_visarea)
// the CPU's side: avgdvg_go() at the go address ($3000), avgdvg_reset(),
// and avgdvg_done() for the done bit (active low in Asteroids' IN0 bit 2)
```

The times are attoseconds (lib/sched's), a 12.096 MHz cycle each
(`AVGDVG_ATTOS`, MAME's `attotime::from_hz(12096000)`). The AVG types
need more of the board: `colorram` (or `colorram16`), `bank_region`,
`rd16` (Quantum), `flip_x` and `flip_y`, as the driver connects them.
`lib/m6502/proof/astdelux.c` is a whole board.

`AVGDVG_MAXVECT`, MAME's 10,000 points between flushes at 20 bytes each,
is 200 KB. Build with `-DAVGDVG_MAXVECT=1024` or so: MAME drops the
points past it and so does this, so keep it above the most a game holds.
Asteroids Deluxe holds at most 799 over 6,000 frames (`astdelux -speed`
says).

## Drawing

`vgdraw` draws as `references/porting.md` says for vector games: a line
one pixel wide from each point to the next, into a 256 x 192 bitmap, the
colour drawn last winning in each 8-pixel row.

```c
#include "avgdvg/vgdraw.h"

static vgdraw_t d;
vgdraw_init(&d, 1045, 789);               // the visible area in MAME's units: 1566 - 522 + 1, 1182 - 394 + 1
static void point(avgdvg_t *v, int x, int y, uint32_t rgb, int intensity) { vgdraw_point(&d, x, y, rgb, intensity); }
static void clear(avgdvg_t *v) { vgdraw_clear(&d); }
// d.pat and d.col are the VDP's pattern and colour tables (6,144 bytes each,
// the names 0-255 three times); send the 8-pixel rows that changed
```

MAME's points are 16.16, relative to the visible area's corner, so
`(x >> 16)` runs 0 to 1045 in Asteroids. `d.colour[]` maps MAME's
colour (its R, G and B top bits) to a TMS9918 colour byte; the DVG's are
all white. Lines dimmer than `d.min_intensity` aren't drawn.

## What it costs on the cart

`avgdvg.c` is 5.7 KB of Thumb code at `-O2` (7.3 KB at `-O3`), and
`vgdraw.c` 1 KB. RAM: the points held (`AVGDVG_MAXVECT` x 20 bytes) and
`vgdraw_t`'s 12 KB. Asteroids Deluxe's DVG costs 2.3 ms of each
16.77 ms list at 150 MHz on average, and drawing its lines 0.5 ms
(`lib/m6502/proof/bench.c`).

## How it was proven

The smoke test checks the DVG's vectors drawn at once against a step at
a time (300,000 vectors, half of them near the edges), 600 programs
from random PROMs on every type, `vg_flush`'s clipping, and vgdraw's
lines:

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers \
    -I lib -o /tmp/avgdvg-test lib/avgdvg/test.c && /tmp/avgdvg-test
```

`proof/fuzz.sh` builds MAME's own `avgdvg.cpp` against a shim of the
few framework pieces it uses, and runs it beside this one on random
vector memory: the DVG with its real PROM (from the user's set), the
AVGs with random PROMs, which drive every handler. Each timer adjust,
point, clip, clear and done bit must be the same in the same order, and
so must the points held between flushes, after each step:

```sh
MAME_SRC=... tools/mame-src.sh get 'src/devices/video/avgdvg*'
MAME_SRC=... lib/avgdvg/proof/fuzz.sh astdelux.zip
```

Over 2,100 trials (300 a type) that is 1,232,195 events, 581,374 of them
points, and 24,824,071 points held.

The Asteroids Deluxe board (`lib/m6502/proof`) runs MAME's `avgdvg.cpp`
beside lib/avgdvg in the game itself (`-mamevg`), with the CPU checked
against MAME's trace instruction by instruction: over 6,000 frames,
6,728,439 events the same, 6,597,692 of them points.
