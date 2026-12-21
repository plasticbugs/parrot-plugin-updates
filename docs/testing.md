# Testing

## On your computer

```sh
test/run.sh                    # the template's plugin and every example
test/run.sh hello sound        # some of them
NO_MAME=1 test/run.sh          # without the MAME step
```

A name that isn't one of its tests stops it with the list of them, so
a typo can't pass by testing nothing. When the MAME step didn't run, the
last line says so (`all checks passed on the models, with no MAME
step`), and the first lines say why.

`test/run.sh` compiles each plugin's `main.c` for your computer and runs
it against models of everything on the cart (`test/host/host.c`):

| The model | What it does | What it catches |
|---|---|---|
| the screen kernel | runs each list a frame after it's sent, sends HELLO and ACK reports, and reports the controller from a script | a malformed list, a list sent too early, three colors in an 8-pixel run, and a screen where the SDK and the console don't match |
| the frame kernel | runs one list each TV frame and adds up its time from the kernel's costs | a list that runs past its frame or its vertical blank, and bad commands |
| the card | a disk image, read through the SDK's file system (FAT16, FAT32, exFAT) | wrong reads and saves that get lost. Afterward, `fsck` checks the image (macOS's, or `fsck.fat` on Linux) |
| the menu | a launch block for a file on the image | a plugin that can't open its file |
| USB | a pad, keyboard, mouse or listening computer, from the script | how the plugin handles them (USB itself isn't tested) |
| the PSRAM | 8 MB of ordinary memory | the plugin's arithmetic |

A clash of three colors fails the run. The log has a line for each of
the first 5 screen updates that drew one, and a line at the end counts
the rest, so a game drawn in lines that clashes every frame doesn't bury
its other notes.

A game drawn in lines that cross can't always avoid a clash. For it,
`PC_CLASH_OK=1` (in `test/run.sh`, or `CLASH_OK=1` in `sim/test.sh`) lets a
run pass when clash is its only failure. Any other FAIL, a crash or a
sanitizer report still fails it. `test/clash-only.sh` makes that call,
and `tools/new-plugin.py --lua --clash-ok` writes an app's tests with it.

The models keep their own clock. It moves on 100 microseconds with each
`time_us_32()` call, and by the time a sleep or the card takes. A plugin
that spends a list's time by the clock (a picture drawn a part at a time
until a budget is spent) reads it often, so here it sees each read cost
100 us and draws less a list than on the cart. Its pictures come later
in the models than on the cart; its lists' contents and costs are still
checked. armcount (below) has the cart's clock. The
pico-sdk's alarms and repeating timers (`add_repeating_timer_ms()`,
`add_alarm_in_ms()` and the rest of `pico/time.h`) run on that clock. A
callback runs once its time has come, when the plugin next calls the
task function or another of the SDK's console calls, or sleeps. On the
cart it's an interrupt that can come between any two instructions, so
the models show a timer's timing but not its races with the loop.

Then the test plays the plugin's lists to the SDK's real Z80 kernel on
MAME's ColecoVision (`tools/mame-replay.sh`, headless). MAME's picture
has to match the model's pixel for pixel, and for the frame kernel, no
list can make a frame start late. For the frame kernel's controller
reports, `tools/mame-controllers.sh` presses every switch of both MAME
controllers and checks what the kernel tells the cart, with
`CONTROLLER2` and without it.

That step needs `mame`, `sjasmplus` and the ColecoVision BIOS. MAME
calls the BIOS `coleco.zip`, and the kit doesn't include it, so bring
your own. Put it in a folder outside the plugin's repository and name
that folder in `MAME_ROMPATH`:

```sh
MAME_ROMPATH=$HOME/mame/roms test/run.sh
```

You can also put it where MAME already looks: the `rompath` in its
`mame.ini`, or, with no `mame.ini`, a `roms` folder in the folder you run
the test from. If MAME can't find it, `test/run.sh` says so and skips the
MAME step, as `NO_MAME=1` does. It says what's missing: no
`MAME_ROMPATH`, a folder that isn't there, no `coleco.zip` in it, or a
`coleco.zip` without the BIOS in it (a file of 8,192 bytes with the CRC
3aa93ef3; MAME finds it by the CRC, so its name in the zip can be
MAME's `313_10031-4005_73108a.u2` or the `coleco.rom` many sets use).
A model that runs the BIOS on the Mac gets the same file with
`bios_extract OUT` from `tools/mame/bios.sh`, which looks for it by CRC
in `CV_BIOS` (the file, or a zip with it), then in `coleco.zip` in each
folder of `MAME_ROMPATH`.
`tools/loudness.sh`, `tools/mame-replay.sh` and
`tools/mame-controllers.sh` say the same (`tools/mame/bios.sh`).

To test your plugin this way, add a block for it to `test/run.sh` by
copying the `hello` one. A plugin made by `tools/new-plugin.py` already
has a block. A test is a block that starts at the beginning of a line
with `if wanted NAME; then` and ends with its `fi`. `test/run.sh NAME`
knows its tests by that line alone, and `tools/new-plugin.py` finds the
plugin's by it too. So give each test a block of its own, written that
way: a second `run` inside another test's block (as `arcade-late` is in
`arcade`'s) runs with that test and isn't a name you can ask for. A
block that starts any other way (`if wanted a || wanted b`, or indented)
runs in a full run, but `test/run.sh a` stops with "no test called". You
can also run it by hand. The script's events are listed
at the top of `test/host/host.c`, and the USB ones are in
docs/features.md:

```sh
test/host/build.sh src /tmp/myplugin
PC_OUT=/tmp PC_END=3000 PC_SCRIPT="500:joy=up 900:key=5" /tmp/myplugin
open /tmp/screen.png; cat /tmp/log.txt
```

`PC_SCRIPT` is one string of words, each `MS:WHAT=VALUE`, in time order.
Spaces or new lines both part them, so a long script can live in a file,
a word or a few to a line, and go in as `PC_SCRIPT="$(cat
test/game.script)"`. A word the models can't read stops the run with
what it was. So does a word with an earlier time than the word before
it, a keypad key that isn't 0 to 9, `*` or `#`, and a pad kind the
models don't know.

`type=TEXT` types on a US keyboard, a key every 50 ms, with Shift held
for the keys that need it. Write a space as `\s`, Return as `\r`, Tab as
`\t`, Backspace as `\b`, Escape as `\e` and a backslash as `\\`. So
`1000:type=SAVE\sPARROT\r` types a line at a BASIC prompt. `typems=120`
slows the keys that come after it, for a machine that drops keys typed
too fast. Words after a `type=` still happen at their times while it
types, and a second `type=` before the first is done stops the run.

A plugin with sources outside `src/`, such as a vendored emulator, gives
`test/host/build.sh` the simulator's options: `--src PATTERN` for more of
its own files, `--vendor PATTERN` for someone else's (built without UBSan
and warnings), `--include DIR` and `--define NAME=VALUE`, with paths
relative to the plugin's folder. In `test/run.sh` they go after the
folder, before the patterns:

```sh
run mygame "$kit/src" --vendor '../vendor/core/*.c' --include ../vendor/core 'back to the menu'
```

A pattern takes every file it matches, so name files one by one when a
folder has one you don't want. `lib/tms9918/*.c` includes its `bench.c`,
which is for armcount, so give `../lib/tms9918/tms.c` and
`../lib/tms9918/mirror.c` instead.

`.cpp` and `.cc` files build as C++17, as in the simulator, and the
plugin's `main()` can be in one. The SDK's headers are C, so keep the
calls to them in C files where you can. GCC (Linux, and the GCC pass on
a Mac) doesn't take `cvlaunch.h`'s `_Static_assert` in C++.

`--vendor` turns off warnings in someone else's `.c` files, but a
warning in their header still counts when one of your files includes it.
Put those includes between `#pragma GCC diagnostic push`, a `#pragma GCC
diagnostic ignored "-W..."` for each warning, and `#pragma GCC diagnostic
pop`. Clang and GCC both take it.

Functions the plugin never calls are left out at the link, on the Mac
and in the simulator, as on the cart. So an emulator core's calls that
the plugin never makes need no stubs. The models also answer
`cvheap_free()`, `cvheap_largest()`, `cvheap_reserve()`, `cvd_stack()`,
`cvd_stack_used()`, `cvxip_fast()` and the pico-sdk's `watchdog_*`
calls, the same in both. A function in an ELF section by name
(`__attribute__((section(".time_critical.x")))`) builds on the Mac too,
where the attribute becomes `used`.

Each pattern is `grep -E`, and the log must match it. A pattern that
starts with `!` must not match: `'!psg.* F0'` fails the run if any line
has it.

Each event happens at its millisecond, on the plugin's next call to the
SDK after it. The console reads its controllers once a TV frame, so a
`joy=` or `key=` reaches the plugin at the next frame, as on the cart.
USB and MIDI events (`keydown=`, `mouse=`, `midiin=` ...) arrive between
frames, so a test can time MIDI to the millisecond.

A TV frame is 16,683 us in the models (`FRAME_US` in `host.c`, 59.94
frames a second), so frame n starts at n times 16.683 ms. MAME's
ColecoVision frame is 59,736 Z80 cycles, 16,688 us, so the two drift
apart by a frame every 3,300 or so. To give the models the inputs of a
MAME run, `tools/pcscript.py to-pc MAP SCRIPT` turns a
`tools/mame-compare` input script into `PC_SCRIPT` words, and `to-mame`
turns words back into a script, for a MAME run of what you tried on the
models. MAP is a line for each MAME input, saying which control it is
on the cart (`P1_BUTTON1 joy=fire`, `COIN1 key=*`). The script's frame n
lands at the start of the models' frame n+1, as MAME's game reads it in
frame n+1. When the plugin's game starts some frames after the console
does, `--shift N` moves every word N frames. The tool's help has the
rest.

In `test/run.sh`, `card SPEC` makes a small card image as
`$out/card-NAME.cdr`, for `PC_CARD`. After the SPEC, `/FOLDER` adds an
empty folder and `FILE=/PATH` copies a file of yours to that path on
the card, with its folders:

```sh
card "MS-DOS FAT32:MBRSPUD:game" "$out/game.rom=/GAMES/Game one.rom" /SAVES
PC_CARD=$out/card-game.cdr PC_OPEN="/GAMES/Game one.rom" PC_END=3000 run game "$kit/src" 'note "Game one"'
```

`PC_NEED0=/PATH` (then `PC_NEED1` and so on) gives a plugin with `NEEDS`
the files it needs, as the cart's menu would after finding them, for
`cvsd_need()`. Without them `cvsd_need()` returns NULL, as under a menu
older than firmware 1.11.

The launch block the models make is also `CVL_BLOCK`, so a plugin that
reads it there, as `cvl_light_off(CVL_BLOCK)` does, works on the Mac
and in the simulator. `PC_LIGHT_OFF=1` turns the menu's Light setting
off in it. With `PC_NO_LAUNCH` there is no block, and the 1K reads as
zeros.

A Lua app's tests check its save with `card_lua_save NAME /PATH TEXT`
after a card run, and that a run left none with `card_no_file NAME
/PATH`. `sim/test.sh` has `lua_save_check` and `lua_no_file` for its
card folders. Both read the save with `tools/lua-save.py FILE [TEXT]`,
which also tells you what a save on a real card holds.

`tools/cardcat.sh IMAGE /PATH [OUT]` reads a file back out of a card
image through the cart's file system code, with nothing mounted, so a
test can check what the plugin wrote. A folder's path lists the folder. It
reads FAT16, FAT32 and exFAT, on any system with a C compiler:

```sh
tools/cardcat.sh "$out/card-game.cdr" /GAMES/SAVE.DAT "$out/save.dat"
cmp "$out/save.dat" test/save-wanted.dat
```

### Files you can't put in the repository

A plugin that needs the user's BIOS or ROMs can't keep them in its
repository, so its tests can't count on them. Keep them in `test/user/`,
which the kit's `.gitignore` leaves out, or name them in an environment
variable for files kept elsewhere (`GALAGA_CARD=card.img` in the
`galaga` test below). A test that needs one checks the variable first,
then `test/user/`. When neither has it, the test says in one line what
it skipped and why, and checks the plugin's message for a missing file
instead, which always runs. So the tests still pass on GitHub's
runners.

`tools/mkcard.sh FOLDER IMAGE [fat16|fat32|exfat] [mbr|gpt]` makes a
card image from a folder, for `PC_CARD=IMAGE`. On a Mac it uses `hdiutil`
and always names the volume, since `hdiutil` fails with "Operation not
permitted" when it names it after a folder whose name is longer than 11
characters. On Linux it uses `mkfs.fat` and `mcopy` (the dosfstools and
mtools packages) and makes FAT16 or FAT32 in an MBR. The checks of the
card afterwards work the same way: on a Mac, macOS's `fsck` and a mount;
on Linux, `fsck.fat` and `mcopy`. So the card tests `tools/new-plugin.py`
writes (FAT32, MBR) run on Linux too, and GitHub's runners run them. A
test of an exFAT or GPT card says it's skipped there. `NO_HDIUTIL=1`
takes the Linux way on a Mac (`brew install dosfstools mtools`). The
simulator takes a folder as the card on any system.

A plugin that makes files (`fs_create()`, `cvnet_get_file()`) wants a
card image with clusters like a real card's. On FAT16 and FAT32 the
card's file system makes a file of 256 clusters at most, and without a
cluster size the tools give a small FAT32 image 512-byte clusters, so
files over 128K fail with `FS_EFULL`. A sixth argument sets the cluster
size in KB: `tools/mkcard.sh card card.img fat16 mbr 64 8` makes 8K
clusters. FAT32 needs 65,525 clusters or more, so for big clusters on a
small image use FAT16 (32K clusters fit in 128 MB).

`PC_CUT_WRITES=N` cuts the power after the card's first N writes: the run
stops there, says so, and exits with 3, and the card image has what was
written until then. Run the plugin again on that image to see what it
makes of it at the next start. A plugin that replaces files on the card
can be checked this way after each write in turn, as the Updates app's
`test/e2e/test.sh power` does.

`PC_NET=PATH` plugs in a Parrot Wi-Fi adapter for a plugin with `NET`:
the console's model connects to the adapter's model listening on the
Unix socket PATH (`test/wifi/README.md`). `net=off` and `net=on` in the
script pull it out and plug it in again. The model's clock and the
adapter's aren't the same: the console's model runs faster than real
time, except while `cvnet.c` waits for the adapter, so give the adapter's
model `--join-ms 30` or so for a join that takes a moment in the
console's time.

`PC_PICO=boot` plugs in a Pico 2 in its USB bootloader for a plugin with
`PICO_UF2` (`wrong`: a 2E8A:000F drive that isn't one; `rp2040`: an older
Pico's), and `PC_STICK=1` a USB stick: a write to it fails the run. When
the bootloader has the whole UF2 it restarts: `PC_OUT/pico.uf2` holds the
blocks it was given, and the Wi-Fi adapter at `PC_NET_AFTER` (or
`PC_NET`) comes in its place. A plugin's BOOTSEL makes the adapter's
model hang up, and the bootloader comes then (`test/wifi/README.md`).
`pico=...` and `stick=on|off` in the script plug them in and out.

`PC_REALTIME=1` keeps the console's clock no faster than the computer's.
A test that does something from outside while the plugin waits, such as
a phone on the adapter's setup page (`test/wifi`, `--setup-port`), needs
it: otherwise the model runs ahead as fast as it can.

### What Linux finds that a Mac doesn't

The Build workflow runs the same tests on GitHub's Ubuntu runners, and
they find things macOS doesn't:

- **GCC's warnings.** Linux builds the models with GCC, which warns
  about things Apple's clang lets by, such as a `snprintf` that might cut
  its text short (`-Wformat-truncation`) or an array parameter declared
  two ways (`-Warray-parameter`). `test/host/build.sh` compiles each of
  the plugin's own files with a GCC too, to assembly only, when it finds
  one (`brew install gcc@13`), and its warnings fail the run as clang's
  do. `HOST_GCC=gcc-14` picks one, and `HOST_GCC=none` turns it off.
- **Leaks.** LeakSanitizer only runs on Linux, so memory a test
  allocates and never frees fails there.
- **Names the C library has.** A plugin's own function named like one
  of the C library's (`sched_yield`, `index`, `random`) takes its place
  for the whole program, and on Linux the sanitizers' runtime then calls
  the plugin's. Give your functions names of their own.

A run that never ends (a plugin stuck waiting for the console) stops
after 600 seconds of your computer's time, with a FAIL. `PC_WALL=SECONDS`
changes that, and `PC_WALL=0` lets it run. Its own `PC_END` is the
model's time, not your computer's.

A plugin whose `CMakeLists.txt` adds the kit's `lib/` files to its
sources (`${PARROTCART_DIR}/lib/arcade/arcscreen.c`), or include folders,
gets the same in the models and the simulator: `test/host/build.sh` and
`sim/run.sh` read them from the plugin's `cvcart_plugin()` target
(`test/host/plugin.cmake`), so a test doesn't need `--src` for them.

An arcade plugin can play its game in the models only with the user's
own ROM set, which never goes in the repository. Give its test a card
image the user makes, named by a variable, and leave the test out
without it, so `test/run.sh` still passes for everyone else. Galaga's:

```sh
# GALAGA_CARD=card.img: tools/mkcard.sh of a folder with /ARCADE/galaga.zip, the user's own set
if wanted galaga-play; then
  if [ -z "${GALAGA_CARD:-}" ]; then echo "galaga-play: no GALAGA_CARD, left out"; else
    PC_CARD=$GALAGA_CARD PC_END=60000 PC_SCRIPT="$(cat "$kit/test/play.script")" \
        run galaga-play "$kit/src" 'note "GALAGA [0-9]+/s 0L' 'back to the menu'
  fi
fi
```

Without a card the same plugin still runs, to its message that the ROMs
are missing, and that is worth a test of its own.

To play your plugin instead of scripting it, use the simulator. It runs
the same models in a window, with sound, the keyboard, mouse and game
pads, your computer's MIDI ports, and a folder as the SD card
(docs/simulator.md). Its headless mode takes the same scripts, plus a
few extra words for the keyboard, mouse and pads, and `sim/test.sh` runs
every example that way.

A plugin's tests are in three places, and they go together. The
template's tests (named after the `.CVP`, from `tools/new-plugin.py`)
are in `test/run.sh`, in the plugin's part of `sim/test.sh`, and in the
Build workflow's list of `test/run.sh` names. When you replace them with
new tests, change all three. `check-release.py` stops a release when the
workflow or `sim/test.sh` names a test `test/run.sh` doesn't have.

`sim/test.sh` compares each run's picture and log with the `test/run.sh`
run of the same name. A run on a card is the exception. The simulator's
card is a folder and the model's is a disk image, so their sector reads
and the times in the log differ by a few milliseconds. Give a card run
in `sim/test.sh` a different name (`sweeper-card-folder`), and call
`same_as sweeper-card picture` after it to compare the picture only, as
the Open File example's runs do.

## How loud

A plugin should sound about as loud as an ordinary ColecoVision
cartridge with the TV at the same volume. The cart's first arcade
plugins were far too quiet next to one. Compare the two in MAME,
recorded the same way:

```sh
# your plugin: 30 seconds on the Mac with the controls that make it play,
# then MAME records what it sent through the SDK's real kernel
tools/loudness.sh src 30 "300:key=1 400:key="
# a cartridge you own, 60 seconds of its title and attract mode
SDL_VIDEODRIVER=dummy mame coleco -rompath "$MAME_ROMPATH" -cart cart.col \
    -video none -videodriver dummy -window -nomaximize -sound none \
    -nothrottle -skip_gameinfo -seconds_to_run 60 -wavwrite cart.wav
python3 tools/wavlevel.py cart.wav
```

`tools/loudness.sh` works for screen plugins and frame plugins. It
builds the plugin for the Mac, runs it with the script (`PC_SCRIPT` in
`test/host/host.c`), and has headless MAME play what it sent to the real
kernel with `-wavwrite` (`MAME_WAV=plugin.wav tools/mame-replay.sh`).
A frame plugin's sound is in its lists. A screen plugin's goes through
the sound mailbox, so the models write it to `sound.bin` beside
`lists.bin`, and MAME plays it at its times. Give it the folder of a
`test/run.sh` run instead (`tools/loudness.sh
"${TMPDIR:-/tmp}/parrotcart-test/myplugin"`) and it measures that run.
A plugin that needs more files or defines to build takes the same
options as `test/run.sh`'s `run` and `test/host/build.sh`, after the
folder: `tools/loudness.sh src 60 "$(cat test/game.script)" --src
'../lib/arcade/arc*.c' --define Z80_COMPACT=1`.

`-sound none` keeps MAME quiet on the computer, and `-wavwrite` still
records. `wavlevel.py` gives each file's level in dBFS, leaving out its
silent seconds. Get the plugin's `rms` within a few dB of the
cartridge's. A `peak` at 0 means the sound clips. `loudness.sh` checks
this with `wavlevel.py --check`: it fails a plugin louder than the
loudest cartridge below, more than 4 dB quieter than their average, or
clipping. The run is only as long as its script, so give it one that
plays the game's sound for a while. Then listen on a TV, which MAME
can't stand in for.

It measures each second from 20 Hz to 15 kHz. A plugin that plays
samples ([`examples/samples`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/samples)) has two things in its recording that aren't
sound: the parked tones' carrier, which MAME folds down to a 16-18 kHz
tone at about -40 dBFS, and the DAC's resting level drifting back at a
few Hz after a loud sound. Unfiltered, both make silent seconds count as
sound, and those seconds pull the level down. `--plain` gives that older
measure. For a cartridge, and for a plugin that's seldom silent, the two
agree within half a dB.

Ordinary cartridges measured this way give an `rms` of -20.5 to -23.9
dBFS (Donkey Kong, Smurf, Lady Bug and Mr. Do!), about -22 on average.
Aim within 3 or 4 dB of that and not above it.

Without the BIOS, MAME can't play anything, but the level can still be
worked out from the run. `loudness.sh` does this when MAME or the BIOS
isn't there, or with `NO_MAME=1`:

```sh
python3 tools/listlevel.py --check "${TMPDIR:-/tmp}/parrotcart-test/myplugin/lists.bin"
```

It times each sound byte as the console would, takes each voice's level
from `tools/ladder.json` (measured on a real console), and prints `rms`,
`median` and `loudest` in the same dBFS as `wavlevel.py` on MAME's
recording. For a screen plugin it reads the `sound.bin` beside
`lists.bin`. On the kit's samples example, on tones, on noise and on
Donkey Kong Jr.'s lists it came within half a dB of MAME, and on the
sound example's mailbox within 0.6 dB.

To match an arcade game's balance instead, record the arcade in MAME
over the same play and measure the plugin over the seconds where the
arcade has sound. `--span` lines the two recordings up by their
envelopes first:

```sh
python3 tools/wavlevel.py --span arcade.wav plugin.wav
```

An emulator is different. Its games set their own loudness, and an
ordinary game for the emulated machine can be well outside the
cartridges' range: Pitfall II measures -29 dBFS on MAME's ColecoVision,
and shmup -17 with the Super Game Module. So `--check`'s range, and
`loudness.sh`'s, would fail a plugin that plays them right. Check an
emulator against the game itself instead: record the game on the
emulated machine in MAME and the plugin's lists over the same play, and
give `--emulator`:

```sh
python3 tools/wavlevel.py --check --emulator --span mame.wav plugin.wav
```

It fails the plugin more than 1 dB louder than the game, or clipping.
Quieter is shown, not failed: the console has one SN76489, which can't
always reach the emulated machine's loudest (the Super Game Module's AY
at full volume swings twice as far as an SN tone in MAME, so those games
are 4 to 6 dB quieter on the cart). Without `--span`, `--emulator` fails
only clipping. `listlevel.py --check` has the cartridges' range too, so
for an emulator read its numbers against the game's rather than its OK.

A plugin that scales its samples up and rounds the peaks off with a soft
knee (`.claude/skills/parrot-cart-plugin/references/porting.md`, "How
loud") can change the balance between its parts. The knee squeezes the
loud effects and leaves the music alone, so the mix reaches its level
with the music louder than in the arcade. Write each part's samples
alone at the same gain (raw 32-bit floats, or 16-bit WAVs), then:

```sh
python3 tools/knee.py music.f32 effects.f32 --gain 1 1.5 2
```

It prints, for each gain, how many samples go into the knee or past full
scale and how much the knee takes off each part. Pick a gain where no
part loses much more than the others.

To check the sound itself against MAME's, not only its level, give
`tools/samplecmp.py` MAME's `-wavwrite` and the plugin's samples as the
Mac host made them (raw 16-bit, at the lists' 5,930 a second):

```sh
python3 tools/samplecmp.py mame.wav cart.s16
```

It lines the two up, then gives each one's level, the lag, the
correlation and how far the difference is under MAME's sound
(`lib/ay8910/README.md`, "Against MAME's sound").

## Fast enough on the cart

The models and the simulator run far faster than the cart's M33, so they
can't tell you whether a plugin keeps up. A list has 16.77 ms of the
console's time, 2.52 million cycles at 150 MHz (3.35 million with
`CLOCK 200`). `tools/armcount/` counts
what your code takes over each one, on your computer:

```sh
python3 -m venv ~/armcount-venv
~/armcount-venv/bin/pip install -r tools/armcount/requirements.txt

cp tools/armcount/bench.c test/bench.c       # then put a list's work in bench_list()
tools/armcount/build.sh /tmp/bench.elf test/bench.c src/game.c -- -O2
~/armcount-venv/bin/python3 tools/armcount/armcount.py /tmp/bench.elf --lists 600 --profile
```

`bench.c` is a working example (a picture scaled by 3/4 each list), so
run it once as it is, with the SDK's scaler:
`tools/armcount/build.sh /tmp/bench.elf tools/armcount/bench.c
sdk/firmware/revc/sdk/cvscale.c`. `build.sh` builds with the pico-sdk's flags,
everything in SRAM; pass your plugin's own flags after `--`. Build each
file as the plugin's `CMakeLists.txt` does, or the count is another
build's: an emulator's files, set there to `-O3 -fno-data-sections`, go
after `--hot`:

```sh
tools/armcount/build.sh /tmp/bench.elf test/bench.c src/roms.c lib/arcade/arc*.c \
    sdk/firmware/revc/sdk/swzip.c --hot src/board.c src/video.c -- -Isrc -DZ80_COMPACT=1
~/armcount-venv/bin/python3 tools/armcount/armcount.py /tmp/bench.elf \
    --load bench_data=$HOME/roms/game.zip --lists 1800 --from 2
```

`--load bench_data=FILE` fills a global from a file before the start,
which is how a bench gets the user's ROMs without the card: make
`bench_data` at least as big as the zip, find its end with
`arc_zip_size()` and read the ROMs with `arc_roms_take_mem()`
(`lib/arcade/arcroms.h`), as `tools/armcount/bench.c` shows. `--from`
leaves out the first lists. Leave out list 1 only (`--from 2`): it also
loads the ROMs and starts the board, which the cart does before its
first list. A game's power-on test and attract mode can cost as much as
play. Galaga's first bench counted from list 1200 and found no late
list. The console counted 84, from the power-on test, where armcount
then found the lists averaging 17.9 ms. And
`--load 0x11000000=FILE` puts a file in the PSRAM, for a plugin that
reads its ROM from there. A bench includes the SDK's `cvpsram.h` as
the plugin does, and `CVPSRAM_CACHED` is `0x11000000` there as on the
cart (`build.sh` gives it the two pico-sdk addresses it needs; with
`host.sh` the PSRAM is 8 MB of the computer's memory). The report gives the
average, the worst and the lists that would be late, and `--profile`
the time by function. `--mhz 150,200` gives a line for each clock, for a
plugin deciding whether it needs `CLOCK 200`.

The PSRAM goes through a model of the chip's cache: 16 KB, two ways,
8-byte lines. Each line it has to read, or write back, costs about 70
cycles at 150 MHz and 73 at 200 (`--psram-miss` changes it), and so does
every access through `CVPSRAM_UNCACHED`. The report's last line counts them. A plugin that
reads a big ROM from the PSRAM in a pattern the cache can't hold shows
it here: 70 cycles for each 8 bytes is about 9 cycles a byte, against 1
or 2 from SRAM. The PSRAM Example's times on a cart are the real speed.

Leave a few milliseconds to spare: it can't count what the bus costs
when the other core or the DMA uses the same RAM, so the plugin's own
count of late lists on the cart is the last word.

`--print GLOBAL` gives a global's value at the end of the run, so a
bench can count what the time bought: `--print pictures` with 1,800
lists gives the pictures drawn in 30 seconds. `GLOBAL+OFFSET:SIZE`
reads a struct's member (`--print zxpic_stats+0:4`, its first
`uint32_t`).

A plugin also does work before its first list: reading the ROMs,
decoding the graphics, making tables. The cart's watchdog and the
console wait for none of it, and a step that runs long without calling
`cvf_task()` leaves the console with no list. The models don't count
time, so they can't see that. Put each start-up step in a list by itself
in the bench, with a `bench_mark()` after it, and count them from
list 1: a step over a few lists' time needs to be cut into pieces, with
`cvf_task()` between them. Zaxxon makes its scaled world in pieces of
8 ms at most, with a bar on the screen.

To bench a played game rather than the attract mode, play a recorded
game's inputs. Record them in MAME as mame-compare's input script
(`tools/mame-compare/README.md`, "The input script"), load the script
into a global with `--load bench_script=game.inp`, and before each
list apply the events of the frames the board is about to run. Count
the board's frames (its VBLANKs), not the lists, since a list runs a
little more than a frame:

```c
static char bench_script[32768];                    // --load bench_script=FILE (a 0 after it: the array's rest)
static const char *ev = bench_script;
static void inputs_to(unsigned frame) {             // "FRAME NAME HEX" lines, in frame order
    while (*ev) {
        char *e;
        const unsigned f = (unsigned)strtoul(ev, &e, 10);
        if (e == ev || f > frame) break;
        while (*e == ' ') e++;
        const char *name = e;
        while (*e && *e != ' ') e++;
        const size_t len = (size_t)(e - name);
        const unsigned v = (unsigned)strtoul(e, &e, 16);
        board_input(name, len, v);                  // the plugin's: the name and its length
        ev = strchr(e, '\n') ? strchr(e, '\n') + 1 : e + strlen(e);
    }
}
```

A ROM set's zip can be too big for a bench, which has the SRAM only:
a merged set carries its clones, and a split set needs the parent's
zip and the clone's. Give the bench the decoded arrays instead. Have
the plugin's Mac model write the board's ROM arrays to a file once
they're decoded, `--load` that into the same arrays in the bench, and
leave the ROM code out of the bench.

### What a bench has to do itself

`build.sh` doesn't read the plugin's `CMakeLists.txt`, so a bench gets
only what you give it:

- The defines `cvcart_features()` makes. Code that changes with them
  (`#if CVUSB_KEYBOARD`) needs them after `--`: `-DCVUSB_PADS=1
  -DCVUSB_KEYBOARD=1` and so on (`docs/features.md`).
- The SDK files the plugin's build adds. `lib/scalen` calls the SDK's
  scaler, so a bench that uses it adds
  `sdk/firmware/revc/sdk/cvscale.c`, as the plugin's build does.
- The console's pace. Nothing in a bench waits for a TV frame: each list
  runs as soon as the last one ends. A plugin that runs its machine to
  the TV (a machine frame a TV frame, and more when it's behind) does the
  same in `bench_list()`, one machine frame a list, unless the bench is
  timing the catch-up.
- Keys. A bench for a computer types at its prompt as a user would.
  Put the keys in the machine's keyboard from `bench_list()`, about one
  key every other list. After a Return, wait while the machine takes the
  line: Applesoft drops keys typed then, and 30 lists was enough for it.
  The models can type for a test with `type=` (above).

It counts C built for SRAM, which is how most plugins run. Code in C++,
or an engine run from flash (`XIP`), can't be counted yet.

### A plugin that times itself

Some plugins spend a list's time by the clock: the board runs to the
list's end, then the picture is drawn a band at a time until the list's
budget is spent, and the rest waits for the next list. armcount keeps
the cart's two clocks from the cycles it counts, so a bench of such a
plugin counts what the cart would do. `tools/armcount/benchclock.h` reads
them: `bench_us()` the microseconds, where the pico-sdk's `time_us_32()`
reads them (TIMER0's `TIMERAWL`, at 150 MHz), and `bench_cycles()` the
M33's cycle counter (the DWT's `CYCCNT`). A file the bench builds can't
include the pico-sdk's headers, so read the clock through a function of
your own: in the plugin it returns `time_us_32()`, and in the bench
`bench_us()`.

```c
// src/game.c
uint32_t game_us(void);                         // the plugin's clock (main.c: return time_us_32();)
...
const uint32_t t0 = game_us();
board_run_to(arc_run_next(&run));
while (bands_left() && game_us() - t0 < BUDGET_US) draw_band();

// test/bench.c
#include "benchclock.h"
uint32_t game_us(void) { return bench_us(); }
```

The clocks move with the counted cycles, to within the block of code
being run. In the lists before `--from`, which run without counting,
they move on a whole list at each list and a microsecond at each read, so
a loop that waits on them still ends, but the work done there isn't the
cart's. Tried on Jungle King's picture with a 13 ms budget, its lists
averaged 13.08 ms over 1,000 lists of a played game.

Without a clock, estimate the time from what the list has done so far:
the board's cycles run (less any idle loops skipped) times a cost a
cycle, and each band drawn at its own cost, all measured in armcount
(`--each`) and fitted over a played game. Jungle King's first build did
it that way (its `jkcart.h`). The estimate is the same on the cart and
in the bench, but it drifts when the game does something the fit didn't
see, and the clock doesn't.

### The same bench on your computer

`tools/armcount/host.sh` builds the same bench, with the same files and
options as `build.sh`, for your computer, with `BENCH_HOST` defined, so a
bench can print its own numbers each list (how many bands it drew, the
board's cycles) to set against armcount's `--each`. `bench.c` shows where.

```sh
tools/armcount/host.sh /tmp/bench tools/armcount/bench.c sdk/firmware/revc/sdk/cvscale.c
BENCH_LISTS=120 /tmp/bench
```

`BENCH_DATA=game.zip /tmp/bench` is armcount's `--load
bench_data=game.zip` there: `bench.c` calls `bench_load(bench_data,
sizeof bench_data)` (`tools/armcount/benchclock.h`) at its start, which
reads the file on the computer and does nothing on the M33.

Float code can come out a little different on the computer. The cart's
GCC fuses a multiply and an add into one instruction wherever it can,
across statements too, and the Mac's clang only within one expression,
so the last bits of a filter's output differ. `build.sh` builds as the
plugin does. A test that compares float samples bit for bit between the
two, or code that tests a float state for "no change" (a filter gone
still), can see a difference. Build those files with `-ffp-contract=off`
on both (in `CMakeLists.txt` and the host build) if they must agree.

It leaves out the functions the bench never calls at the link, with
`-dead_strip` on a Mac and `--gc-sections` on Linux, so a file such as
`lib/arcade/arcroms.c`, whose `arc_roms_load()` wants the card, links
without the card's code. `tools/armcount/selftest.sh` checks the clocks
and this build.

`build.sh` links the C library a plugin links, the pico-sdk's newlib in
full. Don't add `--specs=nano.specs`: newlib-nano's `memset` and
`memcmp` go a byte at a time. In armcount, with the plugin's newlib:

| Call | newlib (a plugin's) | newlib-nano |
|---|---|---|
| `memset` of 4 KB | 2,362 cycles | 32,786 |
| `memcmp` of 16 bytes, both word-aligned | 100 | 242 |
| `memcmp` of 16 bytes, not aligned | 226 | 244 |
| the same 16 bytes as four word loads | 63 | 63 |

`memcmp` compares words only when both pointers are word-aligned, so a
hot loop that compares short keys (a cache of tiles, say) is faster
with its own compare: copy each side into four `uint32_t` with
`memcpy` and compare those, as `lib/nescv`'s `NESCV_FAST_KEYS` does.
The M33 reads a word from any address, so this works for keys that
aren't aligned too.

If you write a counter of your own: Unicorn needs its ARMv8 model
(`UC_CPU_ARM_MAX`) or the M33's `vsel` faults, and after adding or
removing a hook call `ctl_flush_tb()`, or code it translated before runs
uncounted and the numbers come out far too low.

## What you can only test on a console

The models assume a console and devices that behave perfectly. These
things only get tested when your plugin runs on a ColecoVision with the
cart:

- Starting the plugin and going back to the menu, including the menu
  copying the plugin into flash, RESET, and switching the console off
  and on while the plugin runs.
- USB devices, since every one is different. Try hubs, how pads start
  up, and a computer's first "Allow this accessory?" prompt.
- A real SD card, with its start-up time and slow writes, and what
  happens when someone pulls it out.
- The PSRAM chip itself.
- How the sound really sounds, how loud it is next to a cartridge, and
  how the picture looks on a TV, where colors bleed and one-pixel lines
  shimmer.
- The bus. A frame plugin's note can say how many addresses the bus loop
  refused (`cvf_bus_counts()`). A few are normal, and many point at the
  cart's seating or the console.
- Memory, meaning the plugin's real heap and stack. The Mac's are
  bigger.
- Speed. The Mac runs your loop a thousand times faster, so a loop pass
  that takes 30 ms on the cart only shows up as a sluggish screen on the
  console.

## A test plan for the examples on a console

Copy the eleven `.CVP` files to the card's `/PLUGINS` folder, and put a text
file or two anywhere on the card. Check these steps for every plugin
first:

| # | Do | Expect |
|---|---|---|
| A | Go to Home, then the Plugin Manager | Each plugin is listed with its icon in magenta, its name and its version. Text Viewer, which needs a file, has the plug icon |
| B | Press A on it, then `*` | Its details (version, developer `Parrot Cart` or yours, ID, what it uses), then its README, 30 columns wide, with pages turning |
| C | Press B, then A | The copy into flash counting up the first time, then the plugin's screen within a second or two |
| D | Press RESET | The menu, back in the Plugin Manager, with the plugin's note on the bottom line |
| D2 | Start it again. Hold both fire buttons and `*` for 2 seconds, then do it again with Select and Start on a USB pad | The menu each time, as after RESET. Held for only a second, nothing happens |
| E | Start it again. Switch the console off, wait 5 seconds, and switch it on | The menu, as after a cold start |

Then check each plugin:

| Plugin | Do | Expect |
|---|---|---|
| Hello (`HELLO.CVP`) | Use the stick, both fire buttons and each keypad key | Each one is named on the TV while you hold it, and `PRESSES` counts them. After RESET, the menu says `Hello: N presses` |
| Screen Example | Watch it, then press fire | The ball moves smoothly inside its black box, with no trail and no flicker in the parts that don't move. Fire changes its color. The 15 swatches are 15 different colors. The bricks are red on gray, and the coins are yellow |
| Sound Example | Press keypad 1 to 8, move the stick up and down, and press left fire | A C major scale, in tune, with each note stopping when you let go of the key. The stick moves the octave up and down. Left fire plays a drum hit that fades in a third of a second. There are no clicks or stuck notes, and it's silent after RESET |
| Game Pad Example | Start with nothing plugged in. Then plug in a powered hub with a pad, press everything, move both sticks to their corners, and pull the pad out and put it back | `NO PAD YET` at first, then the pad's kind within a few seconds: `SWITCH PRO`, `SWITCH 2 PRO`, `HID PAD`, `XBOX 360`, `XBOX ONE`, or the name of its entry in the firmware's pad table (1.17 and later). Each button lights its name, under the right name for where it is (the bottom face button is `SOUTH`). Each dot follows its stick, rests near the center (numbers near 0) and reaches about +-2047 at the edges, with up being positive. `DIRECTIONS` follows the d-pad and the left stick. Unplugging goes back to `NO PAD YET` without freezing, and plugging in works again |
| Keyboard Example | Plug a keyboard and a mouse into the powered hub. Type, press Enter and Backspace, move the mouse and click | `KEYBOARDS 1 MICE 1`. Letters appear as you type, with none lost or doubled. Enter moves the lines up. The pointer follows the mouse to all four edges of the blue field, and turns red (left button) or green (right button) |
| MIDI Out Example | Plug the cart's USB-C into a Mac and allow the accessory if asked. Open Audio MIDI Setup or GarageBand, and press keypad 1 to 8 | The TV says `A COMPUTER IS LISTENING`, and the Mac lists `Parrot Cart MIDI Example`. Each key plays a note that stops when you let go, and `SENT` counts two for each key. With nothing plugged in, the TV says `PLUG THE CART INTO A COMPUTER`, and the keypad still counts without hanging |
| SD Card Example | Run it, press RESET, run it again, then look at the card on a computer | The top folder's first 8 entries with their sizes, the first file's first characters, and `RUN 1, SAVED AND READ BACK`, then `RUN 2`. The menu's note gives the run. On the computer, `/SDCARD.SAV` is 512 bytes and the card checks clean. Try a FAT32 card and an exFAT card. If it can't read the card, it says so in red |
| Text Viewer | In the card's folders, press A on a `.txt` file (it has the plugin's green icon). Move the stick down and up, hold left fire and move the stick, then press RESET | The file's name and text, wrapped at 30 columns. The stick scrolls by a line, and by a page with left fire held. Back in the menu, you see the same folder with the same file selected, and `Read NAME` on the bottom line. In the Plugin Manager, its details say it starts with a file, and A there doesn't start it. A name with an accented letter still opens |
| Frames Example | Watch for a minute, and steer with the stick | Eight color bars appear within a quarter of a second. A round white ball moves smoothly, with no tearing, no stray blocks left behind and no stutter. There's a short beep at each bounce and silence between, with no drone, and the stick turns the ball |
| Two Controllers Example | Plug a second controller into the console's port 2. Move each stick all eight ways, press each fire button and each keypad key, on one controller and then the other. Then plug a pad into a powered hub and move both its sticks | Each controller's grid lights the way its stick points, `FIRE L` and `FIRE R` turn red while held, and the key held lights on its keypad. Nothing shows on the other controller's side. `TWIN STICK` shows controller 1's stick and the pad's left stick under `MOVE`, and controller 2's stick, the pad's right stick or its face buttons under `FIRE`. After RESET, the menu shows the last values, `C1 JF F3 KF, C2 JF F3 KF` with nothing held |
| PSRAM Example | Run it | `ID 0D 5D ...`, the bar filling twice, then `ALL 8 MB READ BACK RIGHT` and two times in milliseconds. Write the times down, because they're the PSRAM's real speed |

If one fails, look first at the menu's note after RESET, and at the
handoff trace on the menu's USB serial (`t`).
