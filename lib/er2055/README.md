# lib/er2055: the GI ER-2055 EAROM

64 bytes that keep a board's high scores and settings with the power
off: Dig Dug's, and Atari's Centipede, Millipede, Asteroids Deluxe and
others. `er2055.h` is MAME 0.288's `er2055_device`
(`src/devices/machine/er2055.cpp`, Aaron Giles, BSD-3-Clause) in C, header
only.

The chip has a data latch, an address latch, two mode lines (C1, C2),
two chip selects and a clock. As MAME runs it:

- read mode (C1 set): the clock's falling edge loads the address's byte
  into the data latch, which the CPU then reads;
- write mode (C1 and C2 clear): a change of the control lines, or the
  clock's falling edge, ANDs the data latch into the byte (so a byte not
  erased first comes out wrong, as on the chip);
- erase mode (C2 set): the same, setting the byte to 0xff.

## Using it

```c
#include "er2055/er2055.h"

static er2055_t earom;
er2055_init(&earom, NULL);              // all 0xff, as MAME with no file; or the 64 bytes kept

// Dig Dug's (digdug_state): b800-b83f, b840
uint8_t earom_read(void) { return er2055_data(&earom); }
void earom_write(uint16_t a, uint8_t d) { er2055_set_address(&earom, a & 0x3f); er2055_set_data(&earom, d); }
void earom_control_w(uint8_t d) {       // CK = DB0, C1 = /DB1, C2 = DB2, CS1 = DB3, /CS2 = GND
    er2055_set_control(&earom, d >> 3 & 1, 1, !(d >> 1 & 1), d >> 2 & 1);
    er2055_set_clk(&earom, d & 1);
}
```

Call the board's control write once at power on if MAME's
`machine_start` does (Dig Dug's calls `earom_control_w(0)`).
`set_control` takes all four lines at once, as the chip reacts to their
combination, and every line is active high here (pass CS2 as the board
wires it).

The bytes are `earom.rom`. MAME keeps them as `nvram/<set>/earom`, the 64
bytes as they are. Keep the same file in the plugin's `HOME`
(`references/porting.md`, "High scores and settings"), so a user can
copy theirs across. Write it when `earom.rom` has changed and the game
is at its high-score table.

## The smoke test

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Ilib lib/er2055/test.c -o /tmp/er2055test && /tmp/er2055test
```

Through Dig Dug's control port: a write over a byte not erased (an AND),
an erase then a write, a read on the clock's falling edge only, nothing
with the chip not selected or the same lines set again, the 6-bit
address, and bytes kept from before. `lib/test.sh` runs it.

## How it was proven

`lib/namco/proof/prove.sh` runs Dig Dug's board on it against MAME 0.288
for 10800 frames of play (`lib/namco/README.md`). Starting from 0xff
bytes, as with no file, Dig Dug erases and fills the EAROM byte by byte
in its first 10 seconds. The 64 bytes, the control lines, the address
and the data latch match MAME's `m_rom_data`, `m_control_state`,
`m_address` and `m_data` in every frame.
