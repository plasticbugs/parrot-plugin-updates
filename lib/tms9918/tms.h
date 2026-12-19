// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// tms.h -- an emulated machine's TMS9918A, as the machine's program sees it.
// For a machine built on the console's video chip: an MSX1, a
// ColecoVision (with or without the Super Game Module), an SG-1000.
//
// It doesn't draw. The console has the same chip, so the picture is made
// there: mirror.h copies this chip's video RAM and registers to it. What
// this side has to get right is what the program can see: the two ports,
// the address and read-ahead, the registers, and the status byte (vertical
// blank, the fifth sprite on a line, and two sprites touching), which the
// console's chip can't report back to the cart.
//
// The board wires it up (README.md has the ColecoVision's and the MSX's):
//
//   OUT data port  tms_write_data      IN data port    tms_read_data
//   OUT ctrl port  tms_write_ctrl      IN ctrl port    tms_read_status
//   each frame     tms_vblank, then the CPU's INT (MSX, SG-1000) or NMI
//                  (ColecoVision) follows tms_irq()
//
// The status is worked out as MAME 0.288's tms9928a.cpp does it: a picture
// line at a time, as the chip draws them. At each of the 192 lines the
// chip looks through the sprite table and stops at the end mark (Y 208),
// at the line's fifth sprite, or after all 32. Where it stopped is the
// line's number (t->fifth). While 5S is clear, the line puts its number
// in bits 0-4, and a fifth sprite on it sets 5S, but only while F is
// clear. Two of the line's first four sprites with a pixel at the same
// place on the screen set C, whatever their colours. A status read
// returns the status and leaves the last line's number in bits 0-4, with
// F, 5S and C clear. In text mode a line's number is 31 and the status
// stays as it is. With the screen off the lines go by and nothing changes.
//
// When the lines are worked out is up to the board. With t->beam set
// (below), they are worked out as the beam passes them: before a status
// read, and before a write that changes what the lines after it see (the
// sprite table, the sprite patterns, R1, R5, R6). So a program that reads
// the status mid-picture, or moves its sprites mid-picture, sees what it
// would on the machine. Without beam, tms_vblank() works out the whole
// frame's lines at once, from the sprite table as it is then.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TMS_LINE_T 228          // a line in Z80 cycles at 3,579,545 Hz (342 of the chip's pixels at 5,369,318 Hz)

typedef struct {
    uint8_t vram[0x4000];
    uint8_t reg[8];
    uint8_t status;             // F (bit 7), 5S (6), C (5), the fifth sprite's number (0-4)
    uint8_t latch;              // the first byte of a control port pair
    bool second;                // the next control byte is the second of a pair
    uint16_t addr;
    uint8_t ahead;              // the read-ahead buffer
    uint32_t dirty[8];          // 64-byte blocks of video RAM written since tms_take_dirty()
    uint32_t reg_writes;        // register writes so far
    bool blanked;               // R1 written with the screen off (mirror.c clears it)
    // the sprites, a line at a time (above)
    int (*beam)(void *ctx);     // the picture lines the chip has drawn this frame, 0 to 192 (NULL: all of them at tms_vblank)
    void *beam_ctx;             // what beam is given
    uint8_t fifth;              // where the last line's look through the sprite table stopped (MAME's m_FifthSprite)
    uint8_t line;               // the next picture line to work out this frame (192: all done)
    bool spr_stale;             // with beam: the sprite table, R1 or R5 changed since the lines' sprites were found
    uint8_t spr_end;            // the end mark's place in the table, or 31
    uint8_t spr_cnt[192];       // the sprites on each line, 5 at most
    uint8_t spr_on[192][4];     // the first four on each
    uint8_t spr_five[192];      // the fifth on each, or 0xFF
} tms_t;

// power on: everything 0 but the fifth sprite's number (31), and all of
// video RAM marked for the mirror. beam is NULL: set it after this.
void tms_reset(tms_t *t);

void tms_write_data(tms_t *t, uint8_t v);
uint8_t tms_read_data(tms_t *t);
void tms_write_ctrl(tms_t *t, uint8_t v);
uint8_t tms_read_status(tms_t *t);

// the INT line: F set and interrupts on (R1 bit 5). Look at it again after
// tms_vblank, tms_write_ctrl (R1 may have changed) and tms_read_status (F
// cleared). On a ColecoVision it is the Z80's NMI, which fires on its rise.
static inline bool tms_irq(const tms_t *t) { return (t->status & 0x80) && (t->reg[1] & 0x20); }

// The end of the picture: the frame's lines not yet worked out are worked
// out (from the sprite table as it is now), then F is set, as the chip
// sets it at the start of line 193, and the next frame's lines start from
// line 0. With beam set, call it at the cycle F comes, and move the
// board's time for the next F on before the CPU runs again.
void tms_vblank(tms_t *t);

// The picture lines before line n (0 to 192) worked out now, those not
// done yet this frame. The ports call it through beam; a board without
// beam can call it itself.
void tms_lines(tms_t *t, int n);

// For a board's beam function: the picture lines the chip has drawn by
// cycle now, when this frame's F comes at cycle f_at. The chip looks at
// line y's sprites at f_at - (193 - y) * TMS_LINE_T: MAME times both at
// the line's 37th pixel. A ColecoVision, an MSX and an SG-1000 all run
// the Z80 at 2/3 of the chip's pixel clock.
//
//   static uint64_t next_f;                     // the cycle this frame's F comes at
//   static int beam(void *ctx) { (void)ctx; return tms_lines_by(z80_total(0), next_f); }
//   tms_reset(&vdp);
//   vdp.beam = beam;
static inline int tms_lines_by(uint64_t now, uint64_t f_at) {
    const int64_t d = (int64_t)now - ((int64_t)f_at - 193 * TMS_LINE_T);
    if (d < 0) return 0;
    if (d >= 191 * TMS_LINE_T) return 192;
    return (int)((uint32_t)d / TMS_LINE_T) + 1;
}

// the blocks written since the last call, ORed into out[8]
void tms_take_dirty(tms_t *t, uint32_t out[8]);
