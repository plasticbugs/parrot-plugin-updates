// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// ay2sn.h -- an emulated machine's sound on the console's SN76489, once a
// frame: an AY-3-8910 (an MSX's, a Super Game Module's), more square voices
// (an SCC's five, or the three tones of the machine's SN76489), and that
// SN76489's noise, turned into the bytes that bring the
// console's chip nearest to them.
//
//   tones   the AY's tone period is the SN's divider as it is (the AY runs
//           at half the clock and divides by 16, the SN by 32). Below the
//           SN's lowest note (a divider over 1023) it goes up an octave at
//           a time; 1024 itself is written as 0, as the chip takes it.
//   voices  the three loudest of the AY's tones and the extra voices get
//           the SN's three tones; a voice keeps its tone while it sounds.
//   noise   one noise for the AY's three, as loud as the loudest channel
//           that has it on. With the SN's third tone free its pitch is
//           exact (the noise clocked by that tone); if not, the nearest of
//           the SN's fixed rates. The machine's SN noise, if louder,
//           goes as it is, with its third tone too when it clocks it.
//   volume  the AY's 16 levels (about 3 dB apart) on the SN's 2 dB steps.
//   envelope worked out at each frame: slow ones step as they would, fast
//           repeating ones (a "buzz") count as their average. A buzz on a
//           channel with its tone off is the AY playing the envelope as a
//           wave: that becomes a tone at the envelope's pitch.
//
// The AY's clock must be half the console's 3,579,545 Hz, as an MSX's and
// a Super Game Module's are. Sample playback (a program writing a volume
// thousands of times a second) can't be followed at 60 writes a second and
// comes out as whatever the volume was at the frame's end.
//
//   static ay2sn_t snd;
//   ay2sn_reset(&snd);
//   // each frame, after the machine has run it:
//   ay2sn_in_t in = {ay_regs, ay_env_restarts, NULL, 0, NULL};
//   uint8_t psg[AY2SN_OUT_MAX];
//   int n = ay2sn_frame(&snd, &in, psg);   // the list's sound bytes (mirror_frame's psg)
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define AY2SN_EXTRA_MAX 8       // extra voices at most
#define AY2SN_OUT_MAX   16      // bytes a frame at most (11 in fact)

// a square voice beside the AY's
typedef struct {
    uint32_t n;                 // its period as the SN's divider (folded below 1024); under 4: left out
    uint8_t att;                // 0 loud .. 15 off
} ay2sn_voice_t;

// the noise of the machine's SN76489
typedef struct {
    uint8_t reg;                // the noise register: bit 2 white (1) or periodic (0), bits 0-1 the rate (3: tone 3's)
    uint8_t att;                // 0 loud .. 15 off
    uint16_t n;                 // with rate 3: the machine's tone 3 divider, which clocks it (1-1024)
} ay2sn_noise_t;

typedef struct {
    const uint8_t *ay;          // the AY's 16 registers as written (NULL: no AY)
    uint32_t env_restarts;      // writes to its register 13 so far: each restarts the envelope
    const ay2sn_voice_t *extra; // more voices (NULL: none)
    int nextra;                 // how many, up to AY2SN_EXTRA_MAX
    const ay2sn_noise_t *noise; // the machine's SN76489 noise (NULL: none)
} ay2sn_in_t;

typedef struct {
    // the SN76489 as the console will have it once the bytes so far have run
    uint16_t n[3];              // tone dividers, 1-1024 (0xFFFF: not known)
    uint8_t att[4];             // attenuations, tones then noise (15: off)
    uint8_t noise;              // the noise register (0xFF: not known)
    int8_t voice[3];            // what each tone plays: 0-2 the AY's, 3 + i extra[i], -1 nothing
    // the AY's envelope
    uint32_t env_restarts;      // in.env_restarts when it last started
    uint32_t env_t;             // AY clocks since it started (saturates)
    uint32_t frac;              // the clock's fraction, for 29829.5 a frame
    // true (ay2sn_reset's): every sounding tone and all four volumes each
    // frame, so a byte the console read wrong is put right a frame later;
    // false: only what changed, as the MSX plugin sends
    bool full;
} ay2sn_t;

void ay2sn_reset(ay2sn_t *s);

// The bytes for the console's SN76489 that bring it to the machine's sound
// now, into out. Returns how many. The noise register is written only when
// it changes, since a write restarts the noise.
int ay2sn_frame(ay2sn_t *s, const ay2sn_in_t *in, uint8_t out[AY2SN_OUT_MAX]);

// the AY's envelope level (0-15) t AY clocks after it started
int ay2sn_env_level(uint8_t shape, uint16_t period, uint32_t t);

// A Konami SCC's five voices as extra voices: scc is its registers as
// written ($9800-$988F: periods at $80, volumes at $8A, the enable bits at
// $8F). Returns 5. Its linear volume goes a step under the AY's, as it sits
// on a real MSX.
int ay2sn_scc(const uint8_t *scc, ay2sn_voice_t v[5]);

// The machine's SN76489 (a ColecoVision's, an SG-1000's) as its
// program writes it: ay2sn_sn_write() for each byte to the chip's port,
// then once a frame ay2sn_sn_in() for its three tones as extra voices and
// its noise, as in MAME's sn76496.cpp.
typedef struct {
    uint16_t reg[8];            // tone 0, volume 0, tone 1, volume 1, tone 2, volume 2, noise, noise volume
    uint8_t last;               // the register the last latch byte picked
} ay2sn_sn_t;

void ay2sn_sn_reset(ay2sn_sn_t *sn);    // power on, as MAME's SN76489A: tones 0, volumes 0 (loud)
void ay2sn_sn_write(ay2sn_sn_t *sn, uint8_t v);
void ay2sn_sn_in(const ay2sn_sn_t *sn, ay2sn_voice_t v[3], ay2sn_noise_t *noise);
