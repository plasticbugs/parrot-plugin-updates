# lib/tms9918

For a machine with the console's video chip, a TMS9918A: a ColecoVision
(with or without the Super Game Module), an MSX1, an SG-1000. `tms.c` is
the emulated machine's chip as its program sees it, and `mirror.c` copies
that chip's video RAM and registers to the console's, one frame kernel
list a frame. Nothing is drawn on the cart. The console's chip draws the
picture, so it comes out as the machine would show it, sprites and all.

| File | What |
|---|---|
| `tms.h`, `tms.c` | the emulated chip: the two ports, the address and read-ahead, the registers, and the status byte (F, 5S, C and the fifth sprite's number) worked out a line at a time, as MAME's is |
| `mirror.h`, `mirror.c` | the lists: what changed in video RAM and the registers, most visible first, within each list's budget, and what the console should already hold, sent again |
| `test.c` | the smoke test (`lib/test.sh`) |
| `bench.c` | the cost on the cart, for `tools/armcount` |

## Using it

```cmake
target_sources(mygame PRIVATE ${PARROTCART_DIR}/lib/tms9918/tms.c ${PARROTCART_DIR}/lib/tms9918/mirror.c)
parrotcart_frames(mygame)        # or parrotcart_frames(mygame CONTROLLER2): then m.start_t = 660
```

```c
#include "tms9918/mirror.h"
#include "tms9918/tms.h"

static tms_t vdp;                   // the machine's chip
static mirror_t mirror;             // the console's, as the lists leave it
static uint8_t list[MIRROR_LIST_MAX];

tms_reset(&vdp);
mirror_reset(&mirror);
```

### The ports

| Machine | Data | Control and status | The chip's interrupt |
|---|---|---|---|
| ColecoVision | even ports in $A0-$BF (games use $BE) | odd ports in $A0-$BF ($BF) | NMI |
| MSX | $98 | $99 | INT |
| SG-1000 | even ports in $80-$BF ($BE) | odd ports in $80-$BF ($BF) | INT (the pause button is the NMI) |

That is MAME 0.288's `coleco.cpp` (`map(0xa0, 0xa1).mirror(0x1e)`),
`msx.cpp` and `sg1000.cpp`. A ColecoVision board with `lib/z80lite`
(for the status a line at a time, add the beam: "The status", below):

```c
static uint8_t cv_in(z80lite_t *z, uint16_t port) {
    if ((port & 0xE0) == 0xA0) {
        if (!(port & 1)) return tms_read_data(&vdp);
        const uint8_t s = tms_read_status(&vdp);
        z80lite_set_nmi(z, tms_irq(&vdp));          // F cleared
        return s;
    }
    ...                                              // the controllers at $E0-$FF
}

static void cv_out(z80lite_t *z, uint16_t port, uint8_t v) {
    if ((port & 0xE0) == 0xA0) {
        if (port & 1) {
            tms_write_ctrl(&vdp, v);
            z80lite_set_nmi(z, tms_irq(&vdp));      // R1's interrupt bit may have changed
        } else {
            tms_write_data(&vdp, v);
        }
    }
    ...                                              // the SN76489 at $E0-$FF, the controllers' mode at $80 and $C0
}
```

### The interrupt

`tms_irq()` is the chip's INT pin: F set and R1's bit 5 on. Look at it
again after `tms_vblank()`, after each control write (R1 may have
changed) and after each status read (F cleared).

- MSX, SG-1000: it is the Z80's INT, a level. `z80lite_set_irq(z,
  tms_irq(&vdp))`, or `z80_set_irq(cpu, ...)` with `lib/z80`.
- ColecoVision: it is the Z80's NMI, which fires as the line rises.
  `z80lite_set_nmi()` and `lib/z80`'s `z80_set_nmi()` both take one NMI
  for each rise, so pass them the line every time. A game that doesn't
  read the status gets no more NMIs until it does, and one that turns
  R1's bit 5 on while F is set gets an NMI at once. That is how a
  ColecoVision behaves, and games count on both.

### A frame

The MSX plugin's frame, which other machines can copy:

1. `tms_vblank(&vdp)`, then the interrupt line as above.
2. The CPU runs a whole frame: 59,736 cycles (262 lines of 228) at
   3,579,545 Hz.
3. The sound bytes (`lib/ay2sn`), then `mirror_frame()`.

The picture is the same whenever the program changed things: the console
shows video RAM and the registers as they were when `mirror_frame()` ran.
The status isn't (below).

### The status

The chip works the status out a line at a time as it draws, and `tms.c`
does it the same way, as MAME 0.288's `tms9928a.cpp` does:

- At each of the 192 picture lines the chip looks through the sprite
  table and stops at the end mark (Y 208), at the line's fifth sprite,
  or after all 32. Where it stopped is the line's number.
- While 5S is clear, each line puts its number in bits 0-4. A fifth
  sprite on the line sets 5S, but only while F is clear: a program that
  hasn't read the status since the last vblank gets no 5S.
- Two of the line's first four sprites with a pixel at the same place on
  the screen set C, whatever their colours (colour 0 too).
- A status read clears F, 5S and C and leaves the last line's number in
  bits 0-4 (`vdp.fifth`).
- In text mode a line's number is 31 and the status stays as it is. With
  the screen off the lines change nothing.

When each line is worked out depends on `vdp.beam`. Set it, after
`tms_reset()`, to a function that says how many picture lines (0 to 192)
the chip has drawn this frame, and the lines are worked out as the beam
passes them: before each status read, and before each write that changes
what the lines after it see (a byte of the sprite table or of the sprite
patterns, R1, R5 or R6). A program that reads the status mid-picture, or
moves its sprites mid-picture and reads C or 5S, then sees what it would
on the machine. Pitfall II's collision bit needs it to match MAME.

`tms_lines_by(now, f_at)` is that count from the CPU's cycle and the
cycle this frame's F comes at. The chip looks at line y's sprites
`(193 - y) * 228` cycles before F (MAME times both at the line's 37th
pixel). On a ColecoVision F first comes at cycle 57,252 from power on,
and every 59,736 after (`tools/mame-compare/README.md`, "Frame timing").
Call `tms_vblank()` at the cycle F comes, and move `f_at` on to the next
F before the CPU runs again, so the new frame's lines start from 0. With
`lib/z80`:

```c
static uint64_t next_f = 57252;                     // a ColecoVision's first F
static int beam(void *ctx) { (void)ctx; return tms_lines_by(z80_total(0), next_f); }

tms_reset(&vdp);
vdp.beam = beam;
// each frame: the Z80 to next_f, then
tms_vblank(&vdp);
next_f += 59736;
z80_set_nmi(0, tms_irq(&vdp));
```

Without `beam`, `tms_vblank()` works out the whole frame's lines at once
from the sprite table as it is then. That costs less, and a game that
reads the status in its interrupt and doesn't move sprites mid-picture
sees the same. A program that polls the status during the picture (for
a split screen), or moves sprites mid-picture and reads 5S or C, sees the
frame's end. A board that writes `vdp.vram` or `vdp.reg` itself, not
through the ports, sets `vdp.spr_stale = true` after it.

### A list

```c
// each frame, once the last list has been taken
const size_t n = mirror_frame(&mirror, &vdp, psg, npsg, list);
waiting = !cvf_publish(list, n);
// and while waiting: cvf_publish(list, n) again, every pass, until it's taken
```

- One `mirror_frame()` for each list. The sound bytes go first (command
  2), then the registers, then the video RAM runs.
- Never drop a list. `mirror` counts it as run as soon as it's made, so
  offer the same one again until `cvf_publish()` takes it, and make the
  next one after that.
- The budget is the template's, by `gbkernel.asm`'s costs: the vblank
  part ends by 13,960 cycles (the vblank's 15,960 less 2,000) and the
  list by 55,736 (the frame less 4,000). A byte costs 23 cycles in the
  vblank and 31 after it, and each run 106 more, so a list carries about
  1,800 bytes. A program can write about 2,800 bytes a frame (OTIR), so a
  big change takes a few lists.
- What goes first, while the list has room: the registers that changed;
  the sprite attributes, then the names (in the vblank, so sprites and
  tiles move with the TV frame); the patterns, colours and sprite
  patterns the registers point at; then the rest of video RAM, a little
  each list, from where the last one stopped.
- A table base register (R2 to R6) that moves waits, up to 4 lists,
  until the table where it now points has arrived.
- A program that turns its screen off (most do while they fill video
  RAM) and back on while more than 1,400 bytes are still to go gets the
  console's screen held off until they have arrived, for up to
  `MIRROR_HOLD_FRAMES` (20) lists.
- On the console, R1 always has 16K and the frame interrupt on (the
  kernel needs its NMI), and R0's external video bit is off.
- A list starts 480 cycles into the frame (`m.start_t`). With
  `parrotcart_frames(mygame CONTROLLER2)` the kernel reads controller 2
  first, so set `mirror.start_t = 660` after `mirror_reset()`.
- For the note: `mirror.bytes` (video RAM bytes in the last list),
  `mirror.cost` (its cycles), `mirror.backlog` (bytes still to send),
  `max_cost`, `max_backlog` and `frames_behind`.

### The heal

The console can't be asked what its video RAM holds. A byte it reads
wrong off the cart's bus goes into its video RAM wrong, and the mirror
still thinks it's right. So when everything that changed has been sent,
a list carries up to `MIRROR_REFRESH_BYTES` (512) bytes of what the
console should already hold, from where the last list's slice ended, and
one register, in turn. With nothing else to send, all 16K go round in 32
lists, about half a second. The slice only uses the first half of the
frame, so a list that was long already stays as it was.

### More than 4 sprites on a line

The console's chip draws 4 sprites on a line and leaves out the rest,
as the machine's did. A game that puts more on a line loses them for as
long as it keeps them there, unless it changes their order itself, as
many do. Set `m.sprite_turns = true` after `mirror_reset()`, and when the
game keeps a sprite off a line, each list sends the sprite table in
another order, so the ones left out take turns with the others. Every
sprite is seen, and the crowded lines flicker.

Sprites take turns only when all of these hold, worked out each list:

- The table in the game's own order leaves out a sprite with a colour.
  Sprites of colour 0 take their place on a line, as on the chip, but
  one of them left out doesn't count: many games park unused sprites,
  invisible, on one line (Super Pac-Man parks up to 32).
- The same sprite (its pattern and colour, within 8 pixels of where it
  was) was left out the list before too.
- The game hasn't changed its table's order for `MIRROR_TURN_CALM` (60)
  lists. A list where 2 or more sprites with a colour are at another
  place in the table than the list before counts as a change. A game
  that flickers its own sprites does that, and turns on top of its own
  flicker make it worse: shmup went from 192 frames losing a sprite to
  401, Burgertime's two-frame flicker to 8.

The turns:

- Turn 0 is the table as it is. Each turn after it starts at the first
  sprite with a colour the turn before left out, and the rest follow in
  the table's order, round to the start. With 8 on a line that is two
  turns of 4, with 6 three turns, each sprite in two of them, with 12
  three turns. A turn that leaves none with a colour out ends the round.
- A sprite at the same place as the one before it in the table (two
  sprites over each other for a third colour) stays with that one, so a
  turn doesn't start between them and they keep their order.
- When none are kept out the table goes as it is, and the lists are the
  same byte for byte as with the switch off.
- Only the console's copy changes. The machine's table, and the status
  the program reads (5S and the fifth sprite's number), are as on the
  machine.

The turn is worked out from the table each list, so sprites that move
are followed, and turning the switch off puts the machine's order back
in the next list. Turned on again, it waits 60 lists before the first
turn. Leave it for the player to turn off: a game that hides sprites
with the limit on purpose (blank sprites on a line to cover a border)
shows them flickering.

## Where it came from

The cart's MSX plugin (`parrot-plugin-msx` at 1909886, version 0.1.5,
`src/tms.c` and `src/mirror.c`). The plugin as a whole is GPL-3.0
because of its Z80 core, but these files were written for Parrot Cart
and are MIT here. The status a line at a time came later, from the
Super Game Module plugin's `src/cv.c` (MIT), which matched MAME 0.288
frame for frame on seven games with it. MAME's `tms9928a.cpp` (BSD
3-Clause) is what it follows; no code was taken from it.

What changed on the way:

- The MSX became the emulated machine and `msx.h` is gone.
  `HOLD_FRAMES` and `REFRESH_BYTES` are `MIRROR_HOLD_FRAMES` and
  `MIRROR_REFRESH_BYTES`, and a list's start is `m.start_t` (480, as it
  was, or 660).
- `test.c` found two bugs, fixed here:
  - A table smaller than a 64-byte block (Graphics I's colour table is
    32 bytes) marked its whole block as sent, so the other half of that
    block never reached the console and the backlog never got to 0. Now
    only the blocks a table fills are left out of the scan of the rest.
  - A sprite with the early clock at X 0 (32 pixels left of the screen)
    was masked by a shift of 32 bits, which C leaves undefined. The M33
    gave 0 (no collision) and a Mac gave no shift at all (a collision
    off the screen). It's 0 everywhere now.
- Nothing else. With both fixes undone, the lib and the MSX plugin's
  files gave the same lists, status bytes and reads, byte for byte, over
  three runs of 20,000 frames of random traffic (17 MB each).

## How it was checked

In the MSX plugin (its `docs/design.md`):

- `test/carts/video.asm` on the emulated MSX against openMSX: the status
  bytes the BIOS read, and the console's picture, pixel for pixel.
- `test/stats` on 26 games for a minute each: every frame that ended
  with no backlog left the console's video RAM the same as the MSX's,
  and every list kept to its limit. A list carried 13 to 99 bytes of
  video RAM on average, and a game fell behind in 13 frames of the 3,600
  at most, nearly all at scene changes. With one byte in 10,000 misread, the
  longest a wrong byte lasted went from 3,586 frames to 53 with the heal.
- R-Type, Boulder Dash and Nemesis 2 for 30 seconds each through the
  real kernel in MAME (`tools/mame-replay.sh`): every list ran within its
  frame, and MAME's picture was the model's.

Here, `test.c` (`lib/test.sh` runs it):

- The ports: writes, reads and the read-ahead, the address's wrap, the
  register masks, a status read resetting the control pair, INT as F and
  R1's bit 5 change.
- Sprite tables made by hand (22 checks): five on a line and the
  fifth's number, the first such line winning, $D0 ending the table,
  sprites above the top, collisions by one pixel and not, the fifth
  sprite not colliding, the early clock and the right edge, 16x16
  magnified, a blanked screen and text mode, 5S not yet read, and a
  read leaving the last line's number. Then 40,000 random tables against a model
  of MAME 0.288's `tms9928a.cpp`, which works the status out line by
  line: every status the same (27,489 with 5S, 25,536 with C).
- With the beam (14 checks): sprites that touch until line 104 and are
  then moved apart give C (and without the beam, not); moved together
  after their lines were drawn, C the frame after; F unread, no 5S but
  the number; reads mid-picture; the screen off, text mode and R5 moved
  mid-picture. Then 20,000 frames of random tables with up to 8 changes
  each at random lines, through the ports (sprite bytes, sprite
  patterns, R1, R5, R6, status reads, F set and not), against a model of
  `tms9928a.cpp`'s `update_line` run a line at a time: every read, and
  every frame's status and number, the same (9,896 reads mid-picture,
  8,636 frames with 5S, 5,553 with C).
- 4,000 frames of random traffic as games make it (scenes filled with
  the screen off, sprites, names, tables flipped, registers, reads), and
  1,000 more with lists from 660. Every list is checked against the
  kernel's rules and costs and run on a model of the console. The
  mirror's copy is the console's every frame, the console is the
  machine whenever the backlog is 0, and the two are the same within a
  frame of the traffic stopping. The longest list is 55,736 cycles and
  the longest vblank part 13,960, the limits exactly.
- The hold: 16K new with the screen off and back on keeps the console's
  screen off 8 lists, and 20 when the program never lets it catch up. A
  moved name table waits until its names are there.
- The heal: the same traffic with one byte in 2,000 misread (data bytes
  and register values): a wrong byte lasted 53 frames at most. With the
  traffic stopped, video RAM was right 26 lists after the backlog went
  and the registers after 1 (the test allows 32 and 8).

- Sprites taking turns: 5, 6, 8 and 12 on a line, 8x8 and 16x16
  magnified, each list drawing 4 on the line on a model of the console's
  chip and every sprite seen within a round, the sprites on other lines
  every list, the console's table always the machine's in another order;
  sprites in pairs at one place kept whole and in order; 4 or fewer on a
  line, and the switch turned off, giving the machine's table. Then 2,000
  frames of the random traffic with the switch on, checked as above
  against the table as it was sent. With the switch off, the old
  `test.c` gives the same output as before, line for line.
- When sprites don't take turns: a game turning its own table by 2 each
  frame (Burgertime's way) and by 1 (shmup's way), never turned, each
  sprite unseen as long as the game has it; the first turn 61 lists after
  the game's flicker stops; 4 sprites with colours and 10 of colour 0
  after them on one line (Super Pac-Man's way), never turned; two the
  game moves onto a full line by turns, never turned. And 3 with colours
  behind 3 of colour 0 do take turns, each seen within 3 lists, a turn
  never starting at one of colour 0.

`/tmp/tms-test 100000 7` (the build line is at the top of `test.c`)
runs longer, with another seed. Before the first commit it ran 40,000
frames on three more seeds: the longest a wrong byte lasted with traffic
was 84 frames.

## Cost on the cart

`tools/armcount` on `bench.c`: each list a game's frame (the sprite
table, some names, now and then some patterns, the AY's registers), and
every 300 frames a scene change written over 6 frames with the screen
off. Built as an emulator is (`-O3 -fno-data-sections`), with
`lib/ay2sn`:

```sh
tools/armcount/build.sh /tmp/tmsbench.elf lib/tms9918/bench.c --hot lib/tms9918/tms.c lib/tms9918/mirror.c lib/ay2sn/ay2sn.c
~/armcount-venv/bin/python3 tools/armcount/armcount.py /tmp/tmsbench.elf --lists 1800 --from 20
```

| | Time a list at 150 MHz |
|---|---|
| on average | 0.45 ms |
| 99% of lists | under 1.97 ms |
| the worst (the lists while the console catches up after a scene change) | 2.57 ms |

With `-DBENCH_TURNS` (after the `--`) the switch is on. The bench's
random tables crowd lines in most lists but change every frame, so they
hardly ever take turns: 0.52 ms on average and 2.63 ms at worst, the
cost of watching for a sprite kept out. With `-DBENCH_TURNS=2` the
sprite table is 32 sprites drifting through 56 lines in the same order,
which take turns in 1,493 lists of 1,800: 0.63 ms on average, 2.65 ms at
worst (0.58 ms on average before sprites waited to be kept out).

The bench has no beam: `tms_vblank()` works out each frame's lines. The
status a line at a time cost 0.01 ms a list on average over the status
once a frame before it, and 0.11 ms in the worst list, most of it a test
for the beam in each of a scene change's 2,731 writes a list. With the
beam, each write that changes a byte of the sprite table or patterns
also asks the board where the beam is.

That includes the bench's writes through `tms_write_data()`. The code is
8.1 KB at `-O3` (`tms.c` 2.8 KB, `mirror.c` 5.3 KB; `lib/ay2sn`'s is
4.4 KB). A `tms_t` is 17.6 KB, with 1.1 KB of it the sprites on each
line, a `mirror_t` 16.9 KB, and the list 4 KB.
