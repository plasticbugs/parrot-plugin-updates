// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// uf2pick.h says what this is for.
#include "uf2pick.h"

#define MAGIC0     0x0A324655u
#define MAGIC1     0x9E5D5157u
#define MAGIC_END  0x0AB16F30u
#define F_NOT_MAIN 0x00000001u          // flags: not for the flash
#define F_FAMILY   0x00002000u          // flags: the family is given
#define ARM_S      0xE48BFF59u          // RP2350, Arm Secure: Parrot Wi-Fi's

static uint32_t get32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int uf2_pick(const uint8_t *b) {
    if (get32(b) != MAGIC0 || get32(b + 4) != MAGIC1 || get32(b + 508) != MAGIC_END) return UF2_BAD;
    const uint32_t flags = get32(b + 8), addr = get32(b + 12), size = get32(b + 16);
    if (size > 476 || get32(b + 20) >= get32(b + 24)) return UF2_BAD;
    if ((flags & F_NOT_MAIN) || !(flags & F_FAMILY) || get32(b + 28) != ARM_S) return UF2_SKIP;
    if (addr < UF2_FLASH || addr >= UF2_KEEP || size > UF2_KEEP - addr) return UF2_SKIP;
    return UF2_SEND;
}

void uf2_set_start(uf2_set_t *s) {
    s->n = s->total = 0;
    s->bad = false;
}

void uf2_set_add(uf2_set_t *s, const uint8_t *b) {
    const uint32_t no = get32(b + 20), total = get32(b + 24);
    if (s->n == 0) s->total = total;
    if (no != s->n || total != s->total) s->bad = true;
    s->n++;
}

bool uf2_set_whole(const uf2_set_t *s) { return !s->bad && s->n > 0 && s->n == s->total; }
