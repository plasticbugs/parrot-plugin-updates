/* HTTP and HTTPS on a FujiNet unit. OPEN connects ahead; the request goes
 * on the first STATUS or READ (or CLOSE, for a PUT, POST or DELETE that
 * never went), so headers and a body can be set first. The response body
 * goes into the unit's receive buffer as the client reads it. A connection
 * the server keeps open waits (FN_IDLE_MS) for the next OPEN to the same
 * host. See PROTOCOL.md, "FujiNet: HTTP".
 *
 * Written from FujiNet's public wiki pages (HTTP Protocol, HTTP Set Channel
 * Mode, HTTP POST, N: AUX1 Values, the Network Protocol Handbook), not its
 * code. */
#include "pw.h"
#include "pw_int.h"
#include "pw_plat.h"
#include "pw_fuji.h"
#include "pw_fuji_int.h"
#include "pw_http.h"
#include "pw_tls.h"
#include "pw_url.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define FN_PATH_MAX  600        /* path and query, escaped */
#define FN_REQ_MAX   1600
#define FN_HDRS_MAX  512        /* the headers the client set */
#define FN_WANT_MAX  8          /* headers it asked to collect */
#define FN_VALS_MAX  512        /* their values */
#define FN_IDLE_MAX  2

typedef struct {
    int conn;
    pw_tls_t *tls;
    uint8_t https;
    uint16_t port;
    char host[PW_HOST_MAX + 1];
} fn_conn_t;

enum { HS_CONNECT, HS_TLS, HS_READY, HS_SEND, HS_HEAD, HS_BODY, HS_DONE };

struct fn_http {
    uint8_t method;
    uint8_t chmode;
    uint8_t fired;
    uint8_t state;
    uint8_t result;             /* in HS_DONE: FN_OK, the HTTP status's code, or the error */
    uint8_t reused, retried, redirects;
    uint8_t conn_close;         /* the server said it closes (or spoke HTTP/1.0) */
    int status;                 /* HTTP status, 0 until a response */
    fn_conn_t c;
    char path[FN_PATH_MAX + 1];
    pw_http_t h;
    uint8_t raw[512];
    uint16_t raw_off, raw_len;
    char req[FN_REQ_MAX];
    uint16_t req_len, req_off;
    uint16_t body_off;          /* bytes of the body (the unit's tx) sent */
    char hdrs[FN_HDRS_MAX];
    uint16_t hdrs_len;
    char want[FN_WANT_MAX][32];
    uint8_t nwant;
    char vals[FN_VALS_MAX];
    uint16_t voff[FN_WANT_MAX], vlen[FN_WANT_MAX], vals_used;
    uint8_t hdr_next;           /* GET HEADERS: the value being read */
    uint16_t hdr_off;
    char line[160];             /* header line scanner */
    uint16_t line_len;
    uint32_t t_quiet;
};

typedef struct {
    fn_conn_t c;
    uint8_t used;
    uint32_t since, checked;
} fn_idle_t;

static fn_idle_t s_idle[FN_IDLE_MAX];
static int s_tls_live;          /* TLS sessions held by units and the idle ones */
static pw_url_t s_url, s_next;  /* scratch */
static char s_text[PW_URL_MAX + PW_HOST_MAX + 32];

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

static int eq_ci(const char *a, size_t an, const char *b)
{
    size_t bn = strlen(b);
    if (an != bn)
        return 0;
    for (size_t i = 0; i < an; i++)
        if (lower((unsigned char)a[i]) != lower((unsigned char)b[i]))
            return 0;
    return 1;
}

/* ------------------------------------------------------------------ */
/* connections */

static void conn_close(fn_conn_t *c)
{
    if (c->tls) {
        pw_tls_close(c->tls);
        c->tls = NULL;
        s_tls_live--;
    }
    if (c->conn >= 0) {
        plat_tcp_close(c->conn);
        c->conn = -1;
    }
}

/* an idle connection is still good: no bytes, not closed */
static int idle_alive(fn_conn_t *c)
{
    uint8_t b;
    int32_t d = 0;
    int r = c->tls ? pw_tls_read(c->tls, &b, 1, &d) : plat_tcp_read(c->conn, &b, 1);
    return r == 0;
}

static void idle_drop(int i)
{
    conn_close(&s_idle[i].c);
    s_idle[i].used = 0;
}

static int idle_take(fn_conn_t *out)
{
    for (int i = 0; i < FN_IDLE_MAX; i++) {
        fn_idle_t *e = &s_idle[i];
        if (!e->used || e->c.https != out->https || e->c.port != out->port || strcmp(e->c.host, out->host))
            continue;
        if (!idle_alive(&e->c)) {
            idle_drop(i);
            continue;
        }
        out->conn = e->c.conn;
        out->tls = e->c.tls;
        e->used = 0;
        return 1;
    }
    return 0;
}

static void idle_put(fn_conn_t *c, uint32_t now)
{
    int slot = -1;
    for (int i = 0; i < FN_IDLE_MAX; i++)
        if (!s_idle[i].used) {
            slot = i;
            break;
        }
    if (slot < 0) {                 /* the oldest goes */
        slot = 0;
        for (int i = 1; i < FN_IDLE_MAX; i++)
            if (pw_since(now, s_idle[i].since) > pw_since(now, s_idle[slot].since))
                slot = i;
        idle_drop(slot);
    }
    s_idle[slot].c = *c;
    s_idle[slot].used = 1;
    s_idle[slot].since = s_idle[slot].checked = now;
    c->conn = -1;
    c->tls = NULL;
}

/* room for one more TLS session: idle ones go first */
static int tls_room(void)
{
    for (int i = 0; i < FN_IDLE_MAX && s_tls_live >= FN_TLS_MAX; i++)
        if (s_idle[i].used && s_idle[i].c.tls)
            idle_drop(i);
    return s_tls_live < FN_TLS_MAX;
}

void fn_http_idle_poll(uint32_t now)
{
    for (int i = 0; i < FN_IDLE_MAX; i++) {
        fn_idle_t *e = &s_idle[i];
        if (!e->used)
            continue;
        if (pw_since(now, e->since) >= FN_IDLE_MS) {
            idle_drop(i);
        } else if (pw_since(now, e->checked) >= 1000) {
            e->checked = now;
            if (!idle_alive(&e->c))
                idle_drop(i);
        }
    }
}

void fn_http_idle_close_all(void)
{
    for (int i = 0; i < FN_IDLE_MAX; i++)
        if (s_idle[i].used)
            idle_drop(i);
}

static int conn_read(fn_http_t *h, uint8_t *buf, size_t n)
{
    int32_t d = 0;
    if (h->c.tls)
        return pw_tls_read(h->c.tls, buf, n, &d);
    int r = plat_tcp_read(h->c.conn, buf, (int)n);
    if (r == PLAT_EOF)
        return PW_IO_EOF;
    return r < 0 ? PW_IO_ERR : r;
}

static int conn_write(fn_http_t *h, const uint8_t *buf, size_t n)
{
    int32_t d = 0;
    if (h->c.tls)
        return pw_tls_write(h->c.tls, buf, n, &d);
    int r = plat_tcp_write(h->c.conn, buf, (int)n);
    return r < 0 ? PW_IO_ERR : r;
}

/* ------------------------------------------------------------------ */

static void done(fn_unit_t *u, uint8_t result)
{
    fn_http_t *h = u->http;
    h->state = HS_DONE;
    h->result = result;
}

static void failed(fn_unit_t *u, uint8_t result, const char *why)
{
    char what[120];
    snprintf(what, sizeof what, "http: %s", why);
    fn_log(u, what);
    conn_close(&u->http->c);
    done(u, result);
}

static void start_connect(fn_unit_t *u, uint32_t now)
{
    fn_http_t *h = u->http;
    h->t_quiet = now;
    h->state = HS_CONNECT;
    h->reused = 0;
    if (!h->retried && idle_take(&h->c)) {
        h->reused = 1;
        h->state = HS_READY;
        fn_log(u, "http: the kept-alive connection is used again");
        return;
    }
    if (h->c.https && pw_tls_missing()) {
        failed(u, FN_NOT_IMPL, pw_tls_missing());
        return;
    }
    if (h->c.https && !tls_room()) {
        failed(u, FN_NO_MEMORY, "no room for another TLS session");
        return;
    }
    h->c.conn = plat_tcp_open(h->c.host, h->c.port);
    if (h->c.conn < 0)
        failed(u, FN_NO_MEMORY, "no connection free");
}

int fn_http_open(fn_unit_t *u, const char *url, size_t n, uint32_t now)
{
    int method;
    switch (u->mode) {
    case 4: case 12: method = FN_M_GET; break;
    case 13: method = FN_M_POST; break;
    case 8: case 14: method = FN_M_PUT; break;
    case 5: case 9: method = FN_M_DELETE; break;
    case 6:
        fn_log(u, "http: directories (WebDAV, mode 6) aren't in the adapter");
        return FN_NOT_IMPL;
    default:
        fn_log(u, "http: that open mode isn't one HTTP has");
        return FN_INVALID_CMD;
    }
    if (pw_url_parse(&s_url, url, n) || strlen(s_url.path) > FN_PATH_MAX)
        return FN_BAD_SPEC;
    fn_http_t *h = calloc(1, sizeof *h);
    if (!h)
        return FN_NO_MEMORY;
    h->method = (uint8_t)method;
    h->c.conn = -1;
    h->c.https = s_url.https;
    h->c.port = s_url.port;
    strcpy(h->c.host, s_url.host);
    strcpy(h->path, s_url.path);
    u->http = h;
    start_connect(u, now);
    if (h->state == HS_DONE) {          /* no TLS, or no room: NAK the OPEN */
        int r = h->result;
        fn_http_close(u);
        return r;
    }
    return FN_OK;
}

void fn_http_close(fn_unit_t *u)
{
    fn_http_t *h = u->http;
    if (!h)
        return;
    int clean = (h->state == HS_READY) ||
                (h->state == HS_DONE && h->status && h->h.body_done && !h->conn_close);
    if (clean && h->c.conn >= 0)
        idle_put(&h->c, plat_ms());
    else
        conn_close(&h->c);
    free(h);
    u->http = NULL;
}

/* ------------------------------------------------------------------ */
/* the request */

static int client_set(const fn_http_t *h, const char *name)
{
    size_t nl = strlen(name);
    const char *s = h->hdrs;
    const char *end = h->hdrs + h->hdrs_len;
    while (s < end) {
        const char *e = s;
        while (e < end && *e != '\n')
            e++;
        if ((size_t)(e - s) > nl && s[nl] == ':' && eq_ci(s, nl, name))
            return 1;
        s = e + 1;
    }
    return 0;
}

static size_t put(char *out, size_t k, const char *s)
{
    size_t n = strlen(s);
    if (k == (size_t)-1 || k + n + 1 > FN_REQ_MAX)
        return (size_t)-1;
    memcpy(out + k, s, n + 1);
    return k + n;
}

static int build_request(fn_unit_t *u)
{
    fn_http_t *h = u->http;
    static const char *const names[] = { "GET", "POST", "PUT", "DELETE" };
    char num[24];
    size_t k = 0;
    k = put(h->req, k, names[h->method]);
    k = put(h->req, k, " ");
    k = put(h->req, k, h->path);
    k = put(h->req, k, " HTTP/1.1\r\nHost: ");
    k = put(h->req, k, h->c.host);
    if (h->c.port != (h->c.https ? 443 : 80)) {
        snprintf(num, sizeof num, ":%u", (unsigned)h->c.port);
        k = put(h->req, k, num);
    }
    k = put(h->req, k, "\r\n");
    if (!client_set(h, "User-Agent"))
        k = put(h->req, k, "User-Agent: " PW_USER_AGENT "\r\n");
    if (!client_set(h, "Accept"))
        k = put(h->req, k, "Accept: */*\r\n");
    k = put(h->req, k, "Accept-Encoding: identity\r\nConnection: keep-alive\r\n");
    if (h->method == FN_M_POST && !client_set(h, "Content-Type"))
        k = put(h->req, k, "Content-Type: application/x-www-form-urlencoded\r\n");
    if (h->method == FN_M_POST || h->method == FN_M_PUT || u->tx_len) {
        snprintf(num, sizeof num, "Content-Length: %u\r\n", (unsigned)u->tx_len);
        k = put(h->req, k, num);
    }
    if (k != (size_t)-1 && k + h->hdrs_len + 3 <= FN_REQ_MAX) {
        memcpy(h->req + k, h->hdrs, h->hdrs_len);
        k += h->hdrs_len;
    } else {
        k = (size_t)-1;
    }
    k = put(h->req, k, "\r\n");
    if (k == (size_t)-1)
        return -1;
    h->req_len = (uint16_t)k;
    h->req_off = 0;
    h->body_off = 0;
    return 0;
}

/* ------------------------------------------------------------------ */
/* the response header: pw_http.c parses it; this scanner looks at the
 * same bytes for Connection and for the headers the client collects */

static void header_line(fn_http_t *h)
{
    char *s = h->line;
    size_t n = h->line_len;
    while (n && (s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t'))
        n--;
    if (n >= 8 && !memcmp(s, "HTTP/1.0", 8)) {
        h->conn_close = 1;
        return;
    }
    size_t c = 0;
    while (c < n && s[c] != ':')
        c++;
    if (c == n)
        return;
    size_t v = c + 1;
    while (v < n && (s[v] == ' ' || s[v] == '\t'))
        v++;
    if (eq_ci(s, c, "connection")) {
        for (size_t i = v; i + 5 <= n; i++)
            if (eq_ci(s + i, 5, "close"))
                h->conn_close = 1;
    }
    for (int i = 0; i < h->nwant; i++) {
        if (!eq_ci(s, c, h->want[i]) || h->vlen[i])
            continue;
        size_t len = n - v;
        if (len > (size_t)(FN_VALS_MAX - h->vals_used))
            len = (size_t)(FN_VALS_MAX - h->vals_used);
        memcpy(h->vals + h->vals_used, s + v, len);
        h->voff[i] = h->vals_used;
        h->vlen[i] = (uint16_t)len;
        h->vals_used = (uint16_t)(h->vals_used + len);
    }
}

static void scan_header(fn_http_t *h, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '\n') {
            header_line(h);
            h->line_len = 0;
        } else if (h->line_len < sizeof h->line) {
            h->line[h->line_len++] = (char)p[i];
        }
    }
}

static void response_reset(fn_http_t *h)
{
    pw_http_init(&h->h);
    h->raw_off = h->raw_len = 0;
    h->line_len = 0;
    h->conn_close = 0;
    h->vals_used = 0;
    memset(h->vlen, 0, sizeof h->vlen);
    h->hdr_next = 0;
    h->hdr_off = 0;
}

/* a kept-alive connection that the server had already closed: once,
 * the request goes again on a new connection */
static int retry_fresh(fn_unit_t *u, uint32_t now)
{
    fn_http_t *h = u->http;
    if (!h->reused || h->retried || h->h.head_bytes)
        return 0;
    fn_log(u, "http: the kept-alive connection was closed; trying a new one");
    conn_close(&h->c);
    h->retried = 1;
    response_reset(h);
    start_connect(u, now);
    return 1;
}

static void header_done(fn_unit_t *u, uint32_t now)
{
    fn_http_t *h = u->http;
    h->status = h->h.status;
    if (pw_http_is_redirect(h->status) && h->h.has_location && !h->h.location_long) {
        if (h->redirects >= PW_MAX_REDIRECTS) {
            failed(u, FN_GENERAL, "too many redirects");
            return;
        }
        memset(&s_url, 0, sizeof s_url);
        s_url.https = h->c.https;
        s_url.port = h->c.port;
        strcpy(s_url.host, h->c.host);
        strcpy(s_url.path, h->path);
        if (pw_url_resolve(&s_next, &s_url, h->h.location, h->h.location_len) ||
            strlen(s_next.path) > FN_PATH_MAX) {
            failed(u, FN_GENERAL, "a redirect it can't follow");
            return;
        }
        if (h->c.https && !s_next.https) {
            failed(u, FN_GENERAL, "refused a redirect from https to http");
            return;
        }
        if (h->status == 303 || ((h->status == 301 || h->status == 302) && h->method == FN_M_POST)) {
            h->method = FN_M_GET;       /* as browsers do */
            u->tx_len = 0;
        }
        conn_close(&h->c);
        h->redirects++;
        h->c.https = s_next.https;
        h->c.port = s_next.port;
        strcpy(h->c.host, s_next.host);
        strcpy(h->path, s_next.path);
        if (pw_url_format(&s_next, s_text, sizeof s_text)) {
            char what[160];
            snprintf(what, sizeof what, "http: redirect %u to %.120s", h->redirects, s_text);
            fn_log(u, what);
        }
        h->status = 0;
        h->retried = 0;
        response_reset(h);
        start_connect(u, now);
        return;
    }
    if (h->h.body_mode == PW_HB_CLOSE)
        h->conn_close = 1;
    {
        char what[64];
        snprintf(what, sizeof what, "http: status %d", h->status);
        fn_log(u, what);
    }
    h->state = HS_BODY;
    h->t_quiet = now;
    if (h->h.body_done)
        done(u, fn_http_status_code(h->status));
}

/* the body into the unit's buffer, as far as there's room */
static void pump_body(fn_unit_t *u, uint32_t now)
{
    fn_http_t *h = u->http;
    for (int guard = 0; guard < 16 && h->state == HS_BODY; guard++) {
        if (!fn_rx_free(u)) {
            h->t_quiet = now;           /* the client is slow, not the server */
            return;
        }
        if (h->raw_off == h->raw_len) {
            int n = conn_read(h, h->raw, sizeof h->raw);
            if (n == 0) {
                if (pw_since(now, h->t_quiet) >= PW_SERVER_TIMEOUT_MS)
                    failed(u, FN_TIMEOUT, "the server went quiet");
                return;
            }
            if (n == PW_IO_EOF || n < 0) {
                if (n == PW_IO_EOF && pw_http_eof(&h->h)) {
                    h->conn_close = 1;
                    done(u, fn_http_status_code(h->status));
                } else {
                    failed(u, FN_RESET, "the connection closed before the whole body");
                }
                return;
            }
            h->raw_off = 0;
            h->raw_len = (uint16_t)n;
            h->t_quiet = now;
        }
        size_t avail = (size_t)(h->raw_len - h->raw_off);
        if (avail > fn_rx_free(u))
            avail = fn_rx_free(u);
        size_t on = 0;
        uint8_t *at = h->raw + h->raw_off;
        size_t used = pw_http_body(&h->h, at, avail, at, &on);
        h->raw_off = (uint16_t)(h->raw_off + used);
        fn_rx_put(u, at, on);
        if (h->h.bad) {
            failed(u, FN_RESET, "a broken chunked body");
            return;
        }
        if (h->h.body_done) {
            done(u, fn_http_status_code(h->status));
            return;
        }
        if (!used)
            return;
    }
}

static void step(fn_unit_t *u, uint32_t now)
{
    fn_http_t *h = u->http;
    int32_t d = 0;
    switch (h->state) {
    case HS_CONNECT: {
        int st = plat_tcp_state(h->c.conn, &d);
        if (st == PLAT_TCP_OPEN) {
            h->t_quiet = now;
            if (h->c.https) {
                h->c.tls = pw_tls_open(h->c.conn, h->c.host);
                if (!h->c.tls) {
                    failed(u, FN_NO_MEMORY, "no memory for TLS");
                    return;
                }
                s_tls_live++;
                h->state = HS_TLS;
            } else {
                h->state = HS_READY;
            }
        } else if (st == PLAT_TCP_DNS_FAILED) {
            failed(u, FN_NOT_CONNECTED, "the host name didn't resolve");
        } else if (st == PLAT_TCP_FAILED) {
            failed(u, FN_NOT_CONNECTED, "couldn't connect");
        } else if (pw_since(now, h->t_quiet) >= PW_SERVER_TIMEOUT_MS) {
            failed(u, FN_NOT_CONNECTED, "the connect took too long");
        }
        return;
    }
    case HS_TLS: {
        int res = 0;
        int r = pw_tls_handshake(h->c.tls, &res, &d);
        if (r > 0) {
            h->state = HS_READY;
            h->t_quiet = now;
        } else if (r < 0) {
            char why[80];
            snprintf(why, sizeof why, "TLS: %s, detail %ld", pw_result_name(res), (long)d);
            failed(u, res == PW_MEMORY ? FN_NO_MEMORY : FN_NOT_CONNECTED, why);
        } else if (pw_since(now, h->t_quiet) >= PW_SERVER_TIMEOUT_MS) {
            failed(u, FN_NOT_CONNECTED, "the TLS handshake took too long");
        }
        return;
    }
    case HS_READY:
        if (!h->fired)
            return;
        if (build_request(u)) {
            failed(u, FN_BAD_SPEC, "the request is too long");
            return;
        }
        response_reset(h);
        h->state = HS_SEND;
        h->t_quiet = now;
        return;
    case HS_SEND: {
        int n = 0;
        if (h->req_off < h->req_len)
            n = conn_write(h, (const uint8_t *)h->req + h->req_off, (size_t)(h->req_len - h->req_off));
        else if (h->body_off < u->tx_len)
            n = conn_write(h, u->tx + h->body_off, (size_t)(u->tx_len - h->body_off));
        if (n < 0) {
            if (!retry_fresh(u, now))
                failed(u, FN_RESET, "the connection broke while sending");
            return;
        }
        if (n > 0) {
            h->t_quiet = now;
            if (h->req_off < h->req_len)
                h->req_off = (uint16_t)(h->req_off + n);
            else
                h->body_off = (uint16_t)(h->body_off + n);
        } else if (pw_since(now, h->t_quiet) >= PW_SERVER_TIMEOUT_MS &&
                   (h->req_off < h->req_len || h->body_off < u->tx_len)) {
            failed(u, FN_TIMEOUT, "couldn't send the request");
            return;
        }
        if (h->req_off == h->req_len && h->body_off == u->tx_len) {
            h->state = HS_HEAD;
            h->t_quiet = now;
        }
        return;
    }
    case HS_HEAD:
        for (int guard = 0; guard < 16 && h->state == HS_HEAD; guard++) {
            if (h->raw_off == h->raw_len) {
                int n = conn_read(h, h->raw, sizeof h->raw);
                if (n == 0) {
                    if (pw_since(now, h->t_quiet) >= PW_SERVER_TIMEOUT_MS)
                        failed(u, FN_TIMEOUT, "no answer from the server");
                    return;
                }
                if (n < 0) {
                    if (!retry_fresh(u, now))
                        failed(u, FN_RESET, "the connection closed before a whole header");
                    return;
                }
                h->raw_off = 0;
                h->raw_len = (uint16_t)n;
                h->t_quiet = now;
            }
            size_t used = pw_http_head(&h->h, h->raw + h->raw_off, (size_t)(h->raw_len - h->raw_off));
            scan_header(h, h->raw + h->raw_off, used);
            h->raw_off = (uint16_t)(h->raw_off + used);
            if (h->h.bad)
                failed(u, FN_GENERAL, "the answer isn't HTTP");
            else if (h->h.head_done)
                header_done(u, now);
        }
        return;
    case HS_BODY:
        pump_body(u, now);
        return;
    default:
        return;
    }
}

void fn_http_poll(fn_unit_t *u, uint32_t now)
{
    fn_http_t *h = u->http;
    if (!h)
        return;
    for (int guard = 0; guard < 6; guard++) {
        uint8_t before = h->state;
        step(u, now);
        if (h->state == before || h->state == HS_DONE)
            break;
    }
}

void fn_http_fire(fn_unit_t *u, uint32_t now)
{
    fn_http_t *h = u->http;
    if (!h || h->fired)
        return;
    h->fired = 1;
    fn_http_poll(u, now);
}

int fn_http_fired(const fn_unit_t *u)
{
    return u->http && u->http->fired;
}

int fn_http_ready(const fn_unit_t *u)
{
    const fn_http_t *h = u->http;
    if (!h)
        return 1;
    if (h->state == HS_DONE)
        return 1;
    if (h->state == HS_BODY)
        return h->chmode == FN_CH_GET_HEADERS || fn_rx_free(u) == 0;
    return 0;
}

int fn_http_more(const fn_unit_t *u)
{
    return u->http && u->http->state != HS_DONE;
}

/* GET HEADERS: the bytes left of the value being read (with its EOL) */
static uint16_t header_left(const fn_http_t *h)
{
    if (h->state < HS_BODY || h->hdr_next >= h->nwant)
        return 0;
    return (uint16_t)(h->vlen[h->hdr_next] + 1 - h->hdr_off);
}

void fn_http_status(fn_unit_t *u, uint16_t *waiting, uint8_t *connected, uint8_t *err)
{
    const fn_http_t *h = u->http;
    *waiting = 0;
    *connected = 0;
    *err = FN_OK;
    if (!h) {
        *err = u->err;
        return;
    }
    if (h->chmode == FN_CH_GET_HEADERS && h->state != HS_DONE) {
        *waiting = header_left(h);
        *connected = 1;
        return;
    }
    if (h->chmode == FN_CH_GET_HEADERS && h->status) {
        *waiting = header_left(h);
        *connected = 1;
        *err = h->result;
        return;
    }
    *waiting = u->rx_len;
    if (h->state != HS_DONE) {
        *connected = 1;
        return;
    }
    if (h->result != FN_OK) {
        *connected = u->rx_len > 0;
        *err = h->result;
        return;
    }
    *connected = u->rx_len > 0;
    *err = u->rx_len ? FN_OK : FN_EOF;
}

size_t fn_http_read_header(fn_unit_t *u, uint8_t *out, size_t n)
{
    fn_http_t *h = u->http;
    size_t k = 0;
    if (!h)
        return 0;
    if (h->state < HS_BODY && h->state != HS_DONE)
        return 0;
    while (k < n && h->hdr_next < h->nwant) {
        uint16_t len = h->vlen[h->hdr_next];
        if (h->hdr_off < len) {
            size_t c = (size_t)(len - h->hdr_off);
            if (c > n - k)
                c = n - k;
            memcpy(out + k, h->vals + h->voff[h->hdr_next] + h->hdr_off, c);
            h->hdr_off = (uint16_t)(h->hdr_off + c);
            k += c;
        } else {
            out[k++] = 0x9B;            /* ATASCII EOL ends each value */
            h->hdr_next++;
            h->hdr_off = 0;
            break;                      /* one value per READ */
        }
    }
    return k;
}

/* each line of a WRITE, without its end (EOL $9B, CR or LF) */
typedef void (*line_fn)(fn_http_t *h, const char *s, size_t n, int *err);

static void each_line(fn_http_t *h, const uint8_t *p, size_t n, line_fn f, int *err)
{
    size_t s = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || p[i] == 0x9B || p[i] == '\r' || p[i] == '\n' || p[i] == 0) {
            size_t a = s, b = i;
            while (a < b && p[a] == ' ')
                a++;
            while (b > a && p[b - 1] == ' ')
                b--;
            if (b > a)
                f(h, (const char *)p + a, b - a, err);
            s = i + 1;
        }
    }
}

static void add_header(fn_http_t *h, const char *s, size_t n, int *err)
{
    const char *c = memchr(s, ':', n);
    if (!c || c == s) {
        *err = FN_INVALID_CMD;
        return;
    }
    if (h->hdrs_len + n + 2 > FN_HDRS_MAX) {
        *err = FN_NO_MEMORY;
        return;
    }
    memcpy(h->hdrs + h->hdrs_len, s, n);
    h->hdrs_len = (uint16_t)(h->hdrs_len + n);
    h->hdrs[h->hdrs_len++] = '\r';
    h->hdrs[h->hdrs_len++] = '\n';
}

static void add_want(fn_http_t *h, const char *s, size_t n, int *err)
{
    if (h->nwant >= FN_WANT_MAX || n >= sizeof h->want[0]) {
        *err = FN_NO_MEMORY;
        return;
    }
    memcpy(h->want[h->nwant], s, n);
    h->want[h->nwant][n] = 0;
    h->nwant++;
}

int fn_http_write(fn_unit_t *u, const uint8_t *p, size_t n)
{
    fn_http_t *h = u->http;
    int err = FN_OK;
    if (!h)
        return u->err;
    switch (h->chmode) {
    case FN_CH_SET_HEADERS:
        if (h->fired)
            return FN_READ_ONLY;
        each_line(h, p, n, add_header, &err);
        return err;
    case FN_CH_COLLECT:
        if (h->fired)
            return FN_READ_ONLY;
        each_line(h, p, n, add_want, &err);
        return err;
    case FN_CH_GET_HEADERS:
        return FN_READ_ONLY;
    default:
        break;
    }
    /* BODY or POST DATA: the body of a POST, PUT or DELETE */
    if (h->fired)
        return FN_READ_ONLY;
    if (h->method == FN_M_GET) {
        if (h->chmode != FN_CH_POST_DATA)
            return FN_READ_ONLY;
        fn_log(u, "http: POST data on a GET: it becomes a POST");
        h->method = FN_M_POST;
    }
    static uint8_t t[2 * 1024];
    if (n > 1024)
        return FN_NO_MEMORY;
    size_t k = fn_trans_out(u->trans, p, n, t);
    if (k > (size_t)(FN_TX_SIZE - u->tx_len))
        return FN_NO_MEMORY;
    memcpy(u->tx + u->tx_len, t, k);
    u->tx_len = (uint16_t)(u->tx_len + k);
    return FN_OK;
}

int fn_http_close_needs_send(const fn_unit_t *u)
{
    const fn_http_t *h = u->http;
    return h && !h->fired && h->method != FN_M_GET;
}

int fn_http_result(const fn_unit_t *u)
{
    const fn_http_t *h = u->http;
    if (!h)
        return FN_OK;
    if (h->state == HS_DONE)
        return h->result;
    if (h->state == HS_BODY)
        return fn_http_status_code(h->status);
    return -1;
}

int fn_http_set_channel(fn_unit_t *u, int mode)
{
    if (mode < FN_CH_BODY || mode > FN_CH_POST_DATA)
        return FN_INVALID_CMD;
    u->http->chmode = (uint8_t)mode;
    return FN_OK;
}

int fn_http_channel(const fn_unit_t *u)
{
    return u->http ? u->http->chmode : FN_CH_BODY;
}
