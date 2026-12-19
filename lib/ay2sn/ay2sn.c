// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// ay2sn.c -- an emulated machine's sound on the console's SN76489 (ay2sn.h).
#include "ay2sn.h"

#include <string.h>

#define AY_FRAME2 59659         // AY clocks in two frames (1789772.5 / 30)

// the AY's 16 levels as SN76489 attenuations (2 dB steps): the AY's
// measured output, 10 * log10 of it, rounded; level 3 and below kept just
// audible where the AY still is
static const uint8_t AY_ATT[16] = {15, 15, 14, 14, 14, 12, 11, 9, 8, 6, 5, 3, 2, 2, 1, 0};
// the SCC's linear volume likewise, a step down: it sits a little under the
// PSG on a real MSX
static const uint8_t SCC_ATT[16] = {15, 13, 10, 8, 7, 6, 5, 4, 4, 3, 3, 2, 2, 2, 1, 1};

void ay2sn_reset(ay2sn_t *s) {
    memset(s, 0, sizeof *s);
    for (int c = 0; c < 3; c++) {
        s->n[c] = 0xFFFF;
        s->voice[c] = -1;
    }
    memset(s->att, 15, sizeof s->att);  // the frame kernel starts the chip silent
    s->noise = 0xFF;
    s->env_t = 0xFFFFFFFFu;
    s->full = true;
}

int ay2sn_env_level(uint8_t shape, uint16_t period, uint32_t t) {
    const uint32_t step = t / (16u * (period ? period : 1));     // 16 steps a ramp
    const uint32_t ramp = step / 16, pos = step % 16;
    const bool cont = shape & 8, att = shape & 4, alt = shape & 2, hold = shape & 1;
    if (ramp == 0) return att ? (int)pos : 15 - (int)pos;
    if (!cont) return 0;
    if (hold) return att ^ alt ? 15 : 0;
    const bool up = att ^ (alt && (ramp & 1));
    return up ? (int)pos : 15 - (int)pos;
}

static uint16_t sn_divider(uint32_t n) {
    if (n == 1024) return 1024;         // the chip's lowest note, written as 0
    while (n > 1023) n >>= 1;           // under it: up an octave
    return (uint16_t)(n ? n : 1);
}

typedef struct {
    int8_t id;
    uint8_t att;
    uint16_t n;
} voice_t;

static bool playing(const ay2sn_t *s, int8_t id) { return s->voice[0] == id || s->voice[1] == id || s->voice[2] == id; }

int ay2sn_frame(ay2sn_t *s, const ay2sn_in_t *in, uint8_t out[AY2SN_OUT_MAX]) {
    const uint8_t *r = in->ay;
    voice_t v[3 + AY2SN_EXTRA_MAX];
    int nv = 0, noise_lvl = 0;

    if (r) {
        // the envelope: where it is halfway through this frame
        if (in->env_restarts != s->env_restarts) {
            s->env_restarts = in->env_restarts;
            s->env_t = 0;
        }
        const uint16_t ep = (uint16_t)(r[11] | r[12] << 8);
        const uint8_t shape = r[13] & 15;
        const bool env_fast = (shape & 8) && !(shape & 1) && 256u * (ep ? ep : 1) < AY_FRAME2;
        int env;
        if (s->env_t == 0xFFFFFFFFu) env = 0;                 // never started
        else if (env_fast) env = 10;                           // a buzz: its average, as heard
        else env = ay2sn_env_level(shape, ep, s->env_t + AY_FRAME2 / 4);
        if (s->env_t != 0xFFFFFFFFu) {
            s->frac ^= 1;
            const uint32_t step = AY_FRAME2 / 2 + s->frac;     // 29829.5 a frame
            s->env_t = s->env_t > 0x7FFFFFFFu ? s->env_t : s->env_t + step;
        }

        // the AY's voices that sound
        for (int i = 0; i < 3; i++) {
            const bool tone = !(r[7] >> i & 1), noise = !(r[7] >> (i + 3) & 1);
            const bool use_env = r[8 + i] & 0x10;
            const int lvl = use_env ? env : r[8 + i] & 15;
            if (noise && lvl > noise_lvl) noise_lvl = lvl;
            const uint16_t tp = (uint16_t)(r[2 * i] | (r[2 * i + 1] & 15) << 8);
            if (tone && tp >= 4 && AY_ATT[lvl] < 15) {
                v[nv++] = (voice_t){(int8_t)i, AY_ATT[lvl], sn_divider(tp)};
            } else if (!tone && use_env && env_fast) {        // the envelope as the wave
                const uint32_t n = (shape & 2 ? 32u : 16u) * (ep ? ep : 1);
                v[nv++] = (voice_t){(int8_t)i, AY_ATT[12], sn_divider(n)};
            }
        }
    }
    const int ne = !in->extra ? 0 : in->nextra < AY2SN_EXTRA_MAX ? in->nextra : AY2SN_EXTRA_MAX;
    for (int j = 0; j < ne; j++) {
        const ay2sn_voice_t *e = &in->extra[j];
        if ((e->att & 15) < 15 && e->n >= 4) v[nv++] = (voice_t){(int8_t)(3 + j), (uint8_t)(e->att & 15), sn_divider(e->n)};
    }

    // the loudest three, a voice already playing first among equals
    for (int a = 1; a < nv; a++) {
        const voice_t x = v[a];
        const bool xon = playing(s, x.id);
        int b = a;
        for (; b > 0; b--) {
            const voice_t y = v[b - 1];
            const bool yon = playing(s, y.id);
            if (y.att < x.att || (y.att == x.att && (yon || !xon))) break;
            v[b] = y;
        }
        v[b] = x;
    }

    // the noise: the AY's, or the machine's SN76489's if that is as loud
    const bool ay_noise = r && AY_ATT[noise_lvl] < 15;
    const ay2sn_noise_t *bn = in->noise;
    const bool own_noise = bn && (bn->att & 15) < 15 && (!ay_noise || (bn->att & 15) <= AY_ATT[noise_lvl]);
    const bool noise_on = ay_noise || own_noise;
    int keep = nv < 3 ? nv : 3;
    bool clock = false;                 // the third tone clocks the noise
    uint16_t clock_n = 1;
    uint8_t clock_att = 15, noise_att = 15, noise = s->noise;
    int8_t clock_id = -1;
    if (own_noise) {
        const uint8_t nr = bn->reg & 7;
        noise_att = bn->att & 15;
        noise = nr;
        if ((nr & 3) == 3) {
            const uint16_t p = sn_divider(bn->n ? bn->n : 1024);
            int rider = -1;             // a voice at that pitch (the machine's tone 3) goes on the third tone,
            for (int k = 0; k < nv && rider < 0; k++)   // the one there already first
                if (v[k].n == p && v[k].id == s->voice[2]) rider = k;
            for (int k = 0; k < nv && rider < 0; k++)
                if (v[k].n == p) rider = k;
            if (nv - (rider >= 0) <= 2) {
                clock = true;
                clock_n = p;
                if (rider >= 0) {
                    clock_att = v[rider].att;
                    clock_id = v[rider].id;
                    for (int k = rider; k + 1 < nv; k++) v[k] = v[k + 1];
                    nv--;
                }
                keep = nv;
            } else {
                noise = (uint8_t)((nr & 4) | (p < 23 ? 0 : p < 46 ? 1 : 2));   // the nearest fixed rate
            }
        }
    } else if (ay_noise) {
        const uint8_t np = r[6] & 31;
        noise_att = AY_ATT[noise_lvl];
        if (keep < 3) {                 // the third tone is free to clock the noise
            clock = true;
            clock_n = (uint16_t)(np ? np : 1);
            noise = 0x04 | 3;           // white, clocked by tone 3
        } else {
            noise = (uint8_t)(0x04 | (np < 23 ? 0 : 1));     // 6991 Hz (NP 16) or 3496 Hz (NP 32)
        }
    }
    const int chans = clock ? 2 : 3;

    // each voice on the tone it had, if it can
    int8_t want[3] = {-1, -1, -1};
    bool placed[3 + AY2SN_EXTRA_MAX] = {false};
    for (int k = 0; k < keep; k++)
        for (int c = 0; c < chans; c++)
            if (s->voice[c] == v[k].id && want[c] < 0) {
                want[c] = (int8_t)k;
                placed[k] = true;
                break;
            }
    for (int k = 0; k < keep; k++) {
        if (placed[k]) continue;
        for (int c = 0; c < chans; c++)
            if (want[c] < 0) {
                want[c] = (int8_t)k;
                placed[k] = true;
                break;
            }
    }

    // what the chip should hold
    uint16_t n[3];
    uint8_t att[4];
    for (int c = 0; c < 3; c++) {
        if (want[c] >= 0) {
            n[c] = v[want[c]].n;
            att[c] = v[want[c]].att;
            s->voice[c] = v[want[c]].id;
        } else {
            n[c] = s->n[c];
            att[c] = 15;
            s->voice[c] = -1;
        }
    }
    att[3] = 15;
    if (noise_on) {
        att[3] = noise_att;
        if (clock) {
            n[2] = clock_n;
            att[2] = clock_att;
            s->voice[2] = clock_id;
        }
    } else {
        noise = s->noise;
    }

    // the bytes that change it (or, full, all but the noise register)
    int k = 0;
    for (int c = 0; c < 3; c++) {
        if (att[c] < 15 || (c == 2 && clock)) {
            if (s->full || n[c] != s->n[c]) {
                out[k++] = (uint8_t)(0x80 | c << 5 | (n[c] & 15));
                out[k++] = (uint8_t)(n[c] >> 4 & 0x3F);
                s->n[c] = n[c];
            }
        }
        if (s->full || att[c] != s->att[c]) {
            out[k++] = (uint8_t)(0x90 | c << 5 | att[c]);
            s->att[c] = att[c];
        }
    }
    if (noise_on && noise != s->noise) {                    // (a write restarts the noise: only on a change)
        out[k++] = (uint8_t)(0xE0 | noise);
        s->noise = noise;
    }
    if (s->full || att[3] != s->att[3]) {
        out[k++] = (uint8_t)(0xF0 | att[3]);
        s->att[3] = att[3];
    }
    return k;
}

int ay2sn_scc(const uint8_t *scc, ay2sn_voice_t v[5]) {
    for (int j = 0; j < 5; j++) {
        const uint8_t vol = scc[0x8A + j] & 15;
        const uint16_t p = (uint16_t)(scc[0x80 + 2 * j] | (scc[0x81 + 2 * j] & 15) << 8);
        if ((scc[0x8F] >> j & 1) && vol && p >= 8) v[j] = (ay2sn_voice_t){p + 1u, SCC_ATT[vol]};
        else v[j] = (ay2sn_voice_t){0, 15};
    }
    return 5;
}

void ay2sn_sn_reset(ay2sn_sn_t *sn) { memset(sn, 0, sizeof *sn); }

void ay2sn_sn_write(ay2sn_sn_t *sn, uint8_t v) {
    int r;
    if (v & 0x80) {                     // a latch: the register, and its low 4 bits
        r = v >> 4 & 7;
        sn->last = (uint8_t)r;
        sn->reg[r] = (uint16_t)((sn->reg[r] & 0x3F0) | (v & 15));
    } else {
        r = sn->last;
        if (!(r & 1) && r != 6) sn->reg[r] = (uint16_t)((sn->reg[r] & 15) | (v & 0x3F) << 4);   // a tone's high 6 bits
        else sn->reg[r] = (uint16_t)((sn->reg[r] & 0x3F0) | (v & 15));                         // a volume or the noise
    }
}

void ay2sn_sn_in(const ay2sn_sn_t *sn, ay2sn_voice_t v[3], ay2sn_noise_t *noise) {
    for (int c = 0; c < 3; c++) {
        const uint16_t p = sn->reg[2 * c] & 0x3FF;
        v[c] = (ay2sn_voice_t){p ? p : 1024u, (uint8_t)(sn->reg[2 * c + 1] & 15)};   // 0 is 1024 on TI's chips
    }
    noise->reg = (uint8_t)(sn->reg[6] & 7);
    noise->att = (uint8_t)(sn->reg[7] & 15);
    noise->n = (uint16_t)v[2].n;
}
