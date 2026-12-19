---
name: parrot-cart-plugin
description: Build, test and release plugins for Parrot Cart, the ColecoVision SD cartridge that runs .CVP plugins on its RP2350 chip. Use this whenever someone wants to make, port, fix or publish a Parrot Cart plugin, such as a game, app or tool in C or Lua, an emulator port, or something that uses USB pads, a keyboard, a mouse, MIDI, the SD card or the PSRAM. Also use it for questions about the starter kit (parrot-plugin-template), cvcart_plugin(), the SDK's cvk_/cvs_/cvf_ calls, drawing on the TMS9918 or playing the SN76489 from the cart, the plugin simulator, new-plugin.py, .CVP files, or getting a plugin onto the Parrot Cart plugins site. Use it whenever the working folder is a copy of the starter kit, even if the user never says "plugin".
---

# Parrot Cart plugins

Parrot Cart is a cartridge for the ColecoVision with an RP2350 chip, an SD
card slot and a USB-C port. A plugin is a program for that chip, packed
into one `.CVP` file. People copy it to the card's `/PLUGINS` folder and
start it from the cart's menu. The starter kit
(<https://github.com/plasticbugs/parrot-plugin-template>) has the SDK, a
simulator, tests, examples and docs, and this skill is how to use them
well.

## How a plugin works

Keep this picture in mind, because most mistakes come from forgetting it.

- The console's Z80 still runs the show on the TV side, but the program it
  runs is a small kernel that the cart serves. The kernel writes the
  pictures and sounds the plugin asks for and reports the controllers.
- The RP2350 has two Cortex-M33 cores at 150 MHz (200 with `CLOCK 200`). **Core 1 belongs to the
  SDK.** It answers every bus read the console makes, and a late answer
  crashes the console. The plugin runs on core 0, in one loop that never
  waits for long.
- Memory: 520 KB of SRAM, of which the plugin gets everything below
  `0x2007EC00` (about 507 KB) for code, data and heap. 8 MB of PSRAM is
  there for big things. Plugins are copied from flash into SRAM and run
  from there.
- The TV side is a TMS9918A: 256x192 pixels, 15 colours, and only **two
  colours in each run of 8 pixels along a row**. There are 32 sprites, one
  colour each, and only 4 can share a line. Sound is an SN76489: three
  square-wave voices and a noise voice. Each controller has a stick, two
  fire buttons and a 12-key keypad.

There are three ways to write a plugin. Pick one before writing code:

| The plugin | Use | Why |
|---|---|---|
| A small game, a toy, a demo, someone learning | **Lua** (`docs/lua.md`) | No cross-compiler needed to try it, and the simulator runs a script in seconds. About 50,000 Lua steps a TV frame, enough for a few dozen moving things. Too slow for an emulator. |
| An app, a tool, text, menus, music, a turn-based or light game | **C with the screen kernel** (`--screen text`) | You draw into a 256x192 canvas and the SDK sends the console only what changed, about 1,900 bytes a frame. Small changes reach the TV at up to 60 a second, and a whole new screen at about 4 to 8. Lua runs on this kernel too. |
| An emulator, video, full-screen motion | **C with the frame kernel** (`--screen frames`) | Each TV frame you hand the console one list of video RAM writes and sound bytes. You control every frame, and you also manage the budget (about 1,800 bytes of video RAM writes a frame). See `references/porting.md`. |

If the user asks for C or Lua, use what they asked for. A plugin whose
code won't fit in SRAM can run from flash with `XIP` (the SCUMM plugin
does), but try PSRAM for data first.

## Get set up

1. **Find the kit.** A copy of the kit has `cmake/parrotcart.cmake` and
   `sdk/SOURCE.txt`. If the working folder isn't one, the user needs a
   copy: "Use this template" on GitHub, or
   `git clone https://github.com/plasticbugs/parrot-plugin-template`.
   Making a repository on their GitHub account is their call, so ask
   before running `gh repo create`.
2. **Check the tools.** Run `scripts/check-tools.sh` from this skill's
   folder. It lists what's missing and how to install it on macOS or
   Debian/Ubuntu. The versions that matter are pico-sdk **2.1.1** and
   picotool **2.3.1**: another picotool builds a different image. The
   simulator needs SDL3, and nothing else needs the cross-compiler, so a
   Lua plugin can be tried before the ARM tools are installed.
3. **Set `PICO_SDK_PATH`** (usually `$HOME/pico-sdk`), or pass
   `-DPICO_SDK_PATH=...` to CMake.

## Start a plugin

Use `tools/new-plugin.py`. It writes a plugin that builds, with each
feature you ask for already working on the TV and `YOUR CODE` marking
where the plugin's own code goes. It's quicker and safer than editing
Hello by hand. Give it everything on the command line so it doesn't stop
to ask:

```sh
tools/new-plugin.py --name "Star Sweeper" --by "Ann Lee" --id annlee.starsweeper \
    --about "Sweep the stars before they reach the ground." \
    --screen text --features pads,saves --home /SWEEPER --here
```

- `--here` turns this copy of the kit into the plugin, the way the kit's
  README does it. It removes Hello and [`examples/`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/) (`--examples` keeps
  them), so say so. `--out DIR` makes a new folder and leaves the kit as
  it is.
- `--screen text` or `frames`. `--features` takes `pads, keyboard, mouse,
  midi-in, midi-out, psram, saves` (or `all`, `none`). `--controller2`
  (frames only) reads the console's second controller too. Wi-Fi (`NET`)
  isn't one of them yet: add `NET` (and `CARD` for downloads to the card)
  to `cvcart_features()` by hand and follow `docs/features.md`, "Wi-Fi".
- `--file` is the `.CVP`'s name, up to 8 letters and digits. Without it
  the name is made from `--name` ("Donkey Kong Junior" is `DKJUNIOR`);
  pick a better one when that reads badly.
  `--opens ".swp .lvl"` makes the menu open those files with the plugin.
  It turns on the card (`CARD`), and `src/main.c` opens the file the
  plugin was started with and shows its name and size. If the plugin can
  also start without a file, add `USES standalone` to `cvcart_plugin()`,
  and the menu lists it with the apps (`docs/plugin-rules.md`).
- `--home` is the plugin's folder on the card. It can be a friendly name
  with spaces, like the folders people make: `--home "/Game Boy"`. A
  plugin for a system that already has one (a second NES emulator) uses
  that plugin's `HOME`, so it finds the games already there.
  From firmware 1.18 a plugin that needs a game opens a list of its home
  folder from Home, and people can pin any plugin to Home. A
  system or BIOS file the plugin needs goes in `/BIOS`
  (`NEEDS /BIOS/name`). A plugin that looks for one itself looks in
  `/BIOS` first, then in its home folder.
- Saves go in one file, `HOME/FILE.SAV` (or `/PLUGINS/FILE.SAV`). For an
  emulator or a level editor, where each opened file wants its own save,
  add `--save-beside` (with `--opens` and `saves`): `Level 1.swp` saves
  to `Level 1.sav` in the same folder, as emulators do.
- `--license` takes an SPDX ID (default MIT). An emulator core usually
  decides this, so check the core's license first, and the license of
  every part it bundles. A part that allows no commercial use (Marat
  Fayzullin's Z80, old MAME code) can't go out with GPL code: replace it
  with `lib/z80`, `lib/z80lite` (smaller, whole instructions) or a core
  written from the chip's documentation and checked against `lib/z80`,
  delete it, and record the swap in
  `VENDORED.md` and `THIRD-PARTY.md` (`references/porting.md`,
  "Licenses").
- Its tests in `test/run.sh` and `sim/test.sh` only check what holds for
  any plugin (it runs, RESET gets back to the menu, the card stays
  clean). They're named after the `.CVP` (`SWEEPER.CVP`: `sweeper`,
  `sweeper-usb`, `sweeper-card`). Add your plugin's own expectations to
  them as you go.
- `--git` runs `git init` (unless the folder is a repository already)
  and commits the new plugin, so the user's first change has something
  to diff against. It uses their git name and email (`git config
  user.name` and `user.email`), so check those before running it. For a
  public repository the email should be GitHub's no-reply address. The
  summary says who the commit is by.

**The ID is permanent.** It's `developer.pluginname`: lower case, digits,
`.`, `-` and `_`, up to 32 characters. The menu and the plugins site tell
plugins apart by it. The developer part should be the user's own name or
GitHub username. Never use `parrotcart.`, which is for the cart's own
plugins, unless the user is the cart's owner and says the plugin is one
of the cart's (as its arcade ports are: `parrotcart.popeye`). Then run
`scripts/check-release.py` with `--owner` (below), or it warns about the
ID. If you don't know the user's developer name, ask. If nobody is
there to answer, use `yourname.` as a placeholder and say so, because
`scripts/check-release.py` will stop a release that still has it.

**For anything in Lua, use the `parrot-cart-lua` skill** beside this one
(`.claude/skills/parrot-cart-lua`). It covers designing for the screen,
budgets, saves, testing, and turning a script into an app with
`tools/new-plugin.py --lua`, which writes `src/main.lua`, the
`parrotcart_lua()` lines and the tests. This skill still has the rules
every plugin shares and the release steps.

## The loop: build, look, fix

You can't see a TV, but the simulator can show you the picture. Use it
after every change that affects the screen.

```sh
# C: the plugin in src/, run headless for 3 s of console time, keys from a script
sim/run.sh src --headless --strict --ms 3000 \
    --script "500:joy=right 1500:joy= 1600:key=5 1800:key=" \
    --shot /tmp/shot.png --wav /tmp/sound.wav

# Lua
sim/lua.sh src/main.lua --run --headless --ms 3000 --shot /tmp/shot.png
```

Then read `/tmp/shot.png`. It is exactly the console's 256x192 pixels.
Look at it the way a player would: is the text inside the screen, are
the colours right, is anything smeared where three colours met in one
8-pixel run? The run also prints a summary (lists sent, sound changes,
the note left for the menu) and writes `build-sim/NAME/out/log.txt`.
`--strict` stops at the first broken rule (a bad list, a list sent too
early, a frame list over its time). Fix those before anything else,
because on a console they are glitches or crashes.

The script's words: `joy=up+fire` (`up down left right fire fire2`),
`joy=` to let go, `key=5` (`0-9 * #`), `key=` to let go, `snap=NAME` for a
picture at that moment, and USB pads, keyboard, mouse and MIDI words
listed at the top of `test/host/host.c`. Times are milliseconds from the
start.

Then build the real thing:

```sh
cmake -B build -G Ninja -DPICO_SDK_PATH=$HOME/pico-sdk
ninja -C build        # the last line names the .CVP, its version and its size
```

`test/run.sh NAME` runs the plugin against models of the console, the
card and USB, then plays what it sent to the real Z80 kernel in MAME and
compares pictures pixel for pixel (`docs/testing.md`). A plugin made by
`new-plugin.py` already has its block in `test/run.sh`. Without MAME,
`NO_MAME=1 test/run.sh NAME` runs the rest. If you run MAME yourself,
keep it headless the way `tools/mame-replay.sh` does. The MAME step
needs the ColecoVision BIOS, `coleco.zip`, which the kit can't include.
Ask the user which folder holds theirs and pass it as `MAME_ROMPATH`.
Never copy it into the repository.

When it works in the simulator, give the user `sim/run.sh src` (or
`sim/lua.sh src/main.lua --run`) to play it themselves with the keyboard
or a pad, and the `.CVP` to copy into `/PLUGINS` on the card. An arcade
game goes in `/PLUGINS/ARCADE`, where the cart's other arcade plugins
are, so they share the ARCADE row on Home. To hand over a build, lay it
out like the card in a folder of its own: `PLUGINS/ARCADE/GAME.CVP`, the
files it reads in its `HOME` folder if the user gave you theirs, a
`SHA256SUMS`, and a short text of what to copy and what to try.

## The rules the cart depends on

These are the things the simulator can't always catch and the console
won't forgive. Each one has a reason.

- **Start the console side first.** `cvk_start()` (screen kernel) or
  `cvf_start()` (frame kernel) at the top of `main()`. Until then the
  console sits parked, waiting for a cartridge.
- **Call the task function on every pass of every loop**, `cvk_task()`
  or `cvf_task()`, and keep each pass short. It turns the cart's data bus
  on once it sees the console, watches power and RESET, and takes the cart
  back to the menu. It also goes back when both fire buttons and `*` (a
  USB pad's Select and Start) are held for 2 seconds, so a plugin needs
  no exit of its own. A loop without it (a title screen waiting for fire,
  `sleep_ms`, waiting on a flag) shows black or garbage on a real console
  and RESET does nothing. The simulator fails a plugin that polls the
  console for 100 ms without it. One long step at the start, like
  starting the SD card (up to 1.5 s), is fine if the task function comes
  right after it: the models count from the last task call, so a
  `cvf_frames()` straight after `cvsd_init()` fails.
- **Leave core 1 alone.** Don't call `multicore_launch_core1`, and don't
  disable interrupts for long.
- **Don't write to the cart's flash.** The menu and other plugins live
  there.
- **`malloc`, `new` and `printf` with floats need `HEAP`** in
  `cvcart_plugin()`, and `cvheap_reserve()` before the first allocation.
  Without `HEAP` the build fails on purpose, because the heap would grow
  into the menu's launch block. Every KB of code is a KB less of heap
  (USB pads take about 39 KB, newlib's `printf` about 19 KB). Big
  buffers belong in PSRAM (`USES psram`, `cvpsram.h`).
- **On the card, read anything, but write only in place** to files the
  plugin made (`fs_create()` at their final size, then `fs_write_sec()`)
  or to the file it was launched with. Never delete or overwrite the
  user's other files. Open the launched file with `cvsd_open_launched()`,
  not by its path, because names with non-ASCII characters have `?` in
  the path.
- **Two colours per 8-pixel run.** A third colour turns into one of the
  other two. Line things up on the 8-pixel grid, and keep text on a plain
  background. Things that move over a busy background are better as
  sprites. Lua has them built in (`sprite()`). In C, the screen kernel's
  canvas has no sprites: `api_sprites()` in `lua/api.c` shows how to add
  the sprite table to a screen list, and with the frame kernel you write
  the sprite tables yourself.
- **Screen lists** (screen kernel). Pass `cvs_update()` a buffer of
  `CVS_LIST_MAX` (4K): the console reads each list at `$9000` and the
  mailbox at `$8F00`, in the kernel's own 8K, so its cartridge select never
  switches. A whole screen goes as several lists.
- **Frame lists** (frame kernel). Use `parrotcart_frames()`, which serves
  the lists with the SDK's two-sample bus loop. It cured the glitches the
  older loop gave on a console, so don't call `cvframes_use()` on its own.
  Keep each list within its frame by the costs in `gbkernel.asm`
  (`--strict` reports overruns), and under 4K (`CVF_LIST_MAX`). The console repeats the last list when
  no new one arrives, so a list must be safe to run twice. Absolute video
  RAM writes, registers and sound bytes are. If you keep a copy of the
  console's video RAM, never drop a list. Offer it to `cvf_publish()`
  until it's taken (`references/porting.md`, "Timing").
- **Don't set the clock yourself.** Core 1's bus loop is timed for the
  clock the plugin was built for, and a PC Engine build that set 200 MHz
  in its own code crashed the console. If the plugin can't keep up at 150,
  add `CLOCK 200` to its `cvcart_plugin()`. The SDK then sets the clock
  before `main()` and times the loop for it (`sdk/firmware/revc/sdk/CLOCK.md`).
  It's an overclock, so use it only when 150 isn't enough. Measure both
  with `armcount.py --mhz 150,200`, and have the user try it on the console
  next to a 150 MHz build.
- **One kernel per plugin**, and with `cvcart_features()` don't call
  TinyUSB's `tuh_*` functions yourself.
- **USB pads only need reading.** The SDK finds a pad that is already on
  a powered hub when the plugin starts, and one plugged in or pulled out
  while it runs. Some hubs never report a change, so it reads their ports
  every 100 ms. Call `cvusb_pad()`, or use `cvinput.h`. New pads come
  through the firmware's pad table (1.17 and later), which the SDK reads
  before its own drivers, so a plugin built on this SDK reads them with
  no work of its own. The Switch 2 Pro is one of them, so a plugin needs
  firmware 1.17 or later for it. A game that only ever takes one
  controller can build with `PADS ONE_PAD`: one pad slot, about 0.7 KB
  less RAM (`docs/features.md`).
- **Wi-Fi goes through a Parrot Wi-Fi adapter** (a Pico 2 W on the hub,
  `NET`, `cvnet.h`). Call `cvnet_poll()` every pass, one request at a
  time, and show `cvnet_words()` for what went wrong. Download to a file
  of its own with `cvnet_get_file()`, which checks the SHA-256, and only
  then put it in place, so a pulled cable or a power cut never costs the
  old file. On FAT a file is 256 clusters at most (`FS_EFULL` past that).
  The adapter keeps the Wi-Fi password, never the card. Test it on the
  adapter's model (`test/wifi`, `PC_NET`), with `PC_CUT_WRITES` for power
  cuts (`docs/testing.md`).
- **Leave the LED to the SDK.** The menu's Light setting can turn the
  cart's LED off, and `cvk_start()` / `cvf_start()` then keep it dark. A
  plugin that drives the LED (GP25) itself checks
  `cvl_light_off(CVL_BLOCK)` (`cvlaunch.h`) first and leaves it dark when
  that's true.
- **Leave a note** for the menu's bottom line when there's something to
  say: `cvk_note("Saved")`, 32 characters at most.
- **Save as you go, and the last changes on the way out.** The console
  can be switched off at any time, which can cut the cart's power, so write
  a save when something worth keeping changes. Keep two copies with a
  count and a checksum for a save a power cut must not lose.
  `cvk_on_exit(fn)` / `cvf_on_exit(fn)` runs fn on the way back to the
  menu for the last changes. It has 3 seconds before the watchdog
  reboots into the menu, and the models fail a plugin that takes longer
  (`docs/features.md`, "Saves").
- **Arcade games share their keys**: keypad * or # adds a coin, 1 and 2
  start a one- or two-player game, 3 opens the board's settings
  (`lib/dips`), and on a USB pad - is a coin, + a start and Home the
  settings (`references/porting.md`, "Arcade games").

## Pictures and sound

- The visible area is about 240 of the 256 pixels across on most TVs,
  so keep text and controls at least 8 pixels from the left and right
  edges.
- `cvs_line()` and `canvas_text()` use an 8x8 font (`font8.h`) that has
  upper case, digits and some punctuation, ASCII 32 to 95. These aren't
  in it and draw as `?`: `" $ % ; < = > @ [ \ ] ^`. Write `'` for a
  quote (`THE 'POPEYE' SET`). The font is the cart menu's, from the
  cart's SDK, so the kit's copy isn't changed. For lower case, those
  characters and 40 columns, use `cvfont` (`cvfont_use()`, a 6x8 font).
- The colours are `C_BLACK C_MGREEN C_LGREEN C_DBLUE C_LBLUE C_DRED
  C_CYAN C_MRED C_LRED C_DYELLOW C_LYELLOW C_DGREEN C_MAGENTA C_GRAY
  C_WHITE` (`midihello/vdp.h`). There are no dark greys or browns, so
  dark scenes lose their shading.
- Redraw the whole canvas in your draw function every time. The SDK
  works out what changed, so there's nothing to gain by drawing only the
  differences yourself.
- Sound is ten bytes, the chip's own: tone low, tone high and volume for
  voices 0 to 2, then the noise volume. Send them with `cvk_sound()`
  when they change, and again every few frames even when they don't.
  The console misreads a byte from the cart now and then, and a sound
  register stays wrong until it's written again, so a sound sent once
  can turn into a drone that lasts until RESET. All zeros is a tone, not
  silence; use `cvk_silence`. [`examples/sound/main.c`](https://github.com/plasticbugs/parrot-plugin-template/blob/main/examples/sound/main.c) has `psg_tone()`,
  which turns a frequency into those bytes (the lowest note is about
  110 Hz). In the frame kernel, sound bytes go in the list. Put the whole
  chip in every list (`references/porting.md`, "The sound").
- Make it as loud as an ordinary ColecoVision cartridge at the same TV
  volume. The cart's first arcade plugins were far too quiet next to one.
  Round off peaks with a soft knee instead of clipping, and measure the
  level with `tools/loudness.sh`, for a screen plugin or a frame plugin
  (`docs/testing.md`, "How loud").
- A picture taller than 192 lines, such as an arcade game's, fits whole
  when scaled by 3/4 with `cvscale34()` (`cvscale.h`, built into every
  frame plugin). The score and lives go in the side margins that leaves
  (`references/porting.md`, "The picture").

`references/sdk-api.md` lists the SDK's calls by area. The headers in
`sdk/firmware/revc/sdk/` are the full reference.

## Where to look

In a copy of the kit, read the file. Elsewhere, fetch it from
`https://raw.githubusercontent.com/plasticbugs/parrot-plugin-template/main/PATH`.

The kit has everything a plugin needs: these docs, the examples, the
small plugins the tests run (`test/`), `lib/` and the SDK's headers.
Work from them. The published plugins at the end of the table are more
worked examples, for a port like theirs. Nothing in the kit depends on
them, so don't go looking for them when the kit already shows the way.

| Need | File |
|---|---|
| tools, building, the first run on a cart | `docs/getting-started.md` |
| the chip, memory, the two kernels, budgets | `docs/hardware.md` |
| ID, version, size, HOME, OPENS, USES, what a plugin must do | `docs/plugin-rules.md` |
| USB pads, keyboard, mouse, MIDI (and MIDI on time, `MIDI_TIMED`), Wi-Fi (`NET`), PSRAM, saves | `docs/features.md` |
| the simulator, its keys and options | `docs/simulator.md` |
| tests, how loud, and what only a console shows | `docs/testing.md` |
| Lua: the API, speed, memory, scripts as apps | `docs/lua.md`, and the `parrot-cart-lua` skill |
| the README the cart shows (30 columns) | `docs/readme-spec.md` |
| icons, screenshots | `docs/icons.md`, `docs/screenshots.md` |
| releasing and the plugins site | `docs/release-checklist.md` |
| one small working plugin per topic | [`examples/`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/) (screen, sound, usb-gamepad, usb-keyboard-mouse, usb-midi-out, sd-card, open-file, frames, samples, two-controllers, psram). `new-plugin.py` leaves them out of a new plugin's folder unless given `--examples`; the kit has them |
| a plugin for each test: every USB feature, MIDI on time, the font and text editor, timers, the exit function, the VDP, lists back to back | `test/usb`, `test/midi-timed`, `test/font`, `test/timers`, `test/leave`, `test/vdp`, `test/b2b` |
| the SDK's calls | `sdk/firmware/revc/sdk/README.md` and its headers |
| more worked examples, not needed to build a plugin: full plugins with source (NES, Game Boy, Master System, PC Engine, Vectrex, SCUMM, Lua, Text Editor) | `https://github.com/plasticbugs/parrot-plugin-*` |
| arcade games with source (Donkey Kong, Pac-Man, Ms. Pac-Man, Q*bert, Time Pilot, Mr. Do!, Pole Position, Cloak & Dagger, Dragon's Lair, and the vector games Star Wars and The Empire Strikes Back, with speech) | `https://github.com/plasticbugs/parrot-plugin-dkong` and so on (`-pacman`, `-mspacman`, `-qbert`, `-timeplt`, `-mrdo`, `-polepos`, `-cloak`, `-dlair`, `-starwars`, `-esb`). Time Pilot's and Mr. Do!'s have their MAME tests |
| porting an arcade game: keys, ROM sets, high scores, the picture (vectors, palettes per line, resistor palettes, 40 Hz games, boards bigger than the screen), MAME's source at the right version (`tools/mame-src.sh`, `MAME_SRC`), matching MAME and its pitfalls (traces with `tools/mame-compare/mame-trace.sh`), sound boards (an AY through resistors, a DAC on an AY's ports, `tools/samplecmp.py`), RAM, speed | `references/porting.md`, "Arcade games" |
| samples through the DAC, lists back to back, MAME's costs for the kernel | `references/porting.md`, "Lists back to back"; [`examples/samples`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/samples) |
| RAM: the margin each link prints, what takes it, the stack, packing tables, build flags | `references/porting.md`, "Memory and the build" |
| an arcade board's CPUs (Z80, 8035, 6809, 6800, 6502, the MB88xx), a small Z80 for a sound CPU (`z80lite`), the SP0250, the AY-3-8910 and YM2149 (`ay8910`), Namco's wavetable sound chips (`wsg`) and custom I/O chips (`namco`: 06XX, 51XX, 53XX, 54XX), the ER-2055 EAROM (`er2055`), Atari's POKEY and vector generators (`pokey`, `avgdvg`), MAME's discrete sound nodes (`discrete`), MAME's scheduler and screen timing, a dial, scaling to any size, resistor-network colours (`resnet`), a tile machine's picture encoder (`nescv`), the console's video chip for a machine that has it (`tms9918`), an AY or SN76489 on the console's SN76489 (`ay2sn`) | `lib/README.md` |
| a machine with the console's chips (ColecoVision, the Super Game Module, MSX1, SG-1000): its video RAM mirrored, the status byte, NMI or INT, the sound, MAME's drivers, the BIOS | `references/porting.md`, "Machines with the console's chips"; `lib/tms9918/README.md`, `lib/ay2sn/README.md` |
| a Namco three-Z80 board (Galaga, Dig Dug, Xevious, Bosconian): what the kit covers, the board to start from (`lib/namco/proof/board.c`, matched with MAME), what a port writes, the timing traps | `references/porting.md`, "Namco's three-Z80 boards" |
| an arcade game's DIP switches on a settings page (keypad 3), kept as `<set>.dip` (`USES dips`), the table from MAME (`tools/mkdips.py`), the loop's part `dips_frame()` | `lib/dips/README.md` |
| an arcade plugin's lists with samples, DAC, picture, loop, coin and ROMs from the card; black runs skipped, a picture in parts, putting right a byte the console misread (`tools/mame-heal.sh`) | `lib/arcade/README.md` |
| how long the M33 takes over a list | `docs/testing.md`, "Fast enough on the cart" (`tools/armcount/`) |
| a test that types (`type=`), reads a file back from the card image (`tools/cardcat.sh`), takes a MAME input script (`tools/pcscript.py`), or needs the user's BIOS (`test/user/`) | `docs/testing.md`, "On your computer" |
| what the kit doesn't have yet (a 65C02, a disk controller, a bigger stack, a list kept going during a long job, and more) | `lib/README.md`, "Not in the kit yet" |

## Release it and get it listed

Run `scripts/check-release.py` from this skill's folder in the plugin's
folder (add `--cvp build/NAME.CVP` after a build). It checks the ID, the
version against the last tag, the README's credits, source link and
trademark lines, the screenshots, the license files, the timing (the
frame lists' bus loop and the clock), that the tests the Build workflow
names are in `test/run.sh`, and the commit's Build run on GitHub (with
`gh`), and looks for ROMs or game data that must not be in the
repository. Tag only a commit whose Build run is green: its Linux runs
use GCC, which warns where macOS's clang doesn't, and find leaks. For the bus loop it reads the plugin's copy of the kit and the
built ELF (`cvf_serve2` must be in it), since an older kit's
`parrotcart_frames()` had the one-sample loop. A `parrotcart.` ID is a
warning: that prefix is for the plugins the Parrot Cart makes. For one
of those, such as an arcade port the owner asked for, run it with
`--owner` (or set `PARROTCART_OWNER=1`), and say so in the hand-over.
Never add it for anyone else's plugin. Fix what it reports, then:

1. **Screenshots**: up to three, `screenshots/screenshot-1.png` to
   `-3.png`, each exactly 256x192 and under 100 KB. The simulator's
   `--shot` (or F12 in its window) makes them at that size. Check with
   `python3 tools/png256.py check screenshots/*.png`. A plugin that runs
   the user's ROMs shows its own screens, never the game
   (`docs/screenshots.md`, "Arcade games").
2. **README**: what it is, its controls as a list, what to put on the
   card, credits (with license and source link for each), its license
   and a link to its source. Preview what the cart shows with
   `python3 sdk/firmware/revc/sdk/cvreadme.py README.md`. A game or
   system that's someone else's gets this line, and no company named as
   its owner: "Galaga is a trademark of its owner. This plugin isn't
   made or approved by them." (`docs/readme-spec.md`, "Games and other
   trademarks"; check-release.py flags "is Namco's" and "a trademark of
   Namco"). Code credits stay as they are.
3. **Release notes** in `RELEASE_NOTES.md`: what changed, and whether it
   needs newer cart firmware.
4. **Tag and release**: the tag is `v` plus `VERSION` from
   `CMakeLists.txt`. Pushing the tag makes `.github/workflows/release.yml`
   build the `.CVP` and publish the release, and it fails if the tag and
   the version disagree.
5. **List it once**: open an issue at
   <https://github.com/plasticbugs/parrot-cart-plugins> with the
   repository as `owner/repo`. The site picks up later releases by itself.

Tagging, pushing and opening issues act on the user's accounts, so
prepare everything and hand them the commands, or run them only when
they ask. Plugins are free downloads and always link to their source.
Never put ROMs, BIOS files, game data or commercial art in a repository
or a release. A plugin that plays games reads them from the user's card.
GPL or LGPL code needs a source link to the exact tag released.

## What only a console shows

The models don't catch everything a console does. Before a release, ask the
user to try it on a real ColecoVision: start it from Apps on Home if it
starts on its own (and by opening a file, if it opens any), press RESET
and read the note, switch the console off and on while it runs, try
their USB devices through a powered hub (and plug a pad in while it
runs), and listen to the sound and look at the picture on the TV. The sound should be about
as loud as a ColecoVision cartridge at the same volume. The simulator
runs a loop much faster than the cart does, so code that is slow on the
cart only shows up there. `docs/testing.md` has
the full list.

## Bigger projects

For an emulator, a game engine, or other code that wasn't written for
the cart, read `references/porting.md` first. It covers the frame kernel's
budget, turning another machine's picture and sound into the
ColecoVision's, memory, speed, and what the published plugins did. A
picture taller than 192 lines can often be scaled by 3/4 to fit whole
with `cvscale34()`, which is usually better than a view the user has to
move around. For an arcade game, read its "Arcade games" section too.
