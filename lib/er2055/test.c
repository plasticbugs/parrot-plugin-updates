// license:BSD-3-Clause
// copyright-holders:Aaron Giles
//
// lib/er2055/test.c -- a smoke test of er2055.h: Dig Dug's control port
// (CK = DB0, C1 = /DB1, C2 = DB2, CS1 = DB3, /CS2 grounded) erasing,
// writing and reading back bytes, as MAME's er2055_device does it.
//
//   cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Ilib lib/er2055/test.c -o /tmp/er2055test && /tmp/er2055test
#include <stdio.h>

#include "er2055/er2055.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static er2055_t e;
static void control_w(uint8_t d) {      // digdug_state::earom_control_w
    er2055_set_control(&e, (d >> 3) & 1, 1, !((d >> 1) & 1), (d >> 2) & 1);
    er2055_set_clk(&e, d & 1);
}
static void earom_w(uint8_t a, uint8_t d) {   // earom_write: the address and the data latch
    er2055_set_address(&e, a);
    er2055_set_data(&e, d);
}
// the modes, with CS1 (DB3) set: DB1 set is C1 clear
enum { WRITE = 0x08 | 0x02, ERASE = 0x08 | 0x04 | 0x02, READ = 0x08 };

int main(void) {
    er2055_init(&e, NULL);
    control_w(0);                       // machine_start
    for (int i = 0; i < 64; i++) CHECK(e.rom[i] == 0xff, "fresh byte %d: %02X", i, e.rom[i]);

    // a write without an erase is an AND with what's there
    earom_w(0x05, 0x3c);
    control_w(WRITE);
    CHECK(e.rom[5] == 0x3c, "write: %02X", e.rom[5]);
    earom_w(0x05, 0xf0);
    control_w(WRITE | 1);               // a clock pulse: rising, then falling writes again
    control_w(WRITE);
    CHECK(e.rom[5] == 0x30, "write over a byte not erased: %02X, want 30", e.rom[5]);

    // erase, then write
    control_w(ERASE);
    CHECK(e.rom[5] == 0xff, "erase: %02X", e.rom[5]);
    earom_w(0x05, 0xa5);
    control_w(WRITE);
    CHECK(e.rom[5] == 0xa5, "erased and written: %02X", e.rom[5]);

    // a read: on the clock's falling edge, in read mode
    earom_w(0x05, 0x00);
    control_w(READ);
    CHECK(er2055_data(&e) == 0x00, "no read before the clock: %02X", er2055_data(&e));
    control_w(READ | 1);
    CHECK(er2055_data(&e) == 0x00, "no read on the rising edge: %02X", er2055_data(&e));
    control_w(READ);
    CHECK(er2055_data(&e) == 0xa5, "read: %02X", er2055_data(&e));
    CHECK(e.rom[5] == 0xa5, "a read leaves the byte: %02X", e.rom[5]);

    // not selected: nothing happens
    earom_w(0x06, 0x00);
    control_w(WRITE & ~0x08);
    control_w((WRITE & ~0x08) | 1);
    control_w(WRITE & ~0x08);
    CHECK(e.rom[6] == 0xff, "a write with CS1 low: %02X", e.rom[6]);

    // the same control state again does nothing; the address is 6 bits
    control_w(ERASE);
    earom_w(0x47, 0x12);
    CHECK(e.address == 0x07, "address %02X, want 07", e.address);
    control_w(WRITE);
    CHECK(e.rom[7] == 0x12, "byte 7: %02X", e.rom[7]);
    earom_w(0x07, 0x00);
    control_w(WRITE);
    CHECK(e.rom[7] == 0x12, "the same state again wrote: %02X", e.rom[7]);

    // bytes kept from before
    uint8_t kept[64];
    for (int i = 0; i < 64; i++) kept[i] = (uint8_t)i;
    er2055_init(&e, kept);
    CHECK(e.rom[63] == 63 && e.control == 0, "kept bytes: %02X, control %02X", e.rom[63], e.control);

    if (fails) return 1;
    printf("lib/er2055: ok\n");
    return 0;
}
