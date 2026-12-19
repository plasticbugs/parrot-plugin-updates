// license:BSD-3-Clause
// copyright-holders:Brad Oliver, Eric Smith, Juergen Buchmueller
//
// pokey.c -- see pokey.h. MAME 0.288's src/devices/sound/pokey.cpp and
// pokey.h in C, step for step: step_one_clock and what it calls, the
// registers' reads and writes, the pots, the keyboard scan and the serial
// port, and the RC_LOWPASS output. What differs: poly17 is kept as the
// register itself (MAME keeps a table of all 131,071 states, 512 KB), and
// the callbacks MAME makes with devcb are function pointers.
//
// Copyright (c) Brad Oliver, Eric Smith, Juergen Buchmueller and the MAME
// team; the changes for Parrot Cart, the Parrot Cart contributors.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice,
//    this list of conditions and the following disclaimer.
// 2. Redistributions in binary form must reproduce the above copyright
//    notice, this list of conditions and the following disclaimer in the
//    documentation and/or other materials provided with the distribution.
// 3. Neither the name of the copyright holder nor the names of its
//    contributors may be used to endorse or promote products derived from
//    this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
#include "pokey.h"

#include <math.h>
#include <string.h>

#ifndef POKEY_HOT
#define POKEY_HOT
#endif

// AUDCx
#define NOTPOLY5    0x80
#define POLY4       0x40
#define PURE        0x20
#define VOLUME_ONLY 0x10
#define VOLUME_MASK 0x0f
// AUDCTL
#define POLY9       0x80
#define CH1_HICLK   0x40
#define CH3_HICLK   0x20
#define CH12_JOINED 0x10
#define CH34_JOINED 0x08
#define CH1_FILTER  0x04
#define CH2_FILTER  0x02
#define CLK_15KHZ   0x01
// IRQEN, IRQST
#define IRQ_BREAK   0x80
#define IRQ_KEYBD   0x40
#define IRQ_SERIN   0x20
#define IRQ_SEROR   0x10
#define IRQ_SEROC   0x08
#define IRQ_TIMR4   0x04
#define IRQ_TIMR2   0x02
#define IRQ_TIMR1   0x01
// SKSTAT
#define SK_FRAME    0x80
#define SK_KBERR    0x40
#define SK_OVERRUN  0x20
#define SK_SERIN    0x10
#define SK_SHIFT    0x08
#define SK_KEYBD    0x04
#define SK_BUSY     0x02
// SKCTL
#define SK_BREAK    0x80
#define SK_OCLK     0x60
#define SK_ICLK     0x30
#define SK_ASYNC    0x10
#define SK_TWOTONE  0x08
#define SK_PADDLE   0x04
#define SK_RESET    0x03
#define SK_KEYSCAN  0x02
#define SK_DEBOUNCE 0x01

#define DIV_64 28
#define DIV_15 114
#define CLK_1 0
#define CLK_28 1
#define CLK_114 2
#define CHAN1 0
#define CHAN2 1
#define CHAN3 2
#define CHAN4 3

// the keyboard scan's special keys (pokey.h's POK_KEY_*)
#define POK_KEY_BREAK 0x30
#define POK_KEY_SHIFT 0x20
#define POK_KEY_CTRL  0x00

// the polynomials: poly4, poly5 and poly9 as MAME's tables; poly17 stepped
static uint8_t s_poly4[0x0f], s_poly5[0x1f];
static uint16_t s_poly9[0x1ff];
static uint32_t s_l17_first;            // poly17[0]
static bool s_polys;

static void poly_init_4_5(uint8_t *poly, int size) {
    int mask = (1 << size) - 1;
    uint32_t lfsr = 0;
    int const xorbit = size - 1;
    for (int i = 0; i < mask; i++) {
        lfsr = (lfsr << 1) | (~((lfsr >> 2) ^ (lfsr >> xorbit)) & 1);
        *poly++ = (uint8_t)(lfsr & mask);
    }
}
static inline uint32_t l17_step(uint32_t lfsr) {
    const uint32_t in8 = ((lfsr >> 8) ^ (lfsr >> 13)) & 1;
    const uint32_t in = lfsr & 1;
    lfsr = lfsr >> 1;
    lfsr = (lfsr & 0xff7f) | (in8 << 7);
    return (in << 16) | lfsr;
}
// The 17-bit polynomial's step is linear (shifts and an XOR), so n steps
// at once are a 17 x 17 matrix over GF(2). s_l17_pow[k] is 2^k steps, as
// five tables of 16: where each nibble of the state goes (5.4 KB).
static uint32_t s_l17_pow[17][5][16];
static uint32_t l17_apply(uint32_t (*m)[16], uint32_t v) {
    return m[0][v & 15] ^ m[1][v >> 4 & 15] ^ m[2][v >> 8 & 15] ^ m[3][v >> 12 & 15] ^ m[4][v >> 16 & 1];
}
static void l17_pow_init(void) {
    uint32_t col[17], next[17];
    for (int i = 0; i < 17; i++) col[i] = l17_step(1u << i);    // where bit i goes in one step
    for (int k = 0; k < 17; k++) {
        for (int t = 0; t < 5; t++)
            for (int x = 0; x < 16; x++) {
                uint32_t r = 0;
                for (int b = 0; b < 4 && 4 * t + b < 17; b++)
                    if (x >> b & 1) r ^= col[4 * t + b];
                s_l17_pow[k][t][x] = r;
            }
        for (int i = 0; i < 17; i++) next[i] = l17_apply(s_l17_pow[k], col[i]);   // twice as many steps
        memcpy(col, next, sizeof col);
    }
}
static uint32_t l17_jump(uint32_t v, uint32_t n) {
    for (int k = 0; n; k++, n >>= 1)
        if (n & 1) v = l17_apply(s_l17_pow[k], v);
    return v;
}

static void polys_init(void) {
    if (s_polys) return;
    poly_init_4_5(s_poly4, 4);
    poly_init_4_5(s_poly5, 5);
    uint32_t lfsr = 0x1ff;
    for (int i = 0; i < 0x1ff; i++) {
        const uint32_t in = (lfsr ^ (lfsr >> 5)) & 1;
        lfsr = lfsr >> 1;
        lfsr = (in << 8) | lfsr;
        s_poly9[i] = (uint16_t)lfsr;
    }
    s_l17_first = l17_step(0x1ffff);
    l17_pow_init();
    s_polys = true;
}

static inline void sync(pokey_t *p, int what, int param) {
    if (p->sync) p->sync(p, what, param);
    else if (what != POKEY_SYNC_NONE) pokey_synced(p, what, param);
}
#define CB(f, ...) do { if (p->f) p->f(p, __VA_ARGS__); } while (0)

static void potgo(pokey_t *p) {
    p->allpot = 0x00;
    p->pot_counter = 0;
    for (int pot = 0; pot < 8; pot++) {
        p->potx[pot] = 228;
        if (p->pot_r && (p->pot_mask & (1 << pot))) {
            int r = p->pot_r(p, pot);
            if (r >= 228) r = 228;
            if (r == 0) p->allpot |= (uint8_t)(1 << pot);   // no capacitor: ready at once
            p->potx[pot] = (uint8_t)r;
        }
    }
}

void pokey_init(pokey_t *p) {
    polys_init();
    void *user = p->user;
    memset(p, 0, sizeof *p);
    p->user = user;
    p->ch[CHAN1].intmask = IRQ_TIMR1;
    p->ch[CHAN2].intmask = IRQ_TIMR2;
    p->ch[CHAN4].intmask = IRQ_TIMR4;
    for (int i = 0; i < 4; i++) p->ch[i].audc = 0xb0;
    p->kbcode = 0x09;
    p->irqst = IRQ_SEROC;
    p->l17 = s_l17_first;
    p->old_raw_inval = true;
    p->serin_shift = 1;
    p->serout_shift = 1;
    p->ser_iclk = true;
}

void pokey_reset(pokey_t *p) { potgo(p); }

static inline void reset_channel(pokey_chan_t *c) { c->counter = c->audf ^ 0xff; c->borrow_cnt = 0; }
static inline void inc_chan(pokey_t *p, pokey_chan_t *c, int cycles) {
    c->counter = (c->counter + 1) & 0xff;
    if (c->counter == 0 && c->borrow_cnt == 0) {
        c->borrow_cnt = cycles;
        if (p->irqen & c->intmask) sync(p, POKEY_SYNC_IRQST, c->intmask);
    }
}
static inline int check_borrow(pokey_chan_t *c) {
    if (c->borrow_cnt > 0) {
        c->borrow_cnt--;
        return c->borrow_cnt == 0;
    }
    return 0;
}
static inline void process_channel(pokey_t *p, int ch) {
    pokey_chan_t *c = &p->ch[ch];
    if ((c->audc & NOTPOLY5) || (s_poly5[p->p5] & 1)) {
        if (c->audc & PURE) c->output ^= 1;
        else if (c->audc & POLY4) c->output = s_poly4[p->p4] & 1;
        else if (p->audctl & POLY9) c->output = s_poly9[p->p9] & 1;
        else c->output = p->l17 & 1;
        p->old_raw_inval = true;
    }
}

static void process_serin(pokey_t *p) {
    if (p->skstat & SK_BUSY) {
        p->serin_shift >>= 1;
        if (!(p->skstat & SK_SERIN)) p->serin_shift |= 1 << 9;
        if (p->serin_shift & 1) {
            p->skstat &= ~SK_BUSY;
            sync(p, POKEY_SYNC_SERIN_READY, 0);
        }
    } else if (p->skstat & SK_SERIN) {
        p->serin_shift = 1 << 9;
        p->skstat |= SK_BUSY;
    }
}
static void process_serout(pokey_t *p) {
    if (p->serout_shift == 1) {
        if (p->serout_full) {
            p->serout_shift = (uint16_t)((p->serout << 1) | (1 << 9));
            p->serout_full = false;
            sync(p, POKEY_SYNC_SEROUT_READY, 0);
        } else
            sync(p, POKEY_SYNC_SEROUT_COMPLETE, 0);
    } else {
        bool last_sod = p->serout_shift & 1;
        p->serout_shift >>= 1;
        if (last_sod != (p->serout_shift & 1)) sync(p, POKEY_SYNC_SEROUT_BIT, 0);
    }
}

static void step_keyboard(pokey_t *p) {
    if (++p->kbd_cnt > 63) p->kbd_cnt = 0;
    if (!p->keyboard_r) return;
    uint8_t ret = p->keyboard_r(p, p->kbd_cnt);
    switch (p->kbd_cnt) {
    case POK_KEY_BREAK:
        if ((ret & 2) && (p->irqen & IRQ_BREAK)) {
            p->irqst |= IRQ_BREAK;
            CB(irq_w, 1);
        }
        break;
    case POK_KEY_SHIFT:
        p->kbd_latch = (uint8_t)((p->kbd_latch & 0xbf) | ((ret & 2) << 5));
        if (p->kbd_latch & 0x40) p->skstat |= SK_SHIFT;
        else p->skstat &= ~SK_SHIFT;
        break;
    case POK_KEY_CTRL:
        p->kbd_latch = (uint8_t)((p->kbd_latch & 0x7f) | ((ret & 2) << 6));
        break;
    }
    switch (p->kbd_state) {
    case 0:
        if (ret & 1) {
            p->kbd_latch = (uint8_t)((p->kbd_latch & 0xc0) | p->kbd_cnt);
            p->kbd_state++;
        }
        break;
    case 1:
        if (!(p->skctl & SK_DEBOUNCE) || (p->kbd_latch & 0x3f) == p->kbd_cnt) {
            if (ret & 1) {
                p->kbcode = (p->skctl & SK_DEBOUNCE) ? p->kbd_latch : (uint8_t)((p->kbd_latch & 0xc0) | p->kbd_cnt);
                p->skstat |= SK_KEYBD;
                if (p->irqen & IRQ_KEYBD) {
                    if (p->irqst & IRQ_KEYBD) p->skstat |= SK_KBERR;
                    p->irqst |= IRQ_KEYBD;
                    CB(irq_w, 1);
                }
                p->kbd_state++;
            } else
                p->kbd_state = 0;
        }
        break;
    case 2:
        if (!(p->skctl & SK_DEBOUNCE) || (p->kbd_latch & 0x3f) == p->kbd_cnt)
            if ((ret & 1) == 0) p->kbd_state++;
        break;
    case 3:
        if (!(p->skctl & SK_DEBOUNCE) || (p->kbd_latch & 0x3f) == p->kbd_cnt) {
            if (ret & 1) p->kbd_state = 2;
            else {
                p->skstat &= ~SK_KEYBD;
                p->kbd_state = 0;
            }
        }
        break;
    }
}

static void step_pot(pokey_t *p) {
    p->pot_counter++;
    uint8_t upd = 0;
    for (int pot = 0; pot < 8; pot++)
        if (p->potx[pot] < p->pot_counter || p->pot_counter == 228) upd |= (uint8_t)(1 << pot);
    if (upd != 0) sync(p, POKEY_SYNC_POT, upd);
}

// MAME's step_one_clock
static inline void POKEY_HOT step(pokey_t *p) {
    bool toggle_iclk = false, toggle_oclk = false;
    pokey_chan_t *ch = p->ch;
    if (p->skctl & SK_RESET) {
        if (++p->p4 == 0x0000f) p->p4 = 0;
        if (++p->p5 == 0x0001f) p->p5 = 0;
        if (++p->p9 == 0x001ff) p->p9 = 0;
        if (++p->p17 == 0x1ffff) {
            p->p17 = 0;
            p->l17 = s_l17_first;
        } else
            p->l17 = l17_step(p->l17);
        int clock_triggered[3] = {1, 0, 0};
        if (++p->clock_cnt[CLK_28] >= DIV_64) {
            p->clock_cnt[CLK_28] = 0;
            clock_triggered[CLK_28] = 1;
        }
        if (++p->clock_cnt[CLK_114] >= DIV_15) {
            p->clock_cnt[CLK_114] = 0;
            clock_triggered[CLK_114] = 1;
        }
        if ((p->audctl & CH1_HICLK) && clock_triggered[CLK_1])
            inc_chan(p, &ch[CHAN1], (p->audctl & CH12_JOINED) ? 7 : 4);
        int base_clock = (p->audctl & CLK_15KHZ) ? CLK_114 : CLK_28;
        if (!(p->audctl & CH1_HICLK) && clock_triggered[base_clock]) inc_chan(p, &ch[CHAN1], 1);
        bool async_reset = (p->skctl & SK_ASYNC) && !(p->skstat & (SK_BUSY | SK_SERIN));
        if (async_reset) p->ser_iclk = true;
        if ((p->audctl & CH3_HICLK) && clock_triggered[CLK_1] && !async_reset)
            inc_chan(p, &ch[CHAN3], (p->audctl & CH34_JOINED) ? 7 : 4);
        if (!(p->audctl & CH3_HICLK) && clock_triggered[base_clock] && !async_reset) inc_chan(p, &ch[CHAN3], 1);
        if (clock_triggered[base_clock]) {
            if (!(p->audctl & CH12_JOINED)) {
                if (ch[CHAN2].counter == 0xff && (p->skctl & SK_OCLK) == 0x60) toggle_oclk = true;
                inc_chan(p, &ch[CHAN2], 1);
            }
            if (!(p->audctl & CH34_JOINED) && !async_reset) {
                if (ch[CHAN4].counter == 0xff) {
                    if ((p->skctl & SK_ICLK) != 0) toggle_iclk = true;
                    if ((p->skctl & SK_OCLK) && (p->skctl & SK_OCLK) != 0x60) toggle_oclk = true;
                }
                inc_chan(p, &ch[CHAN4], 1);
            }
        }
        if ((clock_triggered[CLK_114] || (p->skctl & SK_PADDLE)) && p->pot_counter < 228) step_pot(p);
        if (clock_triggered[CLK_114] && (p->skctl & SK_KEYSCAN)) step_keyboard(p);
    }
    if (check_borrow(&ch[CHAN3])) {
        if (p->audctl & CH34_JOINED) {
            if (ch[CHAN4].counter == 0xff) {
                if ((p->skctl & SK_ICLK) != 0) toggle_iclk = true;
                if ((p->skctl & SK_OCLK) != 0 && (p->skctl & SK_OCLK) != 0x60) toggle_oclk = true;
            }
            inc_chan(p, &ch[CHAN4], 1);
        } else
            reset_channel(&ch[CHAN3]);
        process_channel(p, CHAN3);
        if (p->audctl & CH1_FILTER) ch[CHAN1].filter_sample = ch[CHAN1].output;
        else ch[CHAN1].filter_sample = 1;
        p->old_raw_inval = true;
    }
    if (check_borrow(&ch[CHAN4])) {
        if (p->audctl & CH34_JOINED) reset_channel(&ch[CHAN3]);
        reset_channel(&ch[CHAN4]);
        process_channel(p, CHAN4);
        if (p->audctl & CH2_FILTER) ch[CHAN2].filter_sample = ch[CHAN2].output;
        else ch[CHAN2].filter_sample = 1;
        p->old_raw_inval = true;
    }
    if ((p->skctl & SK_TWOTONE) && ch[CHAN2].borrow_cnt == 1) {
        reset_channel(&ch[CHAN1]);
        p->old_raw_inval = true;
        p->sod_twotone = !p->sod_twotone;
        CB(sod_w, !p->sod_twotone);
    }
    if (check_borrow(&ch[CHAN1])) {
        if (p->audctl & CH12_JOINED) {
            if (ch[CHAN2].counter == 0xff && (p->skctl & SK_OCLK) == 0x60) toggle_oclk = true;
            inc_chan(p, &ch[CHAN2], 1);
        } else {
            reset_channel(&ch[CHAN1]);
            if ((p->skctl & SK_TWOTONE) && ((p->irqst & IRQ_SEROC) ? !(p->skctl & SK_BREAK) : (p->serout_shift & 1))) {
                reset_channel(&ch[CHAN2]);
                p->old_raw_inval = true;
                p->sod_twotone = !p->sod_twotone;
                CB(sod_w, !p->sod_twotone);
            }
        }
        process_channel(p, CHAN1);
    }
    if (check_borrow(&ch[CHAN2])) {
        if (p->audctl & CH12_JOINED) reset_channel(&ch[CHAN1]);
        reset_channel(&ch[CHAN2]);
        process_channel(p, CHAN2);
    }
    if (p->old_raw_inval) {
        uint32_t sum = 0;
        for (int c = 0; c < 4; c++)
            sum |= (((ch[c].output ^ ch[c].filter_sample) || (ch[c].audc & VOLUME_ONLY)) ? ((uint32_t)(ch[c].audc & VOLUME_MASK) << (c * 4)) : 0);
        if (p->out_raw != sum && p->out) p->out(p, sum);
        p->old_raw_inval = false;
        p->out_raw = sum;
    }
    if (toggle_iclk) {
        p->ser_iclk = !p->ser_iclk;
        if (!p->ser_iclk) process_serin(p);
    }
    if (toggle_oclk && (p->serout_full || !(p->irqst & IRQ_SEROC))) {
        p->ser_oclk = !p->ser_oclk;
        if (p->ser_oclk) process_serout(p);
        else CB(oclk_w, 0);
    }
}

// ---- the fast way --------------------------------------------------------------
// Most clocks change nothing but the free-running counts: the polynomials'
// places, the two prescalers, the channels' counters short of their wrap,
// the pot counter short of a pot, the keyboard's scan count. quiet() is how
// many clocks from now are like that (none while a borrow is under way or
// the output is to be worked out), and advance() runs that many at once.
// The clock after them is an event's, and step() runs it. The same state
// comes out, clock for clock (test.c runs both side by side).
//
// A silent channel (volume 0) on the 64 or 15 kHz clock, joined to none,
// with no timer IRQ, no filter or serial clock or two-tone hung on it, is
// no event either: its borrow comes in the clock it wraps, and all it
// changes is its own counter and output bit, which advance() works out
// for any number of wraps (bulk()). Games leave their quiet channels so
// (Asteroids Deluxe's four sit at AUDF 0, a wrap every 28 clocks).
#define QUIET_MAX 0x40000000
static uint8_t POKEY_HOT bulk_mask(const pokey_t *p) {
    const pokey_chan_t *ch = p->ch;
    const uint8_t ctl = p->audctl, sk = p->skctl;
    uint8_t m = 0;
    if (sk & SK_TWOTONE) return 0;
#define SILENT(c) (!(ch[c].audc & VOLUME_MASK) && !(p->irqen & ch[c].intmask))
    if (!(ctl & (CH1_HICLK | CH12_JOINED)) && SILENT(CHAN1)) m |= 1;
    if (!(ctl & CH12_JOINED) && (sk & SK_OCLK) != 0x60 && SILENT(CHAN2)) m |= 2;
    if (!(ctl & (CH3_HICLK | CH34_JOINED | CH1_FILTER)) && ch[CHAN1].filter_sample == 1 && SILENT(CHAN3)) m |= 4;
    if (!(ctl & (CH34_JOINED | CH2_FILTER)) && ch[CHAN2].filter_sample == 1 && !(sk & SK_ICLK) &&
        !((sk & SK_OCLK) && (sk & SK_OCLK) != 0x60) && SILENT(CHAN4))
        m |= 8;
#undef SILENT
    return m;
}
// The 17-bit polynomial j clocks on from (p17, l17), as advance() moves it
static uint32_t l17_after(uint32_t p17, uint32_t l17, uint32_t j) {
    if (j < 0x1ffff - p17) return l17_jump(l17, j);
    return l17_jump(s_l17_first, (j - (0x1ffff - p17)) % 0x1ffff);
}
// A silent channel's tb ticks of its clock in the n clocks advance() runs
// (the first tick at clock db, then one each div; p is as before them):
// its wraps, each with its borrow and process_channel, at once
static void POKEY_HOT bulk(const pokey_t *p, pokey_chan_t *c, int32_t tb, int32_t db, int div) {
    const int32_t first = 256 - c->counter;     // the tick of the first wrap
    if (tb < first) { c->counter = (uint8_t)(c->counter + tb); return; }
    const int32_t per = c->audf + 1, k = 1 + (tb - first) / per;   // ticks a wrap, wraps
#ifdef POKEY_STATS
    POKEY_STATS(k);
#endif
    c->counter = (uint8_t)(255 - c->audf + (tb - first) % per);
    // wrap m's clock: j0 + m * dj
    const int64_t j0 = db + (int64_t)(first - 1) * div, dj = (int64_t)per * div;
    const uint8_t audc = c->audc;
#define GATED(j) ((audc & NOTPOLY5) || (s_poly5[(p->p5 + (j)) % 0x1f] & 1))
    if (audc & PURE) {                          // a toggle each gated wrap
        int64_t n = k;
        if (!(audc & NOTPOLY5)) {               // poly5's place at the wraps goes round in 31
            int c31 = 0, part = 0, r = (int)(k % 31);
            for (int m = 0; m < 31; m++) {
                int g = GATED(j0 + m * dj);
                c31 += g;
                if (m < r) part += g;
            }
            n = (k / 31) * c31 + part;
        }
        c->output ^= (uint8_t)(n & 1);
    } else {                                    // the polynomial's bit at the last gated wrap
        for (int64_t m = k - 1; m >= 0 && m > k - 1 - 31; m--) {
            const int64_t j = j0 + m * dj;
            if (!GATED(j)) continue;
            if (audc & POLY4) c->output = s_poly4[(p->p4 + j) % 0x0f] & 1;
            else if (p->audctl & POLY9) c->output = s_poly9[(p->p9 + j) % 0x1ff] & 1;
            else c->output = l17_after(p->p17, p->l17, (uint32_t)j) & 1;
            break;
        }
    }
#undef GATED
}
static inline int32_t to_tick(const pokey_t *p, int clk, int div) { return div - p->clock_cnt[clk]; }   // the next tick's clock, 1 = the next
static int32_t POKEY_HOT quiet(const pokey_t *p) {
    const pokey_chan_t *ch = p->ch;
    if (p->old_raw_inval || ch[0].borrow_cnt || ch[1].borrow_cnt || ch[2].borrow_cnt || ch[3].borrow_cnt) return 0;
    if (!(p->skctl & SK_RESET)) return QUIET_MAX;
    const uint8_t ctl = p->audctl;
    const int base = (ctl & CLK_15KHZ) ? CLK_114 : CLK_28, div = (ctl & CLK_15KHZ) ? DIV_15 : DIV_64;
    const int32_t db = to_tick(p, base, div);
    const bool async_reset = (p->skctl & SK_ASYNC) && !(p->skstat & (SK_BUSY | SK_SERIN));
    int32_t e = QUIET_MAX;                      // the first event's clock
    const uint8_t bm = bulk_mask(p);
#define WRAP_FAST(c) do { int32_t w = 256 - ch[c].counter; if (w < e) e = w; } while (0)
#define WRAP_BASE(c) do { if (!(bm >> (c) & 1)) { int32_t w = db + (255 - ch[c].counter) * div; if (w < e) e = w; } } while (0)
    if (ctl & CH1_HICLK) WRAP_FAST(CHAN1); else WRAP_BASE(CHAN1);
    if (!async_reset) { if (ctl & CH3_HICLK) WRAP_FAST(CHAN3); else WRAP_BASE(CHAN3); }
    if (!(ctl & CH12_JOINED)) WRAP_BASE(CHAN2);
    if (!(ctl & CH34_JOINED) && !async_reset) WRAP_BASE(CHAN4);
#undef WRAP_FAST
#undef WRAP_BASE
    if (p->pot_counter < 228) {
        if (p->skctl & SK_PADDLE) return 0;
        int k = 228 - p->pot_counter;           // the tick whose step_pot has something to say
        for (int pot = 0; pot < 8; pot++) {
            int kp = (int)p->potx[pot] + 1 - p->pot_counter;
            if (kp < k) k = kp;
        }
        if (k < 1) k = 1;
        int32_t w = to_tick(p, CLK_114, DIV_15) + (k - 1) * DIV_15;
        if (w < e) e = w;
    }
    if ((p->skctl & SK_KEYSCAN) && p->keyboard_r) {
        int32_t w = to_tick(p, CLK_114, DIV_15);
        if (w < e) e = w;
    }
    return e - 1;
}
static void POKEY_HOT advance(pokey_t *p, int32_t n) {
    if (!(p->skctl & SK_RESET)) return;
    pokey_chan_t *ch = p->ch;
    const uint8_t ctl = p->audctl;
    const int base = (ctl & CLK_15KHZ) ? CLK_114 : CLK_28, div = (ctl & CLK_15KHZ) ? DIV_15 : DIV_64;
    const int32_t db = to_tick(p, base, div), tbulk = n >= db ? 1 + (n - db) / div : 0;
    const bool async_now = (p->skctl & SK_ASYNC) && !(p->skstat & (SK_BUSY | SK_SERIN));
    const uint8_t bm = (uint8_t)(bulk_mask(p) & (async_now ? 0x3 : 0xf));
    uint8_t before[4];
    for (int c = 0; c < 4; c++) before[c] = ch[c].counter;
    if (bm)                                     // (before the polynomials move: bulk() counts from here)
        for (int c = 0; c < 4; c++)
            if (bm >> c & 1) bulk(p, &ch[c], tbulk, db, div);
    p->p4 = (uint32_t)(p->p4 + (uint32_t)n) % 0x0000f;
    p->p5 = (uint32_t)(p->p5 + (uint32_t)n) % 0x0001f;
    p->p9 = (uint32_t)(p->p9 + (uint32_t)n) % 0x001ff;
    uint32_t to_wrap = 0x1ffff - p->p17, left = (uint32_t)n;
    while (left >= to_wrap) {                   // (the table starts again at poly17[0])
        left -= to_wrap;
        p->p17 = 0;
        p->l17 = s_l17_first;
        to_wrap = 0x1ffff;
    }
    p->p17 += left;
    p->l17 = l17_jump(p->l17, left);
    const int32_t c28 = p->clock_cnt[CLK_28] + n, c114 = p->clock_cnt[CLK_114] + n;
    const int32_t t28 = c28 / DIV_64, t114 = c114 / DIV_15;
    p->clock_cnt[CLK_28] = c28 % DIV_64;
    p->clock_cnt[CLK_114] = c114 % DIV_15;
    const int32_t tb = (ctl & CLK_15KHZ) ? t114 : t28;
    const bool async_reset = (p->skctl & SK_ASYNC) && !(p->skstat & (SK_BUSY | SK_SERIN));
    if (async_reset) p->ser_iclk = true;
    if (!(bm & 1)) ch[CHAN1].counter = (uint8_t)(before[CHAN1] + ((ctl & CH1_HICLK) ? n : tb));
    if (!(bm & 4) && !async_reset) ch[CHAN3].counter = (uint8_t)(before[CHAN3] + ((ctl & CH3_HICLK) ? n : tb));
    if (!(bm & 2) && !(ctl & CH12_JOINED)) ch[CHAN2].counter = (uint8_t)(before[CHAN2] + tb);
    if (!(bm & 8) && !(ctl & CH34_JOINED) && !async_reset) ch[CHAN4].counter = (uint8_t)(before[CHAN4] + tb);
    if (p->pot_counter < 228) p->pot_counter = (uint8_t)(p->pot_counter + t114);
    if (p->skctl & SK_KEYSCAN) p->kbd_cnt = (uint8_t)((p->kbd_cnt + t114) & 63);
}

int POKEY_HOT pokey_run(pokey_t *p, int n) {
    p->icount = n;
    p->slice = n;
    do {
        if (!p->exact) {
            int32_t q = quiet(p);
            if (q >= 8) {
                if (q > p->icount) q = p->icount;
                advance(p, q);
                p->clocks += (uint64_t)q;
                p->icount -= q;
                continue;
            }
        }
        step(p);
        p->clocks++;
        p->icount--;
    } while (p->icount > 0);
    return p->slice - p->icount;
}

uint8_t pokey_read(pokey_t *p, unsigned offset) {
    int data;
    sync(p, POKEY_SYNC_NONE, 0);
    switch (offset & 15) {
    case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7: {
        int pot = offset & 7;
        data = (p->allpot & (1 << pot)) ? p->potx[pot] : p->pot_counter;
        break;
    }
    case POKEY_ALLPOT:
        if ((p->skctl & SK_RESET) == 0) data = p->allpot;
        else if (p->allpot_r) p->allpot = (uint8_t)(data = p->allpot_r(p));
        else data = p->allpot ^ 0xff;
        break;
    case POKEY_KBCODE: data = p->kbcode; break;
    case POKEY_RANDOM:
        if (p->audctl & POLY9) data = s_poly9[p->p9] & 0xff;
        else data = (p->l17 >> 8) & 0xff;
        break;
    case POKEY_SERIN: data = p->serin; break;
    case POKEY_IRQST: data = p->irqst ^ 0xff; break;
    case POKEY_SKSTAT: data = p->skstat ^ 0xff; break;
    default: data = 0xff; break;
    }
    return (uint8_t)data;
}

void pokey_write(pokey_t *p, unsigned offset, uint8_t data) {
    sync(p, POKEY_SYNC_WRITE, (int)((offset & 0xff) << 8 | data));
}

void pokey_synced(pokey_t *p, int what, int param) {
    switch (what) {
    case POKEY_SYNC_WRITE:
        pokey_write_now(p, (unsigned)(param >> 8) & 0xff, (uint8_t)param);
        break;
    case POKEY_SYNC_POT:
        p->allpot |= (uint8_t)param;
        break;
    case POKEY_SYNC_IRQST:
        if (p->irqen & param) {
            p->irqst |= (uint8_t)param;
            CB(irq_w, 1);
        }
        break;
    case POKEY_SYNC_SEROUT_READY:
        if (!(p->skctl & SK_TWOTONE)) CB(sod_w, 0);
        CB(oclk_w, 1);
        p->irqst &= ~IRQ_SEROC;
        if (p->irqen & IRQ_SEROR) {
            p->irqst |= IRQ_SEROR;
            CB(irq_w, 1);
        }
        break;
    case POKEY_SYNC_SEROUT_COMPLETE:
        if (!(p->skctl & SK_TWOTONE) && (p->skctl & SK_BREAK)) CB(sod_w, 0);
        p->irqst |= IRQ_SEROC;
        if (p->irqen & IRQ_SEROC) CB(irq_w, 1);
        break;
    case POKEY_SYNC_SEROUT_BIT:
        if (!(p->skctl & SK_TWOTONE)) CB(sod_w, p->serout_shift & 1);
        CB(oclk_w, 1);
        break;
    case POKEY_SYNC_SERIN_READY:
        if (!(p->serin_shift & (1 << 9))) p->skstat |= SK_FRAME;
        p->serin = (uint8_t)((p->serin_shift >> 1) & 0xff);
        if (p->irqst & IRQ_SERIN) p->skstat |= SK_OVERRUN;
        else if (p->irqen & IRQ_SERIN) {
            p->irqst |= IRQ_SERIN;
            CB(irq_w, 1);
        }
        break;
    }
}

void pokey_write_now(pokey_t *p, unsigned offset, uint8_t data) {
    switch (offset & 15) {
    case POKEY_AUDF1: p->ch[CHAN1].audf = data; break;
    case POKEY_AUDC1: p->ch[CHAN1].audc = data; p->old_raw_inval = true; break;
    case POKEY_AUDF2: p->ch[CHAN2].audf = data; break;
    case POKEY_AUDC2: p->ch[CHAN2].audc = data; p->old_raw_inval = true; break;
    case POKEY_AUDF3: p->ch[CHAN3].audf = data; break;
    case POKEY_AUDC3: p->ch[CHAN3].audc = data; p->old_raw_inval = true; break;
    case POKEY_AUDF4: p->ch[CHAN4].audf = data; break;
    case POKEY_AUDC4: p->ch[CHAN4].audc = data; p->old_raw_inval = true; break;
    case POKEY_AUDCTL:
        if (data == p->audctl) return;
        p->audctl = data;
        p->old_raw_inval = true;
        break;
    case POKEY_STIMER:
        for (int i = 0; i < 4; i++) {
            reset_channel(&p->ch[i]);
            p->ch[i].output = 0;
            p->ch[i].filter_sample = (uint8_t)(i < 2 ? 1 : 0);
        }
        p->old_raw_inval = true;
        break;
    case POKEY_SKREST:
        p->skstat &= ~(SK_FRAME | SK_OVERRUN | SK_KBERR);
        break;
    case POKEY_POTGO:
        if (p->skctl & SK_RESET) potgo(p);
        break;
    case POKEY_SEROUT:
        p->serout = data;
        if (p->skctl & SK_RESET) p->serout_full = true;
        break;
    case POKEY_IRQEN:
        if (p->irqst & ~data) p->irqst &= (IRQ_SEROC | data);
        p->irqen = data;
        if (p->irqen & p->irqst & IRQ_SEROC) CB(irq_w, 1);
        else if (!(p->irqen & p->irqst)) CB(irq_w, 0);
        break;
    case POKEY_SKCTL:
        if (data == p->skctl) return;
        p->skctl = data;
        if (!(data & SK_RESET)) {
            pokey_write_now(p, POKEY_IRQEN, 0);
            pokey_write_now(p, POKEY_SKREST, 0);
            p->p9 = 0;
            p->p17 = 0;
            p->l17 = s_l17_first;
            p->p4 = 0;
            p->p5 = 0;
            p->clock_cnt[0] = p->clock_cnt[1] = p->clock_cnt[2] = 0;
            p->serin_shift = 1;
            p->serout_shift = 1;
            p->serout_full = false;
            CB(oclk_w, 0);
            p->skstat &= ~SK_BUSY;
            sync(p, POKEY_SYNC_SEROUT_COMPLETE, 0);
        }
        if (!(data & SK_KEYSCAN)) {
            p->skstat &= ~SK_KEYBD;
            p->kbd_cnt = 0;
            p->kbd_state = 0;
        }
        if ((data & SK_ICLK) == 0) p->ser_iclk = true;
        if ((data & SK_OCLK) == 0) p->ser_oclk = false;
        if ((data & SK_ASYNC) && !(p->skstat & SK_BUSY)) {
            reset_channel(&p->ch[CHAN3]);
            reset_channel(&p->ch[CHAN4]);
        }
        if (!(p->skstat & SK_BUSY) && !(data & SK_TWOTONE)) CB(sod_w, (data & SK_BREAK) ? 0 : 1);
        p->old_raw_inval = true;
        break;
    }
}

void pokey_sid_w(pokey_t *p, int state) {
    if (state) p->skstat &= ~SK_SERIN;
    else p->skstat |= SK_SERIN;
}

// ---- the output ----------------------------------------------------------------
static double s_r_chan[16];
static bool s_r_chan_done;
static void r_chan_init(void) {
    if (s_r_chan_done) return;
    static const double resistors[4] = {90000, 26500, 8050, 3400};
    const double r_off = 8e6;
    for (int j = 0; j < 16; j++) {
        double rTot = 1.0 / 1e12;
        for (int i = 0; i < 4; i++) {
            if (j & (1 << i)) rTot += 1.0 / resistors[i];
            else rTot += 1.0 / r_off;
        }
        s_r_chan[j] = 1.0 / rTot;
    }
    s_r_chan_done = true;
}

double pokey_rc_rtot(uint32_t raw) {
    r_chan_init();
    double rTot = 0;
    for (int i = 0; i < 4; i++) rTot += 1.0 / s_r_chan[(raw >> (i * 4)) & 0x0f];
    rTot = 1.0 / rTot;
    return (double)(float)rTot;     // (MAME's voltab holds them as sample_t, a float)
}

void pokey_rc_init(pokey_rc_t *rc, double r_pullup, double cap, double v_ref, uint32_t clock_hz) {
    rc->r_pullup = r_pullup;
    rc->cap = cap;
    rc->v_ref = v_ref;
    // clocks_to_attotime(1).as_double(): the attoseconds a clock, whole
    rc->clock_period = (double)(1000000000000000000LL / clock_hz) * 1e-18;
    rc->out = 0;
    pokey_rc_set(rc, 0);
}

void pokey_rc_set(pokey_rc_t *rc, uint32_t raw) {
    double rTot = pokey_rc_rtot(raw);
    rc->raw = raw;
    rc->v0 = rTot / (rTot + rc->r_pullup) * rc->v_ref / 5.0;
    rc->mult = (rc->cap == 0.0) ? 1.0 : 1.0 - exp(-(rTot + rc->r_pullup) / (rc->cap * rc->r_pullup * rTot) * rc->clock_period);
}

double pokey_rc_mean(pokey_rc_t *rc, uint32_t n) {
    if (n == 0) return rc->out;
    double a = 1.0 - rc->mult, an = pow(a, (double)n), d = rc->out - rc->v0;
    double mean = rc->mult > 0.999999 ? rc->v0 + d * an / n : rc->v0 + d * a * (1.0 - an) / (n * rc->mult);
    rc->out = rc->v0 + d * an;
    return mean;
}

void pokey_rcf_init(pokey_rcf_t *rc, float r_pullup, float cap, float v_ref, uint32_t clock_hz) {
    r_chan_init();
    rc->r_pullup = r_pullup;
    rc->cap = cap;
    rc->v_ref = v_ref;
    rc->clock_period = (float)((double)(1000000000000000000LL / clock_hz) * 1e-18);
    for (int j = 0; j < 16; j++) rc->g[j] = (float)(1.0 / s_r_chan[j]);
    rc->out = 0;
    pokey_rcf_set(rc, 0);
}

void pokey_rcf_set(pokey_rcf_t *rc, uint32_t raw) {
    float g = rc->g[raw & 15] + rc->g[raw >> 4 & 15] + rc->g[raw >> 8 & 15] + rc->g[raw >> 12 & 15];
    float rTot = 1.0f / g;
    rc->raw = raw;
    rc->v0 = rTot / (rTot + rc->r_pullup) * rc->v_ref / 5.0f;
    rc->rate = rc->cap == 0.0f ? 30.0f : (rTot + rc->r_pullup) / (rc->cap * rc->r_pullup * rTot) * rc->clock_period;
    rc->one_a = -expm1f(-rc->rate);
}

float pokey_rcf_mean(pokey_rcf_t *rc, uint32_t n) {
    if (n == 0) return rc->out;
    // out_k = v0 + d a^k, a = e^-rate: the mean of k = 1..n, and out_n
    const float d = rc->out - rc->v0, an = expf(-rc->rate * (float)n), one_a = rc->one_a;
    const float mean = one_a > 0.999f ? rc->v0 + d * an / (float)n
                                      : rc->v0 + d * (1.0f - one_a) * (1.0f - an) / ((float)n * one_a);
    rc->out = rc->v0 + d * an;
    return mean;
}

// ---- through a PSG -------------------------------------------------------------
void pokey_voices(const pokey_t *p, uint32_t clock_hz, pokey_voice_t v[4]) {
    const uint8_t ctl = p->audctl;
    for (int c = 0; c < 4; c++) {
        const uint8_t audc = p->ch[c].audc;
        pokey_voice_t *o = &v[c];
        o->hz = 0;
        o->vol = audc & 15;
        o->kind = 0;
        if (!o->vol) continue;
        if (audc & VOLUME_ONLY) { o->kind = 3; continue; }
        // the low half of a 16-bit pair makes no sound of its own
        if ((c == 0 && (ctl & CH12_JOINED)) || (c == 2 && (ctl & CH34_JOINED))) { o->vol = 0; continue; }
        bool joined = (c == 1 && (ctl & CH12_JOINED)) || (c == 3 && (ctl & CH34_JOINED));
        int lo = joined ? c - 1 : c;
        bool fast = (lo == 0 && (ctl & CH1_HICLK)) || (lo == 2 && (ctl & CH3_HICLK));
        double ticks = joined ? (double)(p->ch[c].audf << 8 | p->ch[c - 1].audf) + (fast ? 7 : 1)
                              : (double)p->ch[c].audf + (fast ? 4 : 1);
        double clk = fast ? (double)clock_hz : (double)clock_hz / ((ctl & CLK_15KHZ) ? DIV_15 : DIV_64);
        double borrow_hz = clk / ticks;               // a borrow: the output may change
        if ((audc & NOTPOLY5) && (audc & PURE)) {     // a square: two borrows a period
            o->hz = borrow_hz / 2;
            o->kind = 1;
        } else if (audc & PURE) {                     // poly5 gating a toggle: its 31-step pattern
            o->hz = borrow_hz / 31;
            o->kind = 1;
        } else if ((audc & NOTPOLY5) && (audc & POLY4)) {   // poly4 alone: a 15-step buzz
            o->hz = borrow_hz / 15;
            o->kind = 1;
        } else {                                      // the 9- or 17-bit noise (or poly4 with poly5)
            o->hz = borrow_hz;
            o->kind = 2;
        }
    }
}
