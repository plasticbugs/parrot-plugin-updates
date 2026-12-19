// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// mirror.h -- an emulated machine's picture on the console: its TMS9918A's
// video RAM and registers (tms.h) copied to the console's TMS9918A,
// one frame kernel list a frame.
//
// The console's chip is the machine's chip, so nothing is drawn here: what
// the program wrote to its video RAM goes to the console's. A list has
// about 1,800 bytes of video RAM writes in it at most (gbkernel.asm's
// costs), and a program can write all 16K in a frame, so this keeps a copy
// of what the console holds, sends what differs, most visible first, and
// leaves the rest for the next frames:
//
//   1  the registers that changed (R1 always with the console's frame
//      interrupt on and 16K set), in the vertical blank
//   2  the sprite attributes, then the name table, while the vertical
//      blank lasts (so sprites and tiles move with the TV frame)
//   3  the pattern and colour tables and the sprite patterns the
//      registers point at, during the picture
//   4  everything else in video RAM, a little each frame
//   5  with what room is left, a slice of what the console should already
//      hold, and one register, sent again: a byte the console read wrong
//      off the cart's bus (so put in its video RAM wrong) is put right
//      within about half a second, where before it stayed until the
//      program itself wrote that byte again
//
// A table base register (R2-R6) that moves waits until the table where it
// points has arrived, a few frames at most. And when a program has had its
// screen off (as most do while they fill video RAM) and turns it back on
// before the console has caught up, the console's screen stays off until
// it has, at most MIRROR_HOLD_FRAMES frames.
//
// More than 4 sprites on a line. The console's chip draws 4 sprites on a
// line and leaves out the rest, as the machine's did, so a sprite past the
// fourth stays unseen for as long as the game keeps it there. With
// m->sprite_turns set, when the game keeps a sprite off a line, the lists
// send the sprite table in another order each frame, and the sprites left
// out take turns with the others: every sprite is seen, flickering.
//
// Kept off: the table in the game's own order leaves out a sprite with a
// colour (those of colour 0 take their place on a line but aren't missed:
// games park unused ones), the same one was left out the list before, and
// the game hasn't changed its table's order (2 or more sprites with a
// colour at other places) for MIRROR_TURN_CALM lists. A game that flickers
// its own sprites is left to do it.
//
// The order is the table's own, turned round to start at the first sprite
// with a colour left out the time before, and a sprite at the same place
// as the one before it (two sprites over each other for more colours)
// stays with that one. When none are kept out the table goes as it is.
// Only the console's copy changes: the machine's table, and the status the
// program reads (5S and the fifth sprite's number), are as on the machine.
// A game that hides sprites with the limit on purpose (blank sprites on a
// line to cover a border) shows them flickering, so let the player turn it
// off. README.md has the details.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tms.h"

#define MIRROR_LIST_MAX      4096   // bytes (CVF_LIST_MAX); a list never comes near it
#define MIRROR_HOLD_FRAMES   20     // the longest the console's screen stays off to catch up
#define MIRROR_REFRESH_BYTES 512    // video RAM sent again a frame at most: all 16K in 32 frames
#define MIRROR_START_T       480    // where the frame kernel starts a list (660 with CONTROLLER2)
#define MIRROR_TURN_CALM     60     // sprite turns wait this many lists after the program last changed its table's order

typedef struct {
    uint8_t vram[0x4000];       // the console's video RAM once the lists so far have run
    uint8_t reg[8];             // its registers likewise
    uint32_t pending[8];        // 64-byte blocks that may differ from the machine's
    uint32_t cursor;            // where the scan of the rest goes on from
    bool was_off;               // the machine's screen was off and the console hasn't caught up since
    uint8_t held;               // frames the console's screen has been kept off for that
    uint8_t reg_wait[8];        // frames a base register has waited for its table
    uint16_t refresh;           // where the next slice sent again starts
    uint8_t refresh_reg;        // the register sent again next
    uint16_t start_t;           // where a list starts, in Z80 cycles: MIRROR_START_T, or 660 with CONTROLLER2
    bool sprite_turns;          // more than 4 sprites on a line take turns (above); off after mirror_reset
    // the sprites taking turns
    uint8_t sat[128];           // the sprite table as the last list sent it, when sat_on
    bool sat_on;                // the last list sent sat at sat_base in place of the machine's table
    uint16_t sat_base;
    uint8_t turn_step;          // which turn the next list shows (0: the table's own order)
    // whether they take turns: the sprites with a colour the program's own
    // order left out the list before, its table then, and the lists since
    // it last changed its table's order
    uint8_t left_prev[32][4], nleft_prev;
    uint8_t sat_prev[32][4], nsat_prev;
    uint16_t calm;
    // for the note and the tests
    uint32_t bytes;             // video RAM bytes in the last list (not counting those sent again)
    uint32_t resent;            // video RAM bytes it sent again
    uint32_t cost;              // its cost in Z80 cycles
    uint32_t backlog;           // bytes that still differ after it
    uint32_t max_cost, max_backlog;
    uint32_t frames_behind;     // frames that ended with a backlog
    uint32_t turned;            // lists with the sprites in an order other than the machine's
} mirror_t;

// the console as the frame kernel leaves it after its start. A plugin built
// with parrotcart_frames(... CONTROLLER2) then sets m->start_t = 660.
void mirror_reset(mirror_t *m);

// The list for the console's next frame: the sound bytes (npsg of them, 0
// for none), then the registers and video RAM writes that bring the
// console nearer to t. Returns its length. Publish it with cvf_publish(),
// and offer the same list again until it is taken: the copy in m already
// counts it as run.
size_t mirror_frame(mirror_t *m, tms_t *t, const uint8_t *psg, int npsg, uint8_t list[MIRROR_LIST_MAX]);
