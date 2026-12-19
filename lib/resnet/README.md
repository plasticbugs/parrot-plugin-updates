# lib/resnet

A board's colours from its resistors, as MAME 0.288 works them out. Most
arcade boards make each colour channel from a few bits, each driving a
resistor into the monitor's input. MAME's drivers give the resistors to
`compute_resistor_weights()` and add up the weights of the bits that are
set with `combine_weights()`. This is that code in C
(`src/emu/video/resnet.cpp` and `resnet.h`), with the same names and
arguments, so a driver's palette code ports as it is.

| File | What |
|---|---|
| `resnet.h` | the API |
| `resnet.c` | the code |
| `test.c` | the smoke test, with MAME's numbers for four boards |
| `proof/` | the check against MAME (below) |
| `LICENSE` | BSD 3-Clause, MAME's |

Add `resnet.c` to the plugin's sources. `lib/` is on the include path.

```cmake
target_sources(mygame PRIVATE ${PARROTCART_DIR}/lib/resnet/resnet.c)
```

## Use

taitosj's `set_pens()` (Jungle King, Elevator Action) in C:

```c
#include "resnet/resnet.h"

static const int resistances[3] = {1000, 470, 270};
double rweights[3], gweights[3], bweights[3];
compute_resistor_weights(0, 255, -1.0,
        3, resistances, rweights, 0, 0,
        3, resistances, gweights, 0, 0,
        3, resistances, bweights, 0, 0);

// pen i, from the palette RAM's two bytes
int val = ram[(i << 1) | 1];
int r = combine_weights(rweights, (~val >> 6) & 1, (~val >> 7) & 1, ~ram[i << 1] & 1);
```

| Function | What (MAME's name) |
|---|---|
| `compute_resistor_weights(minval, maxval, scaler, ...)` | up to three networks, each a count, its resistors (least significant bit first), the weights to fill, a pull-down and a pull-up (0 for none). Each weight is the output with only that bit high. With `scaler` below 0, all are scaled so the network with the biggest total comes to `maxval`. Returns the scaler used. |
| `combine_weights(tab, b0, b1, ...)` | `tab[0] * b0 + tab[1] * b1 + ...`, added in MAME's order, then `(int)(sum + 0.5)`. Any number of values. It's a macro around `resnet_combine(tab, n, values)`, and needs C99 or later. |
| `compute_resistor_net_outputs(...)` | for open-collector PROM outputs: each network's output for every input value, `1 << count` of them, scaled from the lowest output of all the networks. |

Where MAME stops with an error (no network, more than 18 resistors in
one, `minval` not below `maxval`), these return 0 and write nothing.

MAME's newer form, `compute_res_net()` and `compute_res_net_all()` with a
`res_net_info` (amplifiers, monitor types), isn't here. Popeye's palette
uses it.

## On the cart

It's double arithmetic, and the M33's FPU does only single precision.
Work out the weights once when the plugin starts, then make each
channel's levels into a table of ints (8 for three bits, 16 for four).
A pen is then three table reads. MAME calls `set_pens()` every frame; a plugin only
needs to remake the pens when the palette RAM changes.

## How it was checked

`proof/prove.sh` has two checks.

`prove.sh nets` builds MAME's own `resnet.cpp` from `MAME_SRC` (the
folder `tools/mame-src.sh` makes), with `proof/stub/emu.h` standing in
for the rest of MAME, and runs it next to `resnet.c` (`proof/cmpnet.c`).
The scaler, every weight and every output are compared as doubles, bit
for bit, and `combine_weights()` for every pattern of bits. The boards
are taitosj (1000, 470, 270), namcos86 (2200, 1000, 470, 220), and
Galaga and its stars (a pull-down), then 20,000 random networks of 0 to
8 resistors (18 now and then), with pull-ups, pull-downs, other ranges
and a given scaler. All 40,000 calls were the same. On the boards, the
nearest sum + 0.5 was 0.079 from a whole number, so arithmetic that
differs from MAME's by less than that still gives the same levels.

`prove.sh palette` runs Jungle King (`junglek.zip`, from `ROMS`) in MAME,
headless, for 400 seconds. `proof/paltap.lua` prints the palette RAM and
MAME's 64 pens every 30 frames, and `proof/cmppal.c` makes the pens from
the RAM with this code. 789 pictures, 5 palettes, all 8 levels of each
channel: every pen the same.

Jungle King's own palette code (its `src/jkvid.c`) gives the same
weights, bit for bit, and the same 8 levels.

No namcos86 ROMs were used. Its numbers come from MAME's own
`resnet.cpp` only.
