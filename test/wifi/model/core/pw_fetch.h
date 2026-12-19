/* One HTTP(S) GET: connect, TLS, request, redirects, then the body as the
 * caller asks for it (the caller's pace is the flow control). */
#ifndef PW_FETCH_H
#define PW_FETCH_H

#include <stdint.h>
#include <stddef.h>
#include "pw_url.h"
#include "pw_http.h"
#include "pw_tls.h"

enum {
    PW_F_IDLE,
    PW_F_CONNECT,   /* DNS and TCP connect */
    PW_F_TLS,       /* TLS handshake */
    PW_F_SEND,      /* sending the request */
    PW_F_HEAD,      /* reading the response header */
    PW_F_BODY,      /* the final header is in: status and length are known */
    PW_F_DONE       /* finished: result says how */
};

typedef struct {
    int state;
    int result;             /* PW_OK, or why it stopped */
    int32_t detail;
    int status;             /* HTTP status of the last response (0 if none) */
    uint8_t redirects;      /* redirects followed */
    int64_t length;         /* the final body's length, -1 unknown */
    uint64_t body;          /* body bytes handed out */
    pw_url_t url;           /* the URL as the host sees it (after redirects) */
    pw_url_t via;           /* where it really connects (differs only if mapped) */
    int conn;
    pw_tls_t *tls;
    uint32_t tls_rx;
    pw_http_t http;
    char req[PW_REQ_MAX];
    size_t req_len, req_off;
    uint8_t raw[1024];
    size_t raw_off, raw_len;
    uint8_t eof;
    uint32_t t_phase;       /* when the connect started */
    uint32_t t_quiet;       /* last time the server sent something */
} pw_fetch_t;

/* Starts a GET. After it, state is PW_F_CONNECT, or PW_F_DONE with
 * result PW_BAD_URL (or PW_TLS / PW_MEMORY). */
void pw_fetch_start(pw_fetch_t *f, const char *url, size_t n, uint32_t now);
/* Moves the connect, handshake, request and header along; returns state. */
int  pw_fetch_poll(pw_fetch_t *f, uint32_t now);
/* In PW_F_BODY: up to max body bytes. > 0 bytes, 0 none yet, -1 finished
 * (state is PW_F_DONE; result is PW_OK for a whole body). */
int  pw_fetch_read(pw_fetch_t *f, uint8_t *out, size_t max, uint32_t now);
/* The host is holding the body up, so the server isn't silent. */
void pw_fetch_hold(pw_fetch_t *f, uint32_t now);
/* Closes the connection; state becomes PW_F_IDLE. */
void pw_fetch_stop(pw_fetch_t *f);

#endif
