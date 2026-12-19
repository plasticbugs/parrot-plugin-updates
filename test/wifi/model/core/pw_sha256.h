/* A small portable SHA-256 (FIPS 180-4), for the terminal's get. */
#ifndef PW_SHA256_H
#define PW_SHA256_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    size_t n;
} pw_sha256_t;

void pw_sha256_init(pw_sha256_t *s);
void pw_sha256_update(pw_sha256_t *s, const uint8_t *p, size_t n);
void pw_sha256_final(pw_sha256_t *s, uint8_t out[32]);
/* 64 lowercase hex digits and a 0 */
void pw_sha256_hex(const uint8_t sum[32], char out[65]);

#endif
