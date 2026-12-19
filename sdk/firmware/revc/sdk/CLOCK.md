# The clock

Plugins run at 150 MHz unless they ask for 200:

```cmake
cvcart_plugin(myplugin ID ... CLOCK 200)
```

Nothing else changes in the plugin. Without `CLOCK`, or with `CLOCK 150`,
a plugin builds the same to the byte as before. 200 MHz gives core 0 a
third more time a frame: an emulator that took 20 ms a TV frame takes
about 15.

The RP2350's datasheet rates it for 150 MHz, so 200 is an overclock.
The cart's Game Boy benchmark ran this board at 200 MHz with its PSRAM
checked.
Try a plugin at 200 on the console before you ship it that way, and keep
a 150 MHz build to compare.

## What CLOCK 200 does

`cvclock.c` runs before `main()`, just after the pico-sdk sets its clocks,
so core 1 isn't serving the bus yet:

1. It raises the flash's SCK divider first, so the flash never runs faster
   than at 150 MHz. The datasheet asks for this order: divider up, a read
   through the window, then the clock.
2. It sets the system PLL to 200 MHz (1200 MHz / 6).
3. It sets clk_peri and clk_hstx to clk_sys / 2, 100 MHz. Both are rated
   for 150 MHz at most. The card's SPI then gets its 25 MHz exactly.

It leaves the voltage alone (see below). Then `cvclock.h` builds the bus
loops for 200 MHz, `cvpsram.c` and `cvxip.c` pick their speeds for it, and
everything else already works from the timer or from `clock_get_hz()`.

Going back to the menu is always a watchdog reboot (`cvk_task`,
`cvf_task`, `cvf_menu_now`, the hardware watchdog). It resets the clocks
and the PLLs, so the menu comes up at 150 MHz. The menu doesn't need a
new build.

## What depends on the clock

Everything in the SDK that counts cycles or samples, or runs from
clk_sys:

| Part | At 150 MHz | At 200 MHz |
|---|---|---|
| `cvfserve.S`, the two-sample loop (frame plugins) | waits counted in cycles: the two samples of a read 11 apart (73 ns), a select confirmed by 3 samples 8 apart (53 ns) from 14 after the byte, the header by 5 samples 4 apart from 11 after | the same waits padded with nops (`PAD`) to last at least as long: 15, 11 and 19, 6 and 15 cycles. A turn is 30 cycles (150 ns) instead of 26 (173 ns) |
| `cvframes.c`, the older one-sample loop | a select settles in 3 samples (32 at most), the header in 3, the handoff's trace in 2 | 4 (43), 4, 3 (`CVCLOCK_SCALE`), with nops before the header check's first sample (`CVCLOCK_PAD`) |
| `cvkernel.c`, the screen kernel's loop | the header in 3 samples, a report in 3, the trace in 2 | 4, 4, 3, with nops before the header's check |
| the power check (both kernels) | 256 samples of nCART low | 342 |
| PSRAM (`cvpsram.c`) | clk_sys / 2 = 75 MHz, from `clock_get_hz()` | 100 MHz. The APS6404L allows 109 MHz at 3.3 V while a burst stays in a 1K page, which PAGEBREAK_1024 makes sure of. Above 84 MHz it wants the falling-edge sample, which RXDELAY 2 is at clk_sys / 2. The Game Boy benchmark checked the PSRAM's contents at 200 MHz with these settings |
| flash, no_flash plugins | not read after the start | `cvclock.c` raises the divider by 4/3 anyway |
| flash, XIP plugins (`cvxip_fast`) | EBh at clk_sys / 2 = 75 MHz | clk_sys / 3 = 67 MHz. The W25Q128JV allows 133 MHz, but 100 MHz hasn't been tried on this board. The slot check stays |
| SD card (`cvsd.c`) | SPI0 from clk_peri = 150 MHz: 25 MHz | clk_peri = 100 MHz: 25 MHz |
| `cvdiag.c`'s hang check | SysTick reload from `clock_get_hz()` | the same (10 million, inside its 24 bits) |
| timer, watchdog, `sleep_ms` | clk_ref (the crystal) | unchanged |
| USB | clk_usb, from the USB PLL | unchanged |
| voltage | 1.10 V | unchanged |

A wait with two ways in is padded for the main loop's. The other way, a
read whose two samples differed, is then a little shorter than at 150 MHz
(110 ns instead of 120) but still longer than the main loop's 73.

`CVCLOCK_SCALE(n)` is n samples at 150 MHz turned into as many at the
plugin's clock as take as long, rounded up. A check in a C loop also has
the cycles from the sample that started it to its first one, which a count
doesn't scale. `CVCLOCK_PAD(c)` puts nops there to make those c cycles last
as long too. Without it the screen kernel's header check is 155 ns at 200
MHz instead of 180, and the simulators' slow bus gets a false RESET out of
it (below). The c in each is counted from the code the compiler makes at
150 MHz, so a change to one of those loops wants a look at its
disassembly and a run of `test/clock.sh`.

The select's check in `cvframes.c` has no pad. It has to end inside the
select's read, and padded, it ran past the end of one in the simulator and
lost a frame's select. Unpadded it takes 410 ns at 200 MHz, against 453 at
150, for address lines that settle in tens of ns.

Not covered, because they aren't SDK plugins: the menu and the plugins
in the cart's flash have their own loops. They stay at 150 MHz.

## The voltage

The core stays at the regulator's default 1.10 V.

- RP2350 datasheet: DVDD is 1.05 V to 1.16 V (recommended), 1.21 V
  absolute maximum. The regulator is within 3% of what it's set to.
- At 1.10 V that's 1.067 to 1.133 V, inside the range. At 1.15 V it can
  reach 1.185 V, over the recommended maximum. At 1.20 V it can reach
  1.236 V, over the absolute maximum.
- The pico-sdk raises the voltage to 1.15 V for 200 MHz only on the
  RP2040 (`SYS_CLK_VREG_VOLTAGE_MIN`). For the RP2350 it sets nothing.
- The Game Boy benchmark ran this board at 200 MHz on 1.10 V.
- A watchdog reboot doesn't reset the regulator (it's in POWMAN). If a
  plugin raised it, the menu would run on the raised voltage. Leaving it
  alone avoids that.

So 200 MHz is the ceiling the SDK offers. 250 MHz would need more than
1.10 V and the PSRAM at clk_sys / 3. The loops are ready for it (they're
simulated at 250 below), but the voltage isn't something to guess.

## How it was checked

`test/clock.sh` builds `test/busloop` (the smallest frame and screen
plugins) with the loops counted for 150, 200 and 250 MHz, and runs each in
the simulators at its clock: `cvframes_sim.py` for both frame loops
against the Game Boy kernel's bus cycles, `cvkernel_sim.py` for the screen
kernel's loop. Every byte must be right from set-up time, every select and
report taken once, and no RESET seen that isn't one. Both simulators take
`--mhz` and `--model`.

Each cell is a loop built for that clock and run at it: ok, then the
smallest margin in ns, opcode reads / data reads (how long before the Z80
takes the byte it was there). The buses are `cvserve_sim.py`'s models:
nominal is what the console's captures look like, early and slow are
harder guesses, disturbed is nominal with pins that read wrong for 30 ns
after a change (`--bounce --hit 0.05`).

| Loop | Bus | 150 MHz | 200 MHz | 250 MHz |
|---|---|---|---|---|
| `cvfserve.S` | nominal | ok 193 / 81 | ok 283 / 129 | ok 312 / 158 |
| | early | ok 355 / 201 | ok 395 / 240 | ok 416 / 262 |
| | slow | ok 214 / 54 | ok 248 / 94 | ok 270 / 116 |
| | disturbed | ok 141 / 1 | ok 189 / 50 | ok 222 / 60 |
| `cvframes.c` | nominal, 4 runs | ok 292 / 208 | ok 414 / 284 | ok 484 / 330 |
| | early | ok 144 / 124 | ok 299 / 175 | ok 373 / 219 |
| | slow, 3 runs | ok 194 / 2 | ok 242 / 88 | ok 294 / 118 |
| | disturbed | 136 wrong bytes | 9 wrong bytes | 3 wrong bytes |
| `cvkernel.c` | nominal | ok 462 / 307 | ok 513 / 359 | ok 544 / 390 |
| | early | ok 424 / 249 | ok 455 / 293 | ok 460 / 288 |
| | slow, 4 runs | ok 267 / 149 | ok 330 / 187 | ok 375 / 225 |
| | disturbed | 6 wrong bytes | 1 wrong byte | ok |

The two one-sample loops get bytes wrong on disturbed pins at any clock.
That's why `cvfserve.S` exists, and 200 MHz isn't worse for them.

The same loops with their counts for 150 MHz, run faster:

- `cvfserve.S` passes everything at 200 and 250 too, with more margin.
  Its waits get shorter, but each is still more than a disturbance.
- `cvframes.c` passes nominal, early and slow at 200 (the PC Engine build's
  case), and gets 7 bytes wrong on disturbed pins.
- `cvkernel.c` takes an all-zero address on the slow bus for a header
  read, and so a false RESET, at 200 (1 run in 4) and 250 (4 in 4). With
  its counts scaled but no `CVCLOCK_PAD`, still 1 in 4 at both. Padded, none.

## Still to find out on the console

- Whether a given console and cart are happy at 200 MHz. Build the
  plugin both ways and try them side by side. `cvf_bus_counts()` (with
  `cvframes_serve2()`) in the note shows whether the bus loop refuses
  more addresses at 200.
- Why the PC Engine build crashed at 200 MHz. It set the clock itself, with
  the older loop and its counts for 150, and in the simulators that loop
  doesn't fail at 200. What they show for the screen kernel is one way it
  could: the older loop's header check lasts 247 ns at 150 MHz and 185 ns
  at 200 with those counts. The console does put an all-zero address on
  the bus on its way to a refresh, and if that
  ever lasts between 185 and 247 ns the build takes it for RESET and
  reboots into the menu under a running game. How long it lasts hasn't
  been measured. `cvf_bus_counts()`'s last count is the times the
  two-sample loop saw $8000 and it didn't hold.
