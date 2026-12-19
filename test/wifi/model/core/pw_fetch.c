#include "pw_fetch.h"
#include "pw.h"
#include "pw_plat.h"
#include <string.h>
#include <stdio.h>

/* scratch for URL text: static, the Pico's stack is small */
static char s_text[PW_URL_MAX + PW_HOST_MAX + 32];
static char s_mapped[PW_URL_MAX + PW_HOST_MAX + 32];
static pw_url_t s_next;

static void close_conn(pw_fetch_t *f)
{
    if (f->tls) {
        pw_tls_close(f->tls);
        f->tls = NULL;
    }
    if (f->conn >= 0) {
        plat_tcp_close(f->conn);
        f->conn = -1;
    }
}

static void finish(pw_fetch_t *f, int result, int32_t detail)
{
    close_conn(f);
    f->state = PW_F_DONE;
    f->result = result;
    f->detail = detail;
}

static void logf_url(const char *what, const pw_url_t *u)
{
    static char line[PW_URL_MAX + PW_HOST_MAX + 64];
    size_t k = strlen(what);
    memcpy(line, what, k);
    if (!pw_url_format(u, line + k, sizeof line - k))
        strcpy(line + k, "(too long)");
    plat_log(line);
}

static void connect_url(pw_fetch_t *f, uint32_t now)
{
    close_conn(f);
    pw_http_init(&f->http);
    f->raw_off = f->raw_len = 0;
    f->eof = 0;
    f->req_off = 0;
    f->tls_rx = 0;
    f->status = 0;

    if (!pw_url_format(&f->url, s_text, sizeof s_text)) {
        finish(f, PW_BAD_URL, 0);
        return;
    }
    if (plat_map_url(s_text, s_mapped, (int)sizeof s_mapped)) {
        if (pw_url_parse(&f->via, s_mapped, strlen(s_mapped))) {
            plat_log("get: the mapped URL is unusable");
            finish(f, PW_BAD_URL, 0);
            return;
        }
    } else {
        f->via = f->url;
    }
    if (f->via.https && pw_tls_missing()) {
        char line[96];
        snprintf(line, sizeof line, "get: TLS: %s", pw_tls_missing());
        plat_log(line);
        finish(f, PW_TLS, 0);
        return;
    }
    f->req_len = pw_http_request(f->req, sizeof f->req, &f->via);
    if (!f->req_len) {
        finish(f, PW_BAD_URL, 0);
        return;
    }
    char line[PW_HOST_MAX + 32];
    snprintf(line, sizeof line, "connect %s:%u%s", f->via.host, (unsigned)f->via.port,
             f->via.https ? " (tls)" : "");
    plat_log(line);
    f->conn = plat_tcp_open(f->via.host, f->via.port);
    if (f->conn < 0) {
        finish(f, PW_MEMORY, 0);
        return;
    }
    f->state = PW_F_CONNECT;
    f->t_phase = now;
    f->t_quiet = now;
}

void pw_fetch_start(pw_fetch_t *f, const char *url, size_t n, uint32_t now)
{
    memset(f, 0, sizeof *f);
    f->conn = -1;
    f->length = -1;
    if (pw_url_parse(&f->url, url, n)) {
        f->state = PW_F_DONE;
        f->result = PW_BAD_URL;
        return;
    }
    connect_url(f, now);
}

/* > 0 bytes, 0 none yet, PW_IO_EOF, PW_IO_ERR (detail set) */
static int conn_read(pw_fetch_t *f, uint8_t *buf, size_t n, int32_t *detail)
{
    *detail = 0;
    if (f->tls)
        return pw_tls_read(f->tls, buf, n, detail);
    int r = plat_tcp_read(f->conn, buf, (int)n);
    if (r == PLAT_EOF)
        return PW_IO_EOF;
    if (r < 0) {
        plat_tcp_state(f->conn, detail);
        return PW_IO_ERR;
    }
    return r;
}

static int conn_write(pw_fetch_t *f, const uint8_t *buf, size_t n, int32_t *detail)
{
    *detail = 0;
    if (f->tls)
        return pw_tls_write(f->tls, buf, n, detail);
    int r = plat_tcp_write(f->conn, buf, (int)n);
    if (r < 0) {
        plat_tcp_state(f->conn, detail);
        return PW_IO_ERR;
    }
    return r;
}

/* a read or write that broke: CUT for the connection, TLS for TLS itself */
static int broke(pw_fetch_t *f, int32_t detail)
{
    return (f->tls && detail != PW_TLS_ERR_NET && detail != 0) ? PW_TLS : PW_CUT;
}

static void header_done(pw_fetch_t *f, uint32_t now)
{
    pw_http_t *h = &f->http;
    f->status = h->status;
    if (!pw_http_is_redirect(h->status)) {
        f->length = h->body_mode == PW_HB_LENGTH ? h->length : -1;
        f->state = PW_F_BODY;
        f->t_quiet = now;
        return;
    }
    if (f->redirects >= PW_MAX_REDIRECTS) {
        plat_log("get: too many redirects");
        finish(f, PW_REDIRECT, 0);
        return;
    }
    if (!h->has_location || h->location_long ||
        pw_url_resolve(&s_next, &f->url, h->location, h->location_len)) {
        plat_log("get: a redirect without a usable Location");
        finish(f, PW_REDIRECT, 0);
        return;
    }
    if (f->url.https && !s_next.https) {
        plat_log("get: refused a redirect from https to http");
        finish(f, PW_REDIRECT, 0);
        return;
    }
    f->redirects++;
    f->url = s_next;
    char what[32];
    snprintf(what, sizeof what, "redirect %u (%d): ", f->redirects, h->status);
    logf_url(what, &f->url);
    connect_url(f, now);
}

int pw_fetch_poll(pw_fetch_t *f, uint32_t now)
{
    int32_t d = 0;
    switch (f->state) {
    case PW_F_CONNECT: {
        int st = plat_tcp_state(f->conn, &d);
        if (st == PLAT_TCP_DNS_FAILED) {
            finish(f, PW_DNS, d);
        } else if (st == PLAT_TCP_FAILED) {
            finish(f, PW_CONNECT, d);
        } else if (st == PLAT_TCP_OPEN) {
            f->t_quiet = now;
            if (f->via.https) {
                f->tls = pw_tls_open(f->conn, f->via.host);
                if (!f->tls) {
                    finish(f, PW_MEMORY, 0);
                    break;
                }
                f->state = PW_F_TLS;
            } else {
                f->state = PW_F_SEND;
            }
        } else if (pw_since(now, f->t_phase) >= PW_SERVER_TIMEOUT_MS) {
            finish(f, st == PLAT_TCP_RESOLVING ? PW_DNS : PW_CONNECT, 0);
        }
        break;
    }
    case PW_F_TLS: {
        int res = PW_TLS;
        int r = pw_tls_handshake(f->tls, &res, &d);
        uint32_t rx = pw_tls_rx_bytes(f->tls);
        if (rx != f->tls_rx) {
            f->tls_rx = rx;
            f->t_quiet = now;
        }
        if (r > 0) {
            f->state = PW_F_SEND;
            f->t_quiet = now;
        } else if (r < 0) {
            char line[80];
            snprintf(line, sizeof line, "get: %s, detail %ld (-0x%04lx)", pw_result_name(res),
                     (long)d, (unsigned long)(d < 0 ? -(long)d : (long)d));
            plat_log(line);
            finish(f, res, d);
        } else if (pw_since(now, f->t_quiet) >= PW_SERVER_TIMEOUT_MS) {
            finish(f, PW_TIMEOUT, 0);
        }
        break;
    }
    case PW_F_SEND: {
        int n = conn_write(f, (const uint8_t *)f->req + f->req_off, f->req_len - f->req_off, &d);
        if (n < 0) {
            finish(f, broke(f, d), d);
        } else if (n > 0) {
            f->req_off += (size_t)n;
            f->t_quiet = now;
            if (f->req_off == f->req_len)
                f->state = PW_F_HEAD;
        } else if (pw_since(now, f->t_quiet) >= PW_SERVER_TIMEOUT_MS) {
            finish(f, PW_TIMEOUT, 0);
        }
        break;
    }
    case PW_F_HEAD:
        for (int guard = 0; guard < 16 && f->state == PW_F_HEAD; guard++) {
            if (f->raw_off == f->raw_len) {
                int n = conn_read(f, f->raw, sizeof f->raw, &d);
                if (n == 0) {
                    if (pw_since(now, f->t_quiet) >= PW_SERVER_TIMEOUT_MS)
                        finish(f, PW_TIMEOUT, 0);
                    break;
                }
                if (n == PW_IO_EOF) {
                    plat_log("get: the server closed before a whole header");
                    finish(f, PW_CUT, 0);
                    break;
                }
                if (n < 0) {
                    finish(f, broke(f, d), d);
                    break;
                }
                f->raw_off = 0;
                f->raw_len = (size_t)n;
                f->t_quiet = now;
            }
            f->raw_off += pw_http_head(&f->http, f->raw + f->raw_off, f->raw_len - f->raw_off);
            if (f->http.bad) {
                f->status = f->http.status;
                plat_log("get: the response isn't HTTP");
                finish(f, PW_HTTP, 0);
            } else if (f->http.head_done) {
                header_done(f, now);
            }
        }
        break;
    default:
        break;
    }
    return f->state;
}

static void body_eof(pw_fetch_t *f)
{
    if (pw_http_eof(&f->http)) {
        finish(f, PW_OK, 0);
    } else {
        plat_log("get: the connection closed before the whole body");
        finish(f, PW_CUT, 0);
    }
}

int pw_fetch_read(pw_fetch_t *f, uint8_t *out, size_t max, uint32_t now)
{
    if (f->state != PW_F_BODY)
        return -1;
    if (f->http.body_done) {        /* e.g. Content-Length: 0 */
        finish(f, PW_OK, 0);
        return -1;
    }
    size_t produced = 0;
    int32_t d = 0;
    while (produced < max && f->state == PW_F_BODY) {
        if (f->raw_off == f->raw_len) {
            if (f->eof) {
                body_eof(f);
                break;
            }
            int n = conn_read(f, f->raw, sizeof f->raw, &d);
            if (n == 0) {
                if (produced == 0 && pw_since(now, f->t_quiet) >= PW_SERVER_TIMEOUT_MS)
                    finish(f, PW_TIMEOUT, 0);
                break;
            }
            if (n == PW_IO_EOF) {
                f->eof = 1;
                continue;
            }
            if (n < 0) {
                finish(f, broke(f, d), d);
                break;
            }
            f->raw_off = 0;
            f->raw_len = (size_t)n;
            f->t_quiet = now;
        }
        size_t avail = f->raw_len - f->raw_off;
        if (avail > max - produced)
            avail = max - produced;
        size_t on = 0;
        size_t used = pw_http_body(&f->http, f->raw + f->raw_off, avail, out + produced, &on);
        f->raw_off += used;
        produced += on;
        if (f->http.bad) {
            plat_log("get: a broken chunked body");
            finish(f, PW_CUT, -1);
        } else if (f->http.body_done) {
            finish(f, PW_OK, 0);
        } else if (used == 0) {
            break;
        }
    }
    f->body += produced;
    if (produced)
        return (int)produced;
    return f->state == PW_F_BODY ? 0 : -1;
}

void pw_fetch_hold(pw_fetch_t *f, uint32_t now)
{
    f->t_quiet = now;
}

void pw_fetch_stop(pw_fetch_t *f)
{
    close_conn(f);
    f->state = PW_F_IDLE;
}
