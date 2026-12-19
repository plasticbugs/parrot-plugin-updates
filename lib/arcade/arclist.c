// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// arclist.c -- see arclist.h. The list format is gbkernel.asm's: 1 lo hi n
// d*n a video RAM run, 2 n d*n sound bytes, 3 v r a register, 0 the end of
// the blank part and then of the list.
#include "arclist.h"

#include <string.h>

void arc_list_plain(arc_list_t *l, uint8_t *buf) { *l = (arc_list_t){buf, 0, ARC_START_T, 0, true}; }

void arc_list_b2b(arc_list_t *l, uint8_t *buf) {
    *l = (arc_list_t){buf, 0, 0, 0, true};
    arc_list_end_blank(l);
}

uint8_t *arc_list_run(arc_list_t *l, uint16_t vram, int n) {
    l->t += ARC_RUN_T + (uint32_t)n * (l->vblank ? ARC_BYTE_VB_T : ARC_BYTE_T);
    l->b[l->n++] = 1;
    l->b[l->n++] = (uint8_t)vram;
    l->b[l->n++] = (uint8_t)((vram >> 8 & 0x3F) | 0x40);
    l->b[l->n++] = (uint8_t)n;
    uint8_t *d = l->b + l->n;
    l->n += (size_t)n;
    return d;
}

void arc_list_run_bytes(arc_list_t *l, uint16_t vram, const uint8_t *d, int n) { memcpy(arc_list_run(l, vram, n), d, (size_t)n); }

void arc_list_psg(arc_list_t *l, const uint8_t *d, int n) {
    l->t += ARC_PSG_T + ARC_PSG_BYTE_T * (uint32_t)n;
    l->psg = (uint16_t)(l->psg + n);
    l->b[l->n++] = 2;
    l->b[l->n++] = (uint8_t)n;
    memcpy(l->b + l->n, d, (size_t)n);
    l->n += (size_t)n;
}

void arc_list_reg(arc_list_t *l, uint8_t reg, uint8_t v) {
    l->t += ARC_REG_T;
    l->b[l->n++] = 3;
    l->b[l->n++] = v;
    l->b[l->n++] = (uint8_t)(0x80 | (reg & 7));
}

void arc_list_end_blank(arc_list_t *l) {
    if (!l->vblank) return;
    l->vblank = false;
    l->t += ARC_END_VB_T;
    l->b[l->n++] = 0;
}

size_t arc_list_end(arc_list_t *l) {
    arc_list_end_blank(l);
    l->t += ARC_END_T;
    l->b[l->n++] = 0;
    return l->n;
}

int arc_list_room(const arc_list_t *l) {
    const int t = l->vblank ? ((int)ARC_VB_LIMIT - (int)l->t - ARC_END_VB_T - ARC_RUN_T) / ARC_BYTE_VB_T
                            : ((int)ARC_LIST_LIMIT - (int)l->t - ARC_END_T - ARC_RUN_T) / ARC_BYTE_T;
    return t < 0 ? 0 : t > 255 ? 255 : t;
}

// ---- lists with samples --------------------------------------------------------------
int arc_pcm_bytes(const arc_pcm_t *p, int k, uint8_t *b, int *taken) {
    int n = 0;
    for (int j = 0; j < p->ns; j++) b[n++] = p->s[k][j];
    // the rest of the chip's writes, a whole register write at a time, up
    // to 5 or 6 bytes a sample (so each sample's time stays short)
    while (*taken < p->nmore && n < 5) {
        int g = 1;
        while (*taken + g < p->nmore && !(p->more[*taken + g] & 0x80)) g++;
        if (n + g > 6) break;
        memcpy(b + n, p->more + *taken, (size_t)g);
        n += g;
        *taken += g;
    }
    return n;
}

int arc_pcm_align(int avail, int runs, int need) {
    const int base = avail - runs * ARC_RUN_T;
    int best = 0, best_left = 99;
    for (int r = 0; r < 3 && base - ARC_PSG_BYTE_T * r >= ARC_BYTE_T * need; r++) {
        const int left = (base - ARC_PSG_BYTE_T * r) % ARC_BYTE_T;
        if (left < best_left) {
            best_left = left;
            best = r;
        }
    }
    return best;
}

size_t arc_pcm_list(uint8_t *buf, const arc_pcm_t *p, arc_fill_fn fill, void *ctx) {
    arc_list_t l;
    arc_list_b2b(&l, buf);
    int taken = 0;
    for (int k = 0; k < ARC_PCM_N; k++) {
        uint8_t b[12];
        int n = arc_pcm_bytes(p, k, b, &taken);
        if (k + 1 < ARC_PCM_N) {
            const uint32_t until = arc_pcm_at(k + 1);
            const int avail = (int)until - (int)l.t - (ARC_PSG_T + ARC_PSG_BYTE_T * n);
            for (int r = arc_pcm_align(avail, 1, 1); r > 0; r--) b[n++] = p->s[k][p->ns - 1];   // (its last write again: no change)
            arc_list_psg(&l, b, n);
            fill(ctx, &l, until);
        } else {
            arc_list_psg(&l, b, n);
        }
    }
    return arc_list_end(&l);
}
