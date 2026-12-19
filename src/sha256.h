// sha256.h -- SHA-256 in plain C, a piece at a time: for checking files on
// the card (the downloads are checked by the SDK's cvnet.c as they come).
// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    uint32_t fill;
} sha256_t;

void sha256_start(sha256_t *s);
void sha256_add(sha256_t *s, const void *data, uint32_t n);
void sha256_end(sha256_t *s, uint8_t out[32]);
