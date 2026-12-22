// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// Which blocks of a UF2 go to a Pico 2's bootloader. Only the firmware's
// own: RP2350 Arm Secure blocks (family 0xE48BFF59) that land below the last
// 4 KB of the Pico 2 W's 4 MB of flash, where Parrot Wi-Fi keeps the saved
// network. Anything else in the file is left out. That includes the
// absolute-family block the Pico SDK adds for erratum RP2350-E10: an A2
// chip's bootrom writes it at 0x10FFFF00, which on 4 MB of flash is
// 0x3FFF00, and it erases the saved network's sector on the way. E10 only
// matters to a Pico with a partition table, and Parrot Wi-Fi never writes
// one.
//
// The blocks sent must be a whole image on their own: numbered 0 to n-1,
// each saying n blocks, so the bootloader knows when it has them all.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define UF2_FLASH 0x10000000u           // where the flash starts in the RP2350's address map
#define UF2_KEEP  0x103FF000u           // the saved network's 4 KB: nothing from here on is sent

enum { UF2_SEND, UF2_SKIP, UF2_BAD };   // uf2_pick()

// One 512-byte block: UF2_SEND, UF2_SKIP (a UF2 block, not one to send) or
// UF2_BAD (not a UF2 block at all).
int uf2_pick(const uint8_t *b);

// The blocks to send, in the file's order: a whole image?
typedef struct {
    uint32_t n;                         // blocks
    uint32_t total;                     // what the first said its numBlocks were
    bool bad;                           // one out of order, or saying another total
} uf2_set_t;
void uf2_set_start(uf2_set_t *s);
void uf2_set_add(uf2_set_t *s, const uint8_t *b);       // a block uf2_pick() said to send
bool uf2_set_whole(const uf2_set_t *s);
