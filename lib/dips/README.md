# lib/dips

An arcade board's DIP switches on a settings page of the plugin's own,
and kept on the card. Keypad 3 (or a USB pad's Home button) opens the
page in any arcade plugin that has it. The game stops, the screen shows
the switches by MAME's names, the stick picks one and changes it, and
fire or 3 goes back to the game. The page closes when the button is let
go, so the game doesn't see the press (no jump or shot as it comes
back). Keypad 0 puts back the factory's settings.

The page is drawn in the cart's 8x8 font, never from the game's own test
screens, which are often too small to read once the picture is scaled to
the console. A game that keeps its settings in battery-backed RAM and
changes them in its own service mode (Robotron's CMOS) is another matter:
see "Settings kept in NVRAM" below.

| File | What |
|---|---|
| `dips.h`, `dips.c` | the table's types, the page's keys and lines, the file's bytes |
| `dipscard.h`, `dipscard.c` | `<set>.dip` on the card, beside the set, and the page in the plugin's loop (`dips_frame()`) |
| `dipsarc.h` | the page on lib/arcade's `arc_screen_t`, in `font8` (header only) |
| `test.c` | the smoke test (`lib/test.sh`) |
| `../../tools/mkdips.py` | the table, from `mame -listxml SET` |

## The table

`tools/mkdips.py` writes it from MAME, the version the plugin was
checked against:

```sh
tools/mkdips.py digdug --title "DIG DUG" -o src/digdug_dips.h
```

It keeps the switches a player would change (lives, bonus, difficulty,
demo sounds, coin A) and leaves out the ones the plugin decides or a
player shouldn't touch: Cabinet, Service Mode, Freeze, Flip Screen, Rack
Test and other cheats, Unused and Unknown, MAME's video settings, and
Coin B (the cart's coin keys are coin 1's). Those bits stay as the plugin
sets them. A kept switch's cheat settings are left out as well (Time
Pilot's Lives "255 (Cheat)"), but for the factory's. `--hide` and
`--show` change the choice. The game's own switches come first, the
coins' last.

Each setting keeps MAME's value and label, and MAME's conditions: Dig
Dug's Bonus Life reads differently with 5 lives, and the page follows.
Names are up to 11 characters, labels up to 17 and the title up to 20,
in the font's characters, so the page stays in columns 1-30. The tool shortens long ones a step at a time ("Coins" COIN,
"Credits" CRED, "Every 70K" +70K), and stops with a list of what still
doesn't fit, for `--name "Allow Continue=CONTINUE"` or `--label`.

The set must be the plugin's first `NEEDS` file's name (`digdug` for
`/ARCADE/digdug.zip`), or a clone of that set (`mariof` for
`/ARCADE/mario.zip`): the menu makes the file by that name, and the
table's set is that name (`mario`). Run in the plugin's folder, the tool
checks it against `CMakeLists.txt`.

The values are MAME's port values, as the game reads its port. A plugin
that holds its switches as MAME's defaults (`dd_dswa = 0x99`) takes the
page's from `dips_port()`.

A setting that isn't one of MAME's switches can go on the page too, with
`--extra "GEAR SHIFT=RIGHT FIRE,AUTOMATIC"` (the first label is the
default). The plugin's settings share a port after MAME's, and the
header names that port and each setting's bits (`mygame_dips_EXTRA`,
`mygame_dips_GEAR_SHIFT`), so the plugin reads them with
`dips_port()` like the rest. Spy Hunter keeps its coins a credit there,
which the cabinet sets in its battery-backed RAM, and writes them into
its NVRAM image before the board starts ("Settings kept in NVRAM",
below). Its automatic gears are there as well, a setting the cabinet
never had.

## The plugin's side

```cmake
target_sources(mygame PRIVATE ${PARROTCART_DIR}/lib/dips/dips.c ${PARROTCART_DIR}/lib/dips/dipscard.c)
cvcart_plugin(mygame ... NEEDS /ARCADE/mygame.zip USES dips)
```

A plugin that doesn't add them pays nothing. Both build with `-Os` on
their own (a `#pragma`). In Dig Dug the page, its file and the table
came to 4 KB of the RAM: the library's code 1.5 KB, the table 1.1 KB
with its strings, the plugin's own part the rest, its state 20 bytes.

`USES dips` sets the plugin file's flag 16 (`CVP_F_DIPS`). From firmware 1.14 the
menu then makes `<set>.dip` (16 zero bytes) beside the set before the
plugin starts, if it isn't there. Making the file takes fsro's
`fs_create()` and the writing it brings, code and buffers: 14 to 20 KB of
the plugin's RAM in the plugins measured (build once without
`DIPS_NO_CREATE` and compare the "bytes free" lines to know). A plugin
short of RAM builds `dipscard.c` with `DIPS_NO_CREATE` and leaves that
out; it then writes only into the file the menu made. Under an older menu
the page still works until the cart is switched off, and says so on the
page ("NOT SAVED: GET FIRMWARE 1.14"). A plugin that keeps a save of its
own (`<set>.nv`) has `fs_create()` already and makes the file itself.

Saving needs the card's writer. Call `fs_set_writer(&fs, cvsd_write)`
once the card is mounted (`cvsd.h`), or `dips_save()` returns false and
the page only says "not saved", with nothing to show why.

A big FAT32 card that's nearly full can take a long time to make the
file: `fs_create()` reads the FAT a sector at a time looking for room,
thousands of sectors on a 32 GB card. `cvsd_write()` feeds the watchdog
and `cvsd_read()` doesn't, so a long search could trip the cart's 4 s
watchdog while the page saves. Until the SDK's reader does it, mount the
card with a reader that feeds it, as the Vectrex plugin does:

```c
static bool read_fed(uint32_t lba, uint8_t *buf) {
    watchdog_update();                  // hardware/watchdog.h
    return cvsd_read(lba, buf);
}
...
fs_mount(&fs, read_fed);
fs_set_writer(&fs, cvsd_write);
```

`DIPS_NO_CREATE` leaves `fs_create()` out, and with it the search.

`DIPS_NO_CREATE` goes in the plugin's CMakeLists.txt as
`target_compile_definitions(mygame PRIVATE DIPS_NO_CREATE)`. The Mac
builds (`test/host/build.sh` and the simulator) take it from there too, so
the page's "not saved" path is the one tested.

```c
#include "dips/dipsarc.h"               // (lib/arcade plugins; others draw with their own text function)
#include "dips/dipscard.h"
#include "digdug_dips.h"

static dips_t dips;
static char folder[FS_LNAME];

// the page's three calls (dipscard.h)
static void page_open(void *ctx) { dips_arc_open(&screen); }
static void page_list(void *ctx) {
    uint8_t psg[10];
    send(dips_arc_list(&dips, &screen, list, psg, arc_dac_silence(&dac, psg)));
}
static void page_back(void *ctx, bool changed) {
    if (changed) {
        if (!dips.saved) cvf_note("DIGDUG: settings not saved");
        dd_dswa = dips_port(&dips, 0, dd_dswa);
        dd_dswb = dips_port(&dips, 1, dd_dswb);
        board_restart();                // its NVRAM or EAROM kept
    } else {
        redraw_everything();
    }
    arc_late_start(&late, cvf_frames(), cvf_waiting());
}
static const dips_calls_t page = {page_open, page_list, page_back};

// at the start, with the set found and before the board starts
dips_init(&dips, &digdug_dips);
const char *where = dips_folder(&fs, HOME, folder);
if (dips_load(&dips, &fs, where, sector)) {
    dd_dswa = dips_port(&dips, 0, dd_dswa);
    dd_dswb = dips_port(&dips, 1, dd_dswb);
}

// once a list
const unsigned keys = dips_keys(up, down, left, right, fire, key1, key2, buttons & GP_HOME);
if (dips_frame(&dips, keys, &fs, where, sector, &page, NULL)) {
    send(game_list(list, &in));         // as before: the board, its list
}
```

Use the same keys in every plugin (`dips_keys()`), so the page works the
same in all of them. Keypad 3 is free in every arcade plugin of the
cart's; 1, 2, * and # are the game's, and 0 is the factory's settings on
the page only. Read 3 from controller 2 as well if the plugin reads its
keypad.

What a plugin writes itself:

- **Stopping the board.** While the page is up, the loop doesn't run the
  board, and its lists are plain ones with silence and no heal
  (`dips_arc_open()` sends the name tables again for that). A board
  counted in lists (`arcrun.h`) just waits; the late count
  (`arc_late_start()`) starts again when the page closes.
- **The picture back.** The page goes through the plugin's own screen,
  so the screen's copy of the console's tables stays right. When the page
  closes, the game has to draw its whole picture again: forget runs left
  as they were (`arc_black_t`), cells it thinks are drawn, sprites. Dig
  Dug's `ddcv_init()` does all of that. A plugin with an encoder of its
  own draws the page on its canvas with its own text function and has
  the encoder send everything again afterwards.
- **A restart.** Most games read their switches once, at power on
  (Dig Dug, Pac-Man, Galaga, Donkey Kong, Dragon's Lair, checked in MAME),
  so a change starts the board again. The restart must keep the board's
  NVRAM or EAROM, and must not decode the graphics again where they were
  decoded in place (Dig Dug's `ddv_init()` turns its graphics in place:
  run twice, they come out garbled). A game that reads its switches as it
  runs can say so with `--live` (`DIPS_LIVE`) and carry on instead.
- **The folder.** `dips_folder()` gives the set's folder: where the menu
  found the first `NEEDS` file (firmware 1.11 and later), else the
  default path's folder or the plugin's home. The same folder as
  `<set>.nv` ("High scores and settings" in `references/porting.md`).
- **A card in a scratch buffer.** A plugin whose `fs_t` lives in a buffer
  the game uses passes NULL to `dips_frame()`, mounts the card again in
  `back()` and calls `dips_save()` itself.

## The file

`<set>.dip`, 16 bytes: `DIPS`, a version (1), the ports' count, the
ports (MAME's values), zeros, and a check byte. It's made the first time
the page changes something (`dips_save()`), so a card whose user never
opens the page gets no file, unless the menu made it (16 zeros, which
read as MAME's defaults). It's found with `fs_find()` and read and
written by its first cluster, without `fs_open()`, so a file the plugin
keeps open for its NVRAM stays open. A file that's wrong in any way is
left alone and the game gets MAME's defaults; only the bits the page
shows are taken from it.

## Settings kept in NVRAM

Some boards keep their settings in battery-backed RAM, set in the game's
own service mode (Robotron's CMOS, Q*bert's and Cloak & Dagger's
options, Star Wars' X2212, which the DIP switches only seed when it's
new). For those the page's settings have to go into the plugin's NVRAM
image, at the game's own places and with the game's own check, before the
board starts. That's game by game; the table and the page are the same.

## How it was checked

`test.c` (`lib/test.sh`) checks the keys (`dips_keys()`, open on a press,
not on a key held from the game, repeat, wrap, the factory's settings,
closed with fire or the key once they're let go), a MAME condition, the page's lines (32
columns each, the cursor, the "starts again" and "not saved" lines), and
the file (round trip, a bad check, another port count, a hidden bit kept
from MAME's default). `lib/test.sh` also builds `dipscard.c` both ways and
`dipsarc.h`.

Dig Dug 0.1.6 is the first plugin with it. Its `test/run.sh digdug-dips`
opens the page in the console's model, sets 5 lives, closes it, and
finds `digdug.dip` on the card image with the board started again; a game
then has 5 lives (4 diggers in the margin). The same card again without
the page: 5 lives from the start. A card whose page was never opened
gets no file and 3 lives. `test/dd/compare.sh` with `DD_DSW="d9 24"`
runs its board with those switches beside MAME given the same through a
cfg file (`tools/mame-compare/mame-dump.sh -cfg`), frame by frame.
