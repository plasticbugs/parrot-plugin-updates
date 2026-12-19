// cvmidiq.c -- see cvmidiq.h. From the SCUMM plugin's midiq.c (0.2.21), with
// a sender for whole messages (cvmidiq_peek, cvmidiq_pop) and the clock.
#include "cvmidiq.h"

#include <string.h>

// the other side sees the bytes before the index that hands them over
// (MSVC, for the simulator on Windows: a compiler barrier, enough on x86)
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define FENCE() _ReadWriteBarrier()
#else
#define FENCE() __sync_synchronize()
#endif

void cvmidiq_init(cvmidiq_t *q, uint8_t *buf, uint32_t size) {
    memset(q, 0, sizeof *q);
    q->buf = buf;
    q->mask = size - 1;
}

static void put(cvmidiq_t *q, uint32_t at, const uint8_t *b, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) q->buf[(at + i) & q->mask] = b[i];
}

static void get(const cvmidiq_t *q, uint32_t at, uint8_t *b, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) b[i] = q->buf[(at + i) & q->mask];
}

// pre and post: a byte before and after the n bytes at msg (-1: none)
static bool push(cvmidiq_t *q, uint32_t stamp, int pre, const uint8_t *msg, uint32_t n, int post) {
    const uint32_t len = (uint32_t)(pre >= 0) + n + (uint32_t)(post >= 0);
    if (len == 0) return true;
    const uint32_t used = q->tail - q->head;
    if (len > 0xFFFF || len > q->mask + 1 || q->mask + 1 - used < CVMIDIQ_HEAD + len) {
        q->dropped++;
        return false;
    }
    // never back in time: a message made later goes out later
    if (q->any && (int32_t)(stamp - q->last) < 0) stamp = q->last;
    q->last = stamp;
    q->any = true;
    const uint8_t h[CVMIDIQ_HEAD] = {(uint8_t)stamp, (uint8_t)(stamp >> 8), (uint8_t)(stamp >> 16), (uint8_t)(stamp >> 24),
                                     (uint8_t)len, (uint8_t)(len >> 8)};
    uint32_t t = q->tail;
    put(q, t, h, CVMIDIQ_HEAD);
    t += CVMIDIQ_HEAD;
    if (pre >= 0) q->buf[t++ & q->mask] = (uint8_t)pre;
    put(q, t, msg, n);
    t += n;
    if (post >= 0) q->buf[t++ & q->mask] = (uint8_t)post;
    FENCE();
    q->tail = t;
    if (used + CVMIDIQ_HEAD + len > q->used_max) q->used_max = used + CVMIDIQ_HEAD + len;
    return true;
}

bool cvmidiq_push(cvmidiq_t *q, uint32_t stamp, const uint8_t *msg, uint32_t n) { return push(q, stamp, -1, msg, n, -1); }

bool cvmidiq_push_sysex(cvmidiq_t *q, uint32_t stamp, const uint8_t *body, uint32_t n) {
    return push(q, stamp, 0xF0, body, n, 0xF7);
}

// the header at h: the message's stamp and length
static void header(const cvmidiq_t *q, uint32_t h, uint32_t *stamp, uint32_t *len) {
    uint8_t hd[CVMIDIQ_HEAD];
    get(q, h, hd, CVMIDIQ_HEAD);
    *stamp = (uint32_t)hd[0] | (uint32_t)hd[1] << 8 | (uint32_t)hd[2] << 16 | (uint32_t)hd[3] << 24;
    *len = (uint32_t)hd[4] | (uint32_t)hd[5] << 8;
}

// a message begins to go out: how late it is, counted
static void begun(cvmidiq_t *q, uint32_t late) {
    if (late > q->late_max) q->late_max = late;
    if (late > CVMIDIQ_LATE_US) q->late++;
    q->sent++;
}

uint32_t cvmidiq_send(cvmidiq_t *q, uint32_t now, uint32_t lead, cvmidiq_write_t write, void *ctx) {
    uint32_t took_all = 0;
    for (;;) {
        uint32_t h = q->head;
        const uint32_t t = q->tail;
        if (t == h) break;
        FENCE();
        if (!q->left) {
            uint32_t stamp, len;
            header(q, h, &stamp, &len);
            const int32_t late = (int32_t)(now - (stamp + lead));
            if (late < 0) break;    // not yet
            begun(q, (uint32_t)late);
            q->left = len;
            h += CVMIDIQ_HEAD;
            q->head = h;
        }
        // the message's bytes, up to the end of the buffer at a time
        const uint32_t at = h & q->mask;
        uint32_t n = q->left;
        if (n > q->mask + 1 - at) n = q->mask + 1 - at;
        uint32_t took = write(q->buf + at, n, ctx);
        if (took > n) took = n;
        FENCE();
        q->head = h + took;
        q->left -= took;
        took_all += took;
        if (took < n) break;        // it's full: the rest the next time
    }
    return took_all;
}

int cvmidiq_peek(cvmidiq_t *q, uint32_t now, uint32_t lead, uint8_t *msg, uint32_t max) {
    const uint32_t h = q->head;
    if (q->tail == h || q->left) return 0;
    FENCE();
    uint32_t stamp, len;
    header(q, h, &stamp, &len);
    if ((int32_t)(now - (stamp + lead)) < 0) return 0;
    if (len > max) return -(int)len;
    get(q, h + CVMIDIQ_HEAD, msg, len);
    return (int)len;
}

void cvmidiq_pop(cvmidiq_t *q, uint32_t now, uint32_t lead) {
    const uint32_t h = q->head;
    if (q->tail == h || q->left) return;
    FENCE();
    uint32_t stamp, len;
    header(q, h, &stamp, &len);
    const int32_t late = (int32_t)(now - (stamp + lead));
    begun(q, late > 0 ? (uint32_t)late : 0);
    FENCE();
    q->head = h + CVMIDIQ_HEAD + len;
}

// ---- the clock ---------------------------------------------------------------------------

void cvmidi_clock_start(cvmidi_clock_t *c, uint32_t now, uint32_t period_us) {
    c->period = period_us ? period_us : 1;
    c->due = now + c->period;
    c->on = true;
}

bool cvmidi_clock_next(cvmidi_clock_t *c, uint32_t now, uint32_t *stamp) {
    if (!c->on || (int32_t)(now - c->due) < 0) return false;
    *stamp = c->due;
    c->due += c->period;
    return true;
}

uint32_t cvmidi_clock_stamp(const cvmidi_clock_t *c, uint32_t now) {
    return c->on && (int32_t)(c->due - now) < 0 ? c->due : now;
}
