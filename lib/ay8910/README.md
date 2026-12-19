# lib/ay8910

The General Instrument AY-3-8910 and the Yamaha YM2149, as MAME 0.288
makes them, for any number of chips. It has the three tones, the noise,
the envelope (16 steps on an AY, 32 on a YM), MAME's output tables
(normalized, raw, the single output of the three tied together, and the
output as a resistance), the two ports with their callbacks, and reads
masked as MAME masks them. A board's writes are queued with the tick
they are heard at, and the sound is made from the queue later, a whole
list at a time, without losing a sample's worth of MAME's output.

| File | What |
|---|---|
| `ay8910.h` | the API, with an example |
| `ay8910.c` | the chips |
| `aycart.h` | the cart's samples from the chips: the bins of ticks, the resting level off, the DAC's int16 |
| `aydac.h` | what the AY's ports drive (a DAC, its volume through a ladder, a gate), as each bin's mean (Jungle King) |
| `aynet.h` | the outputs through the board's resistors, for `AY8910_RESISTOR_OUTPUT` (Popeye) |
| `test.c` | the test: the tables against MAME's code, runs against ticks, and random streams against a tick-by-tick model of MAME's loop |
| `proof/aytap.lua` | MAME's side of the proof: each AY write logged with its time, and each AY's stream saved |
| `proof/replay.c` | the lib's side: the writes replayed, each sample and each run compared with MAME's |
| `proof/compare.sh` | the two together, for Jungle King, Popeye or Time Pilot |
| `proof/tpaycmp.c` | the lib beside the Time Pilot plugin's own AY code |
| `proof/bench.c` | the cost on the cart, for `tools/armcount` |
| `proof/ppnet.c` | the Popeye plugin's sound made with `aynet.h` and `aycart.h`, to check them against its own |

## Where it came from

- MAME 0.288: `src/devices/sound/ay8910.cpp` and `ay8910.h`, by
  Couriersud. BSD-3-Clause. The files keep MAME's license and
  copyright-holders lines, and `LICENSE` has the text.
- The Time Pilot plugin's `src/tpay.c` (`parrot-plugin-timeplt`), which
  ran two AYs with three outputs each and no envelope. This is that code
  made general: any number of chips, each an AY or a YM, every output
  table, the envelope, the ports and the reads.

Not here: the AY8930's expanded mode, the AY8914's register layout and
MAME's `AY8910_DISCRETE_OUTPUT` table (in 0.288 that flag changes
nothing, so it is taken as plain raw levels). For an AY-3-8912 or 8913,
clear `mask_reads` if its reads should come back unmasked, as MAME's do.

## Using it

```c
#include "ay8910/ay8910.h"

static ay8910_t ay;

static void ay_port_w(void *user, int port, uint8_t v) { /* port A (0) or B (1) as an output */ }
static uint8_t ay_port_r(void *user, int port) { return 0xff; }

void board_start(void) {
    ay8910_config_t cfg = {0};
    cfg.clock = 1789772;                // the clock pin, Hz
    cfg.type = AY8910_AY;               // or AY8910_YM
    cfg.flags = AY8910_LEGACY_OUTPUT;   // MAME's set_flags (its default)
    cfg.port_w = ay_port_w;             // may be NULL
    cfg.port_r = ay_port_r;             // may be NULL
    ay8910_init(&ay, &cfg);             // the tables, then a reset at tick 0
}

// the CPU's handlers
void ay_address_w(uint8_t v) { ay8910_address_w(&ay, v); }
void ay_data_w(uint8_t v) { ay8910_data_w(&ay, ay_tick(), v); }   // ay_tick(): below
uint8_t ay_data_r(void) { return ay8910_data_r(&ay); }

// later, when the cart wants sound: the next n ticks
float sum[3] = {0, 0, 0};
ay8910_run(&ay, n, sum);                // sum[i] / n is output i's mean
```

`ay8910_outputs(&ay)` says how many outputs a chip has: 3, or 1 with
`AY8910_SINGLE_OUTPUT`. A chip ticks `ay.rate` times a second: its clock
over 8, or over 16 for a YM with `YM2149_PIN26_LOW`.

What `ay8910.h` has:

- `ay8910_init(c, cfg)`: a chip. The board owns the `ay8910_t`.
- `ay8910_address_w`, `ay8910_data_w(c, tick, v)`, `ay8910_data_r`: the
  CPU's side, through the latch. `ay8910_write(c, tick, reg, v)` and
  `ay8910_read(c, reg)` skip the latch.
- `ay8910_reset(c, tick)`: MAME's `device_reset`.
- `ay8910_run(c, n, sum)`: adds each output's sum over the next n ticks
  to `sum`. It is exactly what n calls of `ay8910_tick` would add up,
  made in a few steps.
- `ay8910_tick(c, out)`: one tick, as MAME's loop makes it. For tests.
- `ay8910_queued(c)`: the writes not yet made into sound. `c->qmax` is
  the most there have been, and `c->early` counts writes made early
  because the queue was full.
- `ay8910_rc_k(r, c, rate)`: an RC low-pass's coefficient, as MAME's
  `filter_rc` works it out, for `y += (x - y) * k`.

### What MAME does, and the lib with it

- A register write takes effect on the bus at once: reads, the ports
  and their callbacks see it straight away. The sound hears it at its
  tick. Only a write that changes a register goes in the queue, except
  register 13 (the envelope's shape), which restarts the envelope each
  time.
- Writing register 7 calls `port_w` with 0xff for a port that turns
  into an input. Writing a port while it is an output calls `port_w`
  with the value. Reading a port always calls `port_r`.
- `set_flags` replaces MAME's default flags. So a driver that sets
  `AY8910_SINGLE_OUTPUT` alone has raw levels, not normalized ones, as
  Jungle King's sound board has.
- With `AY8910_SINGLE_OUTPUT` on an AY, give `cfg.table3d`
  (`AY8910_TABLE3D_N` floats, 19 KB). Chips with the same flags and
  load can share one. Without it each level is worked out in doubles as
  it is needed, which is slower. A YM's single output is always worked
  out that way.
- A board short of RAM can build the lib with `-DAY8910_SMALL_3D=1`
  (`ay8910.c` and the board's own files alike) and give
  `cfg.table3d_small` instead: `AY8910_TABLE3D_SMALL_N` floats, 3.9 KB.
  The three outputs are alike, so it holds each set of three states once,
  in any order. Its levels are MAME's exactly for every load from 1 to
  65,535 ohms, raw and normalized, but for 8 of the 4,913 entries at
  three normalized loads (47,826, 54,022 and 59,566 ohms), which are 1
  float step (8.5e-8) off, as MAME adds the outputs in their order. It
  costs about 1.5% more time ("What it costs on the cart"). Without the define the lib
  builds to the same code as before, and a board that sets
  `table3d_small` won't compile.
- `ay8910_reset` resets the bus at once and the sound at its tick.
  MAME doesn't bring the stream up to date first, so a reset takes
  effect back where the stream last got to (below).
- The noise is skipped while nothing hears it and caught up in one step
  when something does, so a game that never uses it pays almost
  nothing for it.

### The write's tick, with lib/sched

MAME makes a chip's samples when something brings its stream up to
date: a write that changes a register (or register 13), a change of an
output's gain, and the sound manager's update every 20 ms. The stream
is then made up to and including the sample at that moment,
`floor(time * rate)`, and a write is heard from the next sample. A write
from a CPU whose local time is behind the stream (its timeslice cut
short, or another CPU brought the stream on) is heard from where the
stream is. So the board keeps where each stream has got to:

```c
static uint64_t ay_made;                // MAME's stream: the next sample it makes

static void ay_update(void) {           // the stream brought up to date now
    uint64_t t = sched_ticks(sched_now(), ay.rate) + 1;
    if (t > ay_made) ay_made = t;
}

void ay_data_w(uint8_t v) {
    if (ay.active && (ay.latch == 13 || ay.regs[ay.latch] != v)) ay_update();
    ay8910_data_w(&ay, ay_made, v);
}
// and: ay_update() from a 50 Hz timer started at power on (the sound
// manager's), and from any set_output_gain that changes a gain;
// ay8910_reset(&ay, ay_made) for a reset (no update first)
```

The queue holds 128 writes a chip. Time Pilot's busiest frame had 43
for its two chips and Jungle King's 21 for its four, so making sound
once a list is plenty. A board that writes more often than that between
calls of `ay8910_run` should make sound more often, or watch `early`.

### The cart's samples

The cart plays samples through the console's DAC: `lib/arcade` sends 100
a list, one list every 60,359 of the console's cycles
(`ARC_PCM_PERIOD_T`), about 5,930 a second (`ARC_PCM_RATE_Q8`). The
board's sound gets there in five steps:

1. **Bins.** A sample is the mean of 2 bins, each a run of the chip's
   ticks (`ay8910_run`), about 11,860 bins a second. The board's filters
   and network run once a bin, so a bin must be short beside them, and 2
   is as many as the cart's budget allows: Time Pilot's two AYs cost
   1.4 ms a list that way (below). A bin's ticks come as a whole part
   and a remainder, so over a whole game the ticks made are exactly the
   ticks heard and nothing drifts against the board.
2. **The mean.** A bin's sum over its ticks, divided by its ticks, is
   each output's mean level. It's exact: `ay8910_run` gives what the
   ticks would add up to.
3. **The board.** Each output through its route's gain (MAME's
   `add_route`), then its filters: an RC low-pass is `ay8910_rc_k(r, c,
   bin_hz)`, worked out at the bins' rate, not the chip's as MAME's are,
   which is close for filters in the audible range. Outputs through
   resistors go through `aynet.h` instead (below). Sum what reaches the
   speaker.
4. **The resting level off.** MAME's output sits at a level (a DC
   offset) that moves with the volumes. A high-pass with its pole at
   15 Hz takes it off, as a coupling capacitor would, so
   the DAC swings about its middle and has its whole range for the
   sound. 15 Hz is under anything a game plays, and settles in a tenth
   of a second.
5. **The DAC.** Times the DAC's levels for 1.0 of the board's output
   (its loudness: `tools/loudness.sh`), times 64, since `lib/arcade`
   takes 64 to a level, clamped to +-32,767, and rounded to `int16_t`.
   A list's `ARC_PCM_N` of them go to `arc_dac_samples()`.

`aycart.h` does steps 1, 4 and 5:

```c
#include "arcade/arcdac.h"
#include "ay8910/aycart.h"

static aycart_t snd;
static float fk[3], fy[3];              // each output's RC filter

void snd_init(void) {
    aycart_init(&snd, ay.rate, ARC_PCM_PERIOD_T, ARC_PCM_N, ARC_CONSOLE_HZ, 2, 15.0f, 1900.0f);
    for (int i = 0; i < 3; i++) fk[i] = ay8910_rc_k(1000.0 * 5100.0 / 6100.0, 220e-9, aycart_bin_hz(&snd));
}

void snd_list(arc_dac_t *dac) {          // a list's samples
    int16_t pcm[ARC_PCM_N];
    for (int k = 0; k < ARC_PCM_N; k++) {
        float x = 0;
        for (int b = 0; b < snd.over; b++) {
            const int n = aycart_ticks(&snd);
            float s[3] = {0, 0, 0};
            ay8910_run(&ay, n, s);
            for (int i = 0; i < 3; i++) {
                fy[i] += (s[i] / (float)n * 0.60f - fy[i]) * fk[i];   // the route's gain, then the RC filter
                x += fy[i];
            }
        }
        pcm[k] = aycart_sample(&snd, x / snd.over);
    }
    arc_dac_samples(dac, pcm, ARC_PCM_N);
}
```

That is the Time Pilot plugin's sound (`src/tpsnd.c`), its filter and
gains as MAME's driver has them, with the list's length `lib/arcade`
uses. Make the samples only from ticks the board has already queued
writes for: a list's samples are a list behind the board (`lib/arcade`'s
`arc_run_t` keeps a lead for this).

A board whose AY drives something else through its ports has
`aydac.h` (below).

### A DAC on the ports

The lib calls `port_w` at once, as the CPU writes a port, and never
queues it. So what a port drives (Jungle King's DAC, the DAC's volume,
a gate on the sound) changes at the CPU's time, which no tick in the
AY's queue marks. `aydac.h` keeps those changes with their times and
gives each bin each level's mean over it:

- `aydac_init(d, q, size, levels, apply, user, t0)`: a queue of `size`
  changes (a power of 2) that the board keeps, and up to 4 levels. Call
  it before `ay8910_init`, since the chip's reset writes 0xff to its
  ports through `port_w`.
- `aydac_push(d, t, kind, value)`: a change, from `port_w` or any other
  handler, at time t in a clock the board picks. The AY's clock pin is a
  good one: 8 to a tick. With the queue full, the oldest change is made
  at once and counted in `d->early`. `d->qmax` is the most queued.
- `aydac_bin(d, t1, mean)`: the bin up to t1. Each change before t1 is
  made at its time by the board's `apply(user, kind, value, level)`,
  which sets the levels from then on.
- `aydac_r1(n, r, v_on, data, v_bias, r_bias, r_gnd)`: MAME's
  `DISCRETE_DAC_R1`, a resistor ladder's voltage, without its capacitor.
- `aydac_dac(code, bits, lo, hi)`: MAME's DAC for an unsigned code
  (`DAC_8BIT_R2R` and the like), between its two range inputs.

Jungle King (MAME's `taitosj.cpp`): ay[1]'s port A is an 8-bit DAC's
code, and its port B sets the DAC's swing through a 7416 and a ladder of
eight resistors (`taitosj_dacvol_ladder`, then `DISCRETE_OUTPUT`'s gain
of 9637). Bit 1 of d50e gates all the sound.

```c
#include "ay8910/aydac.h"

enum { DAC_CODE, DAC_VOL, GATE };
static aydac_t dacq;
static aydac_ev_t dacq_q[512];
static uint8_t code, gate = 1;
static float vol;
static const double ladder[8] = {680e3, 330e3, 150e3, 82e3, 39e3, 20e3, 10e3, 4.7e3};

static void dac_apply(void *user, int kind, uint8_t v, float *level) {
    if (kind == DAC_CODE) code = v;
    else if (kind == DAC_VOL) vol = (float)(aydac_r1(8, ladder, 3.4, v ^ 0xff, 0, 0, 0) * 9637.0 / 32768.0);
    else gate = v;
    level[0] = gate ? 0.15f * aydac_dac(code, 8, -vol, vol) : 0.0f;   // the DAC through its route's 0.15
    level[1] = gate;                                                   // the AYs' gain
}

void board_start(void) {
    aydac_init(&dacq, dacq_q, 512, 2, dac_apply, NULL, 0);
    dac_apply(NULL, DAC_VOL, 0xff, dacq.level);  // as MAME starts: port B 0xff, code 0, the gate on
    // then ay8910_init for each chip
}

static void ay_port_w(void *user, int port, uint8_t v) {   // ay[1]'s
    aydac_push(&dacq, (uint32_t)sched_ticks(sched_now(), AY_CLOCK), port ? DAC_VOL : DAC_CODE, v);
}

// a bin of n ticks from `tick`: the AYs' mean through the gate, and the DAC's
float m[2];
aydac_bin(&dacq, (uint32_t)((tick + n) * 8), m);
float x = ays / (float)n * m[1] + m[0];
```

The plugin's own `src/jksnd.c` works the DAC out as `vol * (2 * code /
256 - 1)`, which is within 3e-7 of the volume of `aydac_dac`'s. Its
`vol_of` gives the same floats as `aydac_r1` for all 256 values.

How it was checked:

- `test.c`, every run: `aydac_r1` against Jungle King's 256 volumes and
  against the current into its node for random ladders with bias and
  ground resistors; 200,000 bins of random changes, across the clock's
  wrap, against a copy of the plugin's own sums (the same floats, bin for
  bin) and against the levels added clock by clock in doubles (within
  1e-6); a full queue, an empty bin, a change at a bin's end.
- In a scratch copy of the plugin's Mac host (`test/jk/jkhost.c`), its
  `jk.c` pushing its DAC, volume and gate changes into `aydac.h` and its
  `jksnd.c` taking them from there: over its played game (7,200 frames
  of `test/jk/game.script`, with 32,419 DAC codes, 180 volumes and 2
  gates), all 721,400 cart samples (int16, at its 2,000 levels) and all
  721,400 floats before the high-pass are the same as the plugin's own.
  Its queue held 371 changes at most, none early.

### Resistor output

With `AY8910_RESISTOR_OUTPUT` each output is the chip's resistance, in
ohms, from the supply, and MAME's netlist makes the sound from the
board's resistors (Popeye's `nl_popeye.cpp`). A mean of resistances
means nothing to the network, but a current does: seen from past its
load, an output is a current I in parallel with a conductance G, and G
is a straight line in I. So `aynet.h` puts each level's current in the
chip's tables (`aynet_tables`), `ay8910_run` sums currents, and a bin's
mean current gives the network what the ticks would.

The network it solves is the one most such boards have. Each output is
a leg:

```
supply v --[ the AY's r ]--+--[ r_series ]--+--[ r_mix ]--+-- output node
                           |                |             |
                        r_load           c (if any)     loads to ground
```

and the legs, up to 8 from any number of chips, meet at the output
node. `r_load` 0 is no load, `r_series` 0 no resistor, and `r_mix` 0 ties
the leg straight to the output node. A node without a capacitor settles
at once; one with a capacitor moves a bin at a time towards where the
rest of the network would hold it, exactly for a bin's inputs. The
output node's own capacitor and what comes after it are left out but
for its load: the coupling capacitor and the output stage go into the
high-pass above. Popeye:

```c
#include "ay8910/aycart.h"
#include "ay8910/aynet.h"

static aynet_t net;
static aycart_t snd;

void snd_init(void) {                   // after ay8910_init, with AY8910_RESISTOR_OUTPUT
    aycart_init(&snd, ay.rate, ARC_PCM_PERIOD_T, ARC_PCM_N, ARC_CONSOLE_HZ, 2, 15.0f, 1300.0f);
    aynet_init(&net, aycart_bin_hz(&snd));
    aynet_load(&net, 120000);                           // R61
    aynet_load(&net, 255000);                           // R62 and R64, through C7
    aynet_leg(&net, 5.0, 2000, 2000, 20000, 0.047e-6);  // A: R52, R53, R51 and C4
    aynet_leg(&net, 5.0, 2000, 2000, 30000, 0);         // B: R55, R56, R57 (C5's 330 pF settles in a microsecond)
    aynet_leg(&net, 5.0, 2000, 2000, 30000, 0);         // C: R58, R59, R60
    for (int k = 0; k < 3; k++) aynet_tables(&net, k, &ay, k);
}

// a bin: the output node's voltage
float snd_bin(int n) {
    float s[3] = {0, 0, 0}, i[3];
    ay8910_run(&ay, n, s);
    for (int k = 0; k < 3; k++) i[k] = s[k] / (float)n;
    return aynet_bin(&net, i);
}
```

and its samples as above, with `snd_bin` for the board's step. What
`aynet.h` has:

- `aynet_init(net, bin_hz)`, `aynet_load(net, r)`: the network, and a
  load from the output node to ground (as many as the board has).
- `aynet_leg(net, v, r_load, r_series, r_mix, c)`: a leg, in the order
  `aynet_bin` takes their currents. Returns its number, or -1 past 8.
- `aynet_tables(net, leg, ay, output)`: the AY's output's levels become
  the leg's currents. Once, after `ay8910_init`.
- `aynet_current(net, leg, r)`: the leg's current for a resistance.
- `aynet_bin(net, i)`: each leg's mean current over a bin to the output
  node's voltage.

It runs in float, a few dozen operations a bin. With several capacitors,
each moves with the others held for the bin, which is close when their
time constants are longer than a bin (85 us).

How it was checked (`test.c`, every run of `lib/test.sh`):

- A leg's current and conductance against the network worked out
  directly, for loads, series resistors and supplies of every size: to
  2e-7 and 2e-6.
- Popeye's network against the Popeye plugin's own sums (its
  `ppsnd.c`, copied into the test) over 300,000 bins of random
  currents: within 2e-6 of its peak. The currents in the tables match
  its `5 / (2R + 2000)`.
- Popeye's network against all of MAME's netlist for it up to the
  output node (every resistor and capacitor in `nl_popeye.cpp`, stepped
  400 times a bin), with the AY's levels from the lib held for a bin at
  a time: without the output node's 680 pF, 0.3 mV apart at worst in
  1 V (77 dB under in RMS); with it, 12 mV (46 dB under), since that
  capacitor is a pole near 28 kHz, above what the cart plays.
- Legs tied straight to the output node, against their currents over
  their conductances.

And against the plugin itself: `proof/ppnet.c` is the Popeye plugin's
sound with `aynet.h` and `aycart.h`, built into its Mac host in place of
its `src/ppsnd.c`. Over 7,300 frames of its played game (MAME 0.288's
board, its own test script), the cart's 722,205 samples are the same but
for 760 that are 1 apart (rounding), and its 5.8 million samples at
48 kHz are at most 1.2e-7 V apart.

```sh
PP=<parrot-plugin-popeye>; sdk=$PP/sdk/firmware/revc/sdk
cc -std=c11 -O2 -I$PP/src -I$KIT/lib -I$sdk $PP/test/pp/pphost.c $PP/src/pp.c $PP/src/pproms.c $PP/src/ppvid.c \
    $PP/src/ppcv.c $KIT/lib/ay8910/proof/ppnet.c $PP/lib/arcade/arcroms.c $PP/lib/arcade/arcscreen.c \
    $PP/lib/arcade/arclist.c $PP/lib/scalen/scalen.c $KIT/lib/ay8910/ay8910.c $sdk/swzip.c $sdk/../sdplayer/fsro.c \
    -lm -o $TMPDIR/ppnet
$TMPDIR/ppnet -roms <your popeye.zip> -frames 7300 -script <a script> -cartsnd $TMPDIR/net.s16
```

(and the same with `$PP/src/ppsnd.c` for the plugin's own).

### Against MAME's sound

`tools/samplecmp.py` compares the cart's samples with MAME's sound
(standard library only):

```sh
tools/samplecmp.py mame.wav cart.s16                    # MAME's -wavwrite, the cart's samples as raw int16
tools/samplecmp.py mame.wav model.f32@48000 --at 12000  # a model's own output, raw float32 at 48 kHz
tools/samplecmp.py --self-test
```

It reads WAV files (16-bit or float, channels averaged), raw `int16`
(`.s16`, at the cart's rate unless `@RATE` says) and raw `float32`
(`.f32@RATE`). It averages the faster one over each of the slower one's
samples, takes both through a 20 Hz high-pass, finds how late the cart
is (to one of MAME's samples), and prints each one's peak and RMS in
dBFS, the correlation, the gain (MAME over the cart) and the
difference's level under MAME's, leaving out MAME's clipped samples, and
the worst second. `--min-corr` makes it exit 1 under a correlation, for
a test. It looks for the lag in 10 seconds from where MAME's sound
starts, so a game that's quiet for its first seconds still lines up
(`--window FROM SECONDS` picks the part by hand).

A run that is silent all through, under `--silence` (-80 dBFS RMS after
the high-pass), has nothing to line up. Two silent runs are a match: it
says so and counts their correlation as 1, so `--min-corr` passes. When
only one is silent it says which and exits 1, with `--min-corr` or
without. Jungle King's attract mode is silent in MAME and in the plugin
("both silent ... a match"). MAME's attract mode against the plugin's
played game says "only MAME is silent" and exits 1.

Popeye's played game, MAME 0.288's `-wavwrite` against the plugin's
cart samples: correlation 0.977, the difference 13.4 dB under MAME's
(lined up only to the nearest cart sample, 0.971 and 12.4 dB). Its 48 kHz model at 12 kHz: 0.9986 and 25.5 dB. The
rest is MAME's netlist beyond the output node and what 5,930 samples a
second can't carry.

Jungle King's played game (7,200 frames of the plugin's
`test/jk/game.script`), MAME 0.288's `-wavwrite` against the plugin's
output before the high-pass: correlation 0.9964, gain 0.9965, the
difference 21.5 dB under. Against its cart samples (int16, at 2,000
levels, 215 of them clipped): 0.984 and 15.0 dB.

## What it costs on the cart

`proof/bench.c` built for the Cortex-M33 and run on `tools/armcount`
(150 MHz, all in SRAM, 571 lists from list 30 on), making the cart's
samples as above: 100 a list, 2 bins a sample, a one-pole filter on each
output. The writes are Time Pilot's music as MAME made it.

| Bench | Average | 99th percentile | Worst |
|---|---|---|---|
| Time Pilot's two AYs, three outputs each (`-DBENCH_TP`) | 1.37 ms (8%) | 1.45 ms | 1.45 ms |
| the plugin's own `tpay.c` on the same writes (`-DBENCH_TPAY`) | 1.22 ms (7%) | 1.30 ms | 1.31 ms |
| Jungle King's four: one with three outputs, three with one (`-DBENCH_JK`) | 3.08 ms (18%) | 3.49 ms | 3.62 ms |

On Jungle King's own writes (`-DBENCH_JK -DBENCH_JK_DUMP`: its four
chips at its ticks, from `replay.c -dump` of `proof/compare.sh junglek`),
with the single output's table full and small (`-DBENCH_SMALL`):

| Bench | Average | 99th percentile | Worst |
|---|---|---|---|
| the full table, `-O3` | 2.97 ms (18%) | 2.98 ms | 3.15 ms |
| the small table, `-O3` | 3.01 ms (18%) | 3.02 ms | 3.20 ms |
| the full table, `-O2` | 3.91 ms (23%) | 3.92 ms | 4.02 ms |
| the small table, `-O2` | 3.97 ms (24%) | 3.97 ms | 4.07 ms |

The small table saves 15,776 bytes of RAM a table (19,652 to 3,876)
and costs 0.04 ms a list at `-O3` (0.06 ms at `-O2`) for Jungle King's
three single-output chips, plus 136 bytes of hot code at `-O3` (80 at
`-O2`). Built for the M33 without `AY8910_SMALL_3D`, `ay8910.c` is the
same machine code as before, byte for byte, at `-O2` and `-O3`, and the
full table's times are the same as the old lib's on this bench.

That is about 0.5 ms a list for a chip with three outputs and 0.7 ms
for one with the single output, with the bench's own filters and mixing
on top. The general code costs about 12% more than Time Pilot's, which
knew its game uses no noise and no envelope. The hot code is in
`.time_critical.ay8910` (RAM): 4.7 KB at `-O2` (6.7 KB at `-O3`), plus
2.6 KB of setup in flash.

```sh
cd $KIT
cc -std=c11 -O2 -Ilib lib/ay8910/proof/replay.c lib/ay8910/ay8910.c -o $TMPDIR/replay -lm
$TMPDIR/replay $AY_WORK/timeplt/ay.log $AY_WORK/timeplt/hook -dump $TMPDIR/tp.bin \
    ay1:ay:01:1789772:0:S:f000:5000:f000:4000 ay2:ay:01:1789772:0:S:f000:7000:f000:6000
tools/armcount/build.sh $TMPDIR/bench.elf lib/ay8910/proof/bench.c -- -O3 -DBENCH_TP -DPICO_ON_DEVICE=1
python3 tools/armcount/armcount.py $TMPDIR/bench.elf --lists 600 --from 30 --load bench_data=$TMPDIR/tp.bin
# -DBENCH_TPAY: add $TP_SRC/tpay.c after bench.c, and -I$TP_SRC after --
# Jungle King's own writes, after proof/compare.sh junglek:
cc -std=c11 -O2 -DAY8910_SMALL_3D=1 -Ilib lib/ay8910/proof/replay.c lib/ay8910/ay8910.c -o $TMPDIR/replay -lm
$TMPDIR/replay $AY_WORK/junglek/ay.log $AY_WORK/junglek/hook -gate B:d50e:1 -dump $TMPDIR/jk.bin \
    ay1:ay:01:1500000:0:M:0f:0e:0f:0f ay2:ay:02:1500000:0:S:07:00:07:01 \
    ay3:ay:02:1500000:0:S:07:02:07:03 ay4:ay:02:1500000:0:S:05:04:05:05
tools/armcount/build.sh $TMPDIR/bench.elf lib/ay8910/proof/bench.c -- -O3 -DBENCH_JK -DBENCH_JK_DUMP -DPICO_ON_DEVICE=1
python3 tools/armcount/armcount.py $TMPDIR/bench.elf --lists 600 --from 30 --load bench_data=$TMPDIR/jk.bin
# the small table: -DBENCH_SMALL as well
```

## The test

From the kit's top folder (`lib/test.sh` runs it too):

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers -Ilib lib/ay8910/test.c -o aytest -lm && ./aytest
```

It checks:

- every output table against MAME's code for it, copied into the test:
  the AY's and the YM's levels, normalized and raw, the resistances, and
  every entry of the single output's table for both chips;
- the noise's register (its period of 131,071), the noise and envelope
  skips against ticks from 3,000 random states, and when the noise's
  bit can next change;
- all 16 envelope shapes on both chips against the datasheet's
  description, and runs against ticks;
- the bus: the read masks, the latch, the ports and their callbacks,
  unchanged writes not queued, the reset, a full queue, ticks past 2^32;
- 20 million ticks of random writes into five chips (an AY and a YM
  with three outputs, an AY and a YM with one, an AY with resistances),
  against a model that follows MAME's loop line by line. Every tick
  matches, and every run matches the sum of its ticks;
- `aynet.h` and `aycart.h`, as "Resistor output" says, and `aydac.h`,
  as "A DAC on the ports" says;
- built with `-DAY8910_SMALL_3D=1` too (`lib/test.sh` builds it both
  ways): every entry of the small table against MAME's own table for 15
  loads from 1 ohm to 65,535, normalized and raw (the three loads with
  entries 1 float step off among them), and 2.16 million
  ticks of random writes into two chips, one with each table, which
  make the same sums and the same cart samples through `aycart.h`.

It prints `ay8910: all passed` and exits 0. It covers every line of
`ay8910.c` (the small table's in the small build).

## How it was proven

Against MAME 0.288, sample by sample. `proof/compare.sh` plays a game in
MAME, headless, for 60 seconds (a coin, a start, then the button and
the stick now and then). `proof/aytap.lua` logs each write to the AYs'
addresses with the writing CPU's local time, each sound manager update,
and Jungle King's sound gate, and saves each AY's stream through MAME's
sound hook, before its gain. `proof/replay.c` makes the same writes into
the lib at MAME's ticks and compares every sample (`ay8910_tick`) and
every run of 31 ticks (`ay8910_run`) with MAME's.

```sh
export KIT=<the kit> TMPDIR=<a scratch folder>
AY_ROMS=<your junglek.zip> sh $KIT/lib/ay8910/proof/compare.sh junglek
AY_ROMS=<your popeye.zip> sh $KIT/lib/ay8910/proof/compare.sh popeye
AY_ROMS=<your timeplt.zip> sh $KIT/lib/ay8910/proof/compare.sh timeplt
```

The ROMs are copied to `$TMPDIR` for MAME's rompath and never go in the
repo. MAME runs with `SDL_VIDEODRIVER=dummy -video none -videodriver
dummy -window -nomaximize -sound none -nothrottle -skip_gameinfo
-seconds_to_run 60`.

| Game | Chips | Samples each | Unlike MAME's | Runs of 31, worst |
|---|---|---|---|---|
| Jungle King | ay1: three outputs, normalized | 11,250,001 | 0 | 1.9e-8 of the sum |
| | ay2: one output, raw (its ports the DAC) | 11,250,001 | 0 | 5.3e-8 |
| | ay3: one output | 11,250,001 | 0 | 1.1e-8 |
| | ay4: one output | 11,250,001 | 0 | 3.2e-8 |
| Popeye | resistances, 2,000 ohm loads | 15,000,001 | 0 | 1.9e-7 |
| Time Pilot | two, three outputs each | 13,423,261 | 0 | 1.8e-8 |

With `AY_SMALL=1`, the single-output chips use the small table, and
Jungle King's ay2, ay3 and ay4 are again 0 unlike MAME's, 11,250,001
samples each.

Every sample is the same float as MAME's. A run's sum differs from the
sum of MAME's samples only by float rounding, since the run multiplies
where MAME adds. Jungle King's 3.6 million data writes include its DAC's,
which go to `port_w`. Popeye's watchdog resets the AY, which the replay
doesn't model. The streams matched, so none came in those 60 seconds.
None of the three games has a YM2149: the test checks it against MAME's
code instead.

And against the Time Pilot plugin's own code (`$TP_SRC` is
`parrot-plugin-timeplt/src`), on Time Pilot's writes from the run above:

```sh
cc -std=c11 -O2 -Wall -Wextra -Ilib -I$TP_SRC lib/ay8910/proof/tpaycmp.c $TP_SRC/tpay.c lib/ay8910/ay8910.c -o $TMPDIR/tpaycmp -lm
$TMPDIR/tpaycmp $TMPDIR/ay8910-proof/timeplt/ay.log ticks   # 13,426,980 ticks of six outputs: 0 unlike tpay's
$TMPDIR/tpaycmp $TMPDIR/ay8910-proof/timeplt/ay.log means   # 706,683 bins of 19: worst 3.6e-8 of MAME's 1.0
```

So a board on the lib makes what the Time Pilot plugin makes, tick for
tick.

`replay.c` and `tpaycmp.c` use `unsigned __int128` for MAME's times, so
they build with GCC and Clang on a computer, not with MSVC or for the
cart. `ay8910.c` builds anywhere.
