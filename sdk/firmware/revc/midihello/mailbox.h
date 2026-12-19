// mailbox.h -- what the cart and the kernel (midihello.asm) agree on. The
// kernel has the same addresses as EQUs; test/run.sh checks the two agree.
//
// Everything the kernel reads is in its own 8K, $8000-$9FFF, so the
// console's cartridge select stays /8000 (the quiet layout): the kernel's
// code from $8000, the mailbox at $8F00, the reports at $8F80, the list at
// $9000. (Before, the mailbox was at $FF00 and the lists at $A000 up, and
// each poll and list byte switched the select to /E000 or /A000 and back,
// which without the Super Game Module gives stray lines and glitches.)
//
// The cart writes, the Z80 reads (it is ROM to the console):
//   $8F00        SND_SEQ   changes whenever SND, NSEQ or NCTL does
//   $8F01-$8F0A  SND       10 PSG bytes: tone low, tone high, volume for
//                          channels 0-2, then the noise volume
//   $8F0B        NSEQ      changes when NCTL is to be written (that restarts
//                          the noise)
//   $8F0C        NCTL      the noise control byte
//   $8F10        LIST_SEQ  a new list is ready
//   $8F11        LIST_FULL nonzero: it is a whole screen (as against VRAM
//                          that vdp_init() describes), not changes
//   $9000-$9FFF  LIST      a VDP write list (vdp.h), when LIST_SEQ changes:
//                          4K at most, so a whole screen (about 12.6K) goes
//                          as several lists (cvscreen.h)
//
// The Z80 tells the cart things by reading $8F80-$8FFF, once a frame; the
// address is the message, and the cart's bus loop notes it:
//   $8F80 | seq   ACK      the last list it ran (LIST_SEQ & 31)
//   $8FA0 | seq   HELLO    it has started and run no list yet: VRAM is as
//                          vdp_init() says, and the screen must be sent whole.
//                          seq is the last list it took as done unrun: the
//                          LIST_SEQ it found at start, or a list of changes
//   $8FC0 | ...   the joystick, and $8FE0 | ... the keypad (pad.h)
//
// The cart writes the bytes first and the sequence numbers last. It writes
// a new list only once the Z80 has run the last one (ACK) or will never run
// it (HELLO with its seq), so the Z80 never reads a list being written
// (screen.c). Until the Z80 has run a list since its start it runs only a
// whole screen; a list of changes it takes as done without running it.
#pragma once

#define MB_BASE      0x8F00
#define MB_SND_SEQ   0x00
#define MB_SND       0x01
#define MB_SND_LEN   10
#define MB_NSEQ      0x0B
#define MB_NCTL      0x0C
#define MB_LIST_SEQ  0x10
#define MB_LIST_FULL 0x11
#define MB_SIZE      0x80       // $8F00-$8F7F

#define LIST_BASE    0x9000
#define LIST_SIZE    0x1000     // to $9FFF

#define REPORT_ACK   0x8F80
#define REPORT_HELLO 0x8FA0
#define REPORT_BASE  0x8F80     // the cart's bus loop watches $8F80-$8FFF:
                                // kind = A5 | A6 << 1 (REPORT_KIND_*)
enum { REPORT_KIND_ACK, REPORT_KIND_HELLO, REPORT_KIND_JOY, REPORT_KIND_KEY };
