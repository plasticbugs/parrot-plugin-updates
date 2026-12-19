/* Parrot Wi-Fi frames: CRC, encoder and a streaming decoder with resync. */
#ifndef PW_FRAME_H
#define PW_FRAME_H

#include <stdint.h>
#include <stddef.h>

#define PW_FRAME_START  0xA5
#define PW_FRAME_HDR    5
#define PW_FRAME_MAX    (PW_FRAME_HDR + 1024 + 2)

/* CRC-16/CCITT-FALSE: start with 0xFFFF. */
uint16_t pw_crc16(uint16_t crc, const uint8_t *p, size_t n);

/* Writes a whole frame (PW_FRAME_HDR + len + 2 bytes) to out. */
size_t pw_frame_encode(uint8_t *out, uint8_t type, uint8_t tag,
                       const uint8_t *payload, uint16_t len);

typedef void (*pw_on_frame)(void *ctx, uint8_t type, uint8_t tag,
                            const uint8_t *payload, uint16_t len);
typedef void (*pw_on_byte)(void *ctx, uint8_t b);   /* a byte outside frames */

typedef struct {
    uint8_t buf[PW_FRAME_MAX];
    size_t len;
    uint32_t since;         /* when the frame start in buf[0] came */
    pw_on_frame on_frame;
    pw_on_byte on_byte;
    void *ctx;
    uint32_t bad;           /* frame starts dropped (bad length or CRC) */
} pw_dec_t;

void pw_dec_init(pw_dec_t *d, pw_on_frame f, pw_on_byte b, void *ctx);
void pw_dec_feed(pw_dec_t *d, const uint8_t *p, size_t n, uint32_t now);
/* Drops a frame start that has waited timeout_ms for the rest of its frame. */
void pw_dec_tick(pw_dec_t *d, uint32_t now, uint32_t timeout_ms);

#endif
