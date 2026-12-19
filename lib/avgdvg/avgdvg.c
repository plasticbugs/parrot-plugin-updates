// license:BSD-3-Clause
// copyright-holders:Mathis Rosenhauer
//
// avgdvg.c -- see avgdvg.h. MAME 0.288's src/devices/video/avgdvg.cpp in
// C: the state machine, the DVG's and the AVGs' handlers, and vg_flush,
// line for line. MAME's classes are one struct here, its virtual handlers
// a switch on the type. The one addition: the DVG draws a vector at once
// (the same counts, worked out) when nothing on its way can be clipped,
// and a step at a time as MAME does otherwise (or always, with v->exact).
//
// Thanks to Eric Smith, Brad Oliver, Bernd Wiebelt, Aaron Giles and Andrew
// Caldwell (MAME's credits for the code it grew from).
//
// Copyright (c) Mathis Rosenhauer and the MAME team; the changes for Parrot
// Cart, the Parrot Cart contributors.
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
#include "avgdvg.h"

#include <string.h>

#define VGVECTOR 0
#define VGCLIP 1
#define BIT(x, n) (((x) >> (n)) & 1)
#define OP0() BIT(v->op, 0)
#define OP1() BIT(v->op, 1)
#define OP2() BIT(v->op, 2)
#define OP3() BIT(v->op, 3)
#define ST3() BIT(v->state_latch, 3)

static inline uint32_t rgb(int r, int g, int b) { return 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b; }
// (a << 16 of a value that may be negative, as MAME's int shift makes it)
static inline int32_t sh16(int32_t a) { return (int32_t)((uint32_t)a << 16); }
// MAME's int products, which can wrap
static inline int32_t mul3(int32_t a, int32_t b, int32_t c) { return (int32_t)((uint32_t)a * (uint32_t)b * (uint32_t)c); }
static inline int32_t mul2(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
static inline int32_t wadd(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
static inline int32_t wsub(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }

void avgdvg_init(avgdvg_t *v, int type, const uint8_t *prom) {
    memset(v, 0, sizeof *v);
    v->type = type;
    v->prom = prom;
}

void avgdvg_screen(avgdvg_t *v, int min_x, int max_x, int min_y, int max_y) {
    v->xmin = min_x;
    v->ymin = min_y;
    if (v->type == AVGDVG_DVG) {
        v->xcenter = 512;
        v->ycenter = 512;
    } else {
        v->xmax = max_x;
        v->ymax = max_y;
        v->xcenter = sh16((v->xmax - v->xmin) / 2);
        v->ycenter = sh16((v->ymax - v->ymin) / 2);
        v->xdac_xor = 0x200;
        v->ydac_xor = 0x200;
    }
}

static void apply_flipping(const avgdvg_t *v, int *x, int *y) {
    if (v->flip_x) *x = wadd(*x, mul2(v->xcenter - *x, 2));
    if (v->flip_y) *y = wadd(*y, mul2(v->ycenter - *y, 2));
}

static void vg_flush(avgdvg_t *v) {
    int cx0 = 0, cy0 = 0, cx1 = 0x5000000, cy1 = 0x5000000;
    int i = 0;
    while (i < AVGDVG_MAXVECT && v->vectbuf[i].status == VGCLIP) i++;
    int xs = i < AVGDVG_MAXVECT ? v->vectbuf[i].x : 0;
    int ys = i < AVGDVG_MAXVECT ? v->vectbuf[i].y : 0;
    for (i = 0; i < v->nvect; i++) {
        const avgdvg_vec_t *e = &v->vectbuf[i];
        if (e->status == VGVECTOR) {
            int xe = e->x, ye = e->y;
            int x0 = xs, y0 = ys, x1 = xe, y1 = ye;
            xs = xe;
            ys = ye;
            if ((x0 < cx0 && x1 < cx0) || (x0 > cx1 && x1 > cx1)) continue;
            if (x0 < cx0) { y0 = wadd(y0, (int)((int64_t)wsub(cx0, x0) * (int64_t)wsub(y1, y0) / wsub(x1, x0))); x0 = cx0; }
            else if (x0 > cx1) { y0 = wadd(y0, (int)((int64_t)wsub(cx1, x0) * (int64_t)wsub(y1, y0) / wsub(x1, x0))); x0 = cx1; }
            if (x1 < cx0) { y1 = wadd(y1, (int)((int64_t)wsub(cx0, x1) * (int64_t)wsub(y1, y0) / wsub(x1, x0))); x1 = cx0; }
            else if (x1 > cx1) { y1 = wadd(y1, (int)((int64_t)wsub(cx1, x1) * (int64_t)wsub(y1, y0) / wsub(x1, x0))); x1 = cx1; }
            if ((y0 < cy0 && y1 < cy0) || (y0 > cy1 && y1 > cy1)) continue;
            if (y0 < cy0) { x0 = wadd(x0, (int)((int64_t)wsub(cy0, y0) * (int64_t)wsub(x1, x0) / wsub(y1, y0))); y0 = cy0; }
            else if (y0 > cy1) { x0 = wadd(x0, (int)((int64_t)wsub(cy1, y0) * (int64_t)wsub(x1, x0) / wsub(y1, y0))); y0 = cy1; }
            if (y1 < cy0) { x1 = wadd(x1, (int)((int64_t)wsub(cy0, y1) * (int64_t)wsub(x1, x0) / wsub(y1, y0))); y1 = cy0; }
            else if (y1 > cy1) { x1 = wadd(x1, (int)((int64_t)wsub(cy1, y1) * (int64_t)wsub(x1, x0) / wsub(y1, y0))); y1 = cy1; }
            if (v->add_point) {
                v->add_point(v, x0, y0, e->color, 0);
                v->add_point(v, x1, y1, e->color, e->intensity);
            }
        }
        if (e->status == VGCLIP) {
            cx0 = e->x;
            cy0 = e->y;
            cx1 = e->arg1;
            cy1 = e->arg2;
            if (cx0 > cx1) { int t = cx0; cx0 = cx1; cx1 = t; }
            if (cy0 > cy1) { int t = cy0; cy0 = cy1; cy1 = t; }
        }
    }
    v->nvect = 0;
}

static void vg_add_point_buf(avgdvg_t *v, int x, int y, uint32_t color, int intensity) {
    if (v->nvect < AVGDVG_MAXVECT) {
        avgdvg_vec_t *e = &v->vectbuf[v->nvect++];
        e->status = VGVECTOR;
        e->x = x;
        e->y = y;
        e->color = color;
        e->intensity = intensity;
    }
}

static void vg_add_clip(avgdvg_t *v, int xmin, int ymin, int xmax, int ymax) {
    if (v->nvect < AVGDVG_MAXVECT) {
        avgdvg_vec_t *e = &v->vectbuf[v->nvect++];
        e->status = VGCLIP;
        e->x = xmin;
        e->y = ymin;
        e->arg1 = xmax;
        e->arg2 = ymax;
    }
}

// ---- the DVG -------------------------------------------------------------------
static void dvg_draw_to(avgdvg_t *v, int x, int y, int intensity) {
    apply_flipping(v, &x, &y);
    if (!((x | y) & 0x400))
        vg_add_point_buf(v, sh16(v->xmin + x - 512), sh16(v->ymin + 512 - y), avgdvg_color111(7), intensity << 4);
}

// the 7497 rate multipliers' pulses in the first n counts from 0: the
// count c gives a pulse for bit b when c has exactly b trailing ones
static inline int dvg_pulses(int m, int n) {
    int k = 0;
    for (int bit = 0; bit < 12; bit++)
        if (m & (1 << (11 - bit))) k += (n + (1 << bit)) >> (bit + 1);
    return k;
}

static int dvg_gostrobe(avgdvg_t *v) {
    int scale;
    if (v->op == 0xf) {
        scale = (v->scale + (((v->dvy & 0x800) >> 11) | (((v->dvx & 0x800) ^ 0x800) >> 10) | ((v->dvx & 0x800) >> 9))) & 0xf;
        v->dvy &= 0xf00;
        v->dvx &= 0xf00;
    } else
        scale = (v->scale + v->op) & 0xf;
    int fin = 0xfff - (((2 << scale) & 0x7ff) ^ 0xfff);
    const int dx = (v->dvx & 0x400) ? -1 : +1;
    const int dy = (v->dvy & 0x400) ? -1 : +1;
    const int mx = (v->dvx << 2) & 0xfff;
    const int my = (v->dvy << 2) & 0xfff;
    const int cycles = 8 * fin;
    if (!v->exact) {
        // at once, when neither counter's bit 10 changes on the way (then
        // MAME's loop draws nothing until the end)
        int kx = dvg_pulses(mx, fin), ky = dvg_pulses(my, fin);
        int xe = (v->xpos + dx * kx) & 0xfff, ye = (v->ypos + dy * ky) & 0xfff;
        int xs = v->xpos + dx * kx, ys = v->ypos + dy * ky;   // (unwrapped: a wrap changes bit 10 too)
        if ((xs >> 10) == (v->xpos >> 10) && (ys >> 10) == (v->ypos >> 10)) {
            v->xpos = xe;
            v->ypos = ye;
            dvg_draw_to(v, v->xpos, v->ypos, v->intensity);
            return cycles;
        }
    }
    int c = 0;
    while (fin--) {
        int countx = 0, county = 0;
        for (int bit = 0; bit < 12; bit++) {
            if ((c & ((1 << (bit + 1)) - 1)) == ((1 << bit) - 1)) {
                if (mx & (1 << (11 - bit))) countx = 1;
                if (my & (1 << (11 - bit))) county = 1;
            }
        }
        c = (c + 1) & 0xfff;
        if (countx) {
            if (!(v->ypos & 0x400) && ((v->xpos ^ (v->xpos + dx)) & 0x400)) {
                if ((v->xpos + dx) & 0x400) dvg_draw_to(v, v->xpos, v->ypos, v->intensity);
                else dvg_draw_to(v, (v->xpos + dx) & 0xfff, v->ypos, 0);
            }
            v->xpos = (v->xpos + dx) & 0xfff;
        }
        if (county) {
            if (!(v->xpos & 0x400) && ((v->ypos ^ (v->ypos + dy)) & 0x400)) {
                if (!(v->xpos & 0x400)) {
                    if ((v->ypos + dy) & 0x400) dvg_draw_to(v, v->xpos, v->ypos, v->intensity);
                    else dvg_draw_to(v, v->xpos, (v->ypos + dy) & 0xfff, 0);
                }
            }
            v->ypos = (v->ypos + dy) & 0xfff;
        }
    }
    dvg_draw_to(v, v->xpos, v->ypos, v->intensity);
    return cycles;
}

static int dvg_handler(avgdvg_t *v, int n) {
    switch (n) {
    case 0:                                     // dmapush
        if (!OP0()) {
            v->sp = (v->sp + 1) & 0xf;
            v->stack[v->sp & 3] = v->pc;
        }
        return 0;
    case 1:                                     // dmald
        if (OP0()) {
            v->pc = v->stack[v->sp & 3];
            v->sp = (v->sp - 1) & 0xf;
        } else
            v->pc = v->dvy;
        return 0;
    case 2:
        return dvg_gostrobe(v);
    case 3:                                     // haltstrobe
        v->halt = (uint8_t)OP0();
        if (!OP0()) {
            v->xpos = v->dvx & 0xfff;
            v->ypos = v->dvy & 0xfff;
            dvg_draw_to(v, v->xpos, v->ypos, 0);
        }
        return 0;
    case 4:                                     // latch0
        v->dvy &= 0xf00;
        if (v->op == 0xf) dvg_handler(v, 7);
        else v->dvy = (v->dvy & 0xf00) | v->data;
        v->pc++;
        return 0;
    case 5:                                     // latch1
        v->dvy = (uint16_t)((v->dvy & 0xff) | ((v->data & 0xf) << 8));
        v->op = (uint8_t)(v->data >> 4);
        if (v->op == 0xf) {
            v->dvx &= 0xf00;
            v->dvy &= 0xf00;
        }
        return 0;
    case 6:                                     // latch2
        v->dvx &= 0xf00;
        if (v->op != 0xf) v->dvx = (v->dvx & 0xf00) | v->data;
        if (OP1() && OP3()) v->scale = v->intensity;
        v->pc++;
        return 0;
    default:                                    // latch3
        v->dvx = (uint16_t)((v->dvx & 0xff) | ((v->data & 0xf) << 8));
        v->intensity = (uint8_t)(v->data >> 4);
        return 0;
    }
}

// ---- the AVG -------------------------------------------------------------------
static int avg_common_strobe1(avgdvg_t *v) {
    if (OP2()) {
        if (OP1()) v->sp = (v->sp - 1) & 0xf;
        else v->sp = (v->sp + 1) & 0xf;
    }
    return 0;
}

static int avg_common_strobe2(avgdvg_t *v) {
    if (OP2()) {
        if (OP0()) {
            v->pc = (uint16_t)(v->dvy << 1);
            if (v->dvy == 0) {                  // Tempest and Quantum loop forever: a frame at the jump to 0
                if (v->clear_list) v->clear_list(v);
                vg_flush(v);
            }
        } else
            v->pc = v->stack[v->sp & 3];
    } else if (v->dvy12) {
        v->scale = v->dvy & 0xff;
        v->bin_scale = (v->dvy >> 8) & 7;
    }
    return 0;
}

static int avg_common_strobe3(avgdvg_t *v) {
    int cycles = 0;
    v->halt = (uint8_t)OP0();
    if (!OP0() && !OP2()) {
        if (OP1()) cycles = 0x100 - (v->timer_ & 0xff);
        else cycles = 0x8000 - v->timer_;
        v->timer_ = 0;
        v->xpos = wadd(v->xpos, mul3(((v->dvx >> 3) ^ v->xdac_xor) - 0x200, cycles, v->scale ^ 0xff) >> 4);
        v->ypos = wsub(v->ypos, mul3(((v->dvy >> 3) ^ v->ydac_xor) - 0x200, cycles, v->scale ^ 0xff) >> 4);
    }
    if (OP2()) {
        cycles = 0x8000 - v->timer_;
        v->timer_ = 0;
        v->xpos = v->xcenter;
        v->ypos = v->ycenter;
        vg_add_point_buf(v, v->xpos, v->ypos, 0, 0);
    }
    return cycles;
}

static inline int avg_int(const avgdvg_t *v) {
    return (((v->int_latch >> 1) == 1) ? v->intensity : v->int_latch & 0xe) << 4;
}

static uint32_t colorram_rgb(const avgdvg_t *v, uint8_t data, int scheme) {
    const int bit3 = BIT(~data, 3), bit2 = BIT(~data, 2), bit1 = BIT(~data, 1), bit0 = BIT(~data, 0);
    if (scheme == 0) return rgb(bit1 * 0xf3 + bit0 * 0x0c, bit3 * 0xf3, bit2 * 0xf3);    // Tempest
    (void)v;
    return rgb(bit3 * 0xcb + bit2 * 0x34, bit1 * 0xcb, bit0 * 0xcb);                     // Major Havoc
}

static int avg_handler(avgdvg_t *v, int n) {
    const int t = v->type;
    switch (n) {
    case 0:
        if (t == AVGDVG_QUANTUM) { v->pc++; return 0; }       // st2st3
        v->dvy = (v->dvy & 0x1f00) | (v->data & 0xff);        // latch0
        v->pc++;
        return 0;
    case 1:
        if (t == AVGDVG_QUANTUM) {                            // quantum_latch1
            v->dvy = v->data & 0x1fff;
            v->dvy12 = (v->data >> 12) & 1;
            v->op = (uint8_t)(v->data >> 13);
            v->int_latch = 0;
            v->dvx = 0;
            v->pc++;
            return 0;
        }
        if (t == AVGDVG_MHAVOC) {                             // ymin clipping only
            if (!v->lst) vg_add_clip(v, 0, v->ypos, sh16(v->xmax), sh16(v->ymax));
            v->lst = 1;
        } else if (t == AVGDVG_BZONE) {                       // the clipping hardware
            if (!v->hst) { v->clipx_max = v->xpos; v->clipy_min = v->ypos; }
            if (!v->lst) { v->clipx_min = v->xpos; v->clipy_max = v->ypos; }
            if (!v->lst || !v->hst) vg_add_clip(v, v->clipx_min, v->clipy_min, v->clipx_max, v->clipy_max);
            v->lst = v->hst = 1;
        }
        v->dvy12 = (v->data >> 4) & 1;                        // latch1
        v->op = (uint8_t)((v->data >> 5) & 7);
        v->int_latch = 0;
        v->dvy = (uint16_t)((v->dvy12 << 12) | ((v->data & 0xf) << 8));
        v->dvx = 0;
        v->pc++;
        return 0;
    case 2:
        if (t == AVGDVG_QUANTUM) { v->pc++; return 0; }
        v->dvx = (v->dvx & 0x1f00) | (v->data & 0xff);        // latch2
        v->pc++;
        return 0;
    case 3:
        if (t == AVGDVG_QUANTUM) {                            // quantum_latch3
            v->int_latch = (uint8_t)(v->data >> 12);
            v->dvx = v->data & 0xfff;
            v->pc++;
            return 0;
        }
        v->int_latch = (uint8_t)((v->data >> 4) & 0xf);       // latch3
        v->dvx = (uint16_t)(((v->int_latch & 1) << 12) | ((v->data & 0xf) << 8) | (v->dvx & 0xff));
        v->pc++;
        return 0;
    case 4:
        if (OP0()) {
            v->stack[v->sp & 3] = v->pc;
        } else if (t == AVGDVG_QUANTUM) {                     // normalizes to 12 bits
            int i = 0;
            while ((((v->dvy ^ (v->dvy << 1)) & 0x800) == 0) && (((v->dvx ^ (v->dvx << 1)) & 0x800) == 0) && (i++ < 16)) {
                v->dvy = (v->dvy << 1) & 0xfff;
                v->dvx = (v->dvx << 1) & 0xfff;
                v->timer_ >>= 1;
                v->timer_ |= 0x2000;
            }
        } else {                                              // strobe0: normalization
            int i = 0;
            while ((((v->dvy ^ (v->dvy << 1)) & 0x1000) == 0) && (((v->dvx ^ (v->dvx << 1)) & 0x1000) == 0) && (i++ < 16)) {
                v->dvy = (uint16_t)((v->dvy & 0x1000) | ((v->dvy << 1) & 0x1fff));
                v->dvx = (uint16_t)((v->dvx & 0x1000) | ((v->dvx << 1) & 0x1fff));
                v->timer_ >>= 1;
                v->timer_ |= (uint16_t)(0x4000 | (OP1() << 7));
            }
            if (OP1()) v->timer_ &= 0xff;
        }
        return 0;
    case 5:
        if (!OP2()) {
            for (int i = v->bin_scale; i > 0; i--) {
                v->timer_ >>= 1;
                v->timer_ |= (uint16_t)(t == AVGDVG_QUANTUM ? 0x2000 : (0x4000 | (OP1() << 7)));
            }
            if (t != AVGDVG_QUANTUM && OP1()) v->timer_ &= 0xff;
        }
        return avg_common_strobe1(v);
    case 6:
        switch (t) {
        case AVGDVG_TEMPEST:
            if (!OP2() && !v->dvy12) {
                if (v->dvy & 0x800) v->color = v->dvy & 0xf;
                else v->intensity = (v->dvy >> 4) & 0xf;
            }
            break;
        case AVGDVG_MHAVOC:
            if (!OP2()) {
                if (v->dvy12) {
                    if (v->dvy & 0x800) v->lst = 0;
                } else {
                    v->color = v->dvy & 0xf;
                    v->intensity = (v->dvy >> 4) & 0xf;
                    v->map = (v->dvy >> 8) & 0x3;
                    if (v->dvy & 0x800) {
                        v->enspkl = 1;
                        // (bits 4-6 from the alpha CPU's address bus: MAME takes machine().rand())
                        v->spkl_shift = (uint8_t)((BIT(v->dvy, 3) | BIT(v->dvy, 2) << 1 | BIT(v->dvy, 1) << 2 | BIT(v->dvy, 0) << 3) |
                                                  (((v->rand ? v->rand(v) : 0) & 0x7) << 4));
                    } else
                        v->enspkl = 0;
                    v->xdac_xor = (v->dvy & 0x400) ? 0x1ff : 0x200;
                }
            }
            break;
        case AVGDVG_STARWARS:
            if (!OP2() && !v->dvy12) {
                v->intensity = v->dvy & 0xff;
                v->color = (v->dvy >> 8) & 0xf;
            }
            break;
        case AVGDVG_QUANTUM:
            if (!OP2() && !v->dvy12 && (v->dvy & 0x800)) {
                v->color = v->dvy & 0xf;
                v->intensity = (v->dvy >> 4) & 0xf;
            }
            break;
        case AVGDVG_BZONE:
            if (!OP2() && !v->dvy12) {
                v->intensity = (v->dvy >> 4) & 0xf;
                if (!(v->dvy & 0x400)) {
                    v->lst = v->dvy & 0x200;
                    v->hst = v->lst ^ 0x200;
                    v->izblank = v->dvy & 0x100;
                }
            }
            break;
        default:                                  // avg_strobe2
            if (!OP2() && !v->dvy12) {
                v->color = v->dvy & 0x7;
                v->intensity = (v->dvy >> 4) & 0xf;
            }
            break;
        }
        return avg_common_strobe2(v);
    default:
        break;
    }
    // handler 7: strobe3
    if (t == AVGDVG_MHAVOC) {
        v->halt = (uint8_t)OP0();
        int cycles = 0;
        if (!OP0() && !OP2()) {
            if (OP1()) cycles = 0x100 - (v->timer_ & 0xff);
            else cycles = 0x8000 - v->timer_;
            v->timer_ = 0;
            const int dx = mul2(((v->dvx >> 3) ^ v->xdac_xor) - 0x200, v->scale ^ 0xff);
            const int dy = mul2(((v->dvy >> 3) ^ v->ydac_xor) - 0x200, v->scale ^ 0xff);
            if (v->enspkl) {
                for (int i = 0; i < cycles / 8; i++) {
                    v->xpos = wadd(v->xpos, dx / 2);
                    v->ypos = wsub(v->ypos, dy / 2);
                    const uint8_t s = v->spkl_shift;
                    const uint8_t data = v->colorram[0xf + (BIT(s, 6) | BIT(s, 4) << 1 | BIT(s, 2) << 2 | BIT(s, 0) << 3)];
                    int x = v->xpos, y = v->ypos;
                    apply_flipping(v, &x, &y);
                    vg_add_point_buf(v, x, y, colorram_rgb(v, data, 1), avg_int(v));
                    v->spkl_shift = (uint8_t)((BIT(v->spkl_shift, 6) ^ BIT(v->spkl_shift, 5) ^ 1) | (v->spkl_shift << 1));
                    if ((v->spkl_shift & 0x7f) == 0x7f) v->spkl_shift = 0;
                }
            } else {
                v->xpos = wadd(v->xpos, mul2(dx, cycles) >> 4);
                v->ypos = wsub(v->ypos, mul2(dy, cycles) >> 4);
                int x = v->xpos, y = v->ypos;
                apply_flipping(v, &x, &y);
                vg_add_point_buf(v, x, y, colorram_rgb(v, v->colorram[v->color], 1), avg_int(v));
            }
        }
        if (OP2()) {
            cycles = 0x8000 - v->timer_;
            v->timer_ = 0;
            v->xpos = v->xcenter;
            v->ypos = v->ycenter;
            vg_add_point_buf(v, v->xpos, v->ypos, 0, 0);
        }
        return cycles;
    }
    if (t == AVGDVG_QUANTUM) {
        int cycles = 0;
        v->halt = (uint8_t)OP0();
        if (!OP0() && !OP2()) {
            const uint16_t data = v->colorram16[v->color];
            const int bit3 = BIT(~data, 3), bit2 = BIT(~data, 2), bit1 = BIT(~data, 1), bit0 = BIT(~data, 0);
            const uint32_t col = rgb(bit3 * 0xce, bit1 * 0xaa + bit0 * 0x54, bit2 * 0xce);
            cycles = 0x4000 - v->timer_;
            v->timer_ = 0;
            v->xpos = wadd(v->xpos, mul3((((v->dvx & 0xfff) >> 2) ^ v->xdac_xor) - 0x200, cycles, v->scale ^ 0xff) >> 4);
            v->ypos = wsub(v->ypos, mul3((((v->dvy & 0xfff) >> 2) ^ v->ydac_xor) - 0x200, cycles, v->scale ^ 0xff) >> 4);
            int x = v->xpos, y = v->ypos;
            apply_flipping(v, &x, &y);
            vg_add_point_buf(v, wadd(wsub(y, v->ycenter), v->xcenter), wadd(wsub(x, v->xcenter), v->ycenter), col,
                             ((v->int_latch == 2) ? v->intensity : v->int_latch) << 4);
        }
        if (OP2()) {
            cycles = 0x4000 - v->timer_;
            v->timer_ = 0;
            v->xpos = v->xcenter;
            v->ypos = v->ycenter;
            vg_add_point_buf(v, v->xpos, v->ypos, 0, 0);
        }
        return cycles;
    }
    const int cycles = avg_common_strobe3(v);
    if (!OP0() && !OP2()) {
        int x = v->xpos, y = v->ypos;
        switch (t) {
        case AVGDVG_TEMPEST:
            apply_flipping(v, &x, &y);
            vg_add_point_buf(v, wadd(wsub(y, v->ycenter), v->xcenter), wadd(wsub(x, v->xcenter), v->ycenter),
                             colorram_rgb(v, v->colorram[v->color], 0), avg_int(v));
            break;
        case AVGDVG_STARWARS:
            vg_add_point_buf(v, v->xpos, v->ypos, avgdvg_color111(v->color), ((v->int_latch >> 1) * v->intensity) >> 3);
            break;
        case AVGDVG_BZONE:
            vg_add_point_buf(v, v->xpos, v->ypos, avgdvg_color111(7), avg_int(v));
            break;
        default:
            apply_flipping(v, &x, &y);
            vg_add_point_buf(v, x, y, avgdvg_color111(v->color), avg_int(v));
            break;
        }
    }
    return cycles;
}

static inline uint8_t state_addr(const avgdvg_t *v) {
    if (v->type == AVGDVG_DVG) {
        uint8_t addr = (uint8_t)(((((v->state_latch >> 4) ^ 1) & 1) << 7) | (v->state_latch & 0xf));
        if (OP3()) addr |= (uint8_t)((v->op & 7) << 4);
        return addr;
    }
    return (uint8_t)((((v->state_latch >> 4) ^ 1) << 7) | (v->op << 4) | (v->state_latch & 0xf));
}

static inline void update_databus(avgdvg_t *v) {
    switch (v->type) {
    case AVGDVG_DVG:
        v->data = v->rd(v, v->membase + ((uint32_t)v->pc << 1) + (v->state_latch & 1));
        break;
    case AVGDVG_MHAVOC:
        if (v->pc & 0x2000) v->data = v->bank_region[(v->map << 13) | ((v->pc ^ 1) & 0x1fff)];
        else v->data = v->rd(v, v->membase + (uint32_t)(v->pc ^ 1));
        break;
    case AVGDVG_STARWARS:
        v->data = v->rd(v, v->membase + v->pc);
        break;
    case AVGDVG_QUANTUM:
        v->data = v->rd16(v, v->membase + v->pc);
        break;
    default:
        v->data = v->rd(v, v->membase + (uint32_t)(v->pc ^ 1));
        break;
    }
}

void avgdvg_run_timer(avgdvg_t *v) {
    int cycles = 0;
    while (cycles < AVGDVG_SLICE) {
        const uint8_t before = v->state_latch;
        v->state_latch = (uint8_t)((v->state_latch & 0x10) | (v->prom[state_addr(v)] & 0xf));
        const bool st3 = ST3();
        if (st3) {
            update_databus(v);
            const int n = v->state_latch & 7;
            cycles += v->type == AVGDVG_DVG ? dvg_handler(v, n) : avg_handler(v, n);
        }
        // the halt flag: seen by the CPU once the cycles so far have gone by
        if (v->halt && !(v->state_latch & 0x10)) v->timer(v, AVGDVG_TIMER_HALT, AVGDVG_ATTOS * cycles, 1);
        v->state_latch = (uint8_t)((v->halt << 4) | (v->state_latch & 0xf));
        cycles += 8;
        // a state that leads back to itself with nothing done (the halted
        // machine's): the rest of the slice goes round it, so at once
        if (!st3 && v->state_latch == before && cycles < AVGDVG_SLICE) cycles += 8 * ((AVGDVG_SLICE - cycles + 7) / 8);
    }
    v->timer(v, AVGDVG_TIMER_RUN, AVGDVG_ATTOS * cycles, 0);
}

void avgdvg_halt_timer(avgdvg_t *v, int param) {
    v->halt = (uint8_t)param;
    v->sync_halt = (uint8_t)param;
}

void avgdvg_go(avgdvg_t *v) {
    if (v->type == AVGDVG_DVG) {               // dvg_vggo
        v->dvy = 0;
        v->op = 0;
    } else {                                    // avg_vggo
        v->pc = 0;
        v->sp = 0;
        if (v->type == AVGDVG_QUANTUM) v->nvect = 0;
    }
    if (v->sync_halt && v->nvect > 10 && v->clear_list) v->clear_list(v);
    vg_flush(v);
    avgdvg_halt_timer(v, 0);
    v->timer(v, AVGDVG_TIMER_RUN, 0, 0);
}

void avgdvg_reset(avgdvg_t *v) {
    if (v->type == AVGDVG_DVG) {               // dvg_vgrst
        v->state_latch = 0;
        v->dvy = 0;
        v->op = 0;
    } else {                                    // avg_vgrst
        v->state_latch = 0;
        v->bin_scale = 0;
        v->scale = 0;
        v->color = 0;
        if (v->type == AVGDVG_MHAVOC) v->enspkl = 0;
    }
    avgdvg_halt_timer(v, 1);
}
