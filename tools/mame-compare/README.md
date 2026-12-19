# tools/mame-compare: a board model against MAME, frame by frame

A board model on the Mac (the plugin's board code, built for the Mac)
should match MAME's driver at every frame. This folder is the harness for
that, taken from the Mappy, Time Pilot and Robotron plugins' own tests and
made general. A small description file says what to dump. MAME dumps it
through a Lua script, the model dumps the same through a C header, and a
compare script says which frames and bytes differ.

| file | what it is |
|---|---|
| `mame-dump.sh` | runs MAME headless with `dump.lua` and writes `mame.dump`, `mame.pix`, `mame.rot`, `mame.taps` |
| `mame-trace.sh` | MAME's debugger traces of the CPUs, with their registers, and its disassembly (`trace.lua`) |
| `dump.lua` | MAME's side: the records, the pictures, the write log, the input script |
| `mame_compare.h` | the model's side, in C: the same records, pictures and write log, and the script reader |
| `compare.py` | two dumps (and pictures and write logs) side by side |
| `tapcheck.py` | a write log against the dump it came with |
| `trace.lua` | the traces' side of `dump.lua`, which loads it for `mame-trace.sh` |
| `pix2png.py` | the pictures as PNG files, turned as MAME shows them |
| `selftest.sh` | the self-test: no MAME, no ROMs |
| `examples/mappy.desc` | Mappy's description, the record its plugin's tests use |
| `examples/mappy-proof.sh` | the harness against the Mappy plugin's own compare |
| `examples/popeye.desc` | Popeye's description, with its items, pens and rebuilt background |
| `examples/popeye-proof.sh` | the rebuilt background against Popeye's own, on MAME |

## Using it

1. Write the description (below): the CPUs' registers and the memory
   ranges to dump each frame, the inputs the script can press, and the
   addresses whose writes to log (a sound chip's registers).
2. In the model's Mac host, write the same records with `mame_compare.h`.
   The header's top comment has the loop.
3. Run both and compare:

```sh
tools/mame-compare/mame-dump.sh game.desc out -roms ~/roms/game.zip -frames 3600 -script script.txt
./model_host ... -dump out/model.dump -pix out/model.pix -taps out/model.taps
tools/mame-compare/compare.py game.desc out/mame.dump out/model.dump out/mame.pix out/model.pix \
    --taps out/mame.taps out/model.taps
tools/mame-compare/pix2png.py out/mame.pix out/png --prefix mame
tools/png256.py diff out/mame.pix out/model.pix --out out/first.png
```

`compare.py` says whether the pictures match and where the first
difference is. `pix2png.py` and `png256.py` turn the pictures as MAME
shows the game, as `mame.rot` says (below). `png256.py diff` gives each frame that differs, with how
many pixels and the box around them, and `--out` puts the first one
beside MAME's with the differences in magenta. `png256.py zoom
out/model.pix:600 sprite.png 96 120 16 16 8` blows up a part of frame
600.

`mame-dump.sh` copies the zip into a fresh rompath as `SYSTEM.zip` (more
`-roms` for a parent or a device's zip, under their own names). MAME runs
headless every time: `SDL_VIDEODRIVER=dummy`, `-video none -videodriver
dummy -window -nomaximize -sound none -nothrottle -skip_gameinfo`, and
`-seconds_to_run` (the frames at the description's fps, plus 30 seconds)
so it can't hang. Its config, NVRAM and snapshots go in the temporary
rompath, and `-noreadconfig` keeps any `mame.ini` out, so each run starts
the same. `-wav FILE` records MAME's sound as well, and `-debug` turns on
its debugger, headless (`mame-trace.sh` uses it). The script exits 1 if
MAME stopped before the last frame, with the end of `mame.log`.

`-media OPT VALUE` gives MAME one of the system's media or slot options,
as `-OPT VALUE`. Again for more. A console takes its game this way, and
a slot its device:

```sh
tools/mame-compare/mame-dump.sh coleco-sgm.desc out -roms ~/roms/coleco.zip \
    -media cart game.col -media exp sgm -frames 1800
```

That is a ColecoVision with the Super Game Module in its expansion slot
(`mame coleco -listslots` names a system's slots, `-listmedia` its
media). A VALUE that is a file goes as a full path. An empty one
(`-media exp ""`) leaves the slot empty. The options go before the
headless flags, so those win, and the script refuses options that would
change how MAME runs rather than what it runs: the window and video,
sound, the time limit and throttle, paths and folders, the config, the
debugger, autoboot, and recording (`-media fullscreen 1` stops with an
error). `mame-trace.sh` takes `-media` too and passes it on.

`-cfg FILE` puts MAME's cfg file for the system in the run's cfg folder,
as if its DIP switches had been changed in MAME's menu, so a board can be
compared with settings other than MAME's defaults. A line a switch:

```xml
<?xml version="1.0"?>
<mameconfig version="10"><system name="digdug"><input>
<port tag=":DSWA" type="DIPSWITCH" mask="192" defvalue="128" value="192" />
</input></system></mameconfig>
```

The mask, default and value are the switch's from `mame -listxml`
(`lib/dips`'s table has them too). The type is `DIPSWITCH` for a
`<dipswitch>` there and `CONFIG` for a `<configuration>`, as Pac-Man's
Difficulty and Ghost Names are: MAME passes over a line of the wrong
type without saying so, and the run has MAME's default for it. Dig Dug's `test/dd/compare.sh` makes
one from `DD_DSW`.

## The description

One line each, `#` to the end of a line is a comment, and a part's name
goes in quotes. Numbers can be hex (`0x4000`).

| line | what it says |
|---|---|
| `system mappy` | MAME's name for the system |
| `magic MPFR` | the 4 characters each record starts with (default `MCFR`) |
| `frames 3600`, `pixevery 60`, `fps 60` | the defaults for `mame-dump.sh` (600, 0, 60) |
| `screen :screen` | the screen to take pictures of |
| `range "name" CPU SPACE FIRST LAST` | bytes read through a CPU's space, as the CPU reads them |
| `share "name" TAG FIRST LAST` | bytes of a memory share |
| `regs "name" CPU REG:2 REG:1 ...` | registers by MAME's state names, each 1, 2 or 4 bytes, little-endian |
| `input NAME PORT MASK ...` | a name for the script: the port's fields with those masks |
| `tap NAME CPU SPACE FIRST LAST` | log every write to these addresses (NAME is one word) |
| `item "name" TAG ITEM FIRST LAST [BYTES]` | entries FIRST to LAST of a device's save-state item, each BYTES (1, 2, 4 or 8, default 1), little-endian |
| `palette "name" TAG FIRST LAST [indirect]` | the colours of pens FIRST to LAST of a palette, R G B each (`indirect`: its indirect colours) |
| `rebuilt "name" TAP FIRST LAST [FILL]` | the last byte the tap TAP saw written to each address, FILL before any (default 0) |
| `frames_by_time 0.01664` | number the frames by machine time (n at n times this) |

A record is the magic, the frame (u32), then the `range`, `share`,
`regs`, `item`, `palette` and `rebuilt` parts in the file's order.
`compare.py` reads the same file, so the two sides can't disagree about
the layout.

A range is read through the bus, handlers and all. Leave out an address
whose read changes something (a watchdog, an interrupt acknowledge, a
FIFO, a latch that clears) unless the model makes the same read, or MAME's
run and the model's part ways there.

## State that isn't in a memory share

A driver keeps much of its video state in its own members: scroll
registers, a flip bit, a palette bank, and sometimes a whole RAM that the
CPU writes through a handler (Popeye's background is 4,096 bytes of
nibbles in `m_background_ram`). None of it is a share, and a `range`
can't read it if the handler is write-only. Three lines reach it.

`item` reads a save-state item: anything the driver or a device keeps
with `save_item`, which is nearly everything MAME needs to restore a
frame. `TAG` is the device (`:` for the driver itself, `:maincpu`, a
sound chip's tag), `ITEM` the member's name, with or without MAME's `0/`
in front. To see what a device has, in MAME's Lua console or a script:

```lua
for name, index in pairs(manager.machine.devices[":"].items) do print(name, emu.item(index).size, emu.item(index).count) end
```

Popeye's driver gives `0/m_background_ram` (1 byte, 4096 entries),
`0/m_background_scroll` (1 byte, 3), `0/m_palette_bank` (1 byte, 1) and
`0/m_field` (4 bytes, 1). `BYTES` must be the item's own size: `dump.lua`
stops with the line to write when it isn't. The scroll, flip and bank
items are the video state most drivers keep outside shares, so `item` is
the way to dump video state in general.

`palette` reads `manager.machine.palettes[TAG]`, the colours the screen
is drawn with after the game's palette RAM, its PROMs and its bank have
gone through the driver's code. It catches a wrong colour table that a
`share` of the palette RAM can't.

`rebuilt` keeps an image of a range from a `tap`'s writes, as they come,
and dumps it each frame like a range. Use it for RAM that is only
written through a handler: the image is the bytes the CPU wrote, before
the driver packs them (Popeye's two writes a byte become two bytes of the
image). The tap needs its own `tap` line, and its writes are logged too.
`compare.py --rebuild TAP FIRST LAST [--fill X]` makes the same image
from two write logs after the run, for logs made without the line.

The model writes the same parts with `mame_compare.h`:

```c
mc_entries(dump, scroll, 1, 3);           // item: 3 entries of 1 byte (uint8_t, uint16_t, uint32_t or uint64_t arrays)
mc_palette(dump, rgb, 80);                // palette: 80 colours, each 0xRRGGBB
static uint8_t bg_img[0x2000];
mc_written_t bg = {0xC000, 0xDFFF, bg_img};
mc_written_fill(&bg, 0);                  // at power on (the line's FILL)
mc_written_put(&bg, addr, data);          // with every write the tap logs
mc_written_dump(dump, &bg);               // rebuilt: in the record
```

## The input script and when inputs land

Script lines are `frame name hex`, held from that frame on. The name is
a description `input` (its fields, by mask) or a port's tag such as
`:IN0` (every field of the port, by its mask).

The value is matched against each field's mask. A digital field is
pressed when the value has a bit of its mask set, and let go when it has
none. A 1 bit means pressed whether the board reads the line high or
low. So `1` presses only a field whose mask is `01`. For a coin on mask
`40`, write `40`, or `ff`, which presses every field of the input. `0`
lets go of all of them.

An analog field (a wheel, a pedal, a dial: MAME's `PORT_POSITIONAL`,
`PORT_PADDLE`, `PORT_PEDAL` and the like) takes the value itself, which
MAME clamps to the field's minimum and maximum (`mame -listxml` has
them). A model reads that value from the event as it is, since
`mc_apply()` only sets bits. By a port's tag, an analog field gets the
bits of its mask, moved down to start at bit 0.

MAME takes a field's new value at its next port update, once a frame at
the frame's start. A coin with `PORT_IMPULSE(n)` in the driver is then
held shut for n frames from that update, however long the script holds
it, so give the model the same pulse. A `PORT_TOGGLE` field (a gear
shift, a switch that stays where it's put) flips each time it is
pressed. Press it and let go on a later frame to flip it once. Holding
it doesn't flip it again, and the model has to flip on the press too.

`dump.lua` runs in MAME's `frame_done`, at the VBLANK start, and sets
frame n's events there. Frame n has run by then, so the game first reads
them in frame n+1. The model must do the same: run frame n, then apply
frame n's events. Applying them before frame n makes a lasting
difference from that frame on. The self-test shows it (`-early`).

The frame number is how many frames dump.lua has seen. With `-debug`,
MAME calls frame_done once at time 0 as well. `dump.lua` doesn't count a
call before 1 ms, or a second call at the same time. For a run whose
script doesn't start at power on, `frames_by_time` numbers the frames by
the machine time instead, as the Robotron tests do.

`mame_compare.h` reads the same script for the model. `mc_script_load`
returns 0 when it has the events (and for a NULL path, with none) and -1
when it can't read the file, so check it with `!= 0`.

## Frame timing

frame_done comes at the start of the first screen's VBLANK. A frame's
time is the screen's: its pixel clock's period (in attoseconds, rounded)
times the pixels in a frame. A CPU's cycle is rounded the same way, so
the frame needn't be a whole number of cycles. The model must end its
frame at the same cycle, and put what the chips do in the frame (an
interrupt, a flag) at the same cycles too.

A ColecoVision (`coleco`): the TMS9928A at 10,738,635 Hz / 2, a pixel
186,243,427,236 attoseconds, 342 pixels a line, 262 lines. The Z80 at
3,579,545 Hz, a cycle 279,365,114,840 attoseconds. The screen starts at
its VBLANK at power on. So:

- a line is 228.00002 cycles, and a frame 59,736.0056 cycles, so MAME's
  frames come a cycle later than 59,736 a frame every 180 frames;
- frame_done is at the VBLANK, the chip's line 244, at k x 59,736.0056
  cycles from power on;
- F (the status's bit 7, and the NMI) is set at line 193 of the picture,
  the chip's line 233, pixel 37: 251 lines and 37 pixels after the
  VBLANK, cycle 57,252.67 of the first frame and 59,736.0056 later each
  time. (The chip's line numbers are MAME's: the picture's line 0 is its
  line 40.)
- the chip looks at picture line y's sprites at its pixel 37, (193 - y)
  x 228 cycles before F (`lib/tms9918`, `tms_lines_by()`).

MAME's scheduler runs the Z80 the whole cycles before a timer's moment,
so a model that works out each moment in attoseconds and runs the Z80 to
`moment / 279,365,114,840` cycles gets MAME's cycle for each, over any
length of run:

```c
typedef unsigned __int128 u128;
const u128 PIX = 186243427236u, LINE = PIX * 342, FRAME = LINE * 262, CYCLE = 279365114840u;
const u128 start = (u128)(k - 1) * FRAME;                                // frame k, from 1
uint64_t f_at = (uint64_t)((start + 251 * LINE + 37 * PIX) / CYCLE);     // F
uint64_t done = (uint64_t)((start + FRAME) / CYCLE);                     // frame_done
```

With 59,736 a frame, a model stays with MAME for about 180 frames, then
a cycle off, which a game that polls the status shows sooner or later.

MAME rounds each period down to a whole attosecond (`attotime::from_hz`
divides and drops the rest). So a frame that should be a whole number of
a CPU's cycles comes out a few attoseconds short, and its VBLANK falls in
the cycle before. A board whose frame is exactly N cycles of its CPU in
theory sees each VBLANK a cycle early in MAME. Work the moments out in
attoseconds with MAME's rounded periods and run the CPU to the whole
cycles before each, as above, instead of adding N cycles a frame.

## The files

- `.dump`: a record a frame, as above.
- `.pix`: for every Nth frame, the frame (u32), the width and height
  (u16), then B G R A a pixel. It is `screen:pixels()` in frame_done:
  the screen's own bitmap, before MAME turns it. The screen keeps two
  bitmaps and swaps them at the VBLANK, so in frame n's frame_done
  `pixels()` gives the picture drawn in frame n-1, finished at the
  VBLANK before, not the one frame n has just drawn. (A snapshot,
  `-snapname` or `video:snapshot()`, gives frame n's.)

  So the model writes its picture a frame late. A model that draws a
  line at a time as the beam goes, and ends its frame at the VBLANK as
  MAME does, has just finished frame n's picture when it writes the
  record: it keeps two pictures, and writes the one before. A model that
  draws the whole picture at once at the end of its frame writes the
  picture it drew at the end of frame n-1, then draws frame n's. Writing
  frame n's own picture gives every frame that changes a difference.

  The colours are the palette's when `pixels()` is called. A screen
  drawn in pens (most arcade boards: `bitmap_ind16` and a palette) keeps
  pens in its bitmap, and `pixels()` looks each one up in the palette as
  it is in frame_done. So frame n's picture is frame n-1's pens in frame
  n's colours, and the model writes the last bitmap it finished through
  its palette as it is now. A frame where the game changes its colours
  shows it. A screen drawn in RGB keeps the colours it was drawn with.
- `.rot`: one line, `rot 180`, how MAME turns the screen's pictures to
  show them: its `screen:orientation()`, the system's `ROT` with the
  screen's own flags, as a clockwise angle and then `flipx` or `flipy`
  for a mirror of the turned picture. `dump.lua` writes `mame.rot` beside
  `mame.pix`. `pix2png.py` and `png256.py` read `FILE.rot` beside
  `FILE.pix` and turn its pictures by it, or by the `.rot` of another
  `.pix` in the same command, so a model's pictures beside MAME's are
  turned the same. `--rot N` turns them by N instead (`--rot 0` for the
  bitmaps as they are), and a `.pix` with no `.rot` anywhere isn't
  turned, as before. A model can write its own with
  `mc_pix_rot("out/model.pix", 180, 0, 0)` (model.rot). `png256.py
  diff`'s x and y are in the turned pictures.
- `.taps`: a line a write: the tap's name, the frames done before it, the
  address, the data and the machine time inside the write (whole seconds,
  attoseconds). MAME's CPUs count each bus cycle as they make it, so this
  is the end of the write's own cycle. For lib/m6809, that is the
  instruction's start plus `m6809_write_cycles` (`lib/m6809/README.md`,
  "Write timing"). The lines are in the order MAME ran the writes, and
  each CPU runs its timeslice ahead of the others, so times on different
  CPUs can go back. A model on lib/sched runs them in the same order.

## The plugin's lists

A model that runs a frame plugin's machine, and its mirror
(`lib/tms9918`'s `mirror_frame()`), makes the lists the plugin would send
the console. Written to `lists.bin`, as `test/host/host.c` writes a
plugin's, `tools/mame-replay.sh` plays them to the SDK's real frame
kernel in MAME, and `tools/listlevel.py` says how loud they are. So the
console's side is checked over the same frames as the machine's.
`mame_compare.h` writes the records:

```c
FILE *lists = fopen("out/lists.bin", "wb");
// each frame n, after mirror_frame() made the list:
mc_list(lists, mc_frame_ms(n, 59736, 3579545), list, len, MC_LIST_CONTROLLER2);
```

`MC_LIST_CONTROLLER2` when the plugin has `CONTROLLER2`, and
`MC_LIST_BACK_TO_BACK` for a list that runs straight into the next.
`mc_frame_ms()` is the time at frame n's end, which the replay and
`listlevel.py` go by.

## What fails

`compare.py` prints each part's matching frames and its first difference.
MAME can stop a CPU partway through an instruction at a frame's end, so
one or two bytes that differ for a single frame are counted but pass. A
range, share, item or rebuilt part fails when more than two of its bytes
differ in a frame, or a byte still differs the frame after (an item
counts entries, a palette counts pens, shown as `entry 2 (0DD6 vs 0CD6)`
and `pen 2 (905007 vs 915007)`). Registers are shown, with the
register's name, but don't fail, because MAME's PC can be inside an
instruction. Any picture difference fails. Write logs fail when the writes
or their order differ, or when a write's time is off by more than
`--slack-us` (default 0). `--strict` fails any difference at all, as the
Time Pilot tests do, `--from N` starts at frame N and `--show N` lists N
differing frames a part.

`tapcheck.py DESC DUMP TAPS PART [NAME=OFFSET]` checks a log against the
dump it came with: each frame's bytes in PART with the next frame's
logged writes applied must be the next frame's bytes. That shows no write
was missed or misread. `snd_sub=0x4000` moves a tap's addresses into the
part's (the sub CPU's $0000 is the main CPU's $4000 on Mappy).

## Things the scripts take care of

- MAME runs an autoboot script again on a soft reset, and the old taps
  and frame_done callback are still there. `dump.lua` sets up once, under
  a global.
- MAME runs on a little after `exit()`. Nothing is written after the last
  frame.
- A write tap's callback must return nothing: MAME writes what it
  returns.
- `read_range` is used when the space has it and `read_u8` when not. The
  bytes are the same (the Mappy proof below compares them).
- MAME removes a write tap when Lua's garbage collector takes the object
  `install_write_tap` returned, and ends a subscription from
  `emu.add_machine_frame_notifier` the same way. A tap or a notifier held
  only in a local works for a while and then stops, at no particular
  frame. In a Popeye run with no `collectgarbage` call, a tap on the
  sound chip's ports held in a local stopped after 205 writes (a kept one
  went on to 6,295) and a notifier in a local after 101 frames of 1,200. `dump.lua` keeps every one in
  the global `mc_keep`. `emu.register_frame_done` keeps its own function,
  and `dump.lua` uses it, with a kept notifier when it isn't there.
- The palette a screen is drawn with is `manager.machine.palettes[TAG]`
  (`pen_color`, `indirect_color`, `entries`). The device of the same tag in
  `manager.machine.devices` has no colours.
- A device's `items` table takes a while to build, so `dump.lua` looks an
  item up once and reads it through `emu.item` every frame.

For the sound itself, `-wav` records MAME's and `tools/wavlevel.py`
compares the loudness. A tap on the sound chip's registers compares what
drives it.

## Traces

When a compare gives the first frame that differs, a trace of every
instruction around it gives the first instruction that differs:

```sh
tools/mame-compare/mame-trace.sh game.desc out/trace -roms ~/roms/game.zip -from 599 -frames 601 \
    -script script.txt -dasm :audiocpu 0 0x2fff
```

It runs MAME as `mame-dump.sh` does, with the same description, input
script and frame numbers, and with its debugger on, headless (`-debug
-debugger none`). `dump.lua` loads `trace.lua`, which gives the
debugger its commands from Lua. OUTDIR gets:

- `trace-maincpu.txt` (a CPU's tag, its colons as dashes): a line an
  instruction, the registers before it and then MAME's `PC: instruction`,
  such as `SP=87FC AF=0040 BC=0000 DE=8800 HL=87FF IX=FFFF IY=FFFF 0867: ld a,($81D7)`
  (MAME pads the instruction with spaces). A line `-- frame
  N` marks where frame N ended, so the lines after it run in frame N+1
  (each CPU runs its timeslice ahead, so this is where that CPU had got
  to). MAME adds its own lines when an interrupt is taken (`(interrupted
  at 00C2, IRQ 0)`, with a blank line each side). For a model's trace,
  write the registers and the PC the same way and compare the part before
  the first colon: `grep -v '^--' trace-maincpu.txt | cut -d: -f1`.
- `dasm-audiocpu-0000-2FFF.txt` for each `-dasm TAG FIRST LAST`: MAME's
  disassembly at frame FROM's end, so a banked area shows the bank mapped
  then.
- the run's `mame.dump`, `mame.taps` and `mame.done`.

The CPUs are each `regs` line's, with its registers but the PC (the
trace has it), or `-cpu TAG=REG:SIZE,REG:SIZE` for each one asked for
(`-cpu TAG` for no registers, `-cpu none` for a dasm only). `-from F`
starts at frame F's end (0, the default, is power on, before the first
instruction) and `-frames N` stops at frame N's (default F + 10). MAME's
loop folding is off unless `-loops`.

What MAME 0.288's debugger does, which `trace.lua` works around:

- With `-debugger none`, a `-debugscript` is never read: MAME reads it
  only while the debugger is stopped, and nothing stops it. The commands
  have to come from Lua, `manager.machine.debugger:command("...")`.
- A trace's action (`{tracelog "A=%02X ",a}`) writes to the trace of the
  CPU the debugger shows, with that CPU's registers, whichever CPU is
  running it. So only one CPU a run can have registers: the one shown,
  which Lua sets with `manager.machine.debugger.visible_cpu`.
  `mame-trace.sh` gives each CPU with registers a run of its own, and
  fails if the runs' dumps differ.
- The debugger starts stopped, and stopping shows the CPU it stopped on,
  the main CPU, which takes the registers from another CPU's trace until
  the first frame's end. `trace.lua` sets
  `debugger.execution_state = "run"` before the first instruction, which
  changes nothing else (the dump is the same bytes).
- `dasm FILE,ADDR,LENGTH[,BYTES[,CPU]]` reads the CPU shown unless it's
  given the CPU, so give it: `dasm sound.txt,0,3000,1,:audiocpu`.
  `focus :audiocpu` doesn't change the CPU shown: it makes the debugger
  ignore every other CPU, which also stops their traces, so `dasm` after
  it still gives the main CPU's code.
- The debugger reads numbers as hex, and a bare one can be a register's
  name: `A`, `BC` and `DE` are registers, not numbers. Write `0x10` or
  `#16`.

## The self-test

```sh
tools/mame-compare/selftest.sh
```

It needs a C compiler and Python 3, and no MAME or ROMs. It builds the
kit's own Lua (`lua/vendor`) with a little of `io` and `os`, and runs
`dump.lua` in a fake MAME (`selftest/fake_mame.lua`) around a made-up
board. `selftest/model.c` writes the same board through `mame_compare.h`.
It checks that:

- the two write the same dump, pictures and write log, byte for byte,
  with a frame_done at time 0 first, the script run twice and a frame
  after exit, and with `frames_by_time` too
- with `selftest/video.desc` added (items of 1 and 2 bytes, pens,
  indirect colours and a rebuilt image), the same, and the rebuilt part is
  `compare.py --rebuild` of the log at every frame
- `dump.lua` gives the same dump on a MAME without `register_frame_done`
- the fake MAME, which collects every frame and holds taps and
  notifiers weakly as MAME does, drops a tap and a notifier nothing keeps
  (`selftest/gc_check.lua`), so a `dump.lua` that lost its taps would fail
  the byte-for-byte check
- `compare.py` passes the same run and a one-frame glitch, shows a
  register difference, and fails a lasting difference, three bytes in a
  frame, a picture, a write's data and a write's time (and passes that
  within `--slack-us`), and inputs applied a frame early; it passes an
  item's entry wrong for one frame and fails a pen wrong for two and a
  wrong write in the rebuilt image, with and without `--rebuild`
- an `item` line with the wrong entry size stops with the right line
- `tapcheck.py` passes the log and catches a wrong write
- `pix2png.py` turns the pictures: by `--rot`, by `mame.rot` (90, and 90
  then mirrored) or a model's `mc_pix_rot`, and not at all with no `.rot`;
  `png256.py` turns a model's `.pix` with no `.rot` as MAME's beside it,
  and gives a diff's and a zoom's x and y in the turned pictures (raw with
  `--rot 0`)
- `mame-trace.sh`, with a stand-in `mame` running the fake MAME and a
  fake debugger that acts as MAME's (a trace's action and `tracelog`
  write for the CPU shown, `dasm` without its CPU reads the CPU shown, a
  stop at the first instruction shows the main CPU, a bare number can be
  a register), writes each CPU's trace with its own registers from the
  first instruction, a run each, headless with `-debug -debugger none`;
  its dump is `mame-dump.sh`'s; it fails when the runs differ; and
  `trace.lua` stops on registers for two CPUs in one run and on a MAME
  without `-debug`
- `mc_script_load` fails on a script it can't read
- `mc_list` writes `lists.bin`'s records byte for byte as
  `test/host/host.c` does, with the time, controller 2 and back to back
- `mame-dump.sh`, with a stand-in `mame`, passes every headless flag and
  `-seconds_to_run`, never `-fullscreen`, puts the zips in the rompath,
  and fails when MAME stops early; with `-media` it passes a cartridge
  (as a full path, with a space in its name), a slot and an empty slot
  before the headless flags, which are all still there, and it refuses
  `-media` with 14 options that would change how MAME runs (`fullscreen`,
  `window`, `video`, `seconds_to_run`, `rompath`, `debug`, ...).
  `mame-trace.sh -media` passes them on, headless

## How it was proven

`examples/mappy-proof.sh` runs the Mappy plugin's own `test/mp/compare.sh`
(its mp_host, built in `$TMPDIR`, against MAME with its own `mpdump.lua`),
then MAME again through `mame-dump.sh` with `examples/mappy.desc` and the
same input script, then `compare.py` on the new MAME dump and mp_host's.
On MAME 0.288 with mappy.zip:

```sh
MP_ROMS=~/roms/mappy.zip tools/mame-compare/examples/mappy-proof.sh ../parrot-plugin-mappy attract
MP_ROMS=~/roms/mappy.zip tools/mame-compare/examples/mappy-proof.sh ../parrot-plugin-mappy game
```

| | attract (3600 frames) | game (7800 frames, mp_host's bot) |
|---|---|---|
| MAME's dumps, Mappy's and this folder's | the same bytes (40,795,200) | the same bytes (88,389,600) |
| MAME's pictures | the same bytes (60) | the same bytes (130) |
| the compare's lines and exit status | the same, 0 | the same, 0 |
| tapcheck.py on the 15XX's registers | 90,368 writes, 3599 frames, none wrong | 224,768 writes, 7799 frames, none wrong |

The compare itself, attract mode:

```
frames compared: 3600 (1..3600)
  video RAM            3587/3600 frames identical, first difference frame 14 at 00B7 (00 vs C4)
  work RAM             3583/3600 frames identical, first difference frame 6 at 10D3 (E8 vs 30)
  15XX                 3597/3600 frames identical, first difference frame 697 at 4262 (5C vs D0)
  58XXs                3600/3600 frames identical
  main CPU registers   1279/3600 frames identical, first lasting difference frame 6 at byte 6 (D3 vs D4) [X]
  sub CPU registers    1065/3600 frames identical, first lasting difference frame 1 at byte 1 (00 vs E0) [PC]
  picture              60/60 identical
```

The RAM differences are single frames where MAME stopped a 6809 inside an
instruction. A run with `-debug` gives the same first 120 frames, byte
for byte.

On Jungle King (MAME 0.288, junglek.zip, ROT180):

- `mame-trace.sh test/jk/junglek.desc ... -frames 11 -dasm :maincpu 0
  0x7fff -dasm :audiocpu 0 0x2fff` traced both Z80s with their registers
  in two runs (5.9 seconds) whose dumps were the same bytes, and the
  first 11 frames of a run without the debugger's. Without the
  registers and frame marks, the traces are those of the port's own
  `tr.lua` line for line (90,999 and 51,582 instructions), and the two
  dasms are its `main.txt` and `sound.txt`. `focus :audiocpu` then
  `dasm` gave the main CPU's code, and a sound CPU's trace with an action
  wrote its registers into the main CPU's trace (the main CPU's own
  registers, too).
- `pixels()` in frame 601's frame_done, turned as `mame.rot` (`rot 180`)
  says, is MAME's own snapshot in frame 600's, colour for colour. Not
  turned, 20,910 pixels differ. (A snapshot is of the picture just drawn,
  `pixels()` of the one before.)
- In the six frames of 3600 where the pens changed (9, 13, 359, 1642,
  1658 and 2791), no pixel of `pixels()` was in a colour only the frame
  before's pens had, and 56,444 to all 57,344 were in colours only the
  new pens have (frame 359 changed pens no pixel used). A pen changed with `set_pen_color` between two `pixels()`
  calls in one frame_done changed its 35,022 pixels in the second.

`examples/popeye-proof.sh` proves the `item`, `palette` and `rebuilt`
lines on Popeye, whose background RAM is not a share. On MAME 0.288 with
popeye.zip, attract mode, 3600 frames (14 seconds):

```sh
PP_ROMS=~/roms/popeye.zip tools/mame-compare/examples/popeye-proof.sh
```

```
frames 3600, background writes 38372
rebuilt part = --rebuild of the log:      3600/3600 frames
rebuilt part gives m_background_ram:      3600/3600 frames
palette banks [0, 11], pen sets for each: [1, 1]
background scrolls seen: 8
```

The rebuilt image, packed two nibbles a byte as the driver packs them,
is `m_background_ram` at every frame. An older description (Popeye's own
test, ranges, shares, registers and taps only) gives the same dump,
pictures and write log, byte for byte, with this `dump.lua` and the one
before it.
