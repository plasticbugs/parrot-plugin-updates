# lib/pokey: Atari's POKEY

MAME 0.288's POKEY (C012294) in C: the four channels with their clocks,
16-bit joins, high-pass filters and polynomial noise, two-tone, the
timers' IRQs, the pots and ALLPOT, the keyboard scan, the serial port,
RANDOM, and the output through an RC low-pass (MAME's `RC_LOWPASS`, as
Asteroids Deluxe, Major Havoc and Star Wars have it). It makes MAME's
samples, one a clock, bit for bit, and runs the clocks where nothing
happens at once, so the cart can afford it.

## Where it came from

MAME's `src/devices/sound/pokey.cpp` and `pokey.h` (copyright-holders
Brad Oliver, Eric Smith, Juergen Buchmueller; BSD-3-Clause), step for
step: `step()` is MAME's `step_one_clock`, `pokey_write_now()` its
`write_internal`, `pokey_read()` its `read`. The changes:

- MAME keeps the 17-bit polynomial as a table of 131,071 values (512
  KB). This keeps the register and steps it, and jumps it ahead with
  5.4 KB of tables.
- The fast way: `pokey_run()` works out how many clocks from now change
  nothing but the free-running counts (the polynomials, the prescalers,
  the counters short of a wrap, the pot and keyboard counts) and runs
  them at once. A silent channel (volume 0, on the 64 or 15 kHz clock,
  joined to none, no timer IRQ, no filter, two-tone or serial clock hung
  on it) is no event either: its wraps are worked out in bulk, with its
  output bit as stepping would leave it. Asteroids Deluxe leaves its four
  channels at AUDF 0 when they're quiet, a wrap every 28 clocks, so this
  takes most of its POKEY's events away. `p->exact` steps every clock.
- The output goes to the board's `out` callback when it changes, with
  the clock it changes on, instead of into a stream.

## Using it

MAME runs a POKEY as a device of its own on the scheduler, a clock at a
time, and so does a board on lib/sched:

```c
#include "pokey/pokey.h"

static pokey_t pk;

#define SCHED_RUN(d, n)   ((d) == 0 ? m6502_run(&cpu, (n)) : pokey_run(&pk, (n)))
#define SCHED_ABORT(d)    ((d) == 0 ? m6502_abort(&cpu) : pokey_abort(&pk))
#define SCHED_DONE(d)     ((d) == 0 ? m6502_done(&cpu) : pokey_done(&pk))
#include "sched/sched.c"

static void pokey_sync_cb(int param) { pokey_synced(&pk, param >> 16, param & 0xffff); }
static void pokey_sync(pokey_t *p, int what, int param) { sched_synchronize(pokey_sync_cb, (what << 16) | (param & 0xffff)); }

sched_cpu(1, 1512000, 1, 1);              // the POKEY's clock, after the CPU (MAME's device order)
pokey_init(&pk);
pk.sync = pokey_sync;                     // MAME's synchronize
pk.allpot_r = read_dsw2;                  // the callbacks the driver connects
pk.out = sound_changed;                   // the output is about to change: p->clocks is now
pokey_reset(&pk);
```

The CPU's reads and writes go through `pokey_read()` and
`pokey_write()`. A write synchronizes, as MAME's does, and acts when the
POKEY gets there. A read answers at once, from where the POKEY has got
to, so RANDOM depends on where the timeslices fall, as in MAME. A game
that reads RANDOM only matches MAME if the board has every timer that
ends a timeslice in MAME. Without a scheduler (`pk.sync` NULL), writes
act at once.

## The sound

`out(p, raw)` gets the four volumes as they will sound, a nibble each,
at the clock they change. MAME's RC output is `pokey_rc_t`: `pokey_rc_set()`
at each change, then `pokey_rc_sample()` a clock (MAME's own doubles), or
`pokey_rc_mean(rc, n)` for n clocks at once in closed form.

### Through the DAC

lib/arcade's DAC plays 100 samples a list, about 5,930.6 a second. Each
of the cart's samples is the mean of the POKEY's output over its clocks,
about 255 at 1.512 MHz. `pokey_rcf_t` is the same filter in floats, for
the M33 (it has no double FPU): `pokey_rcf_set()` at each `out`, and
`pokey_rcf_mean(rc, n)` for the clocks since. The mean is within a few
parts in a million of the double one. `lib/m6502/proof/astdelux.c`'s
`cart_pokey_to()` is the whole of it:

```c
static void sound_changed(pokey_t *p, uint32_t raw) {
    cart_pokey_to(p->clocks);             // the samples so far, at the old raw
    pokey_rcf_set(&rcf, raw);
}
```

Take the POKEY's resting level off: with every volume 0 the RC output
sits near the top (0.98 in Asteroids Deluxe), and the DAC rests at 0.
It is `v0` after `pokey_rcf_set()` with a raw of 0, on a copy. Add any
other sound (a discrete board's, lib/discrete) to the same samples
(MAME's mix is the two at gain 1), scale to int16 for about -22 dBFS
(`references/porting.md`, "How loud") and give them to
`arc_dac_samples()`.

Compare with MAME with `tools/samplecmp.py`. MAME's `-wavwrite` (it
records with `-sound none`) has MAME's resampler in it, and its clipping:
with the POKEY resting near the top, MAME's mix goes over full scale
whenever the game is loud. `astdelux -mix` writes MAME's two streams
(each checked sample for sample) mixed and unclipped, at 48 kHz, which
is the closer reference:

```sh
python3 tools/samplecmp.py mix.f32@48000 cart.s16
```

### Through the PSG

A plugin that keeps the DAC for something else (speech, a sample
player) can play the POKEY's channels as the SN76489's tones.
`pokey_voices(p, clock, v)` gives each channel's kind (silent, a tone,
noise, or a volume-only level), its pitch and its volume:

- a pure tone (AUDC `$A0`) is a square at `clock / divider / (AUDF + 1) / 2`;
  a joined pair counts `AUDF2 << 8 | AUDF1`, plus 7 at 1.79 MHz
- a tone through poly5 (`$20`) repeats every 31 borrows, and poly4 alone
  (`$C0`) every 15
- the 17-bit and 9-bit noise has no pitch: give it the PSG's noise at the
  nearest of its 6,991, 3,496 and 1,748 Hz (at 3.58 MHz)
- POKEY volumes are linear and the SN76489's attenuator is 2 dB a step:
  `{15, 12, 9, 7, 6, 5, 4, 3, 3, 2, 2, 1, 1, 1, 0, 0}` takes one to the other

A pitch at 1.512 MHz is a PSG period of the same count at 3,579,545 / 32,
so the divider counts carry over. The PSG has three tones and one noise,
so keep the loudest, and let a voice already playing keep its channel.
The Star Wars plugin (parrot-plugin-starwars, `swcv.c`) does this for
four POKEYs. A volume-only channel is a 4-bit DAC: it needs the DAC.

## What it costs on the cart

9.1 KB of Thumb code at `-O2` (11.7 KB at `-O3`), and 6.6 KB of
tables in RAM, made at the first `pokey_init()`. Asteroids Deluxe's
POKEY costs 1.7 ms of each 16.77 ms list at 150 MHz on average while
the game plays, and about 0.6 ms more for `bulk_mask()` and the
samples' RC means (`lib/m6502/proof/bench.c`). Most of it is an event for each
borrow of a channel that sounds.

## How it was proven

The smoke test runs two POKEYs side by side, one stepping every clock
and one the fast way, through 400 runs of random register writes (half
of them to silent, fast channels), and checks that their state and
every event (each synchronize, output change, IRQ and keyboard read)
are the same at every step. It checks the 17-bit polynomial against
MAME's table, the jump ahead, both RC filters, and a tone through
`pokey_voices`:

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers \
    -I lib -o /tmp/pokey-test lib/pokey/test.c -lm && /tmp/pokey-test
```

Against MAME, the Asteroids Deluxe board (`lib/m6502/proof`, its README
"How it was proven") compares the POKEY's own stream, hooked in MAME by
`sound.lua` before any mixing, with `pokey_rc_sample()` a clock: over
6,000 frames, 147,450,241 samples (97.5 s at 1.512 MHz), every one the
same float, with the fast way on and the game's wait loops skipped. The
cart's samples from it (`pokey_rcf_t`'s means, with the discrete sound)
have a correlation of 0.9988 with MAME's two streams mixed, and 0.9940
with MAME's `-wavwrite`.
