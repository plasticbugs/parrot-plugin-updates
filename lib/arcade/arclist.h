// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// arclist.h -- frame lists for the SDK's frame kernel (gbkernel.asm), with
// each list's cost counted as it's built, by the costs in the kernel's
// header. Part of lib/arcade (README.md there).
//
// A list the console waits for the vertical blank for (a "plain" list)
// starts ARC_START_T after the NMI and must end by ARC_LIST_LIMIT, its
// blank part by ARC_VB_LIMIT. A list with samples runs back to back with
// the next (porting.md, "Lists back to back"): its blank part is empty,
// it holds ARC_PCM_N samples, and its commands come to ARC_PCM_LIST_T by
// the header's costs, so the console plays ARC_PCM_N samples every
// ARC_PCM_PERIOD_T cycles. That's long enough in MAME too, where a sound
// byte runs a cycle faster: ARC_PCM_LIST_T - (sound bytes) + the kernel's
// ARC_KERNEL_T is over a frame for up to ARC_PCM_BYTES_MAX sound bytes.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---- the kernel's costs, in Z80 cycles (gbkernel.asm's header) -----------------------
#define ARC_FRAME_T      (262 * 228)    // a TV frame, 59,736
#define ARC_VBLANK_T     (70 * 228)     // its vertical blank, 15,960
#define ARC_RUN_T        106            // a video RAM run's command
#define ARC_BYTE_VB_T    23             // a byte of it, in the blank part
#define ARC_BYTE_T       31             // a byte of it, after the blank
#define ARC_PSG_T        75             // a sound command
#define ARC_PSG_BYTE_T   52             // a byte of it (the chip's wait counted)
#define ARC_REG_T        114            // a VDP register, in the blank part
#define ARC_END_VB_T     54             // the blank part's end
#define ARC_END_T        52             // the list's end
#ifdef CVF_CTRL2                        // (parrotcart_frames(... CONTROLLER2))
#define ARC_START_T      660            // from the NMI to the first command
#define ARC_KERNEL_T     638            // MAME: from a list's end to the next's first command, back to back, with the NMI
#else
#define ARC_START_T      480
#define ARC_KERNEL_T     459            // 354 and the NMI's 105
#endif
#define ARC_VB_LIMIT     (ARC_VBLANK_T - 600)   // a plain list's blank part ends by this
#define ARC_LIST_LIMIT   (ARC_FRAME_T - 1200)   // and the list by this (the models' limits)
#define ARC_CONSOLE_HZ   3579545u       // the console's Z80

// ---- lists with samples, back to back ------------------------------------------------
#define ARC_PCM_N        100            // samples a list
#define ARC_PCM_LIST_T   59900          // a list's commands, by the header's costs
#define ARC_PCM_PERIOD_T (ARC_PCM_LIST_T + ARC_KERNEL_T)   // the console's sample clock: ARC_PCM_N in this
#define ARC_PCM_BYTES_MAX 520           // sound bytes a list may have and still be over a frame in MAME
// the samples' rate, << 8 (about 5,930 a second)
#define ARC_PCM_RATE_Q8  ((uint32_t)((uint64_t)ARC_PCM_N * ARC_CONSOLE_HZ * 256u / ARC_PCM_PERIOD_T))
// a board's cycles in a list's time, << 16, for a board clocked at clock_hz
#define ARC_CYCLES_Q16(clock_hz) ((uint64_t)ARC_PCM_PERIOD_T * (uint64_t)(clock_hz) * 65536u / ARC_CONSOLE_HZ)
// (MAME, with up to ARC_PCM_BYTES_MAX sound bytes: still over a frame, with 60 cycles to spare
// for the runs' rounding)
_Static_assert(ARC_PCM_LIST_T - 40 - ARC_PCM_BYTES_MAX + ARC_KERNEL_T >= ARC_FRAME_T + 60, "ARC_PCM_LIST_T");

// ---- a list being built --------------------------------------------------------------
typedef struct {
    uint8_t *b;                         // the list's bytes (CVF_LIST_MAX of room)
    size_t n;                           // so far
    uint32_t t;                         // its cost so far, from the NMI (plain) or its first command (back to back)
    uint16_t psg;                       // sound bytes so far
    bool vblank;                        // still in the blank part
} arc_list_t;

// a plain list: the console starts it ARC_START_T after the NMI
void arc_list_plain(arc_list_t *l, uint8_t *buf);
// a back-to-back list: counted from its first command, its blank part ended
void arc_list_b2b(arc_list_t *l, uint8_t *buf);

// a video RAM run of n bytes (1-255) at vram: returns where to put them
uint8_t *arc_list_run(arc_list_t *l, uint16_t vram, int n);
// the same, with the bytes
void arc_list_run_bytes(arc_list_t *l, uint16_t vram, const uint8_t *d, int n);
// n sound bytes (1-255)
void arc_list_psg(arc_list_t *l, const uint8_t *d, int n);
// a VDP register, in the blank part only
void arc_list_reg(arc_list_t *l, uint8_t reg, uint8_t v);
// the blank part's end (once; nothing if it's ended already)
void arc_list_end_blank(arc_list_t *l);
// the list's end; returns its length in bytes
size_t arc_list_end(arc_list_t *l);
// the bytes a run can have before a plain list's limits (0-255)
int arc_list_room(const arc_list_t *l);

// ---- a list with samples, for a picture of the plugin's own ----------------------------
// The sound's bytes for one list: each sample's writes, in order, and the
// rest of the chip's bytes, spread over the first samples (whole register
// writes: a byte with bit 7 set and the bytes after it without). arcdac.h
// makes them.
typedef struct {
    uint8_t s[ARC_PCM_N][3];            // each sample's writes
    uint8_t ns;                         // bytes a sample (2 or 3)
    uint8_t more[16];                   // the rest of the chip's
    uint8_t nmore;
} arc_pcm_t;
// fill the time until `until` (l->t <= until after; the closer the better)
// with video RAM runs, in the second part (ARC_BYTE_T a byte)
typedef void (*arc_fill_fn)(void *ctx, arc_list_t *l, uint32_t until);
// A whole back-to-back list into buf: the samples evenly spaced, the time
// between them filled by fill (the last sample's bytes repeated, up to two,
// so the runs come out to the cycle). Returns its length. arcscreen.h's
// arc_screen_pcm_list is this with the picture's runs as the fill.
size_t arc_pcm_list(uint8_t *buf, const arc_pcm_t *p, arc_fill_fn fill, void *ctx);
// When sample k (0 to ARC_PCM_N - 1) of a back-to-back list starts, in its
// count: evenly spaced but for the gap around the kernel, between lists
static inline uint32_t arc_pcm_at(int k) {
    // the first after the blank part's end; the last leaves room for its bytes and the end
    const uint32_t first = ARC_END_VB_T, step = ((ARC_PCM_LIST_T - first - ARC_PSG_T - 3 * ARC_PSG_BYTE_T - ARC_END_T) << 8) / (ARC_PCM_N - 1);
    return first + (((uint32_t)k * step) >> 8);
}
// the sound bytes the next sample k has: its own, and as many of p->more as
// go with it (into b: up to 8); *taken: how far into p->more
int arc_pcm_bytes(const arc_pcm_t *p, int k, uint8_t *b, int *taken);
// how many of the sample's last byte to repeat (0-2) so that `avail`
// cycles, less `runs` run commands, are filled the closest by whole bytes
int arc_pcm_align(int avail, int runs, int need);
