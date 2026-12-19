// license:BSD-3-Clause
// copyright-holders:Aaron Giles
//
// er2055.h -- the GI ER-2055, 64 bytes of EAROM (a board's high scores and
// settings: Dig Dug's, and Atari's Centipede, Millipede, Asteroids
// Deluxe and others), as MAME 0.288's er2055_device
// (src/devices/machine/er2055.cpp) works it: a byte is read on a falling
// clock in read mode, written (ANDed with what's there: erase first) or
// erased on a change of the control lines or a falling clock. Header only.
//
//   er2055_t e;
//   er2055_init(&e, NULL);                  // all 0xff (MAME's nvram_default), or a board's 64 bytes
//   er2055_set_address(&e, a); er2055_set_data(&e, d);     // the board's latches
//   er2055_set_control(&e, cs1, cs2, c1, c2); er2055_set_clk(&e, ck);
//   er2055_data(&e)                         // the data latch, for the CPU's read
//
// The 64 bytes are e.rom: a plugin keeps them on the card as MAME keeps
// its .nv file (references/porting.md, "High scores and settings").
//
// Ported from MAME 0.288 by the Parrot Cart contributors. MAME's license
// is BSD-3-Clause (LICENSE).
#ifndef ER2055_H
#define ER2055_H
#include <stdint.h>
#include <string.h>

enum { ER2055_CK = 0x01, ER2055_C1 = 0x02, ER2055_C2 = 0x04, ER2055_CS1 = 0x08, ER2055_CS2 = 0x10 };

typedef struct {
    uint8_t rom[64];                    // m_rom_data
    uint8_t control;                    // m_control_state
    uint8_t address, data;              // m_address, m_data
} er2055_t;

// device_start and nvram_default (or the bytes kept from before)
static inline void er2055_init(er2055_t *e, const uint8_t *kept) {
    if (kept) memcpy(e->rom, kept, sizeof e->rom);
    else memset(e->rom, 0xff, sizeof e->rom);
    e->control = 0;
    e->address = e->data = 0;
}

static inline uint8_t er2055_data(const er2055_t *e) { return e->data; }
static inline void er2055_set_address(er2055_t *e, uint8_t a) { e->address = a & 0x3f; }
static inline void er2055_set_data(er2055_t *e, uint8_t d) { e->data = d; }

// update_state: after a change of the clock, the control lines or the selects
static inline void er2055_update(er2055_t *e) {
    switch (e->control & (ER2055_C1 | ER2055_C2)) {
    case 0:                             // write: an AND, as a byte not erased first comes out wrong
        e->rom[e->address] &= e->data;
        break;
    case ER2055_C2:                     // erase
        e->rom[e->address] = 0xff;
        break;
    default:
        break;
    }
}

// the control lines, all at once and all active high (CS2 too), as MAME's set_control
static inline void er2055_set_control(er2055_t *e, int cs1, int cs2, int c1, int c2) {
    const uint8_t old = e->control;
    e->control = (uint8_t)((old & ER2055_CK) | (c1 ? ER2055_C1 : 0) | (c2 ? ER2055_C2 : 0) | (cs1 ? ER2055_CS1 : 0) |
                           (cs2 ? ER2055_CS2 : 0));
    if ((e->control & (ER2055_CS1 | ER2055_CS2)) != (ER2055_CS1 | ER2055_CS2) || e->control == old) return;
    er2055_update(e);
}

// CLK: a falling edge with the chip selected reads (in read mode) and updates
static inline void er2055_set_clk(er2055_t *e, int state) {
    const uint8_t old = e->control;
    if (state) e->control |= ER2055_CK;
    else e->control &= (uint8_t)~ER2055_CK;
    if ((e->control & (ER2055_CS1 | ER2055_CS2)) == (ER2055_CS1 | ER2055_CS2) && e->control != old && !state) {
        if (e->control & ER2055_C1) e->data = e->rom[e->address];   // read mode (C2 doesn't matter)
        er2055_update(e);
    }
}

#endif
