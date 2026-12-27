/* Printing (PROTOCOL.md "Print"): the printers on the home network that take
 * AirPrint's raster, what one of them says of itself, and a page sent to it.
 * The cart makes the raster (image/urf) and gets plain numbers back. The IPP
 * is here: RFC 8010 (the encoding), RFC 8011 (the operations), RFC 7472
 * (ipps), PWG 5100.x for media names. Plain ipp first, ipps if the
 * printer has only that or asks for it. */
#include "pw.h"
#include "pw_int.h"
#include "pw_browse.h"
#include "pw_http.h"
#include "pw_plat.h"
#include "pw_tls.h"
#include <string.h>
#include <stdio.h>

#define CONNECT_MS  10000u
#define ANSWER_MS   30000u      /* a question's answer; a handshake's next bytes */
#define TAKE_MS     120000u     /* a printer that takes no more of a page: it may be printing the last one */
#define DONE_MS     120000u     /* its answer to a whole page */
#define CART_MS     30000u      /* the cart sends nothing of a page */
#define OUT_MAX     1400u

enum { OP_NONE, OP_OPEN, OP_JOB, OP_STATUS };
enum { X_IDLE, X_LOOK, X_CONNECT, X_TLS, X_SEND, X_HEAD, X_BODY };

/* an IPP answer, a byte at a time: only what's asked for below is kept */
typedef struct {
    uint8_t state, tag, over;
    uint8_t depth;              /* in a collection */
    uint16_t left, at;
    uint16_t status;
    uint8_t ended, broken;
    char name[32], value[64];
} ipp_t;

static struct {
    uint8_t op, tag, x;
    uint8_t secure, tried;      /* over TLS now; bit 0 ipp was tried, bit 1 ipps */
    uint8_t opened;             /* P is good: OPEN ended well */
    uint8_t fresh;              /* P was asked for again for this one */
    pw_printer_t p;
    int conn;
    pw_tls_t *tls;
    uint32_t rx;
    uint32_t began, quiet;
    pw_http_t http;
    ipp_t ipp;
    uint8_t raw[512];
    char out[OUT_MAX];          /* what's being written, from off to len */
    uint16_t out_len, out_off;
    /* what the printer said */
    uint8_t state, accepting, jstate;
    uint16_t reasons;
    uint8_t urf, grey, colour, mono;
    uint8_t rs[4];              /* its raster's resolutions / 10, at most 4 */
    uint8_t media, sheets;      /* its default, and what it can take (bits) */
    int32_t job;
    /* a page */
    uint8_t started, ending, last, early;
    uint32_t heard;
    uint16_t in, fill;          /* the ring: where the next is taken, how much is there */
    uint32_t told;              /* taken and not yet told */
    uint8_t ring[PW_PRINT_WINDOW];
} P = { .conn = -1 };

/* ---- the frames ---- */

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xFFFF); put16(p + 2, v >> 16); }

static void shut(void)
{
    if (P.tls)
        pw_tls_close(P.tls);
    P.tls = NULL;
    if (P.conn >= 0)
        plat_tcp_close(P.conn);
    P.conn = -1;
    P.x = X_IDLE;
}

static void end(int result, int32_t detail)
{
    uint8_t r[24];
    char line[96];
    shut();
    pw_browse_ask_stop();
    int op = P.op;
    P.op = OP_NONE;
    if (op == OP_NONE)
        return;
    if (op == OP_OPEN)
        P.opened = result == PW_PR_OK;
    memset(r, 0, sizeof r);
    r[0] = (uint8_t)result;
    put32(r + 1, (uint32_t)detail);
    r[5] = (uint8_t)(P.secure ? 1 : 0);
    r[6] = P.state;
    r[7] = P.accepting;
    put16(r + 8, P.reasons);
    if (op == OP_OPEN) {
        r[10] = P.grey ? 1 : 0;
        r[11] = P.media;
        r[12] = P.sheets;
        memcpy(r + 13, P.rs, 4);
        pw_send_frame(PW_R_PRINT_OPEN, P.tag, r, 17);
    } else {
        r[10] = P.jstate;
        put32(r + 11, (uint32_t)P.job);
        pw_send_frame(op == OP_JOB ? PW_R_PRINT_JOB : PW_R_PRINT_STATUS, P.tag, r, 15);
    }
    snprintf(line, sizeof line, "print: %s ended, result %d, detail %ld, printer state %d, reasons %04x, job %ld state %d",
             op == OP_OPEN ? "open" : op == OP_JOB ? "job" : "status", result, (long)detail, P.state, P.reasons, (long)P.job, P.jstate);
    plat_log(line);
}

/* ---- an IPP request ---- */

static size_t s_at;             /* in P.out */
static void raw(const void *b, size_t n)
{
    if (s_at + n <= OUT_MAX)
        memcpy(P.out + s_at, b, n);
    s_at += n;
}
static void be(uint32_t v, int n)
{
    uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    raw(b + 4 - n, (size_t)n);
}
static void attr(int tag, const char *name, const char *value)
{
    be((uint32_t)tag, 1);
    be((uint32_t)strlen(name), 2);
    raw(name, strlen(name));
    be((uint32_t)strlen(value), 2);
    raw(value, strlen(value));
}
static const char *const MEDIA[] = { "", "na_letter_8.5x11in", "iso_a4_210x297mm", "na_legal_8.5x14in" };

/* the request's head and its attributes, into P.out; body_len -1: a page
 * follows, in chunks */
static void request(int op, int media)
{
    static char body[1000];
    char uri[160];
    s_at = 0;
    be(0x0101, 2);              /* IPP/1.1, which every version answers */
    be(op == OP_JOB ? 0x0002 : op == OP_STATUS ? 0x0009 : 0x000B, 2);
    be(1, 4);
    be(0x01, 1);
    attr(0x47, "attributes-charset", "utf-8");
    attr(0x48, "attributes-natural-language", "en");
    snprintf(uri, sizeof uri, "%s://%s:%u/%s", P.secure ? "ipps" : "ipp", P.p.host, P.p.port[P.secure], P.p.path[P.secure]);
    attr(0x45, "printer-uri", uri);
    if (op == OP_STATUS) {
        be(0x21, 1);
        be(6, 2);
        raw("job-id", 6);
        be(4, 2);
        be((uint32_t)P.job, 4);
    }
    attr(0x42, "requesting-user-name", "Macintosh");
    if (op == OP_JOB) {
        attr(0x42, "job-name", "Macintosh page");
        attr(0x49, "document-format", "image/urf");
        be(0x02, 1);
        attr(0x44, "media", MEDIA[media]);
        attr(0x44, "sides", "one-sided");
        if (P.mono)
            attr(0x44, "print-color-mode", "monochrome");
    } else if (op == OP_STATUS) {
        attr(0x44, "requested-attributes", "job-state");
    } else {
        attr(0x44, "requested-attributes", "printer-state");
        static const char *const more[] = { "printer-state-reasons", "printer-is-accepting-jobs", "document-format-supported",
                                            "urf-supported", "media-default", "media-supported", "print-color-mode-supported" };
        for (unsigned i = 0; i < sizeof more / sizeof *more; i++)
            attr(0x44, "", more[i]);
    }
    be(0x03, 1);
    size_t n = s_at;
    memcpy(body, P.out, n);
    int k = snprintf(P.out, OUT_MAX, "POST /%s HTTP/1.1\r\nHost: %s:%u\r\nUser-Agent: " PW_USER_AGENT "\r\nContent-Type: application/ipp\r\nAccept: application/ipp\r\nConnection: close\r\n",
                     P.p.path[P.secure], P.p.host, P.p.port[P.secure]);
    if (op == OP_JOB)
        k += snprintf(P.out + k, OUT_MAX - (size_t)k, "Transfer-Encoding: chunked\r\n\r\n%x\r\n", (unsigned)n);
    else
        k += snprintf(P.out + k, OUT_MAX - (size_t)k, "Content-Length: %u\r\n\r\n", (unsigned)n);
    memcpy(P.out + k, body, n);
    k += (int)n;
    if (op == OP_JOB) {
        memcpy(P.out + k, "\r\n", 2);
        k += 2;
    }
    P.out_len = (uint16_t)k;
    P.out_off = 0;
}
/* (the longest: a 63-letter host twice, a 63-letter path twice and the
 * attributes, well under both sizes) */
typedef char print_fits[OUT_MAX >= 1000 + 400 ? 1 : -1];

/* ---- its answer ---- */

static int is(const char *a, const char *b) { return !strcmp(a, b); }
static int begins(const char *a, const char *b) { return !strncmp(a, b, strlen(b)); }

static uint8_t media_of(const char *v)
{
    for (int i = 1; i < 4; i++)
        if (is(v, MEDIA[i]))
            return (uint8_t)i;
    return 0;
}
static uint16_t reason_of(const char *v)
{
    static const struct { const char *is; uint16_t bit; } R[] = {
        { "media-empty", PW_PN_PAPER }, { "media-needed", PW_PN_PAPER }, { "input-tray-missing", PW_PN_PAPER },
        { "media-jam", PW_PN_JAM }, { "cover-open", PW_PN_COVER }, { "door-open", PW_PN_COVER }, { "interlock-open", PW_PN_COVER },
        { "marker-supply-empty", PW_PN_INK }, { "marker-supply-missing", PW_PN_INK }, { "toner-empty", PW_PN_INK },
        { "paused", PW_PN_PAUSED }, { "output-area-full", PW_PN_FULL }, { "output-tray-missing", PW_PN_FULL },
        { "shutdown", PW_PN_OTHER },
    };
    size_t n = strlen(v);
    if ((n > 8 && is(v + n - 8, "-warning")) || (n > 7 && is(v + n - 7, "-report")))
        return 0;
    for (unsigned i = 0; i < sizeof R / sizeof *R; i++)
        if (begins(v, R[i].is))
            return R[i].bit;
    return n > 6 && is(v + n - 6, "-error") ? PW_PN_OTHER : 0;
}
static void on_urf(const char *v)
{
    if (is(v, "W8"))
        P.grey = 1;
    else if (is(v, "SRGB24"))
        P.colour = 1;
    else if (begins(v, "RS")) {
        unsigned k = 0, r = 0;
        for (v += 2;; v++) {
            if (*v >= '0' && *v <= '9') { r = r * 10 + (unsigned)(*v - '0'); if (r > 2400) r = 2400; continue; }
            if (r >= 100 && r <= 2400 && k < 4)
                P.rs[k++] = (uint8_t)(r / 10);
            r = 0;
            if (*v != '-')
                break;
        }
    }
}
static void on_value(ipp_t *a)
{
    const char *n = a->name;
    const uint8_t *b = (const uint8_t *)a->value;
    int32_t v = (int32_t)((uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]);
    if (is(n, "printer-state") && a->at == 4) P.state = (uint8_t)v;
    else if (is(n, "printer-state-reasons")) P.reasons |= reason_of(a->value);
    else if (is(n, "printer-is-accepting-jobs") && a->at == 1) P.accepting = b[0];
    else if (is(n, "document-format-supported")) P.urf |= is(a->value, "image/urf");
    else if (is(n, "urf-supported")) on_urf(a->value);
    else if (is(n, "media-default")) P.media = media_of(a->value);
    else if (is(n, "media-supported")) { uint8_t m = media_of(a->value); if (m) P.sheets |= (uint8_t)(1 << (m - 1)); }
    else if (is(n, "print-color-mode-supported")) P.mono |= is(a->value, "monochrome");
    else if (is(n, "job-id") && a->at == 4) P.job = v;
    else if (is(n, "job-state") && a->at == 4) P.jstate = (uint8_t)v;
}
enum { I_HEAD, I_TAG, I_NLEN, I_NAME, I_VLEN, I_VALUE };
static void ipp_byte(ipp_t *a, uint8_t c)
{
    if (a->ended || a->broken)
        return;
    switch (a->state) {
    case I_HEAD:                /* the version, the status, the request's number */
        if (a->at == 2 || a->at == 3)
            a->status = (uint16_t)(a->status << 8 | c);
        if (++a->at == 8)
            a->state = I_TAG;
        break;
    case I_TAG:
        if (c == 3) { a->ended = 1; break; }
        if (c < 0x10) { a->name[0] = 0; break; }
        a->tag = c;
        a->state = I_NLEN;
        a->left = 0;
        a->at = 0;
        break;
    case I_NLEN:
    case I_VLEN:
        a->left = (uint16_t)(a->left << 8 | c);
        if (++a->at < 2)
            break;
        a->at = 0;
        if (a->state == I_NLEN) {
            if (a->left) { a->state = I_NAME; a->name[0] = 0; }      /* (none: another value of the last one) */
            else a->state = I_VLEN;
            break;
        }
        a->state = I_VALUE;
        a->value[0] = 0;
        if (a->left)
            break;
        goto value;
    case I_NAME:
        if (a->at < sizeof a->name - 1) { a->name[a->at] = (char)c; a->name[a->at + 1] = 0; }
        else a->name[0] = 0;    /* (none we know is so long) */
        a->at++;
        if (!--a->left) { a->state = I_VLEN; a->at = 0; }
        break;
    case I_VALUE:
        if (a->at < sizeof a->value - 1) { a->value[a->at] = (char)c; a->value[a->at + 1] = 0; }
        a->at++;
        if (--a->left)
            break;
    value:
        a->state = I_TAG;
        if (a->tag == 0x34) a->depth++;
        else if (a->tag == 0x37) { if (a->depth) a->depth--; }
        else if (!a->depth && a->tag >= 0x20 && a->tag != 0x4A) on_value(a);
        break;
    }
}

/* ---- the connection ---- */

static int32_t s_d;
static int rd(uint8_t *b, size_t n)
{
    s_d = 0;
    if (P.tls)
        return pw_tls_read(P.tls, b, n, &s_d);
    int r = plat_tcp_read(P.conn, b, (int)n);
    return r == PLAT_EOF ? PW_IO_EOF : r < 0 ? PW_IO_ERR : r;
}
static int wr(const char *b, size_t n)
{
    s_d = 0;
    if (P.tls)
        return pw_tls_write(P.tls, (const uint8_t *)b, n, &s_d);
    int r = plat_tcp_write(P.conn, (const uint8_t *)b, (int)n);
    return r < 0 ? PW_IO_ERR : r;
}

static void call(uint32_t now);
/* It didn't work this way: with the other, if there is one and nothing of a
 * page has gone yet. */
static void other_way(int result, int32_t detail, uint32_t now)
{
    shut();
    if (!P.started && P.op != OP_NONE) {
        int o = !P.secure;
        if (P.p.port[o] && !(P.tried & (1 << o)) && !(o && pw_tls_missing())) {
            P.secure = (uint8_t)o;
            call(now);
            return;
        }
        /* the address may be an old one: ask for it again, once */
        if (!P.fresh && (result == PW_PR_CONNECT || result == PW_PR_NOT_FOUND)) {
            P.fresh = 1;
            P.tried = 0;
            if (pw_browse_ask(P.p.name, 1, now) == 0) {
                P.x = X_LOOK;
                return;
            }
        }
    }
    end(result, detail);
}
static void call(uint32_t now)
{
    char ip[20];
    snprintf(ip, sizeof ip, "%u.%u.%u.%u", P.p.ip[0], P.p.ip[1], P.p.ip[2], P.p.ip[3]);
    P.tried |= (uint8_t)(1 << P.secure);
    pw_http_init(&P.http);
    memset(&P.ipp, 0, sizeof P.ipp);
    P.rx = 0;
    P.out_len = P.out_off = 0;
    P.conn = plat_tcp_open(ip, P.p.port[P.secure]);
    if (P.conn < 0) {
        end(PW_PR_MEMORY, 0);
        return;
    }
    P.x = X_CONNECT;
    P.began = P.quiet = now;
}
static void begin(uint32_t now)     /* with P.p known: the way that worked last, else plain first */
{
    if (!P.p.port[P.secure])
        P.secure = !P.secure;
    if (P.secure && pw_tls_missing()) {
        end(PW_PR_TLS, 0);
        return;
    }
    call(now);
}

static void answered(uint32_t now)  /* the whole answer is in */
{
    int st = P.http.status, s = P.ipp.status;
    if (st == 426 || (st >= 300 && st < 400) || (st == 403 && !P.secure)) {   /* "not like this": over TLS, then */
        other_way(PW_PR_REFUSED, st, now);
        return;
    }
    if (st == 401 || st == 407) { end(PW_PR_PASSWORD, st); return; }
    if (st != 200) { end(PW_PR_REFUSED, st); return; }
    if (!P.ipp.ended) { end(PW_PR_REFUSED, 0); return; }
    if (s >= 0x0100) {
        /* server-error-not-accepting-jobs, -busy; client-error-not-authenticated, -authorized, forbidden */
        if (s == 0x0403 && !P.secure && P.p.port[1]) { other_way(PW_PR_REFUSED, 0x10000 | s, now); return; }
        end(s == 0x0506 || s == 0x0507 ? PW_PR_BUSY : s == 0x0402 || s == 0x0403 ? PW_PR_PASSWORD : PW_PR_REFUSED, 0x10000 | s);
        return;
    }
    if (P.op == OP_OPEN && !P.urf && !P.grey && !P.colour) { end(PW_PR_NOT_AIRPRINT, 0); return; }
    /* a page's whole answer before its end went: the printer had enough of it */
    end(PW_PR_OK, 0);
}

static void chunk(void)             /* the ring's next bytes, as a chunk */
{
    size_t n = P.fill < 1024 ? P.fill : 1024;
    if (!n) {
        if (!P.ending)
            return;
        memcpy(P.out, "0\r\n\r\n", 5);
        P.out_len = 5;
        P.out_off = 0;
        P.last = 1;
        return;
    }
    int k = snprintf(P.out, 16, "%x\r\n", (unsigned)n);
    for (size_t i = 0; i < n; i++)
        P.out[k++] = (char)P.ring[(P.in + i) % PW_PRINT_WINDOW];
    P.out[k++] = '\r';
    P.out[k++] = '\n';
    P.in = (uint16_t)((P.in + n) % PW_PRINT_WINDOW);
    P.fill = (uint16_t)(P.fill - n);
    P.told += (uint32_t)n;
    P.out_len = (uint16_t)k;
    P.out_off = 0;
}

static void answer_bytes(uint32_t now)
{
    for (int i = 0; i < 8 && P.x != X_IDLE; i++) {
        int n = rd(P.raw, sizeof P.raw);
        if (n == 0)
            return;
        if (n < 0) {
            if (P.http.head_done && (P.http.body_done || pw_http_eof(&P.http))) { answered(now); return; }
            /* (a printer that wants TLS here may just hang up) */
            other_way(PW_PR_CUT, s_d, now);
            return;
        }
        P.quiet = now;
        size_t at = 0;
        while (at < (size_t)n) {
            size_t used;
            if (!P.http.head_done) {
                used = pw_http_head(&P.http, P.raw + at, (size_t)n - at);
            } else {
                size_t m = 0;
                used = pw_http_body(&P.http, P.raw + at, (size_t)n - at, P.raw + at, &m);
                for (size_t j = 0; j < m; j++)
                    ipp_byte(&P.ipp, P.raw[at + j]);
            }
            if (P.http.bad) { end(PW_PR_REFUSED, 1); return; }
            if (P.http.head_done && (P.http.body_done || P.http.length == 0)) { answered(now); return; }
            if (!used)
                break;
            at += used;
        }
    }
}

static void look_poll(uint32_t now)
{
    int r = pw_browse_got(&P.p, now);
    if (r < 0) end(PW_PR_NOT_FOUND, 0);
    else if (r > 0) { pw_browse_ask_stop(); begin(now); }
}

static void sent_poll(uint32_t now)     /* X_SEND: P.out, then a page's chunks */
{
    for (int i = 0; i < 4 && P.x == X_SEND; i++) {
        if (P.out_off < P.out_len) {
            int n = wr(P.out + P.out_off, (size_t)(P.out_len - P.out_off));
            if (n < 0) {
                /* it may have said why before it hung up */
                answer_bytes(now);
                if (P.x != X_IDLE && P.x != X_LOOK && P.x != X_CONNECT) other_way(PW_PR_CUT, s_d, now);
                return;
            }
            if (!n) {
                if (pw_since(now, P.quiet) >= TAKE_MS) end(PW_PR_TIMEOUT, 0);
                return;
            }
            P.out_off = (uint16_t)(P.out_off + n);
            P.quiet = now;
            continue;
        }
        if (P.op != OP_JOB || P.last) { P.x = X_HEAD; P.quiet = now; return; }
        if (!P.started) {               /* the page's first chunk has gone: the cart may send it */
            P.started = 1;
            P.heard = now;
            uint8_t r[4] = { 0, 0, 0, 0 };
            pw_send_frame(PW_EV_PRINT_TOOK, P.tag, r, 4);
        }
        chunk();
        if (P.out_off == P.out_len) {
            if (pw_since(now, P.heard) >= CART_MS) end(PW_PR_STOPPED, 0);
            P.quiet = now;              /* (it's the cart we wait for) */
            return;
        }
    }
}

/* the radio doesn't doze meanwhile (answers to the group are easily missed
 * then), and does again as it did before */
static uint8_t s_awake;
static void awake(int on)
{
    if (on && !s_awake && pw_power_save_on())
        s_awake = pw_power_save(0) == 0;
    else if (!on && s_awake) {
        pw_power_save(1);
        s_awake = 0;
    }
}

void pw_print_poll(uint32_t now)
{
    awake(pw_online() && (P.op != OP_NONE || pw_browse_finding()));
    pw_browse_poll(now);
    if (pw_browse_finding() && !pw_online())
        pw_browse_find_stop();
    if (P.op == OP_NONE)
        return;
    if (!pw_online()) { end(PW_PR_NOT_ONLINE, 0); return; }
    int32_t d = 0;
    switch (P.x) {
    case X_LOOK:
        look_poll(now);
        break;
    case X_CONNECT: {
        int st = plat_tcp_state(P.conn, &d);
        if (st == PLAT_TCP_OPEN) {
            P.quiet = now;
            if (P.secure) {
                P.tls = pw_tls_open_any(P.conn, P.p.host);
                if (!P.tls) { end(PW_PR_MEMORY, 0); break; }
                P.x = X_TLS;
            } else {
                P.x = X_SEND;
                request(P.op, P.media);
            }
        } else if (st == PLAT_TCP_FAILED || st == PLAT_TCP_DNS_FAILED || pw_since(now, P.began) >= CONNECT_MS) {
            other_way(PW_PR_CONNECT, d, now);
        }
        break;
    }
    case X_TLS: {
        int why = 0, r = pw_tls_handshake(P.tls, &why, &d);
        if (pw_tls_rx_bytes(P.tls) != P.rx) { P.rx = pw_tls_rx_bytes(P.tls); P.quiet = now; }
        if (r > 0) { P.x = X_SEND; P.quiet = plat_ms(); request(P.op, P.media); }
        else if (r < 0) other_way(why == PW_MEMORY ? PW_PR_MEMORY : PW_PR_TLS, d, now);
        else if (pw_since(now, P.quiet) >= ANSWER_MS) other_way(PW_PR_TIMEOUT, 0, now);
        break;
    }
    case X_SEND:
        sent_poll(now);
        if (P.x == X_SEND)
            answer_bytes(now);          /* it may say no in the middle */
        break;
    case X_HEAD:
        answer_bytes(now);
        if (P.x == X_HEAD && pw_since(now, P.quiet) >= (P.op == OP_JOB ? DONE_MS : ANSWER_MS)) end(PW_PR_TIMEOUT, 1);
        break;
    default:
        break;
    }
    if (P.op == OP_JOB && P.told && (P.told >= 1024 || P.fill == 0)) {
        uint8_t r[4];
        put32(r, P.told);
        if (pw_send_frame(PW_EV_PRINT_TOOK, P.tag, r, 4) == 0)
            P.told = 0;
    }
}

/* ---- the cart's requests ---- */

static void told(const char *name, uint8_t ways)
{
    uint8_t r[2 + PW_PNAME_MAX];
    size_t n = strlen(name);
    r[0] = ways;
    r[1] = (uint8_t)n;
    memcpy(r + 2, name, n);
    pw_send_frame(PW_EV_PRINTER, 0, r, (uint16_t)(n + 2));
}
static void say(uint8_t type, uint8_t tag, int result)
{
    uint8_t r = (uint8_t)result;
    pw_send_frame(type, tag, &r, 1);
}
static void nothing_known(void)
{
    P.state = P.accepting = P.jstate = P.urf = P.grey = P.colour = P.mono = P.media = P.sheets = 0;
    P.reasons = 0;
    memset(P.rs, 0, 4);
    P.job = 0;
}

void pw_print_request(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n)
{
    uint32_t now = plat_ms();
    int can = plat_radio_missing() ? PW_PR_NO_RADIO : !pw_online() ? PW_PR_NOT_ONLINE : PW_PR_OK;
    if (type == PW_T_PRINT_DATA) {      /* no answer: TOOK, and the job's end */
        if (P.op != OP_JOB || tag != P.tag || !P.started || P.ending)
            return;
        P.heard = now;
        if (!n || n > PW_PRINT_WINDOW - P.fill) { end(PW_PR_STOPPED, 1); return; }
        for (uint16_t i = 0; i < n; i++)
            P.ring[(P.in + P.fill + i) % PW_PRINT_WINDOW] = p[i];
        P.fill = (uint16_t)(P.fill + n);
        return;
    }
    if (type == PW_T_PRINT_END) {
        if (P.op == OP_JOB && tag == P.tag && P.started)
            P.ending = 1;
        return;
    }
    if (type == PW_T_PRINT_FIND) {
        if (n != 1 || p[0] > 1) { pw_send_error(tag, PW_ERR_PAYLOAD, type); return; }
        if (!p[0]) pw_browse_find_stop();
        else if (pw_setup_on() || pw_send_on()) { pw_send_error(tag, PW_ERR_BUSY, type); return; }
        else if (can == PW_PR_OK && pw_browse_find(told, now)) can = PW_PR_MEMORY;
        say(PW_R_PRINT_FIND, tag, p[0] ? can : PW_PR_OK);
        return;
    }
    if (type == PW_T_PRINT_STOP) {
        if (n) { pw_send_error(tag, PW_ERR_PAYLOAD, type); return; }
        end(PW_PR_STOPPED, 0);
        say(PW_R_PRINT_STOP, tag, PW_PR_OK);
        return;
    }
    /* OPEN (the printer's name), JOB (the sheet), STATUS (the job's number) */
    if (type == PW_T_PRINT_OPEN ? (n < 2 || p[0] != n - 1 || p[0] > PW_PNAME_MAX || memchr(p + 1, 0, p[0]))
        : type == PW_T_PRINT_JOB ? (n != 1 || p[0] < 1 || p[0] > 3) : n != 4) {
        pw_send_error(tag, PW_ERR_PAYLOAD, type);
        return;
    }
    if (P.op != OP_NONE || pw_setup_on() || pw_send_on()) { pw_send_error(tag, PW_ERR_BUSY, type); return; }
    P.tag = tag;
    P.conn = -1;
    P.tls = NULL;
    P.tried = P.fresh = 0;
    P.started = P.ending = P.last = 0;
    P.in = P.fill = 0;
    P.told = 0;
    P.op = type == PW_T_PRINT_OPEN ? OP_OPEN : type == PW_T_PRINT_JOB ? OP_JOB : OP_STATUS;
    if (can != PW_PR_OK) { end(can, 0); return; }
    if (P.op == OP_OPEN) {
        char name[PW_PNAME_MAX + 1];
        memcpy(name, p + 1, p[0]);
        name[p[0]] = 0;
        nothing_known();
        if (strcmp(name, P.p.name))
            P.secure = 0;
        P.opened = 0;
        memset(&P.p, 0, sizeof P.p);
        strcpy(P.p.name, name);
        if (pw_browse_ask(name, 0, now)) { end(PW_PR_MEMORY, 0); return; }
        P.x = X_LOOK;
        return;
    }
    if (!P.opened) { end(PW_PR_NOT_FOUND, 0); return; }
    P.jstate = 0;
    if (P.op == OP_JOB) { P.media = p[0]; P.job = 0; }
    else P.job = (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
    P.fresh = 1;
    begin(now);
}

int pw_print_moving(uint32_t now)
{
    return P.op == OP_JOB && P.started && pw_since(now, P.quiet) < 250;
}

void pw_print_off(void)
{
    P.op = P.opened = 0;
    shut();
    pw_browse_off();
    awake(0);
}
