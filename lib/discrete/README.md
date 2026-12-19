# lib/discrete: MAME's discrete sound nodes

Some of MAME 0.288's discrete sound nodes in C: the ones a board's noise,
filters and square waves are made of. Each node is a struct with MAME's
reset and MAME's step, so a graph written out node by node, in the
graph's order, makes MAME's samples. It is one header, `discrete.h`.

| Node | MAME's |
|---|---|
| `disc_rc_t` | `DISCRETE_RCFILTER(NODE, IN, R, C)`, R and C fixed |
| `disc_f1_t` | `DISCRETE_FILTER1(NODE, ENAB, IN, FREQ, TYPE)` |
| `disc_f2_t` | `DISCRETE_FILTER2(NODE, ENAB, IN, FREQ, DAMP, TYPE)` |
| `disc_lfsr_t` | `DISCRETE_LFSR_NOISE(NODE, ENAB, RESET, CLK, AMPL, FEED, BIAS, LFSRTB)`, any `discrete_lfsr_desc` |
| `disc_sqw_t` | `DISCRETE_SQUAREWFIX(NODE, ENAB, FREQ, AMPL, DUTY, BIAS, PHASE)` |
| `disc_sh_t` | `DISCRETE_SAMPLHOLD(NODE, IN, CLOCK, CLKTYPE)` |

The math nodes are plain C, written as MAME computes them:
`DISCRETE_GAIN(N, IN, G)` is `IN * G + 0`, `DISCRETE_MULTIPLY(N, A, B)`
is `A * B + 0`, `DISCRETE_DIVIDE` is `A / B`, `DISCRETE_ADDER2` is
`A + B + 0 + 0`. Anything else in a graph (the 555s, op-amp filters,
DACs through resistors) a port writes from MAME's `disc_*.hxx` the same
way, and can add here.

## Where it came from

MAME's `src/devices/sound/disc_flt.hxx`, `disc_wav.hxx`, `disc_mth.hxx`,
`disc_inp.hxx` and `discrete.h` (copyright-holders K.Wilkins,
Couriersud, Derrick Renaud, Frank Palazzolo; BSD-3-Clause).

## Porting a graph

Asteroids Deluxe's thrust and explosions are `lib/m6502/proof/adsnd.h`,
MAME's `astdelux_discrete` (`src/mame/atari/asteroid_a.cpp`) node for
node. What to keep to match MAME:

- **The order.** MAME steps the nodes in the order the graph lists them,
  each reading the values its inputs have this sample. Inputs
  (`DISCRETE_INPUT_DATA`, `_LOGIC`) don't step: their value is set when
  the CPU writes. `DISCRETE_INPUT_PULSE` does: its step gives the value
  written, then goes back to its initial one.
- **The reset.** MAME resets the nodes in order, and a node it resets by
  stepping (the math nodes, `SQUAREWFIX`, `SAMPLHOLD`) reads its inputs'
  values at reset. `adsnd.h`'s `ad_snd_reset()` does each in turn.
- **The writes' times.** A write that changes an input first brings the
  stream up to now: the samples through `floor(t * rate)` are made with
  the old value (MAME's `update_to_current_time`, `sound_stream::update`).
  With lib/sched, the sample index is `sched_ticks(sched_now(), rate)`,
  in the write's handler. A write that changes nothing does nothing.
- **The rate.** The graph runs at the machine's sample rate, 48,000 Hz
  unless the driver gives the device a clock. Filters and RC constants
  are worked out for it at reset.
- **The output.** `DISCRETE_OUTPUT(NODE, GAIN)` puts
  `NODE * GAIN / 32768` in the stream, which MAME mixes with the board's
  other sound at the route's gain.

## On the cart

The M33 has no double FPU, so build the graph with `DISCRETE_FLOAT` and
the nodes keep their values and their time in floats. Run it at MAME's
rate if the cart can afford it, and make each of the cart's samples the
mean of the graph's samples in its time. `lib/m6502/proof/astdelux.c`'s
`cart_disc_to_now()` does this for Asteroids Deluxe, at 48 kHz.

A slower rate is cheaper, and the coefficients are worked out for it, so
the filters keep their frequencies, and a node that keeps time itself
(`LFSR_NOISE` with `DISC_CLK_IS_FREQ`, `SQUAREWFIX`) stays on pitch. One
clocked once a sample (`DISC_CLK_BY_COUNT`, a counter on the sample
clock) doesn't. But anything that samples noise comes out different. At
11.9 kHz, two samples for each of the DAC's, Asteroids Deluxe's
explosions are other explosions: its sample-and-hold catches other bits
of the LFSR, and the cart's samples' correlation with MAME's falls from
0.998 to 0.75. `references/porting.md` ("The sound board") has more on
running a circuit slower than MAME does.

Keep anything that changes only when the CPU writes out of the sample:
`adsnd.h` works out its two math nodes on the explosions' pitch at the
write, and `disc_sqw_step()` works out its times again only when its
frequency or duty changes. The values are the same as working them out
every sample, as MAME does.

## What it costs on the cart

Asteroids Deluxe's graph (an LFSR, two RC filters, a band-pass, a
low-pass, a square wave and a sample-and-hold) costs 1.1 ms of each
16.77 ms list at 150 MHz, in floats at 48 kHz: about 210 M33 cycles for
each of the 809 samples in a list's time (`lib/m6502/proof/bench.c`).
Before its divides came out of the sample it was 1.5 ms. In doubles it
would be several times that.

## How it was proven

The smoke test checks each node against what it should do: an RC's
step, the filters' gain at DC and at their frequency, the square wave's
rises and duty, the LFSR against the same register worked out bit by
bit, the sample-and-hold's edges. `lib/test.sh` runs it in doubles and
with `DISCRETE_FLOAT`:

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers \
    -I lib -o /tmp/discrete-test lib/discrete/test.c -lm && /tmp/discrete-test
```

Against MAME, the Asteroids Deluxe board (`lib/m6502/proof/prove.sh`)
hooks MAME's `:discrete` stream and compares `adsnd.h` at 48 kHz with
it, sample for sample: over 6,000 frames (97.5 s of play), all
4,680,961 samples are the same float. Then the cart's samples (the
POKEY and this graph in floats, `astdelux -pcm` built with
`DISCRETE_FLOAT`) against MAME's two streams mixed, through
`tools/samplecmp.py`: a correlation of 0.9988, the difference 26.3 dB
under MAME's.
