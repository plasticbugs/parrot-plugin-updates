# lib/wsg: Namco's wavetable sound chips

Namco's wavetable sound chips (the WSG family), as MAME 0.288 makes their
samples, tick for tick. Three of MAME's devices are here:

| `type` | MAME's device | Voices | Boards |
|---|---|---|---|
| `WSG_3VOICE` | `namco_wsg_device` | 3, mono | Pac-Man, Ms. Pac-Man, Galaga, Bosconian, Xevious, Dig Dug |
| `WSG_15XX` | `namco_15xx_device` | 8, mono | Mappy, Super Pac-Man, Dig Dug II, The Tower of Druaga |
| `WSG_CUS30` | `namco_cus30_device` | 8, mono or stereo, noise | Rolling Thunder and the rest of System 86, System 1 |

Each voice plays a waveform of 32 four-bit steps at a 20-bit frequency,
with a volume of 0 to 15. The 3-voice chip and the 15XX take their 8
waveforms from the sound PROM. The CUS30 has 256 bytes of wave RAM, 16
waveforms of two steps a byte, and any voice can play noise instead.
MAME's sample is the sum over the voices of (step - 8) x volume, over
MIX_RES (384 for 3 voices, 1024 for 8). The chip's stream runs at 192,000
ticks a second for the usual clocks.

- `wsg.h`: the state (`wsg_t`, one per chip) and the functions.
- `wsg.c`: the code. Add it to the plugin's sources, or include it from
  one `.c` file.
- `test.c`: the smoke test.
- `proof/`: the proof against MAME and the Mappy plugin, and the cost on
  the M33 (below).

Pole Position's WSG (`polepos_wsg_device`, four outputs and the 54XX's
channels) isn't here. The Pole Position plugin has its own.

## Where it came from

It's a C port of MAME's `src/devices/sound/namco.cpp` (tag `mame0288`;
copyright holders Nicola Salmoria and Aaron Giles; BSD-3-Clause). It
started from the Parrot Cart Mappy plugin's 15XX (`src/mpsnd.c`). The
3-voice chip and the CUS30 were added from MAME, the timing rules were
taken from MAME's `sound_stream::update`, and the sound over a run of
ticks is summed a waveform step at a time where it can be.

## Using it

```c
#include "wsg/wsg.h"                    // wsg.c in the plugin's sources

static wsg_t snd;
wsg_init(&snd, WSG_3VOICE, 96000, prom);   // the chip's clock; the 256-byte sound PROM
wsg_write(&snd, now, reg, v);           // the CPU's write to a register (now: below)
wsg_enable(&snd, on);                   // the sound enable, if the board has one
wsg_update(&snd, now);                  // MAME's sound update, every 1/50 s
int32_t s[2];
wsg_run(&snd, n, s);                    // the next n ticks: s[0] = MAME's values x MIX_RES, summed
```

| Function | What (MAME's name) |
|---|---|
| `wsg_init(w, type, clock, prom)` | power on (`device_start`): every voice 0, the sound on. `clock` is MAME's device clock in Hz. `prom` is the sound PROM, `NULL` for the CUS30. |
| `wsg_set_stereo(w, on)` | the CUS30's `set_stereo`: a second output from each voice's right volume |
| `wsg_write(w, now, reg, v)` | `pacman_sound_w`, `namco_15xx_w`, `cus30_w`: reg 0-0x1f (3-voice) or 0-0x3f |
| `wsg_wave_write(w, offset, v)` | a write to the CUS30's wave RAM (its map's 0x000-0x0ff) |
| `wsg_enable(w, on)` | `sound_enable_w` |
| `wsg_update(w, now)` | an update of MAME's stream with no write: the sound manager's |
| `wsg_read(w, now, reg)` | `namco_15xx_r`, `cus30_r`: the register as written. The CUS30's register 5 of a voice gives its waveform position, after an update. |
| `wsg_run(w, n, sums)` | the next n ticks (n up to 2^20), each output summed: `sums[0]` mono or left, `sums[1]` the CUS30's right in stereo |
| `wsg_tick(w, sums)` | one tick, as MAME's `sound_stream_update` makes it, from the PROM or wave RAM's bytes (for tests) |
| `w->ram` | the PROM, or the CUS30's wave RAM as written (the CPU reads it here) |

The 15XX's and the CUS30's shared RAM (the rest of their 1K maps) is the
board's.

| Board (MAME driver) | Chip | Clock | Route gain | Enable |
|---|---|---|---|---|
| Pac-Man, Ms. Pac-Man (pacman.cpp) | 3-voice | 18.432 MHz / 6 / 32 = 96,000 | 1.0 | main latch Q1 (0x5001) |
| Galaga, Bosconian, Xevious, Dig Dug (galaga.cpp) | 3-voice | 96,000 | 0.90 x 10 / 16 | none |
| Mappy, Super Pac-Man, Phozon, Grobda (mappy.cpp) | 15XX | 18.432 MHz / 768 = 24,000 | 1.0 | main latch Q3 |
| Rolling Thunder (namcos86.cpp) | CUS30, mono | 49.152 MHz / 2048 = 24,000 | 0.50 | none |

At 96,000 Hz the frequency has 16 bits of fraction, at 24,000 Hz 18 bits.
Both run at 192,000 ticks a second.

### Keeping time as MAME does

`now` is MAME's sample index at the write: the machine time times
`snd.rate`, rounded down. With lib/sched:

```c
uint64_t now = sched_now() == 0 && sched_epoch() == 0 ? WSG_TIME_ZERO
             : sched_ticks(sched_now() + delay, snd.rate);
```

`delay` is how far into its instruction the CPU writes, when the CPU core
charges an instruction when it ends (lib/m6809: its `wofs`; the Mappy
plugin's `write_delay()` in `src/mp.c`). `WSG_TIME_ZERO` is for a write at
machine time zero.

- **A register write.** Writing the value already there does nothing.
  Any other write brings MAME's stream up to `now` first, that sample
  included, so it sounds from `now + 1`. At time zero MAME makes no
  samples first, and the write sounds from tick 0. A write from a CPU
  that is behind the last update sounds from the stream's next tick.
- **The enable and the CUS30's wave RAM** don't update the stream, so they
  act from MAME's last update (`snd.synced`). MAME updates at each
  register write that changes something, at each read of the CUS30's
  register 5, and every 1/50 s. The board calls `wsg_update` at those
  1/50 s: a lib/sched timer with `sched_timer_adjust(t, SCHED_HZ(50), 0,
  SCHED_HZ(50))`, set before the board's other timers, as MAME sets its
  sound manager's (the Mappy plugin's `src/mp.c`).
- **The latch.** The enable is a 74LS259's output on the Pac-Man and Mappy
  boards, and the latch's reset clears it. Call `wsg_enable(&snd, false)`
  at power on, before the CPUs run. The game turns it on.
- **Making the sound.** The board must have run past a tick before its
  sound is made. A register write is never late then. An enable or a wave
  RAM write reaches back to the last update, up to 20 ms. For those to be
  exact, make the sound only up to `snd.synced`, for example two lists
  behind the board. The simpler way is to call `wsg_update(&snd, now)`
  before making a list's sound. Then an enable or a wave RAM write made
  after that acts from that time, not from MAME's last update, at most
  20 ms later than MAME. The Mappy plugin acts on the enable at its own
  tick. `snd.late` counts writes made after their tick.

The queue holds 512 writes (`-DWSG_QUEUE=n` for another power of 2). When
it's full the oldest is made early and `snd.dropped` counts it. With a
list's sound made at a time, the four games below never had more than 12
writes waiting, except when Rolling Thunder fills its wave RAM at boot
(256).

### The cart's samples

The lists' samples are bins of the chip's ticks. Each sample is the mean
of the ticks it spans, with the remainder kept so nothing drifts. Then a
high-pass at 15 Hz takes out the resting level (a voice's steps are -8 to
7). Then the sample is scaled to the DAC, at 64 an int16 for a level, and
clamped to +-32767. `gain` is MAME's route gain x the DAC levels for 1.0
of MAME's output x 64. The Mappy plugin uses 2,000 levels for MAME's 1.0
(its `MPSND_GAIN`), which measures -24.1 dBFS with `tools/listlevel.py`.
The int16 samples then go to the DAC: lib/arcade's `arc_dac_samples()`
takes a list's `ARC_PCM_N` of them.

```c
// LIST_T: the console's cycles from a list to the next (lib/arcade's ARC_PCM_PERIOD_T;
// the Mappy plugin's own is 60,236); PCM_N samples a list (ARC_PCM_N)
static wsg_pcm_t pcm;
wsg_pcm_init(&pcm, (uint64_t)snd.rate * LIST_T, (uint64_t)PCM_N * 3579545u,
             (float)PCM_N * 3579545u / LIST_T, 15.0f);

// the chip alone (Mappy: a route gain of 1.0)
wsg_pcm(&snd, &pcm, 1.0f * 2000.0f * 64.0f, out, PCM_N);

// or mixed with the board's other sounds (Galaga's 54XX), a sample at a time
for (int i = 0; i < PCM_N; i++) {
    int t = wsg_pcm_ticks(&pcm);        // this sample's ticks (32 or 33 at Mappy's rate)
    int32_t s[2];
    wsg_run(&snd, t, s);
    float x = 0.5625f * (float)s[0] / (384.0f * (float)t) + other_sounds(i);   // MAME's mix, in its units
    out[i] = wsg_pcm_out(&pcm, x, 2000.0f * 64.0f);
}
```

`wsg_pcm` adds all the chip's outputs into one speaker, as a route of
`ALL_OUTPUTS` to a mono speaker does.

## How fast

`proof/bench.c` gives the cart a game's writes as MAME made them and makes
its samples a list at a time, 100 samples a list as in the Mappy plugin.
`tools/armcount` counts it on the M33 at 150 MHz, over the 10 seconds of
each game with the most sound (`proof/prove.sh bench GAME`). A list has
16.77 ms.

| Game | -O2, average | -O3, average | -O3, worst list |
|---|---|---|---|
| Galaga | 0.36 ms | 0.32 ms | 0.68 ms |
| Ms. Pac-Man | 0.41 ms | 0.36 ms | 0.59 ms |
| Mappy | 0.33 ms | 0.27 ms | 0.50 ms |
| Rolling Thunder | 0.39 ms | 0.35 ms | 0.61 ms |

That's about 2% of the M33. The Mappy plugin's `mpsnd.c`, which sums a
tick at a time, takes 0.46 ms a list on average and 1.02 ms at worst on
the same Mappy stream. A voice that stays 4 ticks or more on each step is
summed a step at a time (a 440 Hz note stays 13), and a faster one a tick
at a time. About a quarter of the time goes on each sample's mean,
high-pass and rounding, and 2 to 4% on the writes.

`wsg_t` is 5,600 bytes, 4 KB of it the queue. The code is 3.4 KB at -O2,
1.2 KB of it in `.time_critical.wsg` (RAM); 6.3 KB at -O3.

## How it was proven

- **Against MAME 0.288, tick for tick.** `proof/wsglog.lua` runs in MAME
  (headless). A write tap logs each write to the chip with MAME's sample
  index, and MAME's sound hook gives the chip's own stream at 192 kHz,
  before the route gain. The script puts in a coin, starts a game and
  presses the fire button now and then. `proof/cmpwsg.c` gives the writes
  to lib/wsg and checks every tick (`wsg_tick`) and every run of random
  length (`wsg_run`) against MAME's samples times MIX_RES. Those are whole
  numbers to within 0.00002, since MAME adds each voice as v / MIX_RES.
  Each game ran 120 s, 23,040,001 ticks:

  | Game | Chip | What it was given | Ticks with sound | Differ |
  |---|---|---|---|---|
  | Galaga | 3-voice | 249,299 writes | 1,698,931 | 0 |
  | Ms. Pac-Man | 3-voice | 132,633 writes, 136 enables | 7,315,037 | 0 |
  | Mappy | 15XX | 207,904 writes, 133 enables | 2,494,191 | 0 |
  | Rolling Thunder | CUS30, mono | 289,206 writes, 28,416 wave RAM writes, 424 register 5 reads | 2,104,828 | 0 |

  The games turn the enable on and off, and write the wave RAM, only while
  they're silent. So with `probe` the script does it while the game
  sounds: the enable off and on again every 97 frames, and on Rolling
  Thunder voice 7 set going and the whole wave RAM rewritten 2 ms later,
  with register 5 read between. All of MAME's register 5 values matched.
  To show the runs test the rule, cmpwsg was also run with the enable or
  the wave RAM acting from its own tick: then 4.9 million ticks and runs
  differ for Ms. Pac-Man, 2.0 million for Mappy and 36,525 for Rolling
  Thunder.

  Not run against MAME: the CUS30 in stereo (System 1) and the 15XX's
  register 2 (Grobda's DAC trick). The smoke test's copy of MAME covers
  them.

- **Against the Mappy plugin.** `prove.sh mpsnd` builds the plugin's
  board on the computer (`test/mp/mp_host.c`) with its `src/mpsnd.c` and
  lib/wsg side by side (`proof/mappy_shim.c`). In the attract mode (3,600
  frames) and a game the plugin's bot plays (7,800 frames), every 4-tick
  sum was the same (6,177,599 in the game), and so was every one of the
  cart's samples, `wsg_pcm` against `mpsnd_pcm`, bit for bit (764,803 in
  the game). `mpsnd.c` differs from MAME in two small ways, and the shim
  allows for them: it makes a write from its own tick, one tick (5.2 us)
  before MAME, and the enable from its own tick, not from MAME's last
  update.

- **The smoke test** (below) checks the same rules against a copy of
  namco.cpp.

### Repeating it

```sh
export ROMS=path/to/sets                # galaga.zip, mappy.zip, mspacman.zip, rthunder.zip (MAME's)
export MAPPY_REPO=path/to/parrot-plugin-mappy
export ARM_PY=path/to/armcount-venv/bin/python3   # docs/testing.md
lib/wsg/proof/prove.sh galaga
lib/wsg/proof/prove.sh mspacman probe
lib/wsg/proof/prove.sh mappy probe
lib/wsg/proof/prove.sh rthunder probe
lib/wsg/proof/prove.sh mpsnd
lib/wsg/proof/prove.sh bench mappy      # after "prove.sh mappy"
```

MAME runs headless, from a copy of the set. Everything goes under
`WSG_WORK` (default `$TMPDIR/wsg-proof`). `WSG_SECONDS` is the machine
time to run (default 120). No ROM, and nothing made from one, goes in
the kit.

## The smoke test

From the kit's top folder:

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Ilib lib/wsg/test.c -o /tmp/wsgtest -lm && /tmp/wsgtest
```

It holds a copy of MAME's namco.cpp written out as MAME has it: the three
devices' handlers, `sound_stream_update`, and the rule for which samples
an update makes. Random register streams with random times, enables,
1/50 s updates, wave RAM writes and register 5 reads go to that copy and
to two chips, one made with `wsg_tick` and one with `wsg_run` over runs of
random length. All three must give the same samples, for the 3-voice
chip, the 15XX, and the CUS30 in mono and in stereo, 600,000 ticks each
from two seeds. Then it checks the register decoding, when writes take
effect (time zero, the tick after, a CPU behind, the enable's reach back,
a late write, a full queue) and the cart's samples (the bins' ticks, the
high-pass, the clamp). It prints `lib/wsg: all passed`, or what failed,
and exits 1. Each of ten mistakes put into `wsg.c` on purpose (a
write a tick early, the ticks in a step rounded the wrong way, the noise's
hold, the wave RAM's nibble order, the stereo rule, the noise switch on
the wrong voice) makes it fail. It also builds without warnings for the
cart (`arm-none-eabi-gcc -mcpu=cortex-m33 -mthumb -O2 -Wall -Wextra
-std=c11 -Ilib -c lib/wsg/test.c`).
