/* FujiNet's network device (N:) in the adapter: eight units (N1 to N8,
 * $71 to $78), each a TCP, UDP or HTTP(S) channel, driven by FUJI requests
 * that carry the cart's FujiNet transactions as they are. Also FUJI RESET
 * and TNFS STAT. See PROTOCOL.md, "FujiNet".
 *
 * Written from FujiNet's public documentation (the fujinet-firmware wiki)
 * and from watching real clients, not from FujiNet's code. */
#include "pw.h"
#include "pw_int.h"
#include "pw_plat.h"
#include "pw_fuji.h"
#include "pw_fuji_int.h"
#include "pw_tnfs.h"
#include "pw_tnfsdir.h"
#include <string.h>
#include <stdio.h>

static fn_unit_t s_units[FN_UNITS];
static uint8_t s_events;            /* send PW_EV_FUJI */
static uint8_t s_buf[2 * 1024 + 8]; /* scratch: replies, translation, reads */
static pw_tnfs_t s_stat;            /* TNFS STAT */
static uint8_t s_stat_tag, s_stat_busy;

#define FN_CONNECT_MS 10000u        /* OPEN gives up on a TCP connect */

/* ------------------------------------------------------------------ */
/* small things */

void fn_log(const fn_unit_t *u, const char *what)
{
    char line[200];
    snprintf(line, sizeof line, "fuji N%u: %s", u->num, what);
    plat_log(line);
}

static void logf_unit(const fn_unit_t *u, const char *fmt, int a, int b)
{
    char what[120];
    snprintf(what, sizeof what, fmt, a, b);
    fn_log(u, what);
}

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

static int prefix_ci(const char *s, size_t n, const char *p)
{
    size_t k = strlen(p);
    if (n < k)
        return 0;
    for (size_t i = 0; i < k; i++)
        if (lower((unsigned char)s[i]) != p[i])
            return 0;
    return 1;
}

uint8_t fn_http_status_code(int s)
{
    if (s >= 200 && s < 300)
        return FN_OK;
    switch (s) {
    case 401: case 402: case 403: case 407:
        return FN_BAD_LOGIN;
    case 404: case 410:
        return FN_NOT_FOUND;
    case 405:
        return FN_NOT_IMPL;
    case 408:
        return FN_TIMEOUT;
    case 423: case 451:
        return FN_DENIED;
    default:
        break;
    }
    if (s >= 400 && s < 500)
        return FN_HTTP_4XX;
    if (s >= 500)
        return FN_HTTP_5XX;
    return FN_GENERAL;
}

/* ------------------------------------------------------------------ */
/* the receive buffer: a ring */

size_t fn_rx_free(const fn_unit_t *u)
{
    return FN_RX_SIZE - u->rx_len;
}

static void ring_write(fn_unit_t *u, const uint8_t *p, size_t n)
{
    size_t tail = ((size_t)u->rx_head + u->rx_len) % FN_RX_SIZE;
    size_t first = FN_RX_SIZE - tail;
    if (first > n)
        first = n;
    memcpy(u->rx + tail, p, first);
    memcpy(u->rx, p + first, n - first);
    u->rx_len = (uint16_t)(u->rx_len + n);
}

static void ring_peek(const fn_unit_t *u, size_t off, uint8_t *out, size_t n)
{
    size_t at = ((size_t)u->rx_head + off) % FN_RX_SIZE;
    size_t first = FN_RX_SIZE - at;
    if (first > n)
        first = n;
    memcpy(out, u->rx + at, first);
    memcpy(out + first, u->rx, n - first);
}

static void ring_drop(fn_unit_t *u, size_t n)
{
    u->rx_head = (uint16_t)(((size_t)u->rx_head + n) % FN_RX_SIZE);
    u->rx_len = (uint16_t)(u->rx_len - n);
}

size_t fn_rx_get(fn_unit_t *u, uint8_t *out, size_t n)
{
    if (n > u->rx_len)
        n = u->rx_len;
    ring_peek(u, 0, out, n);
    ring_drop(u, n);
    return n;
}

/* Received bytes in, with the read translation: 1 CR to EOL, 2 LF to EOL,
 * 3 a CR LF pair (or a lone CR or LF) to one EOL. */
size_t fn_rx_put(fn_unit_t *u, const uint8_t *in, size_t n)
{
    uint8_t t = u->json ? 0 : u->trans & 3;    /* a reply to parse comes as it is */
    if (t == 0) {
        size_t k = n < fn_rx_free(u) ? n : fn_rx_free(u);
        ring_write(u, in, k);
        return k;
    }
    size_t i;
    for (i = 0; i < n; i++) {
        uint8_t c = in[i];
        if (t == 3 && c == '\n' && u->last_cr) {
            u->last_cr = 0;         /* the LF of a CR LF: already an EOL */
            continue;
        }
        if (!fn_rx_free(u))
            break;
        u->last_cr = 0;
        if ((t & 1) && c == '\r') {
            c = 0x9B;
            u->last_cr = t == 3;
        } else if ((t & 2) && c == '\n') {
            c = 0x9B;
        }
        ring_write(u, &c, 1);
    }
    return i;
}

/* Bytes to send, with the write translation: EOL to CR, LF or CR LF.
 * out needs room for 2n. */
size_t fn_trans_out(uint8_t trans, const uint8_t *in, size_t n, uint8_t *out)
{
    uint8_t t = trans & 3;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (t && in[i] == 0x9B) {
            if (t & 1)
                out[k++] = '\r';
            if (t & 2)
                out[k++] = '\n';
        } else {
            out[k++] = in[i];
        }
    }
    return k;
}

/* UDP: the length of the next datagram waiting, 0 if none */
static uint16_t udp_next(const fn_unit_t *u)
{
    if (!u->udp_count)
        return 0;
    uint8_t l[2];
    ring_peek(u, 0, l, 2);
    return (uint16_t)(l[0] | l[1] << 8);
}

/* ------------------------------------------------------------------ */
/* answers */

static void send_reply(uint8_t tag, int ack, uint8_t status, const uint8_t *data, size_t n)
{
    static uint8_t r[2 + FN_MAX_REPLY];
    if (n > FN_MAX_REPLY)
        n = FN_MAX_REPLY;
    r[0] = ack ? FN_ACK : FN_NAK;
    r[1] = status;
    if (n)
        memmove(r + 2, data, n);
    pw_send(PW_R_FUJI, tag, r, (uint16_t)(2 + n));
}

static void answer(fn_unit_t *u, int ack, uint8_t status, const uint8_t *data, size_t n)
{
    send_reply(u->pend_tag, ack, status, data, n);
    u->pend = 0;
}

static void nak(fn_unit_t *u, uint8_t err)
{
    answer(u, 0, err, NULL, 0);
}

/* NAK and remember why, for STATUS */
static void fail(fn_unit_t *u, uint8_t err)
{
    u->err = err;
    nak(u, err);
}

/* ------------------------------------------------------------------ */
/* units */

static void unit_close(fn_unit_t *u)
{
    switch (u->proto) {
    case FN_P_TCP:
        if (u->tx_len && u->net_state == 1) {
            int w = plat_tcp_write(u->id, u->tx, u->tx_len);
            if (w < u->tx_len)
                fn_log(u, "closed with bytes not sent");
        }
        plat_tcp_close(u->id);
        break;
    case FN_P_UDP:
        plat_udp_close(u->id);
        break;
    case FN_P_HTTP:
        fn_http_close(u);
        break;
    default:
        break;
    }
    fn_json_free(u);
    u->proto = FN_P_NONE;
    u->id = -1;
    u->net_state = 0;
    u->rx_head = u->rx_len = 0;
    u->udp_count = 0;
    u->tx_len = 0;
    u->last_cr = 0;
    u->err = FN_NOT_CONNECTED;     /* what STATUS says of a unit not open */
    u->ev_sent = 0;
    u->ev_conn = 0;
}

void pw_fuji_init(void)
{
    static uint8_t started;
    if (started)
        pw_fuji_reset();            /* a new start: let go of the old one's */
    started = 1;
    for (int i = 0; i < FN_UNITS; i++) {
        memset(&s_units[i], 0, sizeof s_units[i]);
        s_units[i].num = (uint8_t)(i + 1);
        s_units[i].id = -1;
        s_units[i].err = FN_NOT_CONNECTED;
    }
    s_events = 0;
    fn_json_set_eol(FN_JSON_EOL);
}

static void units_close_all(void)
{
    for (int i = 0; i < FN_UNITS; i++) {
        s_units[i].pend = 0;
        unit_close(&s_units[i]);
    }
    s_events = 0;
}

void pw_fuji_reset(void)
{
    units_close_all();
    fn_http_idle_close_all();
    if (s_stat_busy)
        pw_tnfs_stop(&s_stat);
    s_stat_busy = 0;
    pw_tnfsdir_reset();
}

/* The device spec: "N:" or "Nn:", then the URL, which ends at a 0, an end
 * of line (EOL $9B, CR or LF) or the end of the payload. */
static void spec_url(const uint8_t *p, size_t n, const char **url, size_t *len)
{
    size_t end = 0;
    while (end < n && p[end] && p[end] != 0x9B && p[end] != '\r' && p[end] != '\n')
        end++;
    while (end && p[end - 1] == ' ')
        end--;
    size_t s = 0;
    if (end >= 2 && (p[0] == 'N' || p[0] == 'n')) {
        if (p[1] == ':')
            s = 2;
        else if (end >= 3 && p[1] >= '1' && p[1] <= '8' && p[2] == ':')
            s = 3;
    }
    *url = (const char *)p + s;
    *len = end - s;
}

enum { SCHEME_BAD, SCHEME_TCP, SCHEME_UDP, SCHEME_HTTP, SCHEME_NOT_HERE };

static int scheme(const char *u, size_t n, size_t *skip)
{
    static const struct { const char *s; int k; } t[] = {
        { "tcp://", SCHEME_TCP }, { "udp://", SCHEME_UDP },
        { "http://", SCHEME_HTTP }, { "https://", SCHEME_HTTP },
        { "tnfs://", SCHEME_NOT_HERE }, { "ftp://", SCHEME_NOT_HERE },
        { "ssh://", SCHEME_NOT_HERE }, { "sftp://", SCHEME_NOT_HERE },
        { "telnet://", SCHEME_NOT_HERE }, { "ws://", SCHEME_NOT_HERE },
        { "wss://", SCHEME_NOT_HERE }, { "smb://", SCHEME_NOT_HERE },
        { "nfs://", SCHEME_NOT_HERE }, { "file://", SCHEME_NOT_HERE },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        if (prefix_ci(u, n, t[i].s)) {
            *skip = strlen(t[i].s);
            return t[i].k;
        }
    }
    return SCHEME_BAD;
}

/* "host:port" with anything after a / or ? ignored. The host may be empty.
 * 0 = ok; port is 0 when there was none. */
static int host_port(const char *s, size_t n, char *host, size_t hostsz, uint16_t *port)
{
    size_t i = 0, h = 0;
    *port = 0;
    while (i < n && s[i] != ':' && s[i] != '/' && s[i] != '?') {
        int c = lower((unsigned char)s[i]);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_'))
            return -1;
        if (h + 1 >= hostsz)
            return -1;
        host[h++] = (char)c;
        i++;
    }
    host[h] = 0;
    if (i < n && s[i] == ':') {
        uint32_t v = 0;
        int digits = 0;
        i++;
        while (i < n && s[i] >= '0' && s[i] <= '9') {
            v = v * 10 + (uint32_t)(s[i] - '0');
            if (++digits > 5)
                return -1;
            i++;
        }
        if (!digits || v == 0 || v > 65535)
            return -1;
        *port = (uint16_t)v;
    }
    if (i < n && s[i] != '/' && s[i] != '?')
        return -1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* the commands; each try_ function answers (1) or leaves the answer for
 * a later poll (0) */

static int try_open(fn_unit_t *u, uint32_t now)
{
    int32_t d = 0;
    if (u->proto == FN_P_TCP) {
        int st = plat_tcp_state(u->id, &d);
        if (st == PLAT_TCP_OPEN) {
            u->net_state = 1;
            u->err = FN_OK;
            u->ev_conn = 1;
            answer(u, 1, FN_OK, NULL, 0);
            return 1;
        }
        uint8_t err = 0;
        if (st == PLAT_TCP_DNS_FAILED)
            err = FN_NOT_FOUND;
        else if (st == PLAT_TCP_FAILED)
            err = FN_REFUSED;
        else if (pw_since(now, u->t_open) >= FN_CONNECT_MS)
            err = FN_CONN_TIMEOUT;
        if (!err)
            return 0;
        logf_unit(u, "connect failed: status %d, detail %d", err, (int)d);
        plat_tcp_close(u->id);
        u->proto = FN_P_NONE;
        u->id = -1;
        fail(u, err);
        return 1;
    }
    if (u->proto == FN_P_UDP) {
        int st = plat_udp_state(u->id, &d);
        if (st == PLAT_TCP_OPEN) {
            u->net_state = 1;
            u->err = FN_OK;
            answer(u, 1, FN_OK, NULL, 0);
            return 1;
        }
        if (st == PLAT_TCP_RESOLVING && pw_since(now, u->t_open) < FN_CONNECT_MS)
            return 0;
        fn_log(u, "UDP: the host didn't resolve");
        plat_udp_close(u->id);
        u->proto = FN_P_NONE;
        u->id = -1;
        fail(u, FN_NOT_FOUND);
        return 1;
    }
    nak(u, u->err);
    return 1;
}

static void cmd_open(fn_unit_t *u, uint8_t mode, uint8_t trans, const uint8_t *p, size_t n, uint32_t now)
{
    unit_close(u);
    u->mode = mode;
    u->trans = trans;
    u->err = FN_OK;
    u->t_open = now;
    const char *url;
    size_t len, skip = 0;
    spec_url(p, n, &url, &len);
    {
        char what[120];
        snprintf(what, sizeof what, "open mode %u, translation %u: %.*s", mode, trans,
                 (int)(len > 80 ? 80 : len), url);
        fn_log(u, what);
    }
    int k = scheme(url, len, &skip);
    if (k == SCHEME_BAD) {
        fail(u, FN_BAD_SPEC);
        return;
    }
    if (k == SCHEME_NOT_HERE) {
        fn_log(u, "that scheme isn't in the adapter");
        fail(u, FN_NOT_IMPL);
        return;
    }
    if (!pw_online()) {
        fail(u, FN_NET_DOWN);
        return;
    }
    if (k == SCHEME_HTTP) {
        int r = fn_http_open(u, url, len, now);
        if (r != FN_OK) {
            fail(u, (uint8_t)r);
            return;
        }
        u->proto = FN_P_HTTP;
        u->ev_conn = 1;
        answer(u, 1, FN_OK, NULL, 0);
        return;
    }
    char host[PW_HOST_MAX + 1];
    uint16_t port;
    if (host_port(url + skip, len - skip, host, sizeof host, &port)) {
        fail(u, FN_BAD_SPEC);
        return;
    }
    if (k == SCHEME_TCP) {
        if (!host[0]) {
            fn_log(u, "TCP listening isn't in the adapter yet");
            fail(u, FN_NOT_IMPL);
            return;
        }
        if (!port)
            port = 23;
        u->id = plat_tcp_open(host, port);
        if (u->id < 0) {
            fail(u, FN_NO_MEMORY);
            return;
        }
        u->proto = FN_P_TCP;
        u->net_state = 0;
    } else {
        if (!port) {
            fail(u, FN_BAD_SPEC);
            return;
        }
        u->id = plat_udp_open(host[0] ? host : NULL, port, port);
        if (u->id < 0) {
            fail(u, FN_NO_MEMORY);
            return;
        }
        u->proto = FN_P_UDP;
        u->net_state = 0;
    }
    if (try_open(u, now))
        return;
}

static void status_of(fn_unit_t *u, uint16_t *waiting, uint8_t *conn, uint8_t *err)
{
    if (fn_json_on(u)) {
        fn_json_status(u, waiting, conn, err);
        return;
    }
    *waiting = 0;
    *conn = 0;
    *err = u->err;
    switch (u->proto) {
    case FN_P_TCP:
        *waiting = u->rx_len;
        *conn = u->net_state == 1;
        if (u->net_state == 0)
            *err = FN_OK;
        else if (u->net_state == 1 || u->rx_len)
            *err = FN_OK;
        else if (u->net_state == 2)
            *err = FN_EOF;
        break;
    case FN_P_UDP:
        *waiting = udp_next(u);
        *conn = 1;
        *err = FN_OK;
        break;
    case FN_P_HTTP:
        fn_http_status(u, waiting, conn, err);
        break;
    default:
        break;
    }
}

static int try_status(fn_unit_t *u, uint32_t now)
{
    if (u->proto == FN_P_HTTP && !fn_json_on(u) && fn_http_fired(u) && !fn_http_ready(u) &&
        pw_since(now, u->pend_since) < FN_HOLD_MS)
        return 0;
    uint16_t w;
    uint8_t c, e;
    status_of(u, &w, &c, &e);
    uint8_t r[4] = { (uint8_t)w, (uint8_t)(w >> 8), c, e };
    answer(u, 1, e, r, 4);
    return 1;
}

static void cmd_status(fn_unit_t *u, uint32_t now)
{
    if (u->proto == FN_P_HTTP && !fn_json_on(u)) {
        int ch = fn_http_channel(u);
        if (ch == FN_CH_BODY || ch == FN_CH_GET_HEADERS)
            fn_http_fire(u, now);
    }
    try_status(u, now);
}

/* READ: what is there, or wait a little for more */
static int try_read(fn_unit_t *u, uint32_t now)
{
    size_t want = u->pend_len;
    uint32_t waited = pw_since(now, u->pend_since);
    size_t n = 0;
    if (fn_json_on(u)) {
        n = fn_json_read(u, s_buf, want);
        if (!n) {
            uint16_t w;
            uint8_t c, e;
            fn_json_status(u, &w, &c, &e);
            nak(u, e == FN_OK ? FN_EOF : e);
            return 1;
        }
        answer(u, 1, FN_OK, s_buf, n);
        return 1;
    }
    switch (u->proto) {
    case FN_P_TCP:
        if (u->rx_len < want && u->net_state <= 1 && waited < FN_READ_WAIT_MS)
            return 0;
        n = fn_rx_get(u, s_buf, want);
        if (!n) {
            nak(u, u->net_state >= 2 ? (u->net_state == 2 ? FN_EOF : u->err) : FN_TIMEOUT);
            return 1;
        }
        break;
    case FN_P_UDP: {
        uint16_t len = udp_next(u);
        if (!len) {
            if (u->udp_count) {         /* an empty datagram */
                ring_drop(u, 2);
                u->udp_count--;
            }
            nak(u, FN_EOF);
            return 1;
        }
        n = len < want ? len : want;
        ring_peek(u, 2, s_buf, n);
        ring_drop(u, 2u + len);
        u->udp_count--;
        break;
    }
    case FN_P_HTTP:
        if (fn_http_channel(u) == FN_CH_GET_HEADERS) {
            if (!fn_http_ready(u) && waited < FN_HOLD_MS)
                return 0;
            n = fn_http_read_header(u, s_buf, want);
            if (!n) {
                nak(u, FN_EOF);
                return 1;
            }
            break;
        }
        if (u->rx_len < want && fn_http_more(u) && waited < FN_HOLD_MS)
            return 0;
        n = fn_rx_get(u, s_buf, want);
        if (!n) {
            uint16_t w;
            uint8_t c, e;
            fn_http_status(u, &w, &c, &e);
            nak(u, e == FN_OK ? (fn_http_more(u) ? FN_TIMEOUT : FN_EOF) : e);
            return 1;
        }
        break;
    default:
        nak(u, u->err);
        return 1;
    }
    answer(u, 1, FN_OK, s_buf, n);
    return 1;
}

static void cmd_read(fn_unit_t *u, uint32_t len, uint32_t now)
{
    u->ev_sent = 0;
    if (len == 0) {
        nak(u, FN_INVALID_CMD);
        return;
    }
    if (len > FN_MAX_REPLY)
        len = FN_MAX_REPLY;     /* the cart asks again for the rest */
    u->pend_len = (uint16_t)len;
    if (u->proto == FN_P_HTTP && !fn_json_on(u)) {
        int ch = fn_http_channel(u);
        if (ch != FN_CH_BODY && ch != FN_CH_GET_HEADERS) {
            nak(u, FN_WRITE_ONLY);
            return;
        }
        fn_http_fire(u, now);
    }
    try_read(u, now);
}

static void tcp_flush(fn_unit_t *u)
{
    if (!u->tx_len || u->net_state != 1)
        return;
    int w = plat_tcp_write(u->id, u->tx, u->tx_len);
    if (w > 0) {
        memmove(u->tx, u->tx + w, u->tx_len - (size_t)w);
        u->tx_len = (uint16_t)(u->tx_len - w);
    } else if (w < 0) {
        u->net_state = 3;
        u->err = FN_RESET;
    }
}

static void cmd_write(fn_unit_t *u, const uint8_t *p, size_t n)
{
    switch (u->proto) {
    case FN_P_TCP: {
        if (u->net_state != 1) {
            nak(u, u->net_state == 3 ? u->err : FN_NOT_CONNECTED);
            return;
        }
        size_t k = fn_trans_out(u->trans, p, n, s_buf);
        if (k > (size_t)(FN_TX_SIZE - u->tx_len)) {
            fn_log(u, "write: the send buffer is full");
            nak(u, FN_NO_MEMORY);
            return;
        }
        memcpy(u->tx + u->tx_len, s_buf, k);
        u->tx_len = (uint16_t)(u->tx_len + k);
        tcp_flush(u);
        answer(u, 1, FN_OK, NULL, 0);
        return;
    }
    case FN_P_UDP: {
        size_t k = fn_trans_out(u->trans, p, n, s_buf);
        int st = plat_udp_state(u->id, NULL);
        int w = st == PLAT_TCP_OPEN ? plat_udp_send(u->id, s_buf, (int)k) : 0;
        if (w > 0 || (w == 0 && k == 0))
            answer(u, 1, FN_OK, NULL, 0);
        else
            nak(u, w == 0 ? FN_NOT_CONNECTED : FN_RESET);
        return;
    }
    case FN_P_HTTP: {
        int r = fn_http_write(u, p, n);
        if (r == FN_OK)
            answer(u, 1, FN_OK, NULL, 0);
        else
            nak(u, (uint8_t)r);
        return;
    }
    default:
        nak(u, u->err);
        return;
    }
}

static int try_close(fn_unit_t *u, uint32_t now)
{
    int r = fn_http_result(u);
    if (r < 0 && pw_since(now, u->pend_since) < FN_HOLD_MS)
        return 0;
    if (r < 0)
        r = FN_TIMEOUT;
    unit_close(u);
    if (r == FN_OK)
        answer(u, 1, FN_OK, NULL, 0);
    else
        nak(u, (uint8_t)r);
    return 1;
}

static void cmd_close(fn_unit_t *u, uint32_t now)
{
    if (u->proto == FN_P_HTTP && fn_http_close_needs_send(u)) {
        fn_http_fire(u, now);
        try_close(u, now);
        return;
    }
    unit_close(u);
    answer(u, 1, FN_OK, NULL, 0);
}

static int try_dest(fn_unit_t *u, uint32_t now)
{
    int st = plat_udp_state(u->id, NULL);
    if (st == PLAT_TCP_RESOLVING && pw_since(now, u->pend_since) < FN_CONNECT_MS)
        return 0;
    if (st == PLAT_TCP_OPEN)
        answer(u, 1, FN_OK, NULL, 0);
    else
        nak(u, FN_NOT_FOUND);
    return 1;
}

/* SET DESTINATION: "N:host:port" (or "Nn:host:port", or "host:port") */
static void cmd_dest(fn_unit_t *u, const uint8_t *p, size_t n, uint32_t now)
{
    if (u->proto != FN_P_UDP) {
        nak(u, FN_NOT_IMPL);
        return;
    }
    const char *s;
    size_t len;
    spec_url(p, n, &s, &len);
    size_t skip = 0;
    if (scheme(s, len, &skip) == SCHEME_UDP) {
        s += skip;
        len -= skip;
    }
    char host[PW_HOST_MAX + 1];
    uint16_t port;
    if (host_port(s, len, host, sizeof host, &port) || !host[0] || !port) {
        nak(u, FN_BAD_SPEC);
        return;
    }
    plat_udp_dest(u->id, host, NULL, port);
    try_dest(u, now);
}

/* PARSE: answers once the whole reply is in and checked */
static int try_parse(fn_unit_t *u, uint32_t now)
{
    fn_json_poll(u);
    int r = fn_json_parse_result(u);
    if (r < 0) {
        if (pw_since(now, u->pend_since) < FN_HOLD_MS)
            return 0;
        fn_json_parse_timeout(u);
        r = fn_json_parse_result(u);
    }
    if (r == FN_OK)
        answer(u, 1, FN_OK, NULL, 0);
    else
        nak(u, (uint8_t)r);
    return 1;
}

static void cmd_parse(fn_unit_t *u, uint32_t now)
{
    int r = fn_json_parse_start(u, now);
    if (r != FN_OK) {
        fn_log(u, "parse: the unit isn't in JSON channel mode");
        nak(u, (uint8_t)r);
        return;
    }
    try_parse(u, now);
}

static int try_pending(fn_unit_t *u, uint32_t now)
{
    switch (u->pend) {
    case FN_C_OPEN:
        return try_open(u, now);
    case FN_C_STATUS:
        return try_status(u, now);
    case FN_C_READ:
        return try_read(u, now);
    case FN_C_CLOSE:
        return try_close(u, now);
    case FN_C_UDP_DEST:
        return try_dest(u, now);
    case FN_C_PARSE:
        return try_parse(u, now);
    default:
        u->pend = 0;
        return 1;
    }
}

/* ------------------------------------------------------------------ */
/* the FUJI request: unit, command, parameter count, (size, value)...,
 * payload */

static void fuji_request(uint8_t tag, const uint8_t *p, uint16_t n)
{
    if (n < 3 || p[2] > FN_MAX_PARAMS) {
        pw_send_error(tag, PW_ERR_PAYLOAD, PW_T_FUJI);
        return;
    }
    uint8_t unit = p[0], cmd = p[1], np = p[2];
    uint32_t prm[FN_MAX_PARAMS];
    size_t k = 3;
    for (int i = 0; i < np; i++) {
        if (k >= n) {
            pw_send_error(tag, PW_ERR_PAYLOAD, PW_T_FUJI);
            return;
        }
        uint8_t sz = p[k++];
        if ((sz != 1 && sz != 2 && sz != 4) || k + sz > n) {
            pw_send_error(tag, PW_ERR_PAYLOAD, PW_T_FUJI);
            return;
        }
        uint32_t v = 0;
        for (int b = 0; b < sz; b++)
            v |= (uint32_t)p[k + (size_t)b] << (8 * b);
        prm[i] = v;
        k += sz;
    }
    const uint8_t *pay = p + k;
    size_t plen = n - k;
    uint32_t now = plat_ms();

    if (unit < FN_UNIT_FIRST || unit >= FN_UNIT_FIRST + FN_UNITS) {
        char line[80];
        snprintf(line, sizeof line, "fuji: device $%02X isn't a network unit (command $%02X)", unit, cmd);
        plat_log(line);
        send_reply(tag, 0, FN_NOT_IMPL, NULL, 0);
        return;
    }
    fn_unit_t *u = &s_units[unit - FN_UNIT_FIRST];
    if (u->pend)
        logf_unit(u, "command $%02X came before command $%02X was answered: that answer is dropped", cmd, u->pend);
    u->pend = cmd;
    u->pend_tag = tag;
    u->pend_since = now;

    /* (an adapter acting as one without JSON doesn't know its commands) */
    int known = pw_has(PW_FEAT_JSON) || (cmd != FN_C_PARSE && cmd != FN_C_QUERY && cmd != FN_C_JSON_PARAM);
    switch (known ? cmd : -1) {
    case FN_C_OPEN:
        cmd_open(u, np > 0 ? (uint8_t)prm[0] : 4, np > 1 ? (uint8_t)prm[1] : 0, pay, plen, now);
        break;
    case FN_C_CLOSE:
        cmd_close(u, now);
        break;
    case FN_C_STATUS:
        cmd_status(u, now);
        break;
    case FN_C_READ:
        cmd_read(u, np > 0 ? prm[0] : (uint32_t)plen, now);
        break;
    case FN_C_WRITE: {
        if (u->json) {
            fn_log(u, "write: a unit in JSON channel mode takes no writes");
            nak(u, FN_NOT_IMPL);
            break;
        }
        size_t len = plen;
        if (np > 0 && prm[0] != plen) {
            logf_unit(u, "write: the length says %d, the payload has %d", (int)prm[0], (int)plen);
            if (prm[0] < plen)
                len = prm[0];
        }
        cmd_write(u, pay, len);
        break;
    }
    case FN_C_CHANNEL:
        /* aux1 = the open mode, aux2 = the channel mode; one parameter = the mode */
        if (u->proto != FN_P_HTTP) {
            nak(u, FN_NOT_IMPL);
        } else {
            int r = fn_http_set_channel(u, np ? (int)prm[np - 1] : 0);
            if (r == FN_OK)
                answer(u, 1, FN_OK, NULL, 0);
            else
                nak(u, (uint8_t)r);
        }
        break;
    case FN_C_TRANSLATION:
        u->trans = np ? (uint8_t)prm[np - 1] : 0;
        answer(u, 1, FN_OK, NULL, 0);
        break;
    case FN_C_UDP_DEST:
        cmd_dest(u, pay, plen, now);
        break;
    case FN_C_PROTO_MODE: {
        /* aux1 = the open mode, aux2 = the channel mode: 0 protocol, 1 JSON */
        int r = fn_json_mode(u, np ? (int)prm[np - 1] : 0);
        if (r == FN_OK)
            answer(u, 1, FN_OK, NULL, 0);
        else
            nak(u, (uint8_t)r);
        break;
    }
    case FN_C_PARSE:
        cmd_parse(u, now);
        break;
    case FN_C_QUERY: {
        /* the query in the payload; aux1 = the open mode, aux2 = the query
         * flags (the Atari's fourth argument of XIO 81), or no parameters
         * to keep the flags $FB set */
        int r = fn_json_query(u, pay, plen, np > 1 ? (int)prm[np - 1] : -1);
        if (r == FN_OK)
            answer(u, 1, FN_OK, NULL, 0);
        else
            nak(u, (uint8_t)r);
        break;
    }
    case FN_C_JSON_PARAM: {
        /* aux1 = what (0 the query flags, 1 the line ending), aux2 = the value */
        int r = fn_json_param(u, np > 1 ? (int)prm[np - 2] : 0, np ? (int)prm[np - 1] : 0);
        if (r == FN_OK)
            answer(u, 1, FN_OK, NULL, 0);
        else
            nak(u, (uint8_t)r);
        break;
    }
    default:
        logf_unit(u, "command $%02X (%d parameters) isn't in the adapter", cmd, np);
        nak(u, FN_NOT_IMPL);
        break;
    }
}

/* TNFS STAT: URL (u16 length, then the URL) */
static void stat_request(uint8_t tag, const uint8_t *p, uint16_t n)
{
    if (n < 2 || 2u + (uint16_t)(p[0] | p[1] << 8) != n) {
        pw_send_error(tag, PW_ERR_PAYLOAD, PW_T_TNFS_STAT);
        return;
    }
    if (s_stat_busy) {
        pw_send_error(tag, PW_ERR_BUSY, PW_T_TNFS_STAT);
        return;
    }
    s_stat_tag = tag;
    s_stat_busy = 1;
    if (!pw_online()) {
        s_stat.state = PW_F_DONE;
        s_stat.result = PW_NO_WIFI;
        s_stat.status = 0;
        return;
    }
    pw_tnfs_start(&s_stat, (const char *)p + 2, (size_t)(n - 2), 0, plat_ms());
}

static void stat_poll(uint32_t now)
{
    if (!s_stat_busy)
        return;
    if (s_stat.state != PW_F_DONE && pw_tnfs_poll(&s_stat, now) != PW_F_DONE)
        return;
    uint8_t r[16];
    r[0] = (uint8_t)s_stat.result;
    r[1] = (uint8_t)(s_stat.result == PW_TNFS ? s_stat.status : 0);
    r[2] = (uint8_t)s_stat.mode;
    r[3] = (uint8_t)(s_stat.mode >> 8);
    for (int i = 0; i < 4; i++) {
        r[4 + i] = (uint8_t)(s_stat.size >> (8 * i));
        r[8 + i] = (uint8_t)(s_stat.mtime >> (8 * i));
        r[12 + i] = (uint8_t)(s_stat.ctime >> (8 * i));
    }
    char line[96];
    snprintf(line, sizeof line, "tnfs stat: %s, tnfs %d, %lu bytes", pw_result_name(s_stat.result),
             (int)r[1], (unsigned long)s_stat.size);
    plat_log(line);
    pw_send(PW_R_TNFS_STAT, s_stat_tag, r, 16);
    pw_tnfs_stop(&s_stat);
    s_stat_busy = 0;
}

int pw_fuji_request(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n)
{
    uint16_t need = type <= PW_T_FUJI_RESET ? PW_FEAT_FUJI :
                    type <= PW_T_TNFS_STAT ? PW_FEAT_TNFS : PW_FEAT_TNFS_DIR;
    if (type > PW_T_TNFS_CLOSEDIR || !pw_has(need))
        return 0;
    switch (type) {
    case PW_T_TNFS_OPENDIR:
    case PW_T_TNFS_READDIR:
    case PW_T_TNFS_CLOSEDIR:
        pw_tnfsdir_request(type, tag, p, n);
        return 1;
    case PW_T_FUJI:
        fuji_request(tag, p, n);
        return 1;
    case PW_T_FUJI_RESET: {
        if (n > (pw_has(PW_FEAT_JSON) ? 2 : 1)) {
            pw_send_error(tag, PW_ERR_PAYLOAD, type);
            return 1;
        }
        units_close_all();
        fn_http_idle_close_all();
        s_events = n ? (p[0] & 1) : 0;
        fn_json_set_eol(n > 1 ? p[1] : FN_JSON_EOL);
        uint8_t r = 0;
        pw_send(PW_R_FUJI_RESET, tag, &r, 1);
        plat_log(s_events ? "fuji: reset, events on" : "fuji: reset");
        return 1;
    }
    case PW_T_TNFS_GET: {
        uint32_t window = n >= 4 ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
                                  (uint32_t)p[3] << 24 : 0;
        if (n < 6 || 6u + (uint16_t)(p[4] | p[5] << 8) != n || window < 1024) {
            pw_send_error(tag, PW_ERR_PAYLOAD, type);
            return 1;
        }
        pw_who_t w = { 0, tag, 0 };
        pw_req_get_src(w, window, (const char *)p + 6, (size_t)(n - 6), 1);
        return 1;
    }
    case PW_T_TNFS_STAT:
        stat_request(tag, p, n);
        return 1;
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* poll */

static void tcp_poll(fn_unit_t *u, uint32_t now)
{
    if (u->net_state == 0 && u->pend != FN_C_OPEN) {
        /* still connecting after an OPEN whose answer was dropped */
        int32_t d = 0;
        int st = plat_tcp_state(u->id, &d);
        if (st == PLAT_TCP_OPEN) {
            u->net_state = 1;
            u->ev_conn = 1;
        } else if (st == PLAT_TCP_DNS_FAILED || st == PLAT_TCP_FAILED ||
                   pw_since(now, u->t_open) >= FN_CONNECT_MS) {
            u->net_state = 3;
            u->err = st == PLAT_TCP_DNS_FAILED ? FN_NOT_FOUND : st == PLAT_TCP_FAILED ? FN_REFUSED
                                                                                      : FN_CONN_TIMEOUT;
        }
    }
    if (u->net_state != 1)
        return;
    tcp_flush(u);
    for (int guard = 0; guard < 4 && u->net_state == 1; guard++) {
        size_t room = fn_rx_free(u);
        if (!room)
            break;
        if (room > 1024)
            room = 1024;
        int r = plat_tcp_read(u->id, s_buf, (int)room);
        if (r > 0) {
            fn_rx_put(u, s_buf, (size_t)r);
        } else if (r == PLAT_EOF) {
            u->net_state = 2;
            fn_log(u, "the server closed the connection");
        } else if (r < 0) {
            int32_t d = 0;
            plat_tcp_state(u->id, &d);
            u->net_state = 3;
            u->err = FN_RESET;
            logf_unit(u, "the connection broke (detail %d, unit %d)", (int)d, u->num);
        } else {
            break;
        }
    }
}

static void udp_poll(fn_unit_t *u)
{
    if (u->net_state != 1)
        return;
    for (int guard = 0; guard < 8; guard++) {
        uint8_t ip[4];
        uint16_t port = 0;
        int r = plat_udp_recv(u->id, s_buf, 1024, ip, &port);
        if (r <= 0)
            break;
        /* replies go back to whoever sent the last datagram */
        plat_udp_dest(u->id, NULL, ip, port);
        uint8_t save = u->trans;
        u->trans = 0;               /* translation is done as it's read */
        if (fn_rx_free(u) < 2u + (size_t)r) {
            fn_log(u, "UDP: no room, a datagram was dropped");
            u->trans = save;
            continue;
        }
        uint8_t l[2] = { (uint8_t)r, (uint8_t)(r >> 8) };
        fn_rx_put(u, l, 2);
        u->trans = save;
        /* translate into the ring, then fix the length */
        size_t before = u->rx_len;
        uint8_t last_cr = u->last_cr;
        u->last_cr = 0;
        fn_rx_put(u, s_buf, (size_t)r);
        u->last_cr = last_cr;
        size_t got = u->rx_len - before;
        if (got != (size_t)r) {
            /* the translated datagram is shorter: rewrite its length */
            size_t at = ((size_t)u->rx_head + before - 2) % FN_RX_SIZE;
            u->rx[at] = (uint8_t)got;
            u->rx[(at + 1) % FN_RX_SIZE] = (uint8_t)(got >> 8);
        }
        u->udp_count++;
    }
}

static void event_poll(fn_unit_t *u)
{
    if (!s_events || u->proto == FN_P_NONE)
        return;
    uint16_t w = 0;
    uint8_t c = 0, e = 0;
    if (u->proto == FN_P_HTTP && !(fn_http_fired(u) && fn_http_ready(u)))
        return;
    status_of(u, &w, &c, &e);
    int dropped = u->ev_conn && !c;
    if (!dropped && (u->ev_sent || !w))
        return;
    uint8_t r[4] = { (uint8_t)(FN_UNIT_FIRST + u->num - 1), (uint8_t)w, (uint8_t)(w >> 8), c };
    pw_send(PW_EV_FUJI, 0, r, 4);
    u->ev_sent = 1;
    u->ev_conn = c;
}

void pw_fuji_poll(uint32_t now)
{
    for (int i = 0; i < FN_UNITS; i++) {
        fn_unit_t *u = &s_units[i];
        switch (u->proto) {
        case FN_P_TCP:
            tcp_poll(u, now);
            break;
        case FN_P_UDP:
            if (u->net_state == 0 && !u->pend) {
                /* resolved after an OPEN whose answer was dropped */
                if (plat_udp_state(u->id, NULL) == PLAT_TCP_OPEN)
                    u->net_state = 1;
            }
            udp_poll(u);
            break;
        case FN_P_HTTP:
            fn_http_poll(u, now);
            break;
        default:
            break;
        }
        fn_json_poll(u);
        if (u->pend)
            try_pending(u, now);
        event_poll(u);
    }
    fn_http_idle_poll(now);
    stat_poll(now);
    pw_tnfsdir_poll(now);
}
