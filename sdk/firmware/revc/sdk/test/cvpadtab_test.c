// test/cvpadtab_test.c -- the pad table's reader (cvpadtab.c) given tables it
// must not believe, entries it must skip, and ops it must pass over:
//   - the table: a CRC that's wrong, a format it doesn't know, a header
//     too short, a length out of range; a longer header (a later format 1
//     table) still read
//   - an entry: one that needs a newer reader, a length past the table, a
//     name too long, too short or not ending in 0, an input part too long,
//     parts past the entry, an op past its part, an op it doesn't know
//     (skipped) or one it may pass over (CVPT_OP_OPTIONAL: read, and passed
//     over in the start and in the report), a vendor send too long or with
//     no vendor interface, a CAL with no WAIT before it, REPORT not first,
//     a button code out of range; the next entry for the same pad found
//     when one is skipped
//   - the match: VID:PID, the bcdDevice range's ends, the HID interface,
//     the commands interface
//   - 20,000 tables with bytes changed at random (their CRC made right):
//     found or not, every entry is started, sent replies and reports of
//     every length, with nothing read outside the table, a reply or a
//     report (AddressSanitizer)
//
//   cvpadtab_test padtable.bin
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cvpadtab.h"

static int fails;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);          \
            fails++;                                                     \
        }                                                                \
    } while (0)

static uint32_t crc32(const uint8_t *b, uint32_t n) {
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *b++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v), put16(p + 2, v >> 16); }
static void seal(uint8_t *t) { put32(t + 12, crc32(t + 16, cvpt_u32(t + 8) - 16)); }

// ---- tables made here ------------------------------------------------------------------
typedef struct {
    uint8_t need, flags, in_itf, cmd_itf, starts;
    uint16_t vid, pid, blo, bhi, reply_ms, quiet_ms;
    char name[24];
    int name_len;                       // 0: strlen + 1; -1: 0
    uint8_t in[300], st[600];
    int in_len, st_len;
} ent_t;

static void ent(ent_t *e, const char *name, uint16_t vid, uint16_t pid) {
    memset(e, 0, sizeof *e);
    snprintf(e->name, sizeof e->name, "%s", name);
    e->need = 1;
    e->vid = vid, e->pid = pid, e->bhi = 0xFFFF;
    e->in_itf = e->cmd_itf = 0xFF;
    e->starts = 3, e->reply_ms = 100;
}
static void op_to(uint8_t *buf, int *len, uint8_t code, const uint8_t *a, int n) {
    buf[(*len)++] = code;
    buf[(*len)++] = (uint8_t)n;
    memcpy(buf + *len, a, (size_t)n);
    *len += n;
}
#define IN(e, code, ...)                                                            \
    do {                                                                            \
        const uint8_t a_[] = {__VA_ARGS__};                                         \
        op_to((e)->in, &(e)->in_len, code, a_, sizeof a_);                          \
    } while (0)
#define ST(e, code, ...)                                                            \
    do {                                                                            \
        const uint8_t a_[] = {__VA_ARGS__};                                         \
        op_to((e)->st, &(e)->st_len, code, a_, sizeof a_);                          \
    } while (0)

// a plain HID pad: report 01, buttons at 1, a hat at 2, lx at 3
static void plain(ent_t *e, const char *name, uint16_t pid) {
    ent(e, name, 0x1234, pid);
    IN(e, CVPT_OP_REPORT, 0x01, 4);
    IN(e, CVPT_OP_BUTTONS, 1, 4, 5, 6, 7, 8, 9, 0xFF, 24);
    IN(e, CVPT_OP_HAT, 2, 0, 0);
    IN(e, CVPT_OP_STICK, 0, 3, 7, 128, 0, 127, 0, 0);
}

static int ent_bytes(const ent_t *e, uint8_t *o) {
    const int nl = e->name_len > 0 ? e->name_len : e->name_len < 0 ? 0 : (int)strlen(e->name) + 1;
    const int len = CVPT_E_NAME + nl + e->in_len + e->st_len;
    memset(o, 0, (size_t)len);
    put16(o, (uint32_t)len);
    o[CVPT_E_NEED] = e->need, o[CVPT_E_FLAGS] = e->flags;
    put16(o + CVPT_E_VID, e->vid), put16(o + CVPT_E_PID, e->pid);
    put16(o + CVPT_E_BCD_LO, e->blo), put16(o + CVPT_E_BCD_HI, e->bhi);
    o[CVPT_E_IN_ITF] = e->in_itf, o[CVPT_E_CMD_ITF] = e->cmd_itf, o[CVPT_E_STARTS] = e->starts;
    o[CVPT_E_NAME_LEN] = (uint8_t)nl;
    put16(o + CVPT_E_REPLY_MS, e->reply_ms), put16(o + CVPT_E_QUIET_MS, e->quiet_ms);
    o[CVPT_E_IN_LEN] = (uint8_t)e->in_len;
    put16(o + CVPT_E_START_LEN, (uint32_t)e->st_len);
    memcpy(o + CVPT_E_NAME, e->name, (size_t)nl);
    memcpy(o + CVPT_E_NAME + nl, e->in, (size_t)e->in_len);
    memcpy(o + CVPT_E_NAME + nl + e->in_len, e->st, (size_t)e->st_len);
    return len;
}

static uint8_t T[8192];
static uint32_t table_of(const ent_t *es, int n) {
    memset(T, 0, sizeof T);
    memcpy(T, "PADT", 4);
    T[4] = CVPT_FORMAT, T[5] = CVPT_HDR;
    put16(T + 6, (uint32_t)n);
    put16(T + 16, 1);
    uint32_t len = CVPT_HDR;
    for (int k = 0; k < n; k++) len += (uint32_t)ent_bytes(&es[k], T + len);
    put32(T + 8, len);
    seal(T);
    return len;
}

// the entry the table gives for a pad, its name ("" none)
static const char *found(const uint8_t *t, uint16_t vid, uint16_t pid, uint16_t bcd, uint8_t itf, bool cmd) {
    cvpt_use(t);
    const uint8_t *e = cvpt_find(vid, pid, bcd, itf, cmd);
    return e ? cvpt_name(e) : "";
}

// ---- a pad run on whatever the entry says ------------------------------------------------
static uint32_t rng = 1;
static uint32_t rnd(void) {
    rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
    return rng;
}
static int sends, sent_ep;
static uint8_t sent[CVPT_SEND_MAX];
static bool send_fn(void *ctx, uint8_t ep, const uint8_t *d, uint16_t len) {
    (void)ctx;
    if (len < 1 || len > CVPT_SEND_MAX || ep > CVPT_EP_CTRL) fails++, printf("FAIL a send of %u bytes to %u\n", len, ep);
    memcpy(sent, d, len);
    sent_ep = ep;
    sends++;
    return rnd() % 4 != 0;
}

// a reply or a report of exactly len bytes (malloc'd: a read past it is caught)
static void poke(cvpt_t *p, const uint8_t *e, uint32_t now) {
    const uint16_t len = (uint16_t)(rnd() % 90);
    uint8_t *r = malloc(len ? len : 1);
    for (int i = 0; i < len; i++) r[i] = (uint8_t)rnd();
    if (len && rnd() % 2) r[0] = sent[0];     // (looks like an answer, now and then)
    if (rnd() % 2) cvpt_reply(p, (uint8_t)(rnd() % 3), r, len, now);
    else cvpt_report(p, r, len, now);
    (void)e;
    free(r);
}

static void run_pad(const uint8_t *e, int ms) {
    cvpt_t p;
    uint32_t now = rnd();
    cvpt_init(&p, e, (uint8_t)(rnd() % 10), now);
    for (int i = 0; i < ms; i++) {
        now += 1000;
        cvpt_task(&p, now, send_fn, NULL);
        if (rnd() % 3 == 0) poke(&p, e, now);
        if (cvpt_waits(&p) > CVPT_SRC_CTRL) fails++, printf("FAIL waits %d\n", cvpt_waits(&p));
        (void)cvpt_step(&p);
        CHECK(p.state <= CVPT_GAVE_UP);
    }
}

// ---- the tests ---------------------------------------------------------------------------
static void test_table(const uint8_t *bin, uint32_t len) {
    static uint8_t t[8192];
    memcpy(t, bin, len);
    CHECK(cvpt_check(t) == len);
    CHECK(!strcmp(found(t, 0x057E, 0x2069, 0x0201, 0, false), "SWITCH 2 PRO"));
    CHECK(!strcmp(found(t, 0x057E, 0x2069, 0x0201, 1, true), "SWITCH 2 PRO"));
    CHECK(!strcmp(found(t, 0x057E, 0x2069, 0x0201, 1, false), ""));       // its reports on 0
    CHECK(!strcmp(found(t, 0x057E, 0x2069, 0x0201, 0, true), ""));        // its commands on 1
    CHECK(!strcmp(found(t, 0x057E, 0x2009, 0x0201, 0, false), ""));
    CHECK(!strcmp(found(NULL, 0x057E, 0x2069, 0x0201, 0, false), "") && cvpt_chosen() && !cvpt_table());

    t[100] ^= 1;                                                            // the CRC wrong
    CHECK(!cvpt_check(t) && !strcmp(found(t, 0x057E, 0x2069, 0x0201, 0, false), ""));
    t[100] ^= 1;
    t[4] = CVPT_FORMAT + 1;                                                 // a later format
    seal(t);
    CHECK(!cvpt_check(t));
    t[4] = CVPT_FORMAT;
    t[5] = CVPT_HDR - 1;                                                    // a header too short
    CHECK(!cvpt_check(t));
    t[5] = CVPT_HDR;
    put32(t + 8, CVPT_MAX_LEN + 1);                                         // too long
    CHECK(!cvpt_check(t));
    put32(t + 8, 10);                                                       // shorter than its header
    CHECK(!cvpt_check(t));
    put32(t + 8, len);
    memcpy(t, "PADS", 4);
    CHECK(!cvpt_check(t));
    memcpy(t, "PADT", 4);
    CHECK(cvpt_check(t) == len);

    // a longer header (a later table of the same format): its entries are where it says
    static uint8_t u[8192];
    memcpy(u, t, CVPT_HDR);
    memset(u + CVPT_HDR, 0xEE, 8);
    memcpy(u + CVPT_HDR + 8, t + CVPT_HDR, len - CVPT_HDR);
    u[5] = CVPT_HDR + 8;
    put32(u + 8, len + 8);
    seal(u);
    CHECK(cvpt_check(u) == len + 8 && !strcmp(found(u, 0x057E, 0x2069, 0x0201, 0, false), "SWITCH 2 PRO"));
}

static void test_entries(void) {
    ent_t e[3];
    uint32_t len;
    // as made: found; then a second entry for the same pad, after one that's skipped
    plain(&e[0], "ONE", 1);
    len = table_of(e, 1);
    CHECK(cvpt_check(T) == len && !strcmp(found(T, 0x1234, 1, 0x0100, 0, false), "ONE"));
    plain(&e[0], "FIRST", 1);
    plain(&e[1], "SECOND", 1);
    e[0].need = CVPT_VERSION + 1;
    table_of(e, 2);
    CHECK(!strcmp(found(T, 0x1234, 1, 0, 0, false), "SECOND"));
    e[0].need = CVPT_VERSION;
    table_of(e, 2);
    CHECK(!strcmp(found(T, 0x1234, 1, 0, 0, false), "FIRST"));

    // the match's ends
    plain(&e[0], "RANGE", 2);
    e[0].blo = 0x0100, e[0].bhi = 0x01FF, e[0].in_itf = 2;
    table_of(e, 1);
    CHECK(!strcmp(found(T, 0x1234, 2, 0x0100, 2, false), "RANGE") && !strcmp(found(T, 0x1234, 2, 0x01FF, 2, false), "RANGE"));
    CHECK(!*found(T, 0x1234, 2, 0x00FF, 2, false) && !*found(T, 0x1234, 2, 0x0200, 2, false));
    CHECK(!*found(T, 0x1234, 2, 0x0150, 1, false) && !*found(T, 0x1235, 2, 0x0150, 2, false));
    CHECK(!*found(T, 0x1234, 2, 0x0150, 2, true));                          // no commands interface

    // what makes an entry skipped (the next one for the pad, a good one, then)
    static const char *const what[] = {
        "a name of 17 characters", "a name of none", "a name with no 0", "an input part of 81 bytes",
        "an op past its part", "an op it doesn't know (input)", "an op it doesn't know (start)",
        "a vendor send of 33 bytes", "a vendor send with no vendor interface", "a vendor wait with no vendor interface",
        "a CAL with no WAIT before it", "REPORT not first", "a button past the last", "a send of none",
        "a light past the send", "a control request shorter than its setup", "a STICK of 9 bytes",
        "a hat shift of 8", "a WAIT with half a pair", "a CAL of another layout", "an entry past the table",
        "a start past the entry", "a send of 65 bytes",
    };
    const int nbad = (int)(sizeof what / sizeof what[0]);
    for (int k = 0; k < nbad; k++) {
        plain(&e[0], "SPOILT", 3);
        plain(&e[1], "GOOD", 3);
        ent_t *x = &e[0];
        bool past = false;              // the entry's length made wrong after it's built
        switch (k) {
        case 0: snprintf(x->name, sizeof x->name, "ABCDEFGHIJKLMNOPQ"); break;
        case 1: x->name_len = -1; break;
        case 2: x->name_len = 3; snprintf(x->name, sizeof x->name, "ABCD"); break;
        case 3: while (x->in_len < 81) IN(x, CVPT_OP_HAT | CVPT_OP_OPTIONAL, 0); x->in_len = 81; break;
        case 4: x->in[x->in_len - 9] = 9; break;                            // the STICK's n: past the part
        case 5: IN(x, 0x20, 1, 2); break;
        case 6: ST(x, 0x05, 1, 2); break;
        case 7: {
            x->cmd_itf = 1;
            uint8_t b[35] = {CVPT_EP_VOUT, 0xFF};
            op_to(x->st, &x->st_len, CVPT_OP_SEND, b, 35);
            break;
        }
        case 8: ST(x, CVPT_OP_SEND, CVPT_EP_VOUT, 0xFF, 1); break;
        case 9: ST(x, CVPT_OP_WAIT, CVPT_SRC_VIN, 0); break;
        case 10: ST(x, CVPT_OP_CAL, 0, 1, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF); break;
        case 11: x->in_len = 0; IN(x, CVPT_OP_HAT, 2, 0, 0); IN(x, CVPT_OP_REPORT, 1, 4); break;
        case 12: x->in[4 + 8] = GP_BUTTONS; break;                          // the BUTTONS' bit 7
        case 13: ST(x, CVPT_OP_SEND, CVPT_EP_HID_OUT, 0xFF); break;
        case 14: ST(x, CVPT_OP_SEND, CVPT_EP_HID_OUT, 2, 1, 2, 3, 4, 5, 6, 7, 8, 0x05, 0x00); break;
        case 15: ST(x, CVPT_OP_SEND, CVPT_EP_CTRL, 0xFF, 0xC1, 1, 0, 0, 0, 0, 4); break;
        case 16: x->in_len = 0; IN(x, CVPT_OP_REPORT, 1, 4); IN(x, CVPT_OP_STICK, 0, 3, 7, 128, 0, 127, 0, 0, 0); break;
        case 17: IN(x, CVPT_OP_STICK, 1, 3, 0x87, 128, 0, 127, 0, 0); break;
        case 18: ST(x, CVPT_OP_SEND, CVPT_EP_HID_OUT, 0xFF, 5); ST(x, CVPT_OP_WAIT, CVPT_SRC_HID, 0, 1); break;
        case 19:
            ST(x, CVPT_OP_SEND, CVPT_EP_HID_OUT, 0xFF, 5);
            ST(x, CVPT_OP_WAIT, CVPT_SRC_HID, 0);
            ST(x, CVPT_OP_CAL, 0, 2, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF);
            break;
        case 20: past = true; break;
        case 21: past = true; break;
        case 22: {
            uint8_t b[67] = {CVPT_EP_HID_OUT, 0xFF};
            op_to(x->st, &x->st_len, CVPT_OP_SEND, b, 67);
            break;
        }
        }
        uint32_t tl = table_of(e, 2);
        if (past) {
            const uint32_t l0 = cvpt_u16(T + CVPT_HDR);
            if (k == 20) {                                                  // the first entry alone, its length past the end
                put16(T + 6, 1);
                put16(T + CVPT_HDR, l0 + 1);
                tl = CVPT_HDR + l0;
                put32(T + 8, tl);
            } else {                                                        // its start's length past its own end
                put16(T + CVPT_HDR + CVPT_E_START_LEN, cvpt_u16(T + CVPT_HDR + CVPT_E_START_LEN) + 1);
            }
            seal(T);
        }
        const char *f = found(T, 0x1234, 3, 0, 0, false);
        const bool ok = k == 20 ? !*f : !strcmp(f, "GOOD");
        if (!ok) printf("FAIL %s: found \"%s\"\n", what[k], f), fails++;
        (void)tl;
    }

    // ops it may pass over: in the report (an extra STICK's place, say) and in the start
    plain(&e[0], "LATER", 4);
    IN(&e[0], CVPT_OP_STICK | CVPT_OP_OPTIONAL, 9, 9, 9);
    ST(&e[0], CVPT_OP_SEND, CVPT_EP_HID_OUT, 0xFF, 0x05, 0x01);
    ST(&e[0], 0x3F | CVPT_OP_OPTIONAL);
    ST(&e[0], CVPT_OP_SEND, CVPT_EP_HID_OUT, 0xFF, 0x05, 0x02);
    table_of(e, 1);
    CHECK(!strcmp(found(T, 0x1234, 4, 0, 0, false), "LATER"));
    const uint8_t *le = cvpt_find(0x1234, 4, 0, 0, false);
    cvpt_t p;
    sends = 0;
    rng = 1;
    cvpt_init(&p, le, 1, 0);
    bool sent2 = false;
    for (uint32_t t = 1000; t < 20000 && p.state == CVPT_STARTING; t += 1000) {
        cvpt_task(&p, t, send_fn, NULL);
        if (sends && sent[1] == 0x02) sent2 = true;
    }
    CHECK(p.state == CVPT_RUN && sent2 && cvpt_step(&p) == CVPT_STEP_RUN);
    const uint8_t r[4] = {0x01, 0x81, 0x02, 255};
    CHECK(cvpt_report(&p, r, 4, 30000) && p.pad.buttons == (GP_SOUTH | GP_RIGHT) && p.extra == 1 && p.pad.lx == 2047);
    // no start at all: started from the moment it's mounted
    plain(&e[0], "NO START", 5);
    table_of(e, 1);
    cvpt_use(T);
    cvpt_init(&p, cvpt_find(0x1234, 5, 0, 0, false), 1, 0);
    CHECK(p.state == CVPT_RUN && p.ready_us == 0);
}

// bytes changed at random, the CRC made right: nothing read outside the table
static void test_fuzz(const uint8_t *bin, uint32_t len, int runs) {
    int taken = 0;
    for (int run = 0; run < runs; run++) {
        uint8_t *t = malloc(len);
        memcpy(t, bin, len);
        const int n = 1 + (int)(rnd() % 8);
        for (int k = 0; k < n; k++) {
            const uint32_t at = rnd() % 3 ? 16 + rnd() % (len - 16) : 6 + rnd() % 2;    // (the count, now and then)
            t[at] = rnd() % 4 ? (uint8_t)rnd() : (uint8_t)(t[at] ^ (1u << (rnd() % 8)));
        }
        seal(t);
        cvpt_use(t);
        if (!cvpt_table()) {
            free(t);
            continue;
        }
        // every entry's own match, and those of the made-up pads
        const uint8_t *e = t + t[5], *end = t + len;
        for (unsigned k = cvpt_u16(t + 6); k-- && end - e >= CVPT_E_NAME && cvpt_u16(e) >= CVPT_E_NAME &&
                                           cvpt_u16(e) <= end - e;
             e += cvpt_u16(e)) {
            const uint16_t vid = cvpt_u16(e + CVPT_E_VID), pid = cvpt_u16(e + CVPT_E_PID);
            for (int cmd = 0; cmd < 2; cmd++) {
                const uint8_t *f = cvpt_find(vid, pid, cvpt_u16(e + CVPT_E_BCD_LO), cmd ? e[CVPT_E_CMD_ITF] : e[CVPT_E_IN_ITF],
                                             cmd);
                if (!f) continue;
                taken++;
                CHECK(f >= t + t[5] && f + cvpt_u16(f) <= end && strlen(cvpt_name(f)) < CVPT_NAME_MAX);
                run_pad(f, 300);
            }
        }
        free(t);
    }
    printf("cvpadtab_test: %d changed tables, %d entries taken and run\n", runs, taken);
}

static uint8_t *load(const char *path, uint32_t *len) {
    static uint8_t b[2][8192];
    static int k;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    *len = (uint32_t)fread(b[k], 1, sizeof b[k], f);
    fclose(f);
    return b[k++];
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: cvpadtab_test padtable.bin [more.bin ...]\n");
        return 2;
    }
    uint32_t len;
    const uint8_t *bin = load(argv[1], &len);
    if (!bin || cvpt_check(bin) != len) {
        printf("cvpadtab_test: %s didn't read\n", argv[1]);
        return 1;
    }
    test_table(bin, len);
    test_entries();
    test_fuzz(bin, len, 10000);
    for (int a = 2; a < argc; a++) {
        uint32_t l2;
        const uint8_t *b2 = load(argv[a], &l2);
        if (!b2 || cvpt_check(b2) != l2) {
            printf("cvpadtab_test: %s didn't read\n", argv[a]);
            return 1;
        }
        test_fuzz(b2, l2, 10000);
    }
    printf("cvpadtab_test: %s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
