# lib/ay2sn

An emulated machine's sound on the console's SN76489, worked out once a
frame. It takes an AY-3-8910's registers (an MSX's, a Super Game
Module's), more square voices (a Konami SCC's five, or the machine's
SN76489's three tones) and the machine's SN76489 noise, and gives the
bytes for the frame's list that bring the console's chip nearest to them.
It doesn't make samples. For those, see `lib/ay8910` and `lib/arcade`
(`references/porting.md`, "The sound").

| File | What |
|---|---|
| `ay2sn.h`, `ay2sn.c` | the frame's bytes; the SCC's voices; the machine's SN76489 as its program writes it |
| `test.c` | the smoke test (`lib/test.sh`) |

## Using it

```cmake
target_sources(mygame PRIVATE ${PARROTCART_DIR}/lib/ay2sn/ay2sn.c)
```

```c
#include "ay2sn/ay2sn.h"

static ay2sn_t snd;
ay2sn_reset(&snd);

// each frame, after the machine has run it
uint8_t psg[AY2SN_OUT_MAX];
const ay2sn_in_t in = {ay_regs, ay_env_restarts, NULL, 0, NULL};   // an MSX without an SCC
const int n = ay2sn_frame(&snd, &in, psg);
// psg[0..n) are the list's sound bytes: mirror_frame(&mirror, &vdp, psg, n, list)
```

`ay2sn_in_t` is:

| Field | What |
|---|---|
| `ay` | the AY's 16 registers as the program wrote them, or NULL for a machine without one |
| `env_restarts` | how many times the program has written register 13 (each write restarts the envelope, even with the same value) |
| `extra`, `nextra` | up to `AY2SN_EXTRA_MAX` (8) more voices: `{n, att}`, the period as the SN's divider and the attenuation, 0 loud to 15 off |
| `noise` | the machine's SN76489 noise, or NULL: `{reg, att, n}`, its register's low 3 bits, its attenuation, and with rate 3 the tone 3 divider that clocks it |

The voices are told apart by their place (0 to 2 the AY's, 3 + i
`extra[i]`), so keep each voice in the same place every frame, or it
loses its tone on the console.

### An MSX with a Konami SCC

```c
ay2sn_voice_t v[5];
const int ne = ay2sn_scc(scc_regs, v);      // the SCC's registers as written, $9800-$988F
const ay2sn_in_t in = {msx_psg, msx_env_restarts, v, ne, NULL};
```

### A ColecoVision with the Super Game Module

The game writes its SN76489 at the ports $E0-$FF and the module's AY at
$50 (the register), $51 (a write) and $52 (a read), as MAME 0.288's
`coleco.cpp` and `sgm.cpp` have them. One real SN76489 plays both:

```c
static ay2sn_sn_t sn;                       // the ColecoVision's SN76489, as the game has it
static uint8_t ay[16], ay_latch;            // the module's AY
static bool ay_on;
static uint32_t ay_env_restarts;

ay2sn_sn_reset(&sn);                        // at power on (MAME's: tones 0, loud, until the BIOS quiets it)

// the CPU's OUT handler
if (port >= 0xE0) ay2sn_sn_write(&sn, v);
else if (port == 0x50) { ay_on = (v >> 4) == 0; if (ay_on) ay_latch = v & 15; }   // (top bits set: the AY stops listening)
else if (port == 0x51 && ay_on) { ay[ay_latch] = v; if (ay_latch == 13) ay_env_restarts++; }
// IN $52: 0xFF if !ay_on, else ay[ay_latch] masked as an AY reads back (ay8910_read() in lib/ay8910/ay8910.c)

// each frame
ay2sn_voice_t v[3];
ay2sn_noise_t noise;
ay2sn_sn_in(&sn, v, &noise);                // the game's three tones and its noise
const ay2sn_in_t in = {ay, ay_env_restarts, v, 3, &noise};
const int n = ay2sn_frame(&snd, &in, psg);
```

A ColecoVision without the module, or an SG-1000, is the same with
`in.ay` NULL. `ay2sn_sn_write()` keeps the registers as MAME's
`sn76496.cpp` does: a latch byte picks a register and sets its low 4
bits, a data byte sets a tone's high 6 bits or a volume's or the noise's
low 4. A tone of 0 is 1024 on TI's chips, as on the console, and
`ay2sn_sn_in()` gives it that way.

A board with its SN76489 kept another way fills the voices itself: each
tone's divider (1 to 1024) and attenuation, and the noise's register, its
attenuation and tone 3's divider.

## What it does

- **Tones.** The AY runs at half the console's clock and divides by 16,
  the SN by 32, so an AY tone period is the SN's divider as it is. Below
  the SN's lowest note (over 1,023) it goes up an octave at a time, but
  1,024 itself is written as 0, which the chip takes as 1,024. A voice
  under 4 (above 28 kHz) is left out. The AY's clock must be half the
  console's 3,579,545 Hz, as an MSX's and a Super Game Module's are.
- **Voices.** The SN's three tones go to the three loudest voices, the
  AY's and the extra ones together. A voice keeps its tone while it
  sounds, so nothing jumps from one tone to another when a fourth comes
  and goes.
- **The AY's noise.** One for the AY's three channels, as loud as the
  loudest channel that has it on. While the SN's third tone is free (two
  voices or fewer), the noise is clocked by it at the AY's exact rate.
  Otherwise it takes the nearest of the SN's fixed rates.
- **The machine's noise.** When it is as loud as the AY's or louder, it
  goes as it is: white or periodic, at its rate. If it is clocked by
  tone 3 and at most two other voices sound, the console's tone 3 gets
  that divider and the volume of the voice at that pitch (the game's tone
  3, as a ColecoVision game sets it, or silent). Periodic noise on tone 3
  is how ColecoVision games play a bass line, so that comes out at its
  pitch. With three other voices it falls back to the nearest fixed rate.
- **Volume.** The AY's 16 levels (about 3 dB apart) go onto the SN's 2 dB
  steps through a table from the AY's measured output. The SCC's linear
  volume goes a step under it, as it sits on a real MSX.
- **The envelope.** It is worked out halfway through each frame. Slow
  ones step as they would. A fast repeating one (a buzz) counts as its
  average, and a buzz on a channel with its tone off is the AY playing
  the envelope as a wave, which becomes a tone at the envelope's pitch.
- **Every frame, the whole chip.** With `full` on (as `ay2sn_reset()`
  leaves it), every frame has all four volumes and every sounding tone,
  11 bytes at most, so a byte the console reads wrong is put right a
  frame later (the kit's rule, `references/porting.md`, "The sound"). The
  noise register goes only when it changes, because a write restarts
  the noise. `full` off sends only what changed, as the MSX plugin does.

What it can't do: anything faster than the frame. Sample playback (a
program writing a volume thousands of times a second, as some
ColecoVision games do for speech or drums) comes out as the volume at
the end of each frame, and so does a volume envelope a game runs faster
than 60 times a second. The SCC's waveforms are square waves here.

## Where it came from

The cart's MSX plugin (`parrot-plugin-msx` at 1909886, version 0.1.5,
`src/sound.c`). The plugin as a whole is GPL-3.0 because of its Z80
core, but this file was written for Parrot Cart and is MIT here.

What changed on the way:

- The AY's registers and its count of envelope restarts come in
  `ay2sn_in_t` instead of the MSX's state. The SCC became `ay2sn_scc()`
  and one use of the extra voices.
- New: the machine's SN76489 noise and `ay2sn_sn_*`, for the
  ColecoVision and the SG-1000; the rule for a voice at the noise's
  clock; `full`, on by default.
- A period of exactly 1,024 is written as 0, the chip's lowest note,
  instead of going up an octave.
- Nothing else. With `full` off and the 1,024 case undone, it gave the
  MSX plugin's bytes, byte for byte, over three runs of 300,000 frames of
  random AY registers, alone and with an SCC. With the 1,024 case, the
  frames that differ are the ones with a period of exactly 1,024 (23 to
  70 in 300,000).

## How it was checked

`test.c` (`lib/test.sh` runs it) sends each frame's bytes to a model of
the console's SN76489, its registers kept as MAME 0.288's `sn76496.cpp`
keeps them, and checks what the console then plays:

- The envelope's 16 shapes, 64,000 times, against MAME's `ay8910.cpp`
  stepping it one step at a time.
- The machine's SN76489 alone (200,000 frames of random writes): every
  tone it sounds is on the console at its pitch and volume, its noise
  has its register and volume, and when tone 3 clocks the noise the
  console's tone 3 has its divider. `ay2sn_sn_write()` keeps the same
  registers as the test's model of MAME's `write()`.
- An AY (200,000 frames): the console plays the loudest three of its
  tones, folded into the SN's range, and the noise as loud as the
  loudest channel with it on, clocked by tone 3 at its exact rate while
  that tone is free. The same frame again sends nothing (with `full`
  off) and moves no voice.
- An AY and the machine's SN76489 together, as on a Super Game Module
  (200,000 frames): the loudest three voices of the six, and the louder
  noise.
- An AY and an SCC (50,000 frames), and an AY with its envelope (50,000).
- With `full` on, all four volumes in every frame, and a console
  register set wrong is right after the next frame.
- By hand: the AY's lowest notes (1,023, 1,024, 1,025, 1,500, 2,048,
  4,095), the envelope as a wave, a ColecoVision bass on periodic noise
  with tone 3 silent, and MAME's SN76489A at power on.

Each kind runs with `full` on and off. Before the first commit it ran 2
million frames of each on two more seeds as well (`/tmp/ay2sn-test
2000000 7`, the build line at the top of `test.c`).

## Cost on the cart

A few microseconds a frame (`lib/tms9918/bench.c` under `tools/armcount`:
under 1% of its 0.45 ms a list), and 4.4 KB of code at `-O3`.
