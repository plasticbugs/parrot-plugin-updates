# Porting an emulator or other big code

The published plugins are worked examples, each with its full source:

| Plugin | Repository | Core | What to look at |
|---|---|---|---|
| NES | `parrot-plugin-nes` | QuickNES (LGPL-2.1) | `src/nescv.c`, the picture encoder the others reuse (now in the kit as `lib/nescv`), and `nesapu.h` for sound |
| Game Boy | `parrot-plugin-gameboy` | Peanut-GB (MIT) | saves written in `cvf_on_exit()`, a speed-up that skips the game's wait loops |
| Master System, Game Gear | `parrot-plugin-sms-gamegear` | SMS Plus (GPL) | another machine on `nescv` |
| MSX | `parrot-plugin-msx` | the Z80 from pico-smsplus (GPL-3.0), C-BIOS | a machine with the console's chips: its video RAM mirrored, not drawn (now in the kit as `lib/tms9918`), its sound on the console's SN76489 (`lib/ay2sn`) |
| PC Engine | `parrot-plugin-pcengine` | PCE-GO (GPL-2.0) | a picture bigger than the TV: view keys and squeezing |
| Vectrex | `parrot-plugin-vectrex` | its own, following MAME's Vectrex driver (BSD-3-Clause) | vectors drawn into a bitmap |
| Star Wars, The Empire Strikes Back | `parrot-plugin-starwars`, `parrot-plugin-esb` | their own boards, following MAME's Atari Star Wars driver (BSD-3-Clause) | an arcade vector game drawn into a bitmap, the TMS5220's speech through the DAC, a flight yoke on the stick |
| Donkey Kong, Time Pilot, Mr. Do! and the other arcade games | `parrot-plugin-dkong`, `parrot-plugin-timeplt`, `parrot-plugin-mrdo`, ... | their own boards, following MAME's drivers (BSD-3-Clause) | a portrait screen at 3/4 with the HUD in the margins, the sound CPU, tests against MAME (Time Pilot's and Mr. Do!'s `test/`) |
| SCUMM | `parrot-plugin-scumm` | ScummVM's SCUMM engine (GPL) | a 900 KB plugin run from flash (`XIP`), a mouse pointer as a sprite, MIDI out to a computer |

They are at `https://github.com/plasticbugs/<repository>`. The kit
itself (its examples, `lib/`, `test/` and these references) is enough to
port something. When you can reach GitHub, the plugin closest to the job
is still worth reading before you design a port, for the choices it
made.

## Plan around the budgets

| Budget | Size |
|---|---|
| CPU | one Cortex-M33 at 150 MHz for the plugin, or 200 with `CLOCK 200` (core 1 serves the bus) |
| a TV frame | 16.7 ms |
| video RAM writes | about 1,800 bytes a frame, in the frame kernel |
| SRAM | about 507 KB for code, data and heap |
| PSRAM | 8 MB, slower than SRAM and read through a cache |

- **Keep the game's speed and the picture's rate apart.** Run the core at
  its own speed, 60 frames of game time a second, and send the TV a new
  picture only when the last one has fully arrived. A busy picture then
  takes a few frames, the game doesn't slow down, and the console always
  shows a whole picture. The NES and PC Engine plugins work this way,
  and the PC Engine plugin's note shows the pictures a second it got.
- **Don't set the system clock in the plugin.** The SDK's bus loop on
  core 1 is timed for the clock the plugin was built for. A PC Engine
  build that set 200 MHz in its own code crashed the console. `CLOCK 200`
  in `cvcart_plugin()` is the way to 200 MHz, a third more time a frame.
  It's an overclock, so use it only when 150 isn't enough
  (`sdk/firmware/revc/sdk/CLOCK.md`).
- **Big data goes in PSRAM**: the game's ROM, buffers, tables. Hot loops
  and the data they touch every cycle stay in SRAM. A cache miss to PSRAM
  costs far more than an SRAM read.
- **Measure on the cart.** The simulator runs the loop far faster than the
  M33 does. Put the slowest frame time, pictures a second and frames
  missed into the note (`cvf_note`), so the user can read them after
  RESET and tell you.

## Timing

`parrotcart_frames()` builds the plugin with the frame kernel and the
SDK's two-sample bus loop (`cvframes_serve2()`, `cvfserve.S`). Core 1
acts on an address only when two samples of the console's pins, 60 ns
apart, agree. The older loop acted on one sample. On a console, the
74HCT245 switching the data bus spoils a sample now and then, and with
the old loop The Empire Strikes Back got wrong bytes: commands out of
place, a green border, a restart. With the new loop it played clean, and
all the cart's frame plugins are built with it now. Don't switch it off.
It's timed for the plugin's clock, 150 MHz or 200 with `CLOCK 200`.

- **The budget.** A frame is 59,736 Z80 cycles, and the vertical blank
  is the first 15,960 of them. Add up each list's cost as you build it,
  by the costs in `gbkernel.asm`'s header: 480 for the kernel's start
  (660 with `CONTROLLER2`), a video RAM run 106 plus 23 a byte in the
  blank and 31 a byte after it, sound 75 plus 52 a byte (the chip holds
  the Z80 for about 29 cycles at each byte), a register 114, and 54 and
  52 for the two ends. The models in `test/run.sh` and the simulator
  fail a list whose blank part runs past 15,360 cycles or whose whole
  runs past 58,536. The template keeps 2,000 and 4,000 cycles in hand.
  That leaves room for about 1,800 bytes of video RAM a frame.
- **Safe to run twice.** When no new list has come, the console runs the
  last one again. Absolute video RAM writes, registers and sound bytes do
  no harm twice. Writing the noise's kind and rate restarts the noise, so
  write that register only when it changes.
- **Publishing.** `cvf_publish()` copies the list and returns false while
  the one before is still waiting. If you keep a copy of the console's
  video RAM, never drop a list. Keep it and offer it again until it's
  taken, or your copy and the console part ways. Make the next list as
  soon as the last is taken. A list that isn't there in time means the
  console runs the last one again, and its sound repeats.
- **A long job.** Reading a disk image the user picked on a page, or
  any job longer than a frame, means no new list until it's done, so the
  console runs the last one again each frame. Keep calling the task
  function through the job. A plain list repeated does no harm. A list
  of samples repeats its sound, so before a long job publish a list
  without samples (the page's, or a quiet one) for the console to
  repeat. The models' last line counts the lists run again, and how many
  of them were lists of samples (longer than a frame). There's no helper
  yet that keeps a list going during a job.
- **Telling you're behind.** The SDK has no signal for it, but
  `cvf_frames()` counts every list the console starts, a repeated one
  too. Count the lists you publish. When `cvf_frames()` has gone up by
  more than that since the start, the difference is the lists the
  console ran again, less one if a list is still waiting
  (`cvf_waiting()`). `lib/arcade/arcrun.h`'s `arc_late()` keeps the
  count, and `test/run.sh`'s `arcade-late` checks it against the model's.
  The arcade plugins put it in their note.
- **The note.** The cart's arcade plugins leave one like
  `60/s 0L 8.7ms s0 h1`: pictures a second, lists the console ran again
  since the start, the slowest list lately, and from `cvf_bus_counts()`
  the addresses the bus loop refused (`s` looked like a select, `h` like
  the header). A few refusals are normal. They are addresses the old loop
  would have acted on. The menu shows the first 32 characters of a note
  and drops the rest, so put what matters first and keep the plugin's
  name short (`POPEYE 60/s 0 late 9.1ms` is 24).

### Lists back to back

A plugin that plays samples (below, "The sound") makes every list a
little longer than a frame. The console then goes from one list straight
into the next without waiting for the frame's start, and a list's length
is the sample clock. Build it with `parrotcart_frames(mygame
BACK_TO_BACK)`. That changes nothing on the cart, but the models then
check each list past 58,536 cycles as a back-to-back one:

- By MAME's costs (below), the list plus the kernel's 459 cycles between
  lists must come to more than a frame, 59,736. A shorter one makes the
  console wait for the next frame, a gap in the sound, and the models
  fail it. So does the MAME step in `test/run.sh`, which counts the
  lists followed by a wait.
- Only the first list starts in the vertical blank. The others start
  wherever the last one ended, so their blank part must be empty and
  every video write goes in the second part, at 31 cycles a byte.
- `cvf_frames()` counts the lists the console starts, not TV frames.

Without `BACK_TO_BACK`, the models fail every list past 58,536 cycles.
If such a list has nothing in its blank part, they also say it may be
meant to run back to back.

[`examples/samples`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/samples) does all of it: 100 samples a list, evenly spaced,
with runs of the picture between them to fill the time. `lib/arcade`
builds such lists for an arcade plugin, with the picture and the DAC
(its README).

How long to make a list: count its commands by the header's costs, from
its first command. MAME 0.288 runs a sound byte a cycle faster than the
header counts, and the kernel takes 459 cycles between back-to-back
lists. So a back-to-back list's period in MAME is

```
commands by the header's costs - sound bytes + 459
```

That's measured, to the cycle, in MAME with the frame kernel, for lists
of 100 to 500 sound bytes. On the console a sound byte costs what the
header says (it counts the chip's wait), so there the period is about
the commands plus 459. Keep the count the same in every list, so the
console's sample clock is steady, and make it long enough for the most
sound bytes a list can have:

```
commands >= 59,277 + the most sound bytes in a list + about 100 to spare
```

With `CONTROLLER2` the kernel takes 638 cycles between lists, so it's
59,098 there.

[`examples/samples`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/samples) has 307 sound bytes and about 59,690 cycles of
commands, 86 to 99 over a frame in MAME. An arcade plugin's 100 samples of three writes
each, up to two more each for the timing and eight for the tones come to
508 bytes. That needs about 59,890 cycles of commands. Time Pilot and
Mappy count a list from 357, so for them it's about 60,250 (Mappy has
60,236). Time Pilot's 60,036 is 200 short: in a 30-second run, MAME
waits after 1,726 of its 1,775 lists. The console plays 100 samples in
`commands + 459` cycles, about 5,930 a second.

The costs, by each count:

| | `gbkernel.asm`'s header | MAME 0.288 |
|---|---|---|
| a video RAM run of n bytes, after the blank | 106 + 31n | the same |
| sound, n bytes | 75 + 52n | 75 + 51n |
| from a list's end to the next one's first command, back to back | | 354 (533 with `CONTROLLER2`) |
| the NMI, once a frame, wherever the list is | | 105 |
| from the last sample's first write to the next list's first | | 688 |

A list of 100 samples has about 310 sound bytes, so by MAME's costs it's
about 0.5% shorter than the header says, and its samples play that much
faster in MAME. That's fine for the sound, but don't expect the header's
costs to give an exact sample clock.

## The picture

The TMS9918 has 15 fixed colours, two per 8x1 run, and 256x192 pixels.
Most machines have more colours, finer colour placement and a taller
picture.

- **Colours**: map the machine's palette to the nearest of the 15 (the
  encoders use a table), then pick two colours per 8x1 run. Dark colours
  mostly vanish, because the palette has almost none. Most arcade boards
  make each colour from a few bits through resistors. Don't work the
  levels out by hand: `lib/resnet` has MAME's
  `compute_resistor_weights()` and `combine_weights()`, with the same
  names and arguments, so the driver's palette function ports line for
  line. Work the weights out once at the start and keep each channel's
  levels as a table of ints, since doubles are slow on the M33. A board
  that uses MAME's `res_net_info` form (`compute_res_net`, as Popeye
  does) still needs its own code.
- **Tiles**: if the machine draws from 8x8 tiles, as the NES, SMS and PC
  Engine do, cut the picture along its tile grid. Most cells repeat, so
  each third of the screen keeps a cache of 256 cell patterns and a
  picture costs 16 bytes for each new cell plus the names that change.
  The kit's `lib/nescv` does this with double-buffered name tables, so a
  picture is never shown half drawn. Feed it a band of 8 lines at a time
  as the emulator draws, or only the columns that changed
  (`nescv_band_cols()`), and build it with `NESCV_FAST_KEYS`. It's LGPL
  2.1, so a plugin that uses it credits it and links to its source.
- **Height**: games draw 224 to 288 lines and the TV shows 192. Scaling
  the whole picture by 3/4 often fits it with nothing cut off, and the
  SDK does it: `cvscale34()` in `cvscale.h`, built into every frame
  plugin. Of each 4 lines it keeps the 1st and the 4th and turns the
  middle two into one. Where one of those two differs from the lines on
  both sides of it, it keeps that one, so a stroke 1 pixel wide survives.
  Then it does the same with the columns. It works on pens (the machine's
  colour numbers, any 8-bit values), so scale first and map to the
  TMS9918's colours after. A 224x256 picture becomes 168x192, and a
  240x256 one 180x192, with black at the sides.
  For other sizes (278 columns to 256, 215 lines to 179), the kit's
  `lib/scalen` does the same with the pairs spread evenly, and can make
  one 8-line band at a time to save RAM.

  ```c
  // w x h pens (multiples of 4) to 3w/4 x 3h/4; columns cx0 to cx1 - 1 only (0, w: all)
  cvscale34(src, src_stride, w, h, 0, w, dst, dst_stride);
  ```

  A scaled picture no longer lines up with 8x8 tiles, so send it as a
  bitmap: keep a copy of the console's pattern and colour tables and send
  the bytes that change. A view the user moves with keypad keys is the
  other way, for games where fine detail matters more than seeing the
  whole screen, such as ones full of text. Pick a sensible start for it.
- **The arcade layout**: a portrait arcade screen 224 wide comes out 168
  wide at 3/4. Put it in the middle, at x 44, and five 8-pixel columns on
  each side are free, since none of them shares an 8x1 run with the game.
  The cart's Donkey Kong and Pac-Man plugins cut the score, high score,
  lives, level and bonus out of the status rows and set them in those
  margins, with the play area in the middle. If the play area is still
  too tall, scale only it, and move the rest to the margins the same way.
  Text in the margins reads better at the arcade's own size: five columns
  hold five of its 8x8 characters, so draw labels, scores and lives
  unscaled, stacked where they don't fit across, and scale only what has
  to shrink. Scaled 8x8 text loses strokes: Time Pilot's CREDIT came out
  CREDII at 3/4, its T's crossbar gone, until its HUD went to the
  arcade's size. Check every piece of the margins against the arcade's
  picture, glyph by glyph, for a lost stroke or a closed gap.
- **Sprites**: the TMS9918's 32 sprites, 4 to a line, are useful for a
  mouse pointer or a few objects, not for another machine's 64.
- **Model video RAM.** Keep a copy of what the console holds, send only
  the bytes that differ, and keep each list until `cvf_publish()` takes it
  so the model stays in step.

## The sound

The SN76489 has three square-wave voices and a noise voice. Read the
machine's sound registers once a TV frame and turn them into PSG bytes:
the three most important tones, and noise for drums. Samples and voices
don't carry over. `nesapu.h` and the SMS plugin are examples. Send the
bytes in the frame list (command 2), and expect a sound write to cost the
Z80 about 29 cycles more than the chip's datasheet says.

Write the whole chip in every list: each voice's tone and volume and the
noise volume, including what hasn't changed and the volumes of voices
you don't use. Now and then the console reads a byte from the cart
wrong, and if that byte was a sound write, the register stays wrong
until something writes it again. An arcade plugin that set its tones up
once, and never wrote the voices it didn't use, got a low buzz under the
game after one bad byte. It lasted until RESET. Ten bytes cost about 1%
of a frame. If you play samples through the volume registers, set the
tones' pitch again in every list as well. Leave the noise's kind and
rate until they change, because writing that register restarts the
noise.

Samples can go out through tones parked at a period of 1, with their
volumes summed as a DAC. Use three tones: with two, Donkey Kong's sound
had only about 20 distinct levels and was scratchy in quiet parts, and a
third tone fixed it. `tools/mkdac3.py tools/ladder.json OUT.h PREFIX`
makes the table: 512 levels, each a choice of the three attenuations,
from levels measured on a real console, chosen so neighbouring levels
differ little (the console hears a sample's three writes one at a time).
The cart's Q*bert, Pac-Man, Donkey Kong and Time Pilot plugins play their
sound that way, about 6,000 samples a second, with their lists back to
back (above, "Lists back to back"). [`examples/samples`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/samples) is the small
version to start from, and `lib/arcade/arcdac.h` is theirs, with the soft
knee and the fade-in after silence. It's more work than tones, so try
tones first.

### How loud

The cart's first arcade plugins came out far too quiet next to a
cartridge, so the TV had to be turned well up for them. Aim for the
loudness of an ordinary ColecoVision cartridge at the same TV setting.

Four cartridges recorded in MAME with `-wavwrite` and measured with
`tools/wavlevel.py` give an `rms` of -20.5 to -23.9 dBFS (Donkey Kong
-20.5, Smurf -21.1, Lady Bug -23.9, Mr. Do! -23.9), about -22 on
average. Aim within 3 or 4 dB of that and not above it. The first
arcade plugins measured about 12 dB below it.

- With tones, map the machine's full volume to the chip's full volume
  (attenuation 0), not to the middle of its range, and keep the balance
  between the voices.
- With samples, scale the mix up to that level, and round the peaks off
  with a soft knee instead of clipping them. Below the knee k (about 3/4
  of full scale) a sample stays as it is. Above it, with x and y as
  fractions of full scale and the sign kept:
  `y = k + (1 - k) * (1 - exp(-(x - k) / (1 - k)))`. Put it in a table.
- Measure it. `tools/loudness.sh src 30 "SCRIPT"` runs the plugin for
  30 seconds with a script that makes it play, records what it sent
  through the real kernel in headless MAME, and says OK or FAIL against
  the cartridges. It works for screen plugins too: their sound goes to
  `sound.bin` beside `lists.bin`. To compare with a cartridge you own,
  record it in MAME with `-wavwrite` and measure both with
  `python3 tools/wavlevel.py` (`docs/testing.md`, "How loud"). Then ask
  the user to listen on a TV.
- The MAME step needs the ColecoVision BIOS, `coleco.zip`, which the kit
  can't include. Ask the user for the folder that has it and set
  `MAME_ROMPATH` to it. Never copy it into the repository. Without it,
  `loudness.sh` works the level out from the run instead
  (`tools/listlevel.py`), in the same dBFS, within about half a dB of
  MAME.
- To compare with the arcade, `tools/wavlevel.py --span arcade.wav
  plugin.wav` measures over the arcade's seconds with sound, and
  `tools/knee.py` says what the knee takes off each part of the mix.
- An emulator plays games that set their own loudness, often outside
  the cartridges' range (Pitfall II is -29 dBFS on MAME's ColecoVision),
  so `loudness.sh`'s OK or FAIL doesn't apply. Record the game on the
  emulated machine in MAME and the plugin's lists over the same play,
  and check with `python3 tools/wavlevel.py --check --emulator --span
  mame.wav plugin.wav`: more than 1 dB louder than the game, or
  clipping, fails; quieter is shown (the console's one SN76489 can't
  always reach the machine's loudest).

## Machines with the console's chips

A ColecoVision (with or without the Super Game Module), an MSX1 and an
SG-1000 are built from the console's chips: a Z80 at the same clock, a
TMS9918A for the picture, and an SN76489 for the sound, or an AY-3-8910
on the MSX and the Super Game Module. The MSX plugin works this way.
`lib/tms9918` is its video and `lib/ay2sn` its sound, made general, and
their READMEs have the code a board needs.

- **Mirror, don't draw.** The console's video chip is the machine's, so
  there is no picture to make, scale or map to 15 colours. Emulate the
  chip as the program sees it (`lib/tms9918/tms.c`: the ports, the
  address, the read-ahead, the registers) and copy its video RAM and
  registers to the console's (`mirror.c`). The console draws them, every
  mode and sprite as the machine would. That costs the M33 about 0.5 ms a
  list, and a frame of the Z80 about 4 ms (`lib/z80lite`'s README), so it
  fits at 150 MHz.
- **The status the console can't report back.** The cart can't read the
  console's video chip, so the emulated chip works out the status byte
  itself: F, 5S with the fifth sprite's number, and C, a line at a time
  as MAME's chip does (5S only while F is clear, a read leaving the last
  line's number). Give it `beam`, a function that says how many picture
  lines the chip has drawn this frame (`tms_lines_by()` works it out from
  the Z80's cycle), and each line is worked out as the beam passes it, so
  a game that moves sprites or reads the status mid-picture sees what it
  would on the machine. Pitfall II's collision bit needs that to match
  MAME. Without `beam`, `tms_vblank()` works out the frame's lines at
  once, from the sprite table as it is then (`lib/tms9918`'s README,
  "The status"). Video RAM reads come from the emulated chip's copy too.
- **NMI or INT.** On a ColecoVision the chip's interrupt is the Z80's
  NMI, on an MSX and an SG-1000 its INT. Give the line `tms_irq()` after
  `tms_vblank()`, after each control write and after each status read.
  An NMI fires on a rise (`z80lite_set_nmi()`, `lib/z80`'s
  `z80_set_nmi()`), so a game that never reads the status gets one, and
  a game that turns R1's interrupt bit on while F is set gets one at
  once, as on the machine. The INT is a level, cleared by the status
  read in the program's handler.
- **What a list can carry, and in what order.** About 1,800 bytes of
  video RAM a list, and a Z80 can write 2,800 a frame, a whole 16K in six.
  `mirror_frame()` sends the registers that changed, then the sprite
  attributes and names in the vertical blank, then the tables the
  registers point at, then the rest a little each list. A moved table
  base waits for its table, up to 4 lists, and a screen turned back on
  with more than 1,400 bytes still to go stays dark on the console, up to
  20 lists, so a new scene comes in whole a few frames late. Offer each
  list until `cvf_publish()` takes it and never drop one. Once nothing
  is waiting, each list sends 512 bytes and a register of what the
  console should already hold, so a misread byte is gone within 32
  lists. With `CONTROLLER2`, set `start_t` to 660.
- **More than 4 sprites on a line.** The console's chip leaves out the
  fifth sprite on a line and those after it, as the machine did, and it
  draws the picture, so the limit can't be lifted. What a plugin can do
  is `m.sprite_turns = true`: when the game keeps a sprite with a colour
  off a line, the lists send the sprite table in a turning order, and
  every sprite is seen, flickering, where the machine left some out
  (`lib/tms9918`'s README, "More than 4 sprites on a line"). It turns only
  when the same sprite with a colour is left out two lists running and
  the game hasn't changed its table's order for 60 lists. So games that
  park sprites of colour 0 on a line, or flicker their own sprites, are
  left as they are; turning those made things worse. Leave the switch to
  the mirror, with no rule of your own on top. It costs about 0.1 ms a
  list, and 0.2 ms while sprites take turns. Give the player a way to
  turn it off, for games that hide sprites with the limit on purpose.
- **The frame.** 59,736 Z80 cycles (262 lines of 228). Run the Z80 a
  whole frame, then `tms_vblank()`, the sound bytes and `mirror_frame()`.
  To match MAME frame for frame, put each where MAME has it:
  - MAME's frame_done, where `dump.lua` dumps a frame, comes at the
    screen's VBLANK (line 244 of the chip's 262). MAME's screen starts
    there, so frame k ends at k x 59,736 cycles from power on. End the
    model's frame there.
  - F comes earlier in the frame, at line 193 of the picture: the first
    at cycle 57,252 from power on, then every 59,736. Call `tms_vblank()`
    there, not at the frame's end.
  - MAME's frame is 59,736.0056 cycles, not 59,736 (its pixel clock and
    the Z80's clock don't divide evenly in its attoseconds), so its
    frames come a cycle later every 180 or so. A model that must stay
    with MAME for minutes works its times out as MAME does (the Super
    Game Module plugin's `test/cv/model.c`); the plugin itself keeps
    59,736. `tools/mame-compare/README.md`, "Frame timing", has the sums.

  A ColecoVision's Z80 also waits, in two places, and MAME has both:
  - One cycle on each opcode fetch (`z80_set_m1_cycles(4+1)`). With
    `lib/z80`, `#define Z80_M1_CYCLES 5`. `z80lite` has no waits, but R
    counts the fetches, so read `z80lite_r(z)` before each
    `z80lite_step()` and add `(z80lite_r(z) - before) & 0x7F` cycles
    after it. Over 3 million random instructions that gave `lib/z80`'s
    cycles with `Z80_M1_CYCLES 5`, but for one cycle more at each
    interrupt (MAME puts no wait on the acknowledge) and code that writes
    R (`LD R,A`), which games hardly use.
  - The SN76489's READY holds the Z80 at each write to it: MAME 0.288
    lets it go 32 cycles after the write, and a console about as long.
    The OUT's own 4-cycle I/O access is part of those 32, so the wait on
    top of the instruction is 28: `#define Z80_OUT_WAIT(cpu, port)
    (((port) & 0xE0) == 0xE0 ? 28 : 0)` with `lib/z80`, or 28 more
    cycles in the OUT hook with `z80lite`. 28 gives MAME's traces cycle
    for cycle; 32 runs 4 cycles slow at each write.

  Without the waits, whatever a game times by counting cycles runs fast.
- **The sound.** `lib/ay2sn` turns the machine's chips into the frame's
  SN76489 bytes: an MSX's AY and SCC, or what a ColecoVision game writes
  to its SN76489 with the Super Game Module's AY on top, on the one chip
  the console has. It works once a frame, so samples played through the
  volume registers (speech, drums) are lost. For those, the sample path
  above ("The sound") needs lists back to back, which `mirror_frame()`
  doesn't make yet.
- **MAME's drivers**, at 0.288 (`tools/mame-src.sh get PATH`):
  - `src/mame/coleco/coleco.cpp`: the BIOS at `0000`-`1FFF`, 1K of RAM
    at `6000` mirrored to `7FFF`, the cartridge from `8000`; ports `80`
    and `C0` set the controllers' mode, `A0`-`BF` the video chip (even
    data, odd control), `E0`-`FF` the SN76489 when written and the
    controllers when read (A1 picks which). The controllers' bits are in
    `coleco_m.cpp`.
  - `src/devices/bus/coleco/expansion/sgm.cpp`: the Super Game Module.
    Its AY at 7.15909 MHz / 4 on ports `50` (register), `51` (write) and
    `52` (read). Port `53` bit 0 puts 24K of RAM at `2000`-`7FFF`, and
    port `7F` with bit 1 clear puts 8K of RAM over the BIOS. Both are off
    at reset. MAME runs it as `mame coleco -exp sgm`, headless as the
    kit's tools run it.
  - `src/devices/bus/coleco/cartridge/megacart.cpp`: the MegaCart, 16K
    pages, the last one fixed at `8000`, `C000` picked by a read of
    `FFC0`-`FFFF`.
  - `src/mame/msx/msx.cpp`: the video chip at `98` and `99`, the AY at
    `A0`-`A2`. `src/mame/sega/sg1000.cpp`: the video chip at `80`-`BF`,
    the SN76489 at `40`-`7F`, the pause button on the NMI.
  - `src/devices/video/tms9928a.cpp`, `src/devices/sound/sn76496.cpp`
    and `ay8910.cpp` for the chips.
- **The BIOS is never shipped.** For the ColecoVision it is
  `/BIOS/COLECO.ROM` on the card: the console's BIOS, which firmware 1.9
  and later copies there from the console itself (8K). A plugin reads it
  from there (`fs_find(&fs, "/BIOS/COLECO.ROM", &e)`, with `CARD` in
  `cvcart_features()`), and if it's missing or not 8,192 bytes, says so
  in its note, such as `Need /BIOS/COLECO.ROM: fw 1.9+`. Its README says
  what to do: start the cart once with firmware 1.9 or later, or put
  your own copy there. On the Mac, tests take it from the user's
  `coleco.zip` (below, "Testing on the Mac first"). The MSX plugin uses
  C-BIOS, which may be shipped. The SG-1000 has no BIOS.
- **Which games it gets.** The menu gives `.rom` and `.col` files with
  the ColecoVision header to the built-in ColecoVision plugin, so a
  plugin for ColecoVision games opens another extension, such as `.sgm`,
  until firmware 1.9 (`sdk-api.md`, "CMake").

## Arcade games

Every arcade plugin uses the same keys, so someone who knows one knows
them all:

| | ColecoVision controller | USB pad |
|---|---|---|
| move | the stick | the d-pad or the left stick |
| fire (or jump) | either fire button | any face button |
| twin-stick fire (Robotron) | controller 2's stick | the right stick, or the face buttons (two at once for a diagonal) |
| coin | keypad * or # | - (minus; Share on a PS4 pad) |
| one-player start | keypad 1 | + (plus; Options on a PS4 pad) |
| two-player start | keypad 2 | |
| the board's settings (DIP switches) | keypad 3 | Home |
| back to the menu | RESET, or both fire buttons and * held 2 s (the SDK does it) | Select and Start held 2 s (the SDK does it) |

Keypad 3 opens the game's settings page (`lib/dips`): its DIP switches
by MAME's names, in the cart's font, kept on the card beside the set as
`<set>.dip`. The game stops while it's up, and a change starts the board
again, as most games read their switches only at power on. On the page
the stick picks and changes, fire or 3 goes back, and 0 puts back the
factory's settings. Leave keypad 3 free for it in every arcade plugin.
Give the plugin `USES dips` (with its set as the first `NEEDS` file):
from firmware 1.14 the menu makes the settings file before the plugin
starts, so a plugin short of RAM can leave out the code that makes files
(`DIPS_NO_CREATE`). `dips_frame()` runs the page in the loop with three
calls of the plugin's: open, a list of the page, and back to the game.

If the game also starts on a fire button, keep that. A one-player game
leaves keypad 2 unused. A game with two fire buttons can give each one
its own: the left fire and `GP_SOUTH`, the right fire and `GP_EAST`. Make
a coin a pulse of about 6 frames from the press, however long the key is
held, and need the key up for 3 frames before the next one. Some games
ignore a coin switch held shut for long, and a key that bounces should
still give one coin. `lib/arcade/arcrun.h`'s `arc_coin()` does this.

`lib/arcade` (its README) is what the cart's Donkey Kong, Time Pilot and
Mappy plugins share around their boards: the lists with samples, the
DAC, the picture 8 pixels at a time, the loop that runs the board a list
at a time, the coin and the ROMs. Start from it.

`tools/new-plugin.py` has no arcade choice yet. Start the plugin with
`--screen frames --features saves` (saves turns the card on), then take
the loop from `test/arcade/main.c`. It's lib/arcade's loop around a
made-up board, with the ROMs read from the card, the heal, the coin and
the message for a missing ROM. Add lib/arcade's sources to
`CMakeLists.txt` (its README), `NEEDS /ARCADE/<set>.zip` and
`USES dips` to `cvcart_plugin()`, and the settings page
(`lib/dips/README.md`).

Read the pad yourself, as below, and not through `cvin_update()`. That
one presses * and # with the pad's top and left buttons, which in an
arcade game would be coins.

A game with a dial or spinner (Star Trek, Tempest) takes it from
`lib/dial/dial.h`: `dial_update(&dial, left, right)` once a list gives
the dial's move from the stick held left or right (faster the longer
it's held), a pad's left stick in proportion, and a mouse's x.

A twin-stick game moves with controller 1's stick and fires the way
controller 2's stick points, in 8 directions. Build it with
`parrotcart_frames(mygame CONTROLLER2)` so the kernel reads controller 2.
On a USB pad, the left stick moves and the right stick fires. A pad
whose right stick doesn't read (a DualShock 4, `docs/features.md`) fires
with the face buttons: top up, bottom down, left left, right right, and
two at once for a diagonal. Keypad 1 and 2, * and # do what they do in
every arcade game, on controller 1.

```c
// once a list, for player 1: the console's controller and USB pad 1
uint8_t joy, fire, lines;
cvf_input(&joy, &fire, &lines);                     // low = pressed
const int key = cvin_decode_key(lines);             // cvinput.h: 0-9, CVIN_STAR, CVIN_HASH, -1
uint32_t dirs = 0, buttons = 0;
gamepad_t p;
if (cvusb_pad(0, &p)) { dirs = cvusb_pad_dirs(&p); buttons = p.buttons; }
const bool up = !(joy & 1) || (dirs & GP_UP);      // right 2, down 4, left 8, the same way
const bool shoot = (fire & 3) != 3 || (buttons & (GP_SOUTH | GP_EAST | GP_WEST | GP_NORTH));
const bool coin = key == CVIN_STAR || key == CVIN_HASH || (buttons & GP_MINUS);
const bool start1 = key == 1 || (buttons & GP_PLUS);
const bool start2 = key == 2;
static int coin_left, coin_wait;                    // one coin a press
if (coin && !coin_wait) coin_left = 6;
if (coin) coin_wait = 3; else if (coin_wait) coin_wait--;
const bool coin_switch = coin_left > 0;             // the game's coin input for this list
if (coin_left) coin_left--;
```

When both players play at once, read controller 2 (`CONTROLLER2`,
`cvf_input2()`) and both USB pads, and let `cvplayers.h` say which player
each pad is (docs/features.md, "Two players"). Cancel opposite directions
for player 2 as well, since a controller and a pad can both be player 2.
The frame kernel's start costs 180 cycles more with `CONTROLLER2`, so
check the late lists again.

For a twin-stick game, the fire direction from controller 2 and the pad:

```c
// once a list, after the code above; needs parrotcart_frames(mygame CONTROLLER2)
uint8_t joy2, fire2, lines2;
cvf_input2(&joy2, &fire2, &lines2);                 // controller 2, low = pressed
int16_t rx = 0, ry = 0;
if (cvusb_pad(0, &p)) { rx = p.rx; ry = p.ry; }     // the right stick, y up
const bool fire_up    = !(joy2 & 1) || ry > 820 || (buttons & GP_NORTH);
const bool fire_right = !(joy2 & 2) || rx > 820 || (buttons & GP_EAST);
const bool fire_down  = !(joy2 & 4) || ry < -820 || (buttons & GP_SOUTH);
const bool fire_left  = !(joy2 & 8) || rx < -820 || (buttons & GP_WEST);
// (up and down together, or left and right, cancel: no fire that way)
```

[`examples/two-controllers`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/two-controllers) shows both controllers and the pad's two
sticks live, with this rule.

Arcade controls the console doesn't have go on what it does have, and
the README says how:

- **A spinner or dial** goes on the stick: hold left or right to turn,
  faster the longer it's held, up to about the arcade's top speed. On a
  USB pad, the left stick's x turns in proportion.
- **A yoke or analog stick** follows the stick: it moves toward the end
  the stick points to and springs back to the middle when it's let go,
  as in Star Wars. On a USB pad, the left stick sets it directly.
- **More buttons than two**: the two most used get the fire buttons
  (`GP_SOUTH` and `GP_EAST` on a pad), the next go on the stick's up and
  down if the game doesn't use them, and the rest on keypad keys other
  than 1, 2, * and # (and on `GP_WEST`, `GP_NORTH`, `GP_L` and `GP_R`).
- **A wheel, a pedal and a gear shift** (Spy Hunter): the stick's left
  and right steer, turning faster the longer they're held, and its up
  and down move the pedal, which stays where it's left, as a foot on a
  real pedal does. On a USB pad the left stick steers in proportion and
  the triggers work the pedal too. A fire button shifts the gear. Spy
  Hunter puts the car in low gear by itself when it stops, since a start
  needs low, and its settings page offers automatic gears
  (`tools/mkdips.py --extra`). MAME takes the wheel and the pedal as
  analog values, which mame-compare's input script can set
  (`tools/mame-compare/README.md`).
- **Lit buttons and lamps**: a cabinet that lights a button when a
  weapon is ready, or shows where a lever is, gets a word for each on
  the screen, white when it's lit and dim when it's not. Spy Hunter's
  right margin shows the gear and GUN, MIS, OIL, SMK and VAN. Take them
  from the port the board writes its lamps to.

The pads need nothing more from the plugin. The SDK finds a pad that's
already on a powered hub when the plugin starts, and one plugged in or
pulled out while it runs (it reads the ports of hubs that never report a
change). It reads Switch, plain HID and Xbox pads. On a console that's
been tried with the Switch Pro Controller, a PS4 controller, 8BitDo pads
in their Switch mode, and an Anker hub with a Genesys GL3523 chip. A game whose stick has four ways, not eight, should
turn a diagonal into one of them the way MAME does: the way that came on
last wins.

### The ROM set

When the ROMs aren't all found, say which: no set on the card, or a set
that isn't this game's. `arc_roms_need()` can't tell them apart (none
found either way). Its `*menu` says the menu found the file, so a set
without the game's ROMs there is the wrong one. Otherwise look for the
file with `fs_find()`: there and still nothing found is the wrong set,
not there is a missing one. A line on the screen is 32 characters and
some of MAME's ROM names are longer (`spy-hunter_cpu_pg0_6-9-83.6d`).
Cut a prefix every name shares, or keep the end, which names the chip.

On the card, the plugin goes in `/PLUGINS/ARCADE` with the cart's other
arcade games (one row on Home), and its README says so. The README and
`CART-README.md` also say "Galaga is a trademark of its owner. This
plugin isn't made or approved by them.", with no company named as the
owner (`docs/readme-spec.md`).
The user's own MAME set is the plugin's need: `NEEDS
/ARCADE/dkong.zip`, the zip MAME uses, by MAME's name for the set
(`docs/plugin-rules.md`, "Files it needs"). The menu finds it wherever
the user keeps it, or asks for it, before the plugin starts. Give no
`HOME`: the set's folder is the user's choice. The SDK reads the zip:
`swzip.h` lists its entries and inflates them (add
`${PARROTCART_SDK}/sdk/swzip.c` to the sources). Find each file by its
CRC from MAME's driver, not by its name, since sets name them
differently, and say on the screen which one is missing or wrong.
`lib/arcade/arcroms.h` does that: list the ROMs by MAME's name, size and
CRC, and `arc_roms_need()` reads the set the menu found, then the other
files in its folder (a parent set's zip, a sound board's, or loose
files), and says which ROMs are missing. Under a menu older than 1.11
it looks at `CVPLUGIN_NEED0` and then the old places itself. If ROMs
are missing from the set the menu gave, call `cvsd_need_bad(0)` before
going back, so the menu asks for another set the next time. Decode the
PROMs (palette, colour lookup) when the plugin starts. Never commit a
ROM; tests read the user's set from a folder they name.

### High scores and settings

A board with battery-backed RAM (CMOS, NVRAM) keeps its high scores and
settings there. Keep it on the card next to the set, named after it
(`/ARCADE/robotron.nv` beside `/ARCADE/robotron.zip`, wherever the menu
found the set), in the same format as MAME's `nvram/<set>/` file, so a
user can copy theirs across either way. An EAROM is the same: Dig Dug's
ER-2055 (`lib/er2055`) is MAME's `nvram/digdug/earom`, its 64 bytes as
they are.

- Make the file once, at its full size, at the start (`fs_create()`),
  so later writes go to sectors that are already there. Mount the card
  with `fs_set_writer(&fs, cvsd_write)` too, or every write fails.
  `fs_create()` and the writing code it brings cost about 19 KB of RAM at
  `-O3`. Build fsro with `-Os` if that's too much:
  `set_source_files_properties(${PARROTCART_SDK}/sdplayer/fsro.c
  TARGET_DIRECTORY mygame PROPERTIES COMPILE_OPTIONS -Os)`. Look at the
  "bytes free" line before and after.
- On a big, nearly full FAT32 card, `fs_create()` can read thousands of
  FAT sectors looking for room. `cvsd_read()` doesn't feed the watchdog
  (`cvsd_write()` does), so mount the card with a reader that calls
  `watchdog_update()` before `cvsd_read()` (`lib/dips/README.md` shows
  one).
- Check what you read. A file that's all zeros, or not in the board's
  format, means a fresh start, as MAME does with no file.
- Write it during play, a sector a list, and only when it has changed
  and the game is between waves or at its high-score table. A sector
  write holds the loop up for a few milliseconds, and one a list doesn't
  make a list late. Writing a whole file at once would.

The DIP switches the settings page sets are `<set>.dip` in the same
folder (`lib/dips/README.md`). Settings a board keeps in its NVRAM and
changes in its own service mode (Robotron's adjustments, Q*bert's
options, Star Wars' X2212) are better on that page too, written into the
NVRAM image with the game's own check before the board starts: its test
screens are seldom readable at the console's scale.

### The arcade picture

- **Palettes that change down the screen.** Some boards change pens as
  the beam draws (Robotron changes its 16 pens line by line). Take the
  board's picture a line at a time as the beam reaches it, with that
  line's palette, and note which 8-pixel words and pens changed so
  the encoder only redoes those.
- **Not 60 pictures a second.** Star Trek draws 40 pictures a second.
  Run the game at its own rate and, at each of its frames, make its
  picture the next one only if the console has had all of the last one.
  Otherwise skip that frame's picture and let the game run on. It shows
  about 36 a second that way, and the sound, which is in every list,
  never waits for the picture. `lib/arcade/arcrun.h` does this.
- **Vector games.** Draw each vector as a line one pixel wide into a
  bitmap the size of the TV. On two colours per 8 pixels, the colour
  drawn last wins. Give way where it matters, as Star Trek's stars' grey
  gives way to any other colour. Check the nearest-colour map by eye:
  the nearest TMS9918 colour in OKLab can be the wrong hue (Star Trek's
  dim olive came out dark red, so it's dark yellow). Small symbols that
  become specks at the TV's size can be drawn bigger about their own
  centre, in the same place. To do that only on the right screen, find
  a vector that only that screen draws (Star Trek's scanner edge).
  `lib/avgdvg/vgdraw.h` draws Atari's vector generators' points this
  way ("Atari's 6502 vector boards").
- **Pictures bigger than the screen.** Some boards draw 512 x 448
  (Popeye), and many landscape games 256 x 224. First check whether 512
  x 448 is really 256 x 224 drawn at twice the size: every layer's
  pixels, places and scroll steps on even coordinates. If so, draw each
  layer at half size directly. It's exact, and the picture takes 57 KB
  instead of 229 KB. Halve a layer with detail of its own a line at a
  time with `scalen_half_line()`, and make the sprites half size once
  at the start with `scfit_sprite_half2()` (a 2 x 2 block is drawn if
  two or more of its four pixels are, in their most common pen). For 224
  lines on 192, keep the score line at full size and scale the rest
  (`scfit_squeeze_init(&q, 224, 192, 8, 0)`). Note which source lines
  changed and remake only the bands `scfit_squeeze_bands()` returns:
  Popeye's average list took 10 ms that way, against 22 ms making the
  whole picture. A full-width score line puts its ends in the screen's
  outer columns, next to the console's border, where an old TV's
  overscan can reach. Nothing in the kit measures how much a TV hides,
  so keep the score line's groups whole and close the gaps with
  `scfit_hud_map()`, as Popeye does (14 pixels in, gaps of 4), and check
  the edges on a real TV. `lib/scalen/README.md`, "Pictures bigger than
  the screen", has the details.
- **Status rows wider than the margins.** A turned game's play area
  (224 x 256: its 288 lines less 4 status rows) scaled by 3/4 is 168 x
  192, which leaves 88 columns of margin, but its status rows are 28
  characters wide. Galaga moves each
  piece of its status rows into the margins at the arcade's size: 1UP,
  its score, HIGH SCORE, 2UP and the ships or CREDIT on the left (6
  characters), the stage badges on the right (5), two-wide badges never
  split. Lay the margins out as a grid of cells from the game's status
  rows each picture, and draw only the cells that changed.
- **How much a picture can change.** A list with samples carries about
  585 bytes of pattern and colour changes (12,288 in 21 lists,
  `lib/arcade`), about 35,000 a second. A busy screen that changes
  2,000 bytes a picture shows at most about 17 pictures a second,
  however fast the board runs. `screen.stats` counts the bytes sent:
  divide by the pictures to know a game's figure (Galaga's bench prints
  it with `BENCH_STATS`). Past that, more pictures only cost the M33
  time to draw: cap them (30 a second for Galaga, `lib/arcade`'s
  README) and give the time to the board.
- **A band at a time.** A plugin that makes its picture a band at a time
  doesn't need the board's whole picture. Each band of the squeezed
  picture reads source lines `q.band_lo[b]` to `q.band_hi[b]`, and
  `scfit_squeeze_window()` lines at most (11 for 224 lines to 192 with
  16 kept at the top and 8 at the bottom). Keep those in a window, move
  it on with `scfit_window_to_band()`, which says which line to make
  next, and draw with `scfit_squeeze_row_win()`. Each source line is made
  once a picture, and the output is `scfit_squeeze_row()`'s.

### MAME's source

Port from MAME's source at the version of the MAME you test against
(0.288 here: `mame -version`). A driver's files change between versions,
and a model built from newer code won't match an older MAME. Read the
whole driver, not just its main file: Popeye's video is in
`popeye_v.cpp` and its sound network in `nl_popeye.cpp`, beside
`popeye.cpp` and `popeye.h`, and a port that missed `popeye_v.cpp` had
to work the video out again.

`tools/mame-src.sh` keeps a copy of the parts you need, as a sparse
checkout of github.com/mamedev/mame at the tag of the MAME here
(`mame0288`). Set `MAME_SRC` to its folder, outside the plugin:

```sh
export MAME_SRC=$HOME/mame-src
tools/mame-src.sh find junglek            # a set's driver: src/mame/taito/taitosj*
tools/mame-src.sh get junglek src/devices/cpu/z80/ 'src/devices/sound/ay8910*'
tools/mame-src.sh check                   # its version against the MAME here
```

A set's name stands for its driver's files, which can have another name
(`junglek` is `taito/taitosj`, as `mame -listsource junglek` says).
`find` with any other word lists the paths that have it. Every copy also
has `src/emu` and `src/lib/util`'s headers, which every driver uses:
`devcb.h`, the machine, the scheduler, the screen and `video/resnet.cpp`.

Take the driver's folder (`src/mame/<maker>/<driver>*`) and every device
its `#include` lines name (`src/devices/cpu/...`, `src/devices/sound/...`,
`src/devices/machine/...`), and the maker folder's shared files it uses
(Atari's `atarigen`, `atarimo`, `slapstic`; Namco's custom chips).
`get` adds to the copy each time, so follow the includes as you go.
Keep the copy out of the plugin's repository: the plugin has its own C
port of what it needs, with MAME's credits (below, "Licenses"). There
are no ROMs in MAME's repository.

### Match MAME exactly

Build the board (its CPUs, memory map, inputs and video and sound
registers) as code that compiles both for the cart and for the Mac, and
test it on the Mac against MAME's driver for the game, run headless.

Start from the kit's `lib/` (`lib/README.md`): the Z80, 8035, 6809 and
6800 as MAME 0.288 runs them, the SP0250 speech chip, and MAME's
scheduler for a board with several CPUs and timers. Each was checked
against MAME instruction by instruction inside a real plugin, so a
mismatch is in your board, not the CPU. They run one CPU or several from
one copy of the code (one Z80 core for both of Time Pilot's Z80s fits in
RAM once). The board's `.c` file sets each CPU's memory map and ports as
macros and includes the core, so its reads and writes are inlined.

For a 6809 board, `lib/m6809`'s `M6809_RESET_IN_RUN` gives MAME's reset
timing, `M6809_WRITE_CYCLES` with `m6809_write_cycles()` gives each
write's time, and `M6809_IDLE` with `m6809_idle_skip()` skips a wait
loop's turns without changing any frame (`lib/m6809/README.md`).

If a board takes a signal from the Z80's refresh cycle (Popeye's NMI
and watchdog enables come from I, on address bits 8 and 9), define
`lib/z80`'s `Z80_REFRESH(cpu, a)`. It is MAME's `refresh_cb`, with the
same address and cycle. Add `Z80_REFRESH_IF(cpu, a)` to skip the fetches
with nothing to do, such as `(a >> 8) != last_i`: on Popeye that costs
0.7% where calling it on every fetch costs 7%. Don't fake it with
`Z80_OPCODE` (`lib/z80/README.md`, "The refresh callback").

The kit has no 68000. MAME's source has two, both BSD-3-Clause in
`src/devices/cpu/m68000/`: the one its drivers use (`m68000-*.cpp`, made
by `m68000gen.py`, every bus cycle in steps, megabytes of source) and
Musashi (`m68000musashi.cpp`, `m68kcpu.*`, with each opcode's body and
cycles in `m68k_in.lst`). Port from Musashi, and check it against the
MAME you run, whose timing is the first one's. A table with an entry for
each of the 65,536 opcodes takes 128 KB even at 2 bytes an entry, so
decode in two steps, or list the opcodes the board's ROM really runs (a
MAME trace of it) and leave the rest out, with a note on the cart if one
turns up. A 68000 that only makes sound spends much of its time waiting:
measure how much of a list its work really is before you decide
anything, and skip its wait loops as below.

A sound board whose 68000 program does one simple thing can do without
the CPU. Spy Hunter's Cheap Squeak Deluxe only reads tunes and adds up 8
voices of 256-byte waves into a DAC. Its plugin writes that program out
in C (`spycsd.c`), from a disassembly of the board's ROM: the same
voices, records and echo, the same RAM places named in the comments,
the DAC written at the cycle the 68000 writes it, and the tunes and
waves read from the ROM as they are. Check it against MAME's DAC
writes, cycle by cycle (a mame-compare tap on its writes). Spy Hunter's
makes the same samples as MAME's 68000, except that when the ending cuts
a tune short it can be a sample out. Port the whole CPU when the
program does more than play, or when you can't read it all.

For a Z80 board, `lib/z80`'s `Z80_IDLE(cpu, pc)` skips a wait loop's
turns without changing any frame, as `M6809_IDLE` does for the 6809.
Define `Z80_IDLE_IF(cpu, pc)` to test the loops' first addresses, and
call `z80_idle_wait(cpu, &w)` from `Z80_IDLE`. Fill `w` from the ROM's
bytes with `z80_wait_loop()`, which knows NOP and JR loops, `DJNZ $`,
`DEC` and `JR NZ` counts, `LD A,(nn)`, `LD A,(HL)`, `LD A,(DE)`,
`LD A,(BC)` and `BIT b,(HL)` polls (a `DEC A` after the load too), and
`LDIR` and `LDDR`, which it takes a byte a turn up to the first page
with a handler. `z80_wait_loop_at()` is given the loop's address, so it
knows a `JP` back to the top and `LD SP,nn` before the jump (Galaga's
sub CPU waits in `LD SP,9100` / `JP 05B1`). `Z80_IDLE_IF` runs before
every instruction: make it one table lookup, not a compare for each
loop (`lib/z80/README.md`). For a loop of the board's own, set `w.turn` and `w.r` by hand
(Jungle King's sound CPU waits at `00BF` for 91 cycles a turn). It
skips only when the CPU came round by itself, exactly one turn since it
was last at the top, and never while an interrupt, a HALT or an EI's
delay needs the core. Don't reach into `lib/z80`'s `PC` or
`service_attention` from `Z80_TRACE` (`lib/z80/README.md`, "Wait
loops").

Some boards' video makes registers the game reads. Jungle King's
`taitosj_v.cpp` works out which sprites touch each other and the layers
in `screen_update`, into `m_collision_reg`, which the game reads at
`$D400`-`$D403` and clears by writing `$D508`. The driver sets
`VIDEO_ALWAYS_UPDATE`, so MAME runs `screen_update` at every VBLANK, drawn
or not. Make them in the model at the same moment (the VBLANK timer's
callback, before the IRQ), every frame, from the video state at that
time, even when the cart skips the picture. Made only with the picture,
or a frame late, they send the game's logic another way, and the model
leaves MAME. They don't need the picture drawn: Jungle King tests each
sprite's rows as 16-bit masks of its drawn pixels against the masks of
the sprites and layers under it (`src/jkvid.c`, `jkvid_vblank()`), the
same pixels as MAME's pixel-at-a-time loops at a fraction of the cost.
Dump the registers in the mame-compare description (a `share` line, or
an `item` for a member), so a difference shows the frame it starts.

- **Trace**: `tools/mame-compare/mame-trace.sh game.desc out -roms
  game.zip -from F -frames N` traces each CPU, an instruction a line with
  its registers, for the frames after F up to N, with the compare's
  input script. It runs MAME headless with its debugger on (`-debug
  -debugger none`) and gives the debugger its commands from Lua
  (`trace.lua`). Write the same registers and PC from the model and
  compare the part before the first colon (`grep -v '^--'
  trace-maincpu.txt | cut -d: -f1`), from the frame the compare says
  first differs. The first different line is the bug. `-dasm TAG FIRST
  LAST` adds MAME's disassembly of that CPU.
- **Compare**: `tools/mame-compare` (its README). A description file
  names the CPUs' registers, the memory ranges and shares to dump at
  each VBLANK, the inputs a script can press, and the addresses whose
  writes to log (a sound chip's registers). `mame-dump.sh` runs MAME
  headless with its `dump.lua` (a console's cartridge and slots with
  `-media cart game.col -media exp sgm`), the model writes the same
  records with `mame_compare.h` (and the plugin's lists, `mc_list()`,
  for `tools/mame-replay.sh`), and `compare.py` gives each part's matching frames
  and first difference. Run a minute of attract mode, then a played
  game: the model's own bot plays, its inputs go into the script, and
  MAME plays the same script. `compare.py --taps` checks that the
  model's writes land at MAME's machine time, and `tapcheck.py` checks a
  write log against its dump. `dump.lua` handles MAME's quirks below: a
  soft reset runs it again, and `-debug` adds a `frame_done` at time 0.
- **Pictures**: every 60th frame, MAME's `screen:pixels()` beside the
  model's picture before scaling, and the console's picture from
  `tools/mame-replay.sh`. `pix2png.py` and `png256.py` turn them as MAME
  shows the game (`mame.rot`, which `dump.lua` writes).

A played game's inputs make a long `PC_SCRIPT`. Keep them in a file
(`test/game.script`, words apart by spaces or new lines) and pass
`PC_SCRIPT="$(cat test/game.script)"` (`docs/testing.md`).

The Time Pilot and Mr. Do! plugins (under "Where to look") have these
tests in `test/`: `trace.sh`, `compare.sh` with its Lua dump script,
`hudcheck.sh` for the margins and `armcount.sh` for the cost below.
Donkey Kong Jr., Star Trek and Robotron have them too, for boards with
an 8035, three CPUs, and a 6809 with blitters.

Details in MAME's driver that decide whether the model matches:

- **The ROM layout.** `ROM_LOAD` with `ROM_CONTINUE` puts the pieces of
  one file at several addresses. Donkey Kong Jr.'s program is three files
  in ten pieces. Copy the driver's table exactly.
- **The palette.** Many boards drive resistor networks from PROM bits,
  sometimes inverted by the monitor. Take the levels from MAME's palette
  function, not from a guess at the resistors, and check a few colours
  against MAME's `screen:pixels()`.
- **When the CPU is held.** A DMA that stops the CPU (Donkey Kong Jr.'s
  8257 copying the sprites) lets it go at the end of one of MAME's
  scheduler slices, not when the copy ends. The game's timing depends on
  it. Model MAME's rule, and let the Mac tests replay MAME's own holds.
- **The CPU clock.** MAME rounds a divided clock. Robotron's 6808 runs at
  3,579,545 / 4 rounded up, which moves a sound command by an
  instruction over a game.
- **Instructions that delay interrupts.** After some instructions (the
  6800's TAP, a CLI that clears the mask) MAME runs the next instruction
  before taking an interrupt. Do the same.

MAME's own tools have pitfalls:

| What | What to do |
|---|---|
| With `-debugger none`, a `-debugscript` is never read (MAME reads it only while the debugger is stopped) | give the debugger its commands from a Lua autoboot script, `manager.machine.debugger:command(...)`, as `mame-trace.sh` does |
| A trace's `tracelog` action writes to the trace of the CPU the debugger shows, with that CPU's registers, whichever CPU runs it, and the debugger's first stop shows the main CPU | one CPU with registers a run, shown with `debugger.visible_cpu`, after `debugger.execution_state = "run"`; `mame-trace.sh` does a run per CPU |
| `focus TAG` doesn't change the CPU `dasm` reads. It makes the debugger ignore every other CPU, so their traces stop | never use `focus`; give `dasm` its CPU: `dasm FILE,ADDR,LENGTH,1,:audiocpu` |
| The debugger reads numbers as hex, and a bare one can be a register (`A`, `BC`) | write `0x10` or `#16` |
| `screen:pixels()` in frame n's `frame_done` is the picture drawn in frame n-1, not the one frame n just drew (the screen swaps its two bitmaps at the VBLANK) | write the model's picture a frame late: keep two, and write the one before (`tools/mame-compare/README.md`, "The files") |
| `screen:pixels()` looks the bitmap's pens up in the palette as it is when it's called, so frame n's picture is frame n-1's pens in frame n's colours | compare a model's picture made the same way: the last bitmap's pens through the palette as it is now |
| MAME's ColecoVision frame is 59,736.0056 Z80 cycles, so after 180 frames or so a model running 59,736 a frame is a cycle early | work out frame_done (the VBLANK) and F in attoseconds as MAME does (`tools/mame-compare/README.md`, "Frame timing") |
| A ROT180 or ROT90 game's `.pix` pictures are the bitmap before MAME turns it | `pix2png.py` and `png256.py` turn them by `mame.rot`; `mc_pix_rot()` writes one for a model's `.pix`, and `--rot` overrides |
| The MCS-48's Lua state has no PSW | read it from the debugger's trace, or leave it out of the dump |
| An input set in frame n's `frame_done` is first read in frame n+1 | apply frame n's events after the model runs frame n (`mame_compare.h`); `frames_by_time` numbers frames by machine time when the script starts late |
| With `-debug`, `frame_done` runs once more, at time 0, before the first frame | don't count it (`dump.lua` doesn't) |
| An `-autoboot_script` runs again on a soft reset | guard its setup with a global (`if not _G.done then _G.done = true ... end`); `dump.lua` does |
| Not every address space or share has `read_range` | use it where there is one (the same bytes as `read_u8`), and `read_u8` otherwise, as `dump.lua` does |
| MAME stops in the middle of an instruction at a frame's end, so two dumps can differ for one frame | fail a compare only when a difference lasts two frames or more |
| Some coin circuits ignore the first coin after power-on | tap the coin once at the start of the script, as the Star Trek tests do |
| A Lua tap (`install_write_tap`) or frame notifier (`emu.add_machine_frame_notifier`) held only in a local stops after a while, at no particular frame (in Popeye: after 205 writes, or 101 frames). MAME removes it when Lua's collector takes the object it returned | keep every tap and subscription in a global table. `emu.register_frame_done` keeps its own function. `dump.lua` does both |
| `manager.machine.devices[":palette"]` has no colours | the palette is `manager.machine.palettes[":palette"]` (`pen_color`, `indirect_color`, `entries`). Dump it with a `palette` line |
| Scroll, flip, the palette bank, and RAM the CPU writes through a handler (Popeye's `m_background_ram`) are the driver's members, not memory shares, so a `share` or `range` line can't dump them | dump them with `item "name" : m_member FIRST LAST [BYTES]`, after listing the names with `devices[":"].items` and `emu.item(i).size` and `.count`. For RAM nothing can read back, add a `rebuilt` line from a `tap` (or `compare.py --rebuild`), with `mc_written_t` in the model (`tools/mame-compare/README.md`) |

To look at pictures, `tools/png256.py side OUT.png mame.png plugin.png`
puts two side by side with a third panel marking where they differ,
`sheet` makes a contact sheet of many, `halve` takes a 2x snapshot back
to 1x, and `zoom` blows up a sprite. `png256.py diff mame.pix model.pix
--out first.png` goes through two `.pix` files frame by frame and gives
each frame's count of differing pixels and the box around them. Each of
them takes a frame of a `.pix` file as `FILE.pix:FRAME`, the
`screen:pixels()` from `dump.lua` or a model's `mc_pix()` (the picture
the board model makes, or the one it sends the console), and
`pix2png.py` turns a whole `.pix` into PNGs. `lib/tms9918_rgb.h` has the
console's colours for previews a test writes itself. The kit's tools need
only Python's standard library, with no numpy or PIL, so a port's own
tools can do the same: `import png256` reads and writes PNGs.


### The sound board

Run the sound CPU in the model too (Donkey Kong's 8035, a Konami board's
Z80 and AY chips), and mix what it makes into one sample stream at the
lists' rate for the three-tone DAC. Sounds made by circuits instead of a
chip, as Donkey Kong's walk, jump and stomp are, can be synthesized from
MAME's discrete model of the circuit (MAME's sound code is BSD-3; credit
it). `lib/discrete` has MAME's common nodes, and its README says how to
write a graph out so it makes MAME's samples. Record the game in MAME with `-wavwrite` and the plugin with
`MAME_WAV`, and compare their loudness with `tools/wavlevel.py` and their
shape by ear and by lining the two up.

MAME often runs a synthesizer circuit far faster than the cart can.
Star Trek's sound board runs at 2 MHz in MAME. The plugin runs it at two
steps a sample, about 11,900 a second, and stays within 0.2 dB of MAME's
level:

- integrate each square wave exactly over the step (the part of the step
  it's high), instead of sampling it
- average a noise generator's bit over the step
- convert each filter to the step's rate (the same cutoff, recomputed
  for the new step)
- where a filter is switched in and out, weight it by how long it's in
  during the step

A speech chip that makes its own samples (an SP0250, a TMS5220) can run
exactly, and each of the cart's samples is the mean of the chip's
samples it covers.

A cabinet with two speakers comes to the console's one as the sum of
both. Take each source's gain on each speaker from the driver's machine
config (its `add_route` lines). A source routed to both speakers counts
twice. Spy Hunter's AYs go to one speaker each at 0.33, and its Cheap
Squeak Deluxe goes to both at 0.8, so the DAC counts 1.6 in the mono
mix. Set the plugin's level after that (`tools/loudness.sh`).

A DAC's resting level can be far from the middle its tunes play around.
Spy Hunter's Cheap Squeak Deluxe rests at 508 of its 1,024 levels, and
its tunes centre on 255. MAME's high-pass hides that on the speaker, but
when a tune starts, the step of half the range is a loud pop in the
console's mix. Take the step back when the DAC leaves its rest, and let
it go over about 0.15 s (Spy Hunter's `spycsd.c`).

A sound MAME builds from its discrete nodes (`DISCRETE_SOUND_START` in
the driver's `_a.cpp`: Galaga's 54XX noise in `galaga_a.cpp`, Donkey
Kong's walk) ports node by node. Each node is a few lines of
`disc_mth.hxx` or `disc_flt.hxx`: a resistor DAC (`DST_DAC_R1`) is a
table of 16 voltages, an op-amp filter (`DST_OP_AMP_FILT`) a biquad with
`calculate_filter2_coefficients`' coefficients, worked out once at the
start, a mixer (`DST_MIXER`) a weighted sum, and a capacitor's high pass
one multiply. Run them at MAME's sample rate (48 kHz for Galaga) in the
order the node list gives, with each input change at its sample (queue
the chip's writes with `sched_ticks(sched_now(), 48000)`), and give each
cart sample the mean of the 48 kHz samples it covers. Float is enough:
Galaga's runs in single precision against MAME's double, and its board's
48 kHz output against MAME's recording correlates at 0.992. Most of the
time the inputs don't change and the filters settle. When a sample
leaves every filter's state as it was, bit for bit, the output stays
the same until the next input change, so hold it and skip the circuit.
That check compares floats, so it can fall a sample differently on the
Mac and on the cart (`docs/testing.md`, "The same bench on your
computer").

Some drivers play recordings instead (`SAMPLES(config, m_samples)`:
Zaxxon's, whose sounds are all circuits nobody has modelled). The
recordings aren't in the ROM set, and they aren't yours to ship. Make
each sound yourself: the driver says which port bit starts, stops or
loops which sound and how loud it is, and its comments often name the
circuit. Keep each one a small generator (noise through an envelope, a
swept square wave, a filter) whose state is a few words, and trigger it
at the write's time, with the driver's rules for a sound that's already
playing. Test the triggers against MAME's, by tracing the port writes:
those can match exactly. The sounds themselves can't, so say in the
README that they're made by the plugin, and in your report which ones
you had nothing to compare with. To hear one without the cart, run the
generator in a small Mac program and write its bytes through the
simulator's SN76489 (`sim/psg.c`) into a WAV file. The kit has no tool
for that yet. Zaxxon's port wrote one in about 80 lines.

An AY-3-8910 or YM2149 is `lib/ay8910`. Build each chip's config from
the driver's machine config: the clock, AY or YM, `set_flags`,
`set_resistors_load` and the port callbacks. `set_flags` replaces the
default `AY8910_LEGACY_OUTPUT`. An `AY8910_SINGLE_OUTPUT` chip needs a
`table3d`, which chips with the same flags and load can share. Give
`ay8910_data_w()` the tick MAME's stream has got to: keep a `made` tick
for each chip, and raise it to `sched_ticks(sched_now(), rate) + 1` on
each write that changes a register (or writes register 13), from a
50 Hz timer started at power on, and on a change of an output's gain. A
reset is `ay8910_reset(c, made)`. Make the samples with
`lib/ay8910/aycart.h`. `aycart_init()` takes `lib/arcade`'s list
(`ARC_PCM_PERIOD_T`, `ARC_PCM_N`, `ARC_CONSOLE_HZ`), 2 bins a sample,
the 15 Hz high-pass and the plugin's DAC levels. `aycart_ticks()` gives
each bin's ticks for `ay8910_run()`. Apply the route gains and RC
filters (`ay8910_rc_k()` at `aycart_bin_hz()`) to each bin's means, and
give the mean of a sample's bins to `aycart_sample()`, which takes the
resting level off and returns the `int16_t` for `arc_dac_samples()`.
Budget about 0.5 ms a list for a three-output AY and 0.7 ms for a
single-output one. Its README has the details, "The cart's samples".

A board that loads the AY's outputs with resistors and leaves the sound
to MAME's netlist (`AY8910_RESISTOR_OUTPUT`, as Popeye does) needs
`lib/ay8910/aynet.h`. Give it each output as a leg from the netlist file
(the supply, the load to ground, the series resistor, its capacitor, the
mixing resistor) and the output node's loads. Call `aynet_tables()` once
after `ay8910_init()`, then `aynet_bin()` with each bin's mean currents
to get the output node's voltage. It leaves out the output node's own
capacitor and the stage after it, and the high-pass stands in for the
coupling capacitor.

An AY whose ports drive something else, such as Jungle King's DAC on
one AY's port A with its volume on port B through a resistor ladder,
needs `lib/ay8910/aydac.h`, because the lib calls `port_w` at once and
never queues it. Call `aydac_init()` before `ay8910_init()`, since the
chip's reset writes 0xFF to its ports. In `port_w`, push each change
with the CPU's time in the AY's clock (`aydac_push()`). For each bin,
`aydac_bin()` applies the changes up to the bin's end at their times
through the board's own `apply()` and gives each level's mean. Work the
ladder out with `aydac_r1()` (MAME's `DISCRETE_DAC_R1`) and the DAC with
`aydac_dac()`.

A board short of RAM with single-output AYs can build with
`-DAY8910_SMALL_3D=1` and give `cfg.table3d_small` (969 floats, 3.9 KB)
instead of `cfg.table3d` (19.6 KB). The levels are the same, apart from
one float step at three unusual loads, for about 1.5% more time.

Compare the plugin's sound with MAME's with `tools/samplecmp.py
mame.wav cart.s16`, where `mame.wav` is MAME's `-wavwrite` and
`cart.s16` is the plugin's samples as raw int16 from its Mac host. It
gives both levels, the lag, the correlation and how far the difference
is under MAME's. Popeye's are 0.977 and 13.4 dB. Two runs silent all
through, such as an attract mode, count as a match. If only one is
silent, it fails.

A Namco board's wavetable chip (the 3-voice WSG of Pac-Man and Galaga,
Mappy's 15XX, Rolling Thunder's CUS30) is `lib/wsg`. Give it each
register write with MAME's sample index for it, call `wsg_update()` from
a 50 Hz timer, and make each list's samples with `wsg_pcm()`, or with
`wsg_run()` and `wsg_pcm_out()` when other sounds mix in. It matches
MAME tick for tick and costs about 2% of the M33. Its README says how to
time the writes and set the gain.

### Namco's three-Z80 boards

Galaga, Dig Dug, Xevious and Bosconian are one board family in MAME
(`namco/galaga.cpp`, `xevious.cpp`, `bosco.cpp`): three Z80s at 3.072
MHz sharing RAM, Namco's custom I/O chips behind an 06XX, a 3-voice WSG,
and video of each game's own. The kit has every part of Galaga's and Dig
Dug's boards but the video and the sound's wiring (Xevious and
Bosconian also need a 50XX, and Bosconian a 52XX, which `lib/namco`
doesn't have):

| Part | Where |
|---|---|
| the three Z80s, one copy of the core, and their wait loops | `lib/z80` |
| MAME's scheduler, quantum and screen timing (VBLANK, a scanline's time) | `lib/sched` (`sched_screen_raw`) |
| the 06XX, 51XX (inputs, coins), 53XX (DIP switches) and 54XX (noise sounds' controller) | `lib/namco` |
| their MCU, the MB88xx | `lib/mb88` (`lib/namco` wires it) |
| Dig Dug's EAROM (high scores, settings) | `lib/er2055` |
| the WSG | `lib/wsg` |
| the lists, DAC, picture, loop, ROMs and heal | `lib/arcade` |

Start from `lib/namco/proof/board.c`. It is Galaga's and Dig Dug's
boards, without picture or sound, matched with MAME 0.288 over 10,800
frames of play: the memory map, the misc latch (IRQ masks, the sub
CPUs' and the chips' RESET, Dig Dug's 53XX mode), the watchdog, the
third CPU's NMI at lines 64 and 192, the IRQs at VBLANK, the inputs and
DIP switches, the custom chips' wiring, the timers in MAME's order and
the machine's reset. Copy it into the plugin as the board, keep its
`tools/mame-compare` dump for the plugin's own tests (`galaga.desc`,
`digdug.desc`, `play.txt`), and add:

- **The ROMs.** MAME's `ROM_START` for the set, with the custom chips'
  programs (`51xx.bin`, and `54xx.bin` or `53xx.bin`), through
  `lib/arcade/arcroms.h`.
- **The video.** Galaga's (`galaga_v.cpp`): a 36 x 28 tile map of the
  turned screen, 64 sprites, and the starfield of the 05XX
  (`starfield_05xx.cpp`). Dig Dug's (`digdug.cpp`; its board is in
  `galaga.cpp`): a playfield of 36 x 28 tiles read from its own ROM, the
  map picked by the video latch's bits (`a000`-`a007`, `video_q` in
  `board.c`), a text layer over it, and 64 sprites. Read the whole video
  file (`tools/mame-src.sh get digdug 'src/mame/namco/digdug*'
  'src/mame/namco/namco*' src/devices/cpu/mb88xx/`: the set's own
  name brings `galaga.cpp`'s files only), and work its palette
  PROMs as MAME does (`lib/resnet`).
- **The sound.** The WSG's registers at `6800`-`681f` to `lib/wsg`, with
  the set's waveform PROM. Galaga's 54XX gives three 4-bit outputs
  (`namco_cfg_t`'s `sound`), and the noise is MAME's discrete circuit in
  `galaga_a.cpp`, which the port writes ("The sound board", above). Dig
  Dug has no 54XX: its sound is the WSG alone.
- **The EAROM's file.** Dig Dug's 64 bytes (`earom.rom`) in the plugin's
  `HOME`, as MAME's `nvram/digdug/earom` ("High scores and settings").
- **The picture's layout, controls and lists**, as any arcade plugin.

The traps that made Galaga's board leave MAME, each now in `board.c` or
the libs:

- **The quantum.** These drivers set `set_maximum_quantum` to 6000 Hz:
  `sched_max_quantum(SCHED_HZ(6000))`.
- **The timer order.** Timers due at the same moment fire in the order
  MAME made them: the sound manager's 50 Hz update first (it ends
  slices, so keep it even with no sound to update), then the screen's,
  then the chips' and the board's. `board_init()` makes them in that
  order.
- **The reset.** Devices reset in MAME's order: the CPUs, the latches,
  the 06XX. The misc latch starts with every output high, so its reset
  sends each from 1 to 0, and the chips' RESET edge with it
  (`lib/namco/README.md`).
- **The watchdog.** Galaga's counts 8 VBLANKs, re-armed by a write to
  `6830`; Dig Dug's is a 3-second timer, re-armed the same way.
- **The 06XX's NMI timer.** Its period rounds as attotime's divide does,
  and a control write starts it at the next tick of its 48 kHz clock
  from power on (`lib/namco` does both).
- **The MB88's serial clock.** The 51XX turns it on for about 4 ms after
  each reset, and its 256 kHz timer ends a slice at each tick. Keep it
  (`lib/namco` does): without it the slices, and then the Z80s, differ.
  On the cart those 1,000 slices cost about 9 ms, all in one list:
  Galaga's worst list, 25.9 ms, is that one.
- **The inputs.** Set them after the frame they're pressed in, as
  `mame_compare.h` says.

What Galaga needed to keep up on the cart (in armcount no late list from
list 2, the worst 25.9 ms): 14 Z80 loops skipped, 8 waits and 6 sprite
`LDIR`s (`Z80_IDLE`, `board.c`'s table), the 51XX's
timer wait taken whole (`lib/namco`), black runs left as they are, the
picture drawn in parts at 30 a second at most, and a WSG write that
leaves its register as it was dropped before `wsg_write` and its
`sched_ticks`. Dig Dug's main CPU copies 128 bytes twice a frame
with `LDIR` at `029F` and `02A8`, and its third CPU waits in `LD SP` /
`JR` at `00B0`. `board.c` skips them. Count from list 2:
Galaga's power-on test was its dearest part.

### Is it fast enough

A list is 16.77 ms of the console's time, 2.52 million cycles at 150 MHz
(3.35 million at 200),
for the board, its sound and the picture. The simulator can't say: it
runs far faster than the M33. `tools/armcount/` can: put a list's work in
a copy of its `bench.c`, build it with `build.sh` and the plugin's flags,
and `armcount.py` runs it in Unicorn and charges the M33's book times per
instruction (`docs/testing.md`, "Fast enough on the cart"). armcount
keeps the cart's microsecond timer and cycle counter too, so a plugin
that stops its picture at a time budget benches the same way: read the
clock through a function of the plugin's own, `time_us_32()` on the
cart and `bench_us()` (`tools/armcount/benchclock.h`) in the bench.
`tools/armcount/host.sh` builds the same bench for the Mac or Linux.
Time Pilot averages 12.8 ms a list this way, worst 15.5, and Donkey
Kong about 14. Keep one CPU core for both
of a board's Z80s (`lib/z80` and `lib/z80lite` do), so it fits in RAM once. If a busy picture can't keep
up, send part of it now and the rest next list (Donkey Kong caps a
picture at 96 changed tiles) rather than slow the game. Count late lists
in the plugin's note (`cvf_note`), since only the cart has the last word.

The picture is usually the biggest cost, more than the CPUs:

- Redraw only what changed: the tiles that changed and the blocks under
  sprites, the bands of a scaled picture with a changed line in them, the
  8-pixel runs whose pixels changed.
- Give the picture a budget a list. Robotron spends about 0.8 million
  cycles on it, and a picture that needs more (the whole screen changes
  between waves) carries on at the next list from that frame's lines. It
  comes a few frames late, and no list is late.
- On the M33 a 64-bit divide costs about 100 cycles. newlib's `memset`
  is quick (4 KB in 2,400 cycles), but `memcmp` of 16 bytes takes 100
  cycles, or 226 when a pointer isn't word-aligned. For short keys in a
  hot loop, compare four `uint32_t` loaded with `memcpy` (63 cycles), as
  `lib/nescv` does (`docs/testing.md`, "Fast enough on the cart").
- A delay loop in the game's code (Robotron's sound ROM spends a third
  of its time in `DECA` / `BNE`) can run all but its last turn at once,
  which leaves the board as running each instruction would. Check that
  against the full run.
- A hook for the Mac tests must not change the board's state. One in
  Donkey Kong Jr. hid a bug that blanked the score.

### Atari's 6502 vector boards

Asteroids, Asteroids Deluxe and Lunar Lander (the DVG), and Battlezone,
Red Baron, Tempest, Space Duel, Gravitar and Black Widow (the AVG) are a
6502 at 1.512 MHz, a vector generator, and sound from POKEYs, discrete
circuits or both. The kit has each part as MAME 0.288 has it:

| Part | Where |
|---|---|
| the 6502 | `lib/m6502` |
| the POKEY | `lib/pokey` |
| the DVG and the AVGs, and the lines on the console's bitmap | `lib/avgdvg` (`vgdraw.h`) |
| the discrete sound's nodes | `lib/discrete` |
| MAME's scheduler | `lib/sched` |
| the lists, the DAC, the picture, the loop, the coin, the ROMs | `lib/arcade` |

`lib/m6502/proof/astdelux.c` is Asteroids Deluxe on all of them, MAME's
`asteroid.cpp` line for line: the memory map, the inputs, the latches,
the EAROM, the timers and the sound. Over 6,000 frames every instruction,
every POKEY and discrete sample and every vector is the same as MAME's.
Start a port from a copy of it (BSD 3-Clause: credit MAME's authors as
its header does), with `bench.c` for its cost on the cart.

How it's wired:

- Two devices on `lib/sched`, both at 1.512 MHz: the CPU (`m6502_run`)
  and then the POKEY (`pokey_run`), in MAME's device order. A POKEY
  write goes through `sched_synchronize`, as MAME's does.
- The timers, each as MAME's machine has it: the NMI at 12.096 MHz /
  4096 / 12 (246.1 Hz, four a frame, none while the self-test switch is
  on), the watchdog (a write to `$3400` restarts it, and if it runs out
  the board resets), the DVG's run and halt timers, the screen's VBLANK
  and scanline 0, and the sound manager's 50 Hz update.
- The DVG reads vector RAM and ROM through `vg.rd`. `$3000` is
  `avgdvg_go()`, and its done bit is IN0 bit 2, active low.
- The EAROM (an ER2055, 64 bytes) holds the high scores and settings.
  `$3200`-`$323F` latch its address and data, `$3A00` is its control,
  and `$2C40`-`$2C7F` read its data. Keep its 64 bytes on the card as
  MAME's `nvram/astdelux/earom` file, as "High scores and settings" says.
- Asteroids Deluxe's sound is a POKEY at `$2C00` (its ALLPOT reads the
  second DIP switch bank) and a discrete board: the explosions at
  `$3600`, the thrust on latch output 3 (`$3C03`) and the noise reset at
  `$3E00`. `lib/m6502/proof/adsnd.h` is MAME's `astdelux_discrete` graph
  on `lib/discrete`.

The timing traps:

- The game reads POKEY's RANDOM. Its value depends on how many POKEY
  clocks have run when the CPU reads, so it depends on where every
  timeslice ends. Leave out a timer that ends a timeslice in MAME (the
  screen's, the 50 Hz sound update) and the game still plays, but it
  soon differs from MAME's and can't be compared.
- IN0 bit 1 is a 3 kHz clock, `m6502_total(&cpu) & 0x100`: MAME's
  `total_cycles()`, counted from the last reset, not from power on.
- MAME's screen runs at 61.5 Hz and the lists at 59.3 Hz. Run the board
  a list's time at a time (`lib/arcade`'s loop) and show the newest
  finished picture.
- The game spends a third of its instructions in two wait loops:
  `BIT $2002; BMI` at `$6014` (the DVG's done bit) and `LSR $75; BCC`
  at `$601C` (the NMI's flag). `m6502_wait_loop()` and
  `m6502_idle_skip()` take their turns at once, to the same cycle. Find
  another game's by counting instructions by PC over a run on the Mac
  (`lib/m6502/README.md`, "Wait loops"). The clock bit above can't be
  skipped this way.

What the kit doesn't give a port, which it writes itself:

- The picture. In `vg.clear_list` the last picture is whole: copy
  vgdraw's `pat` and `col` into `arc_screen_t`'s `want_pat` and
  `want_col`, set `bands` to `0xFFFFFF` and `dirty`, call
  `arc_screen_done()`, then `vgdraw_clear()`. Its colours and any
  symbols drawn bigger are the port's ("The arcade picture").
- The sound out. Take the POKEY's resting level out (its RC output with
  every volume 0, `pokey_rcf_t`'s `v0` after `pokey_rcf_set(rc, 0)`),
  add the discrete graph's mean over each sample, scale to about -22
  dBFS ("How loud") and give the samples to `arc_dac_samples()`.
  `astdelux.c`'s `cart_pokey_to()` and `cart_disc_to_now()` do it. Run
  the graph at MAME's 48 kHz in floats (`DISCRETE_FLOAT`): about 1.1 ms
  a list. At 11.9 kHz it is a quarter of that, but the explosions'
  sample-and-hold catches other bits of the noise, so they are other
  explosions (correlation 0.75 with MAME's against 0.998).
- The controls ("Arcade games"), the DIP switches, the ROM list for
  `arc_roms_need()` with the CRCs from MAME's driver, and the EAROM file.
- A game whose discrete board has nodes `lib/discrete` lacks (Asteroids'
  thump and saucer) adds them from MAME's `disc_*.hxx`, as its README
  says.

Asteroids Deluxe costs 13 ms of a 16.77 ms list at 150 MHz on average,
and up to 23.4 ms when the screen is busy: 5 late lists in 571
(`lib/m6502/proof/bench.sh`). At 200 MHz (`CLOCK 200`) it is 9.8 ms on
average and none are late. The 6502 is 4.5 ms, the POKEY 2.3, the DVG
2.3, the lines 0.5, the discrete sound 1.1 and the scheduler about 1.
So build it with `CLOCK 200`, or give the picture a budget a list.

### Not in the kit yet

Arcade boards have needed these, and each port so far wrote the part itself.
Start from theirs, and say in your report what you wrote.

- **A 68000** (MAME's Musashi, above). Spy Hunter's sound 68000 is its
  program written in C instead.
- **The Z80 CTC and the daisy chain** (MAME's `z80ctc`, `z80daisy`).
  Spy Hunter's `spy.c` has four CTC channels and their interrupts.
- **The 6821 PIA** (`6821pia`) and **the ADC0804** (`adc0804`), on Spy
  Hunter's sound board and for its wheel and pedal.
- **The 8255 PPI and the LS259 latch** (`i8255`, `74259`), Zaxxon's
  sound triggers and control bits. Each is a few lines in the board's
  write hook.
- **A WAV of a sound generator on the Mac**, to hear a sound the plugin
  makes itself. Zaxxon's port wrote one on `sim/psg.c` ("The sound
  board", above).

## Memory and the build

An arcade plugin runs out of RAM before it runs out of time. All of it,
code included, runs from the 507 KB of SRAM, and `.bss` must end below
`0x2007EC00`. Each link prints how much is left:

```
jungle_king: RAM to 0x2007ea60: code 220,148, constants 22,072, data 340, .bss 276,184; 416 bytes free below 0x2007EC00
```

When it doesn't fit, the build says by how much and lists the biggest
variables and functions. For the rest, read the map file the build
writes beside the ELF (`build/NAME.elf.map`). Skip the "Discarded input
sections" at the top. After "Linker script and memory map", each line
under `.text`, `.rodata`, `.data` and `.bss` is one input section, with
its address, its size and the object file it came from.
`arm-none-eabi-nm -S --size-sort build/NAME.elf | tail -20` gives the
biggest symbols.

In a plugin that runs from RAM, `.time_critical` is part of `.text`, so
moving code there costs nothing and saves nothing. It matters only with
`XIP`, where everything outside it stays in flash. Put there only what
runs while the console waits: the board's CPU core, and the picture's
and sound's hot loops. Popeye marks its board, picture and sound that
way (`PP_HOT`, `PPCV_HOT`, `PPSND_HOT`).

The pico-sdk's `__not_in_flash_func()` and `__time_critical_func()`
come from `pico.h`. On the Mac, `test/host/include/pico.h` stands in for
it (empty macros), so a file that includes `pico.h` builds for the cart,
the models and the simulator. armcount's bench has neither header.
Guard the attribute as `lib/` does, so the same file builds for the Mac
(whose compiler rejects an ELF section's name) and for armcount's bench:

```c
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#define GAME_HOT __attribute__((section(".time_critical.game")))
#else
#define GAME_HOT
#endif
```

A CPU core written as a template, which the board's `.c` file includes
with its own macros (as `lib/z80/z80.c` and `lib/mb88/mb88.c` are), is
never in the plugin's sources by itself. Name a template of the
plugin's own `.inc` (Galaga's MB88 was `src/mb88.inc`), so neither CMake
nor a glob of `src/*.c` builds it alone. `check-release.py` reads `.inc`
files with the rest.

| What | Size |
|---|---|
| the frame kernel's buffers in the SDK | about 64 KB |
| the screen kernel's buffers in the SDK, and a `cvs_t` (its canvas is about 49 KB) | about 64 KB and 66 KB |
| core 0's stack | 2 KB |
| a copy of the console's pattern and colour tables | 12 KB |

- The stack is small, so a big array is `static`, never a local.
- Pack tables. Donkey Kong Jr. keeps its tiles' rotations in 16 KB
  instead of 64, and its copy of the console's screen in 24 KB instead
  of 48, by scaling a band at a time.
- Build the emulator's files with `-O3 -fno-data-sections`, set per file
  in `CMakeLists.txt` (`set_source_files_properties`), the rest with
  `-O2`, and the card and start-up code with `-Os`. The SDK's
  `-fdata-sections` puts each variable in a section of its own, so GCC
  loads each one's address separately. Without it, GCC reaches all of a
  file's variables from one base address, which is faster in a hot loop.
- With GCC 9 a global without `static` and without a value is a COMMON
  symbol. A linker script of your own (for a cycle counter, say) needs
  `*(COMMON)` in its `.bss`.
- Emulator cores usually call `malloc`: add `HEAP`, call
  `cvheap_reserve()` first, and watch `cvheap_largest()`. Give
  `cvcart_plugin()` the core's memory as `ROOM`, so a build that leaves
  too little fails at the link instead of on the cart.
- Remove `printf` and file I/O from the core, or point them at your own
  functions. A stray `fprintf` pulls in about 19 KB of newlib.
- Build the core with `-O2` or `-O3`, and its vendored code with its
  warnings off. Keep the core in `vendor/` with a `VENDORED.md` that lists
  your changes.
- `lib/z80` is about 100 KB at `-O3`. `-DZ80_COMPACT` takes 15 KB off
  for 2% of its speed, and `-DZ80_COMPACT=2` takes 34 KB off for a
  third (`lib/z80/README.md`).
- `lib/z80lite` is 34 KB and a little faster than `lib/z80`. It runs
  whole instructions, so it can't stop where MAME's timeslices do. That
  is fine for a sound CPU or a console's Z80, not for a board that has
  to match MAME cycle for cycle (`lib/z80lite/README.md`, "Which Z80").
- If it doesn't fit below `0x2007EC00`, try `-Os` for cold code first.
  The SDK already builds its USB code (TinyUSB, `cvpad`, `cvusb`) with
  `-Os`, which `-DCVUSB_OPTIMIZE=` turns off. A `CMakeLists.txt` that
  still lists the USB files for `-Os` by hand (an older plugin's
  `foreach(f cvpad.c swpro.c hidpad.c xinput.c)`) can drop that block:
  `cvpad_use()` and `cvcart_features()` do the same for every USB file.
  A plugin that sets their flags itself uses `${CVPAD_SOURCES}`, which
  names them all. A list of its own leaves out `cvpadtab.c`, the pad
  table's reader (firmware 1.17), which costs a plugin with USB pads
  about 5 KB of RAM and reads new pads and the Switch 2 Pro
  (`docs/features.md`). Such a list doesn't link, since `cvpad.c` calls
  the reader, and there's no switch yet that leaves the table out by
  itself. A game that only ever takes one controller saves about 0.7 KB
  more with `PADS ONE_PAD`.
  `XIP` (run from flash) is the last step, and the code that talks to the
  console still has to be in RAM (`cvxip.h`).

Add it up before writing the board. Popeye's first build didn't fit:
`lib/z80` (100 KB), the frame kernel's 64 KB, a 57 KB picture buffer,
lib/arcade's 25 KB of screen copies, and 70 KB of ROMs as they are on
the chips, before the board's own tables. What got it under:

- **The ROMs through a scratch buffer.** Read the files into a big
  buffer the game needs only later (the picture's), decode them into
  the board's own arrays (decrypted, nibbles together, only the parts
  it reads), and let the game have the buffer back. A set bigger than
  the buffer goes in groups, each decoded before the next is read
  (`lib/arcade/arcroms.h`: `arc_roms_place()`, then `arc_roms_load()`
  with the room after the group).
- **A pointer, not a copy.** A ROM the board reads as it is can stay
  where it was loaded, if that place stays its own: keep a pointer to it
  in the board's state instead of copying it out.
- **Graphics at the bits they have.** Four-colour sprites decoded to a
  byte a pixel take four times what they need. Keep them at 2 bits a
  pixel (`lib/scalen/scfit.h`'s `scfit_sprite_half2()` does it for
  sprites drawn at half size), or decode each one as it's drawn.
- **`-DZ80_COMPACT`**, for 15 KB at 2% of the speed (above).

Jungle King's 0.1.0 was 856 bytes over, and these got it 416 bytes
under:

- It works the DAC's volume out when the port changes, instead of
  keeping a 1 KB table.
- It keeps the lines' change marks in the card's file system RAM, which
  the game doesn't use while it runs.

Its first build fitted by having no canvas (its messages are spans),
using the board's state as the ROM loader's scratch before `jk_init()`,
sharing the file system's RAM with the game's buffers, building the Z80
core with `Z80_COMPACT=1`, and having the collision pass read the live
tile maps instead of a copy. A board with single-output AYs can also
take 15 KB off with `AY8910_SMALL_3D` (above).

## Testing on the Mac first

Compile the core and your encoder for the Mac against the kit's models.
`sim/run.sh`, `test/host/build.sh` and `test/run.sh`'s `run` take the
same options for code outside `src/`: `--src` for your own files,
`--vendor` for the core's (built without UBSan and warnings, so its
habits don't bury your reports; ASan stays on), `--include` and
`--define`, all relative to the plugin's folder:

```sh
sim/run.sh src --vendor '../vendor/core/*.c' --include ../vendor/core \
    --define CORE_OPTION=1 --headless --ms 3000 --shot /tmp/shot.png
```

Put the same options on the plugin's `run` lines in `test/run.sh` and
`sim/test.sh`, so its tests build it the way the cart does. Then:

- play it in the simulator with a game the user owns, from a folder given
  as `--card`;
- look at `--shot` pictures against what the machine would show;
- add a block to `test/run.sh` so the encoder's lists are checked
  against the real kernel in MAME.

Every MAME step needs the ColecoVision BIOS. MAME calls it `coleco.zip`,
a zip holding one file of 8,192 bytes with the CRC 3aa93ef3. The kit
can't include it, so ask the user which folder has theirs, and pass it
as `MAME_ROMPATH`:

```sh
MAME_ROMPATH=/path/to/folder/with/coleco.zip test/run.sh
```

MAME's name for the file in the zip is `313_10031-4005_73108a.u2`, but
many sets name it `coleco.rom`, and MAME finds it by the CRC either way.
Find it by the CRC too: a model that runs the BIOS gets it with
`bios_extract OUT` (`tools/mame/bios.sh`), never by the file's name.

Without it, `test/run.sh` skips the MAME steps, and it, `loudness.sh`,
`mame-replay.sh` and `mame-controllers.sh` all say what's missing: no
`MAME_ROMPATH`, a folder that isn't there, no `coleco.zip` in it, or a
`coleco.zip` without the BIOS in it (`tools/mame/bios.sh`). The game's
own ROMs work the same way: the plugin's tests read them from a path in
the environment (Time Pilot's `TP_ROMS` names MAME's `timeplt.zip`), skip
those runs without it, and say so.

Never commit or attach a game, a BIOS or a ROM. Tests read them from the
user's own folders, and README files tell users where to put their games
on the card (`HOME`, `NEEDS`) and which files the plugin opens (`OPENS`).

## Licenses

The core's license usually decides the plugin's. GPL and LGPL code needs
the README to link to the source of the exact release (the tag), and
every core, font and table that isn't yours goes in the README's credits
and `THIRD-PARTY.md`, with its license.

Check every folder of an emulator, not just its top `LICENSE`. Many
bundle parts under other terms, and some of those can't go out with
the rest. Marat Fayzullin's CPU cores (his Z80 is in NeoPop, fMSX and
others) allow no commercial use, and old MAME code (before 2016) had a
non-commercial license too. A license with that kind of extra limit is
incompatible with the GPL, so a GPL emulator that bundles one can't be
released with it as it is, even as a free plugin.

Replace such a part before the first release:

- A Z80: use `lib/z80` (MAME 0.288's, BSD 3-Clause) behind the
  emulator's own Z80 calls, as a small glue file. Build it with
  `-DZ80_COMPACT` if RAM is short (`lib/z80/README.md`). If the
  emulator only needs whole instructions, `lib/z80lite` (MIT) is a
  third the size.
- If that doesn't fit, or for another CPU, write one from the chip's
  documentation, not from the part it replaces, and check it against
  the kit's core for that CPU in `lib/` (or MAME's) instruction by
  instruction: run both on the same code
  (random instructions, then the game's own driver) and compare the
  registers, flags, cycles and writes after each one. For a Z80,
  `lib/z80`'s `Z80_TRACE` is the place: it's called before each of its
  instructions, so run one of yours there and compare. Keep the check in
  the plugin's `test/` and run it before each release.
- Delete the old part from `vendor/`, so it isn't in the repository at
  all, and say so in the emulator's `VENDORED.md`: what was taken out,
  why (its license), and what replaces it.

Then record it in `THIRD-PARTY.md`. The replacement is either your code
under the plugin's license (say so in the paragraph above the table:
"its Z80, `src/myz80.c`, is the plugin's code, GPL-2.0-or-later") or a
row for `lib/z80` with MAME's BSD 3-Clause (or for `lib/z80lite`, MIT,
the Parrot Cart contributors). Don't list the part you removed, since it
isn't in the release.
