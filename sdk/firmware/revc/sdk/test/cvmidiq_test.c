// cvmidiq_test.c -- the timed MIDI queue and its clock (cvmidiq.h) on the
// Mac (test/run.sh): messages held until stamp + lead and then sent whole
// and in order, stamps that never go back, part-taken messages, the buffer's
// wrap and the clock's, a full queue, whole-message sending, the clock's
// steps, and a long run of music from a loop with busy stretches, which must
// come out on time while the stretches are shorter than the lead.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cvmidiq.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// a write() that keeps what it's given, taking at most `room` bytes a call
typedef struct {
    uint8_t out[1 << 16];
    uint32_t n;
    uint32_t room;                  // 0: all of it
} sink_t;

static uint32_t take(const uint8_t *b, uint32_t n, void *ctx) {
    sink_t *s = ctx;
    if (s->room && n > s->room) n = s->room;
    if (s->n + n > sizeof s->out) n = (uint32_t)sizeof s->out - s->n;
    memcpy(s->out + s->n, b, n);
    s->n += n;
    return n;
}

static void test_basics(void) {
    uint8_t buf[256];
    cvmidiq_t q;
    cvmidiq_init(&q, buf, sizeof buf);
    sink_t s = {.n = 0};
    CHECK(cvmidiq_send(&q, 0, 0, take, &s) == 0 && s.n == 0);

    const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0};
    CHECK(cvmidiq_push(&q, 1000, on, 3));
    CHECK(cvmidiq_push(&q, 2000, off, 3));
    CHECK(cvmidiq_used(&q) == 2 * (CVMIDIQ_HEAD + 3));
    // lead 500: the first at 1500, the second at 2500
    CHECK(cvmidiq_send(&q, 1499, 500, take, &s) == 0);
    CHECK(cvmidiq_send(&q, 1500, 500, take, &s) == 3 && s.n == 3 && !memcmp(s.out, on, 3));
    CHECK(cvmidiq_send(&q, 2499, 500, take, &s) == 0);
    CHECK(cvmidiq_send(&q, 2500, 500, take, &s) == 3 && !memcmp(s.out + 3, off, 3));
    CHECK(cvmidiq_used(&q) == 0 && q.sent == 2 && q.late == 0 && q.late_max == 0);

    // an empty message queues nothing
    CHECK(cvmidiq_push(&q, 3000, on, 0) && cvmidiq_used(&q) == 0);

    // a stamp before the last one pushed goes out after it, at the last's time
    s.n = 0;
    CHECK(cvmidiq_push(&q, 5000, on, 3));
    CHECK(cvmidiq_push(&q, 4000, off, 3));
    CHECK(cvmidiq_send(&q, 4999, 0, take, &s) == 0);
    CHECK(cvmidiq_send(&q, 5000, 0, take, &s) == 6 && !memcmp(s.out, on, 3) && !memcmp(s.out + 3, off, 3));

    // a SysEx without its F0 and F7: they're added
    s.n = 0;
    const uint8_t body[4] = {0x41, 0x10, 0x16, 0x12};
    CHECK(cvmidiq_push_sysex(&q, 6000, body, 4));
    CHECK(cvmidiq_send(&q, 6000, 0, take, &s) == 6);
    CHECK(s.out[0] == 0xF0 && !memcmp(s.out + 1, body, 4) && s.out[5] == 0xF7);

    // late: counted past CVMIDIQ_LATE_US, and the most kept
    q.late = q.late_max = 0;
    s.n = 0;
    CHECK(cvmidiq_push(&q, 10000, on, 3));
    CHECK(cvmidiq_send(&q, 10000 + 100 + CVMIDIQ_LATE_US, 100, take, &s) == 3);
    CHECK(q.late == 0 && q.late_max == CVMIDIQ_LATE_US);
    CHECK(cvmidiq_push(&q, 20000, on, 3));
    CHECK(cvmidiq_send(&q, 20000 + CVMIDIQ_LATE_US + 1, 0, take, &s) == 3);
    CHECK(q.late == 1 && q.late_max == CVMIDIQ_LATE_US + 1);
}

// a write() that takes a byte at a time: a message goes out over several
// calls, and the next one waits for it even when it's due
static void test_partial(void) {
    uint8_t buf[128];
    cvmidiq_t q;
    cvmidiq_init(&q, buf, sizeof buf);
    sink_t s = {.n = 0, .room = 1};
    const uint8_t a[3] = {0x90, 1, 2}, b[2] = {0xC0, 5};
    CHECK(cvmidiq_push(&q, 0, a, 3) && cvmidiq_push(&q, 0, b, 2));
    // each call: until write() takes less than it was given
    uint32_t calls = 0;
    while (s.n < 5 && calls < 20) {
        cvmidiq_send(&q, 0, 0, take, &s);
        calls++;
    }
    CHECK(s.n == 5 && !memcmp(s.out, a, 3) && !memcmp(s.out + 3, b, 2));
    CHECK(calls >= 3);
    CHECK(cvmidiq_used(&q) == 0 && q.left == 0 && q.sent == 2);

    // a message that has begun finishes even though the next isn't due:
    // only the start of a message waits for its time
    s.n = 0;
    s.room = 2;
    const uint8_t c[3] = {0xB0, 7, 100};
    CHECK(cvmidiq_push(&q, 100, c, 3) && cvmidiq_push(&q, 900, a, 3));
    CHECK(cvmidiq_send(&q, 100, 0, take, &s) == 2);
    CHECK(cvmidiq_send(&q, 101, 0, take, &s) == 1 && s.n == 3 && !memcmp(s.out, c, 3));
    CHECK(cvmidiq_send(&q, 102, 0, take, &s) == 0 && cvmidiq_used(&q) == CVMIDIQ_HEAD + 3);
    // a write() that takes nothing (full) leaves it all for later
    s.room = 0;
    sink_t full = {.n = sizeof full.out};
    CHECK(cvmidiq_send(&q, 900, 0, take, &full) == 0 && q.left == 3);
    CHECK(cvmidiq_send(&q, 901, 0, take, &s) == 3 && !memcmp(s.out + 3, a, 3));
}

// the buffer's end: messages split across it come out whole, and a full
// queue drops whole messages, never part of one
static void test_wrap_and_full(void) {
    uint8_t buf[64];
    cvmidiq_t q;
    cvmidiq_init(&q, buf, sizeof buf);
    sink_t s = {.n = 0};
    uint8_t want[4096];
    uint32_t nwant = 0;
    srand(1);
    for (int i = 0; i < 500; i++) {
        uint8_t m[20];
        const uint32_t n = 1 + (uint32_t)(rand() % 20);
        for (uint32_t k = 0; k < n; k++) m[k] = (uint8_t)rand();
        if (cvmidiq_push(&q, (uint32_t)i, m, n)) {
            if (nwant + n <= sizeof want) {
                memcpy(want + nwant, m, n);
                nwant += n;
            }
        }
        if (i % 3 == 0) cvmidiq_send(&q, (uint32_t)i, 0, take, &s);
        if (nwant >= sizeof want - 64) break;
    }
    cvmidiq_send(&q, 100000, 0, take, &s);
    CHECK(s.n == nwant && !memcmp(s.out, want, nwant));
    CHECK(cvmidiq_used(&q) == 0);
    CHECK(q.used_max <= sizeof buf);

    // full: the next message is dropped whole and counted
    cvmidiq_init(&q, buf, sizeof buf);
    const uint8_t m[20] = {0x90};
    int pushed = 0;
    while (cvmidiq_push(&q, 0, m, 20)) pushed++;
    CHECK(pushed == 64 / (CVMIDIQ_HEAD + 20));
    CHECK(q.dropped == 1);
    CHECK(cvmidiq_used(&q) == (uint32_t)pushed * (CVMIDIQ_HEAD + 20));
    // a message bigger than the whole buffer is dropped too
    uint8_t big[100] = {0xF0};
    cvmidiq_init(&q, buf, sizeof buf);
    CHECK(!cvmidiq_push(&q, 0, big, sizeof big) && q.dropped == 1 && cvmidiq_used(&q) == 0);
}

// stamps and the clock across time_us_32()'s wrap
static void test_time_wrap(void) {
    uint8_t buf[128];
    cvmidiq_t q;
    cvmidiq_init(&q, buf, sizeof buf);
    sink_t s = {.n = 0};
    const uint8_t on[3] = {0x90, 60, 100};
    const uint32_t t0 = 0xFFFFFF00u;
    CHECK(cvmidiq_push(&q, t0, on, 3));
    CHECK(cvmidiq_push(&q, t0 + 0x200, on, 3));    // past the wrap: 0x100
    CHECK(cvmidiq_send(&q, t0 + 0x7F, 0x80, take, &s) == 0);
    CHECK(cvmidiq_send(&q, t0 + 0x80, 0x80, take, &s) == 3);
    CHECK(cvmidiq_send(&q, 0x17F, 0x80, take, &s) == 0);
    CHECK(cvmidiq_send(&q, 0x180, 0x80, take, &s) == 3);
    // a stamp just past the wrap is later than one just before it
    cvmidiq_init(&q, buf, sizeof buf);
    CHECK(cvmidiq_push(&q, 0xFFFFFFF0u, on, 3) && q.last == 0xFFFFFFF0u);
    CHECK(cvmidiq_push(&q, 0x10, on, 3) && q.last == 0x10);
    CHECK(cvmidiq_push(&q, 0xFFFFFFF8u, on, 3) && q.last == 0x10);   // (before it: moved up)
    cvmidi_clock_t c;
    cvmidi_clock_start(&c, 0xFFFFFFF0u, 0x20);
    uint32_t t;
    CHECK(!cvmidi_clock_next(&c, 0x0F, &t));
    CHECK(cvmidi_clock_next(&c, 0x10, &t) && t == 0x10);
}

// whole messages: peek, pop, too big, and late counted at pop
static void test_peek_pop(void) {
    uint8_t buf[256];
    cvmidiq_t q;
    cvmidiq_init(&q, buf, sizeof buf);
    uint8_t m[8];
    CHECK(cvmidiq_peek(&q, 0, 0, m, sizeof m) == 0);
    const uint8_t a[3] = {0x90, 64, 1}, big[12] = {0xF0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0xF7};
    CHECK(cvmidiq_push(&q, 100, a, 3) && cvmidiq_push(&q, 200, big, 12) && cvmidiq_push(&q, 300, a, 3));
    CHECK(cvmidiq_peek(&q, 149, 50, m, sizeof m) == 0);
    CHECK(cvmidiq_peek(&q, 150, 50, m, sizeof m) == 3 && !memcmp(m, a, 3));
    CHECK(cvmidiq_peek(&q, 150, 50, m, sizeof m) == 3);    // still there until popped
    cvmidiq_pop(&q, 160, 50);
    CHECK(q.sent == 1 && q.late_max == 10);
    CHECK(cvmidiq_peek(&q, 249, 50, m, sizeof m) == 0);
    CHECK(cvmidiq_peek(&q, 250, 50, m, sizeof m) == -12);    // too big for m
    uint8_t m2[12];
    CHECK(cvmidiq_peek(&q, 250, 50, m2, sizeof m2) == 12 && !memcmp(m2, big, 12));
    cvmidiq_pop(&q, 250 + 50 + CVMIDIQ_LATE_US + 1, 50);    // waited for room
    CHECK(q.late == 1);
    CHECK(cvmidiq_peek(&q, 400, 50, m, sizeof m) == 3);
    cvmidiq_pop(&q, 400, 50);
    CHECK(cvmidiq_used(&q) == 0 && q.sent == 3);
    cvmidiq_pop(&q, 400, 50);                                // empty: nothing
    CHECK(q.sent == 3);
}

static void test_clock(void) {
    cvmidi_clock_t c = {0};
    uint32_t t = 0;
    CHECK(!cvmidi_clock_next(&c, 1000000, &t));             // not started
    CHECK(cvmidi_clock_stamp(&c, 1234) == 1234);
    cvmidi_clock_start(&c, 1000, 10000);
    CHECK(!cvmidi_clock_next(&c, 10999, &t));
    CHECK(cvmidi_clock_stamp(&c, 10999) == 10999);          // not behind: now
    // busy until 35000: three steps at once, each at its own time
    uint32_t got[8];
    int n = 0;
    while (n < 8 && cvmidi_clock_next(&c, 35000, &t)) got[n++] = t;
    CHECK(n == 3 && got[0] == 11000 && got[1] == 21000 && got[2] == 31000);
    CHECK(cvmidi_clock_stamp(&c, 35000) == 35000);
    // behind: a message from outside the steps takes the first step still to run
    CHECK(cvmidi_clock_stamp(&c, 50000) == 41000);
    cvmidi_clock_stop(&c);
    CHECK(!cvmidi_clock_next(&c, 50000, &t) && cvmidi_clock_stamp(&c, 50000) == 50000);
}

// A minute of music: a step every 10 ms with a note on or off, from a loop
// that is sometimes busy for up to busy_max; the timer every 1 ms sends what's
// due with the lead. Returns the queue's late_max; *bad if anything came out
// out of order, or was lost.
static uint32_t run_music(uint32_t lead, uint32_t busy_max, uint32_t seed, bool *bad) {
    static uint8_t buf[4096];
    cvmidiq_t q;
    cvmidiq_init(&q, buf, sizeof buf);
    static sink_t s;
    s.n = 0;
    s.room = 0;
    cvmidi_clock_t c;
    uint32_t now = 0x7FFFF000u, loop_free = now;       // (across bit 31 for good measure)
    cvmidi_clock_start(&c, now, 10000);
    srand(seed);
    uint8_t note = 0;
    uint32_t made = 0;
    for (uint32_t ms = 0; ms < 60000; ms++, now += 1000) {
        if ((int32_t)(now - loop_free) >= 0) {
            // the loop's turn: the steps that are due, then perhaps a busy stretch
            uint32_t t;
            while (cvmidi_clock_next(&c, now, &t)) {
                const uint8_t m[3] = {(uint8_t)(note & 1 ? 0x80 : 0x90), (uint8_t)(note & 0x7F), 100};
                if (cvmidiq_push(&q, t, m, 3)) made++;
                note++;
            }
            const uint32_t busy = rand() % 4 == 0 ? (uint32_t)(rand() % (busy_max + 1)) : 0;
            loop_free = now + busy;
        }
        cvmidiq_send(&q, now, lead, take, &s);         // the 1 ms timer
    }
    for (uint32_t ms = 0; ms < lead / 1000 + 100; ms++, now += 1000)   // the timer goes on to the end
        cvmidiq_send(&q, now, lead, take, &s);
    *bad = q.dropped != 0 || s.n != made * 3;
    for (uint32_t i = 0; i < made && !*bad; i++)
        if (s.out[3 * i + 1] != (uint8_t)(i & 0x7F) || s.out[3 * i] != (i & 1 ? 0x80 : 0x90)) *bad = true;
    return q.late_max;
}

static void test_music(void) {
    bool bad;
    // stretches up to 95 ms (the SCUMM engine's longest seen) under a 150 ms lead: on time
    uint32_t late = run_music(150000, 95000, 7, &bad);
    CHECK(!bad);
    CHECK(late <= 1000);
    // with no lead the same loop makes the notes late, by up to a stretch
    late = run_music(0, 95000, 7, &bad);
    CHECK(!bad);
    CHECK(late > 50000);
    // stretches longer than the lead: late, but still in order and none lost
    late = run_music(20000, 95000, 9, &bad);
    CHECK(!bad && late > 1000);
}

int main(void) {
    test_basics();
    test_partial();
    test_wrap_and_full();
    test_time_wrap();
    test_peek_pop();
    test_clock();
    test_music();
    printf("cvmidiq: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
