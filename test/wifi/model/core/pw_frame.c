#include "pw_frame.h"
#include <string.h>

uint16_t pw_crc16(uint16_t crc, const uint8_t *p, size_t n)
{
    while (n--) {
        crc ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

size_t pw_frame_encode(uint8_t *out, uint8_t type, uint8_t tag,
                       const uint8_t *payload, uint16_t len)
{
    out[0] = PW_FRAME_START;
    out[1] = type;
    out[2] = tag;
    out[3] = (uint8_t)len;
    out[4] = (uint8_t)(len >> 8);
    if (len)
        memcpy(out + PW_FRAME_HDR, payload, len);
    uint16_t crc = pw_crc16(0xFFFF, out + 1, 4u + len);
    out[PW_FRAME_HDR + len] = (uint8_t)crc;
    out[PW_FRAME_HDR + len + 1] = (uint8_t)(crc >> 8);
    return PW_FRAME_HDR + len + 2u;
}

void pw_dec_init(pw_dec_t *d, pw_on_frame f, pw_on_byte b, void *ctx)
{
    memset(d, 0, sizeof *d);
    d->on_frame = f;
    d->on_byte = b;
    d->ctx = ctx;
}

static void drop(pw_dec_t *d, size_t n)
{
    memmove(d->buf, d->buf + n, d->len - n);
    d->len -= n;
}

/* Works through buf: bytes before a frame start go out as typing, whole
 * frames go out as frames, a bad frame start is dropped and the bytes after
 * it are looked at again. Stops when buf holds only an incomplete frame. */
static void process(pw_dec_t *d, uint32_t now)
{
    while (d->len) {
        if (d->buf[0] != PW_FRAME_START) {
            size_t i = 0;
            while (i < d->len && d->buf[i] != PW_FRAME_START) {
                if (d->on_byte)
                    d->on_byte(d->ctx, d->buf[i]);
                i++;
            }
            drop(d, i);
            d->since = now;
            continue;
        }
        if (d->len < PW_FRAME_HDR)
            return;
        uint16_t n = (uint16_t)(d->buf[3] | (d->buf[4] << 8));
        if (n > 1024) {
            d->bad++;
            drop(d, 1);
            d->since = now;
            continue;
        }
        size_t whole = PW_FRAME_HDR + (size_t)n + 2;
        if (d->len < whole)
            return;
        uint16_t crc = pw_crc16(0xFFFF, d->buf + 1, 4u + n);
        uint16_t got = (uint16_t)(d->buf[PW_FRAME_HDR + n] | (d->buf[PW_FRAME_HDR + n + 1] << 8));
        if (crc != got) {
            d->bad++;
            drop(d, 1);
            d->since = now;
            continue;
        }
        if (d->on_frame)
            d->on_frame(d->ctx, d->buf[1], d->buf[2], d->buf + PW_FRAME_HDR, n);
        drop(d, whole);
        d->since = now;
    }
}

void pw_dec_feed(pw_dec_t *d, const uint8_t *p, size_t n, uint32_t now)
{
    while (n) {
        /* Fast path: no frame in progress, so plain bytes are typing. */
        if (d->len == 0 && *p != PW_FRAME_START) {
            if (d->on_byte)
                d->on_byte(d->ctx, *p);
            p++;
            n--;
            continue;
        }
        if (d->len == 0)
            d->since = now;
        /* process() never leaves more than one incomplete frame, so there
         * is always room for the next byte. */
        d->buf[d->len++] = *p++;
        n--;
        process(d, now);
    }
}

void pw_dec_tick(pw_dec_t *d, uint32_t now, uint32_t timeout_ms)
{
    if (d->len && (int32_t)(now - d->since) >= (int32_t)timeout_ms) {
        d->bad++;
        drop(d, 1);
        d->since = now;
        process(d, now);
    }
}
