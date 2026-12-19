# lib/arcade

What an arcade plugin needs around its board: the frame kernel's lists
with samples back to back, the SN76489 as a DAC, a Graphics II picture
sent 8 pixels at a time, the loop that runs the board a list at a time,
the coin switch, and the board's ROMs from the user's card. The cart's
arcade plugins each had their own copy. This is that code, with one API.

The board itself (its CPUs, video and sound chips) stays in the plugin.
`lib/arcade` only takes the board's picture and sound to the console.

| File | What |
|---|---|
| `arclist.h`, `arclist.c` | the kernel's costs, a list built and costed a command at a time, a back-to-back list with samples |
| `arcdac.h`, `arcdac.c` | samples (int16_t) to the SN76489's writes, with a soft knee and a fade-in after silence |
| `arcdac3.h` | the DAC's table, made by `tools/mkdac3.py` from `tools/ladder.json` |
| `arcscreen.h`, `arcscreen.c` | the picture wanted and the console's video RAM, and the lists that bring one to the other |
| `arcrun.h` | how far to run the board for each list, which VBLANK to draw, the lists run again, and the coin |
| `arcroms.h`, `arcroms.c` | the ROMs from the card by size and CRC-32, loose or zipped, through a scratch buffer, or from memory |
| `test.c` | the smoke test (`lib/test.sh`) |

Add the four `.c` files to the plugin's sources, with the SDK's
`swzip.c` for zips (`lib/` is on the include path already). The ROMs
need the card: `cvsd_use`, or the card feature (`docs/features.md`).

```cmake
target_sources(mygame PRIVATE
    ${PARROTCART_DIR}/lib/arcade/arclist.c ${PARROTCART_DIR}/lib/arcade/arcdac.c
    ${PARROTCART_DIR}/lib/arcade/arcscreen.c ${PARROTCART_DIR}/lib/arcade/arcroms.c
    ${PARROTCART_SDK}/sdk/swzip.c)
parrotcart_frames(mygame BACK_TO_BACK)
```

The lists' hot functions go in RAM on the cart (`.time_critical`).

## The loop

```c
#include "arcade/arcdac.h"
#include "arcade/arcroms.h"
#include "arcade/arcrun.h"
#include "arcade/arcscreen.h"

static arc_screen_t screen;
static arc_dac_t dac;
static arc_run_t run;
static arc_coin_t coin;
static arc_late_t late;
static uint8_t list[CVF_LIST_MAX];

// the ROMs: MAME's names, sizes and CRC-32s, and where each one goes
static const arc_rom_t roms[] = {{"tm1", 0x2000, 0x1551f1b9, maincpu}, ...};
// CMakeLists.txt: cvcart_plugin(... NEEDS /ARCADE/timeplt.zip)
bool menu;
uint32_t found = arc_roms_need(&fs, 0, CVPLUGIN_NEED0, "/TIMEPLT", "/TIMEPLT.ZIP", roms, n, buf, sizeof buf, tick, &menu);
if (found != ARC_ROMS_ALL(n)) {
    arc_roms_missing(roms, n, found, &first);   // ... say so ...
    if (menu) cvsd_need_bad(0);                 // the menu asks for another set next time
}

arc_screen_init(&screen);
arc_dac_init(&dac);
arc_run_start(&run, board_time(), ARC_CYCLES_Q16(BOARD_HZ), 2600, 4);
arc_late_start(&late, cvf_frames(), cvf_waiting());
for (;;) {
    coin_switch = arc_coin(&coin, coin_key_down);       // once a list
    board_run_to(arc_run_next(&run));                    // the board's VBLANKs call arc_run_vblank
    int k = arc_run_picture(&run, screen.dirty);
    if (k >= 0) draw(&screen, &kept[k]);                 // arc_screen_span + arc_screen_band
    const arc_pcm_t *p = arc_dac_samples(&dac, samples, ARC_PCM_N);
    size_t len = arc_screen_pcm_list(&screen, list, p);
    while (!cvf_publish(list, len)) cvf_task(time_us_32());
    arc_late_published(&late);
    // once a second, the note (32 characters at most): pictures a second,
    // and arc_late(&late, cvf_frames(), cvf_waiting()), the lists the
    // console ran again because the next wasn't there in time
}
```

`test/arcade` is this loop with a made-up board, and `test/run.sh
arcade` runs it on the console's model and in MAME. `arcade-late` makes
it late now and then, and checks the note's count against the model's.

## Plain lists: tones and noise

The loop above sends back-to-back lists with 100 samples each, so the
board's sound plays as it is. The samples take most of a list's time. A
plain list (`arc_screen_plain_list()`) has no samples and about three
times the room for the picture: a whole new screen takes 7 plain lists
and 21 with samples. Zaxxon's play area moves every other frame, and
plain lists are what let it show every step.

A plain list waits for the console's vertical blank, so there's one a
TV frame (`ARC_FRAME_T`, 59,736 cycles), not one every
`ARC_PCM_PERIOD_T` (60,359). `ARC_CYCLES_Q16()` and the lead in
`arcrun.h` are for back-to-back lists. With plain lists, give
`arc_run_start()` a frame's worth,
`(uint64_t)ARC_FRAME_T * BOARD_HZ * 65536 / ARC_CONSOLE_HZ`, and a lead
of 0. Or run one board frame for each list, as Zaxxon does. The game is
then 0.1% slower than the arcade (59.92 frames a second for 60) and no
frame goes unshown.

The sound then comes from the console's chip, played as tones and noise.
The plugin turns the board's sound into the SN76489's bytes for each
list. Zaxxon's `zxsnd.c` makes its twelve sounds that way, since MAME
plays recordings for them. Give the whole chip's bytes every list, so a
byte the console misreads lasts one list.

The bytes go at the start of the list, so the chip changes once a frame,
60 times a second. A sweep moves in 60 steps a second, and a vibrato or
a trill faster than about 30 Hz can't be played. Choose sounds that work
in those steps: slides of a few semitones a frame, noise for engines
and explosions, and beeps of whole frames. The noise can take its pitch
from the third tone (silent itself), so a roar can rise and fall.
Zaxxon's flight and explosions do that.

Use plain lists when the picture needs the room and the board's sounds
can be made again from tones and noise. A game whose sound is samples,
a DAC or speech, or one that must sound like MAME, needs back-to-back
lists.

## RAM

The ROMs as they are on the chips are often more than the board needs
and more than the cart can keep beside everything else. Read them into a
scratch buffer the game uses only later (the picture's), decode them
into the board's own arrays, and give the buffer back:

```c
size_t used = arc_roms_place(group, n, scratch);       // each one's `to`, one after another
uint32_t found = arc_roms_need(&fs, 0, CVPLUGIN_NEED0, "/GAME", "/GAME.ZIP", group, n,
                               scratch + used, room - used, tick, NULL);   // the zip's pieces after them
decode(scratch);                                        // decrypt, interleave, nibbles together
```

A set too big for the buffer goes in groups, each decoded before the
next is read over it. Popeye reads 70 KB that way through its 57 KB
picture buffer: the program, text and PROMs, then the sprites. A ROM the
board reads as it is can stay where it was loaded, with a pointer to it,
if nothing else uses that place.

Graphics ROMs can go straight into the PSRAM. Give each one a `to` in
`CVPSRAM_CACHED` (after `cvpsram_init()`), and `arc_roms_need()` reads
it there. Zaxxon keeps all of its ROMs in the PSRAM after its scaled
world and copies only the CPU's program into SRAM, since the CPU reads
it all the time. The characters, tiles and maps are read from the PSRAM
when a picture is drawn. That saved about 75 KB of SRAM.

The screen's copy can be lent as scratch before the game starts. An
`arc_screen_t` is about 25 KB, and Spy Hunter reads its last ROMs through
it. Afterwards, make it again with `arc_screen_init()`, draw what should
show, and call `arc_screen_unknown()`. The console still shows whatever
it showed, and the copy no longer says what that is, so every byte has
to go again. A screen with sprites calls `arc_screen_sprites()` again
too.

A bench for `tools/armcount` has no card: it gets the user's zip with
`--load bench_data=game.zip` into a fixed array. `arc_zip_size()` finds
where the zip ends in it, and `arc_roms_take_mem()` reads the ROMs from
it as `arc_roms_need()` does from the card (`docs/testing.md`, "Fast
enough on the cart").

## When the picture costs too much

Three helpers from the Galaga plugin, for a picture that doesn't fit in
a list's time:

- **Black runs left as they are** (`arc_black_t` in `arcscreen.h`). A bit
  for each 8-pixel run says it was drawn all black. A run that's black
  again is left: `arc_black_skip(&bw, a, black)` before
  `arc_screen_span`. Mark a band only if a run in it was drawn. Galaga's
  play area is mostly black, and the skip was one of the changes that
  took its average list from 156% of a list's time to 85% (with the wait
  loops skipped, the LDIRs taken whole and a faster MB88).
- **A picture a part at a time** (`arc_parts_t` in `arcrun.h`). The
  picture is cut into parts (Galaga's: the status rows, then 8 chunks of
  32 lines), all drawn from the same VBLANK's state. Each list draws the
  next parts while its time so far and each part's last cost fit in a
  budget (Galaga's is 13 ms of the 16.77), and one part anyway after a
  few lists that drew none. A new picture starts only when the last
  one's parts are done; `arc_run_wait()` counts the lists between.
  Galaga's power-on test drawn whole cost 18 ms a list on average and 40
  at worst; in parts, armcount counted no late list.
- **A cap on pictures.** Pass `busy` to `arc_run_picture()` also when
  fewer than 2 lists have gone by since the last picture, for 30
  pictures a second at most. Most games draw at 60, but the console
  can't take a busy screen's changes that fast, and the time goes to the
  board instead.

## A scrolling picture

When the background scrolls, every run of the screen changes at each
step. A picture made smaller also shimmers. The lines and columns left
out are different ones at each step, so a line of the map comes and
goes. What Zaxxon and Spy Hunter did about it:

- **Scale the map, not the screen.** Make the smaller map once, fixed to
  the map. The lines left out are then the same lines of the map
  wherever it is on the screen, and the picture moves as one piece. Spy
  Hunter keeps 4 of every 5 lines and columns, counted from the map's
  edge, not the screen's. Zaxxon makes its whole world (4,096 x 256, at
  3/4, with the board's diagonal shear) once at the start, in the PSRAM,
  in pieces of 8 ms with a bar on the screen.
- **Keep it as the console's bytes.** Zaxxon keeps every 8 x 1 run a
  picture can need as its pattern and colour bytes (590 KB of the
  PSRAM), and draws the background by copying 3,528 of them with
  `arc_screen_span_bytes()`. No colours are chosen while the game runs.
  Like `arc_screen_span()`, it keeps the console's bytes when they show
  the same 8 pixels.
- **Simple shapes cost fewer bytes.** The lists send only the bytes that
  differ, and a scroll changes the bytes along the edges of shapes. Big
  areas of one colour and edges along the scroll's direction stay the
  same bytes as they move. Most of Zaxxon's floor lines run along the
  flight. Spy Hunter draws its trees and the road's edges more simply
  than the arcade so they can scroll. Draw a step and read
  `arc_screen_backlog()` to see what it costs, against about 1,750 bytes
  in a plain list and 585 in one with samples.
- **Steps the lists can carry.** A step that needs more than a list is
  shown over two and tears. `arcrun.h` holds the next picture back
  until the last is all sent. Zaxxon's moves 2 pixels left and 1 down a
  step.

## Sprites

A board's moving characters can be the console's own 16x16 sprites, over
the picture, so they stay sharp where the picture's 8 pixels would run
their colours together. Give the screen a room for them after
`arc_screen_init()`, then each picture's sprites, the front first:

```c
static arc_sprites_t spr;               // 2.4 KB
arc_screen_sprites(&screen, &spr);
...
arc_sprite_t s[ARC_SPR_MAX];            // x, y: its top left on the TV; rows[r]: bit 15 its left pixel
...
arc_sprites_set(&screen, s, n);
```

R1 goes to $E2 (16x16) with the next list and every plain list. The
attributes are at $1B00 (R5 $36), the patterns at $3800 (R6 7), 64 of
them. A pattern goes to a slot that has it, or else to one no sprite
shows, the one let go longest ago first, before the attributes that show
it, so the console never shows a pattern half sent. A plain list puts
the changes in its blank part as far as they go; a list with samples
has no blank part, so they go in its first gaps, the attributes from the
end back, a sprite's 4 bytes in one run. Only the changes go. The TMS9918
shows 4 sprites on a line and no more: the plugin chooses which, and
draws the rest into the picture. `arc_screen_shown()` and
`arc_screen_wanted()` have the sprites in them.

`arc_sprites_set()` sends the sprites it's given, as they are. Choosing
them is the plugin's job. Zaxxon's `zxpic_sprites()` is an example:

- **Four on a line.** Count each line's sprites as they're added, the
  most important first (Zaxxon's: the enemy's shots, the plane, the
  cross, the player's shots, the shadow). One that doesn't fit is drawn
  into the picture.
- **One colour each.** A console sprite has one colour. A board sprite
  with more becomes one sprite for each colour, in the same place. When
  its lines have room for fewer, fold the colours left out into the
  first.
- **Clipped.** Clear a sprite's rows outside the play area and over
  anything it must not cover, such as the score panel. An x below 0
  uses the early clock (down to -32).
- **Drawn into the picture.** A sprite that didn't fit is drawn with the
  background, in the next picture. The console's sprites move 60 times
  a second, and the picture changes as often as the lists can carry it.

```c
uint8_t on_line[ARC_H + 16] = {0};
for (each board sprite, the most important first) {
    int room = 4;
    for (int r = 0; r < 16; r++)
        if (y + r >= 0 && y + r < ARC_H && 4 - on_line[y + r] < room) room = 4 - on_line[y + r];
    if (room < 1) { draw_into_picture(it); continue; }
    for (each of its colours, up to room) {
        out[n] = (arc_sprite_t){x, y, colour, rows};    // rows clipped
        for (int r = 0; r < 16; r++) if (y + r >= 0) on_line[y + r]++;
        n++;
    }
}
arc_sprites_set(&screen, out, n);
```

## When the console misreads a byte

Now and then the console reads a byte of a list wrong off the cart's
bus. A wrong video RAM byte is a stray block. A wrong address byte can
become a VDP register write: a green border, or a table moved, which
turns the whole screen to garbage until something writes the register
again. The lists send the pattern and colour tables again only when the
picture is still, and never the names, the sprite table's end ($1B00)
or the registers.

`arc_heal_t` (`arcscreen.h`) sends them a little at a time. Before each
back-to-back list, `arc_heal_tables()` forgets a few places of the
tables (32 in Galaga), so they go again with the changes. After it,
`arc_heal_list()` puts one VDP register (at the frame kernel's value) in
its blank part and a run of the names and $1B00 in place of two of its
runs near the start. The register costs 114 cycles and the run 4 bytes
less (124), so the list's length and its samples move by 10 cycles at
most (the samples before that run come 114 late). Wait for
`arc_heal_busy()` instead of `screen.dirty` before a new picture, so the
places forgotten don't hold the pictures up.

```c
arc_heal_t heal;
arc_heal_init(&heal);
...
int k = arc_run_picture(&run, arc_heal_busy(&heal, &screen));
...
arc_heal_tables(&heal, &screen, 32);
size_t len = arc_heal_list(&heal, &screen, list, arc_screen_pcm_list(&screen, list, p));
```

`lib/test.sh` breaks a register, the names, $1B00 and a few table bytes
in its model of the console. The registers are right again in 8 lists,
the names and $1B00 in 129 (about 2 seconds) and the tables in 107. In
busy play it costs Galaga about a fifth of its pictures.
`tools/mame-heal.sh` tries it on a plugin's own lists in MAME: it breaks
the console's VDP partway through, makes some lists late, and checks
that the registers and tables end up as in a clean run.

A plugin that sets a register of its own (`arc_list_reg`) puts its value
in `heal.regs`, or the heal puts the kernel's back.

With sprites on, the heal sends R1 as $E2, its names run stops at $1AFF,
and every 4th list it sends the sprites' tables again a piece at a time:
all the attributes, then each pattern a sprite shows, in turn. It never
replaces a run of theirs. `lib/test.sh` breaks an attribute, a pattern a
sprite shows and R1: all are right again in 20 lists.
`tools/mame-heal.sh` judges the registers against a clean run's, so R1
at $E2 passes, and it says which registers the plugin sets itself.

A pattern byte the screen's copy of the console (`vram_pat`) has as
wanted is on the console. The heal forgets a byte by making its copy
`~want`, so a byte still to go whose new want is its copy goes anyway.
Before, a forgotten byte that came to be wanted as `~` what it was
counted as sent, and the console showed it inverted until it changed or
the heal came round to it again.

`arc_screen_shown()` draws the screen's copy of the console. A byte the
heal has forgotten has its copy made wrong on purpose (`~want`, and
colour 0), so `arc_screen_shown()` shows it wrong until it's sent again,
though the console most likely shows it right. A test that compares
pictures with the heal on should use `arc_screen_wanted()`, or wait for
`arc_screen_backlog()` to reach 0.

## A board model on the Mac

A Mac model of the board that reads its ROMs from a zip in memory
(`arc_roms_take_mem`) builds `arcroms.c` with `-DARC_ROMS_NO_CARD`.
That leaves out `arc_roms_load()` and `arc_roms_need()`, so it needs the SDK's `swzip.c` and
`-I sdk/firmware/revc/sdk`, but not `cvsd.h`'s file system or the menu's
`cvsd_need()`. A model that links the whole of `arcroms.c` against stubs
of fsro's functions instead, as some plugins' older ones do, breaks on
`cvsd_need()` since `arc_roms_need()` came in (firmware 1.11's NEEDS):
build it with `-DARC_ROMS_NO_CARD` and drop the stubs. `lib/dips`'s
`dips.c` builds on its own for such a model; `dipscard.c` is the card's
side and wants `cvsd_need()` too.

## The numbers

A list with samples holds `ARC_PCM_N` (100) of them, and its commands
come to `ARC_PCM_LIST_T` (59,900 cycles) by `gbkernel.asm`'s header. The
console then plays 100 samples every `ARC_PCM_PERIOD_T` (60,359), about
5,930 a second (`ARC_PCM_RATE_Q8`). MAME 0.288 runs each sound byte a
cycle faster than the header counts, so the list is long enough there
too for up to `ARC_PCM_BYTES_MAX` (520) sound bytes; a list has about
450. The plugin's own count of a list must not start late: Time Pilot
counted from cycle 357, came to 60,036, and MAME waited after most of its
lists (`references/porting.md`, "Lists back to back").

A picture that changes more than a list can carry goes over several
lists, and `arcrun.h` makes the next picture only once the console has
the last one, or every `skip` lists (4 above). The game runs at its own
speed meanwhile. A whole new screen (12,288 bytes) takes 7 plain lists,
or 21 lists with samples (`lib/test.sh`'s figures).

## Where it came from

The cart's Donkey Kong, Time Pilot and Mappy plugins share this code,
and Pac-Man's and Q*bert's lists and DAC came before them. `arcrun.h`
is Time Pilot's `tprun.c` and Mappy's `mprun.c`. `arcroms.c` reads zips
by PKWARE's APPNOTE, with the SDK's `swzip_inflate`. All of it is the
Parrot Cart contributors' own, under the kit's MIT license.

## How it was checked

`test.c` (`lib/test.sh`) checks:

- each list's cost against the kernel's rules, as `test/host/host.c`
  counts them, and that a list with samples is over a frame by MAME's
  count;
- that sample k starts within 9 cycles of where it should;
- the picture, through a model of the console's video RAM: plain lists,
  lists with samples, the change from one to the other, any colours,
  runs given as the console's bytes (kept when they show the same
  pixels), and a console whose tables are unknown;
- the DAC's bytes;
- the ROMs from stored and deflated zips, loose files, a wrong CRC-32, a
  file twice, and one too big;
- the loop's VBLANK slots and the coin switch;
- the black-run skip, the heal (a broken register, names, $1B00 and
  table bytes put right, the lists still well-formed and long enough),
  and the parts' budget and stuck rule;
- 14 sprites moving over a picture for 120 lists, plain and with
  samples: after each list the model of the console shows what the
  screen thinks it shows, and in the end what's wanted; then the heal
  puts a broken attribute, pattern and R1 right.

`test/run.sh arcade` runs `test/arcade` on the console's model and in
MAME: 162 lists back to back in 3 seconds, none waited for, the same
picture in both, a coin, and the message when a ROM is missing.

The lists and the DAC are Time Pilot's and Mappy's, with the list's
length set as above. The table in `arcdac3.h` is the same as theirs,
byte for byte.
