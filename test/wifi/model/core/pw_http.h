/* HTTP/1.1 client side: the request, and a response parser that takes any
 * split of the bytes (one at a time is fine). */
#ifndef PW_HTTP_H
#define PW_HTTP_H

#include <stdint.h>
#include <stddef.h>
#include "pw_url.h"

#define PW_HTTP_HEAD_MAX  (64 * 1024)   /* header bytes allowed before giving up */
#define PW_REQ_MAX        (PW_URL_MAX + PW_HOST_MAX + 160)

enum { PW_HB_LENGTH, PW_HB_CHUNKED, PW_HB_CLOSE };

typedef struct {
    /* results */
    int status;                 /* 0 until the status line is in */
    int64_t length;             /* Content-Length, -1 if none */
    uint8_t chunked;
    uint8_t has_location;
    uint8_t location_long;      /* Location was over PW_URL_MAX */
    uint8_t head_done;          /* the header is complete */
    uint8_t body_done;          /* the body is complete */
    uint8_t bad;                /* not HTTP, or a broken chunk */
    uint8_t body_mode;          /* PW_HB_* */
    char location[PW_URL_MAX + 1];
    size_t location_len;

    /* header scanner */
    uint8_t hstate;
    uint8_t which;              /* the header whose value is kept */
    char name[32];
    uint8_t name_len;
    char val[64];
    uint8_t val_len;
    char line[64];              /* the status line's start */
    uint8_t line_len;
    uint32_t head_bytes;

    /* body */
    uint64_t remaining;         /* LENGTH: bytes left; CHUNKED: of this chunk */
    uint8_t cstate;
    uint8_t chex;               /* hex digits seen in the chunk size */
} pw_http_t;

void pw_http_init(pw_http_t *h);
/* Takes header bytes; returns how many it used. Stops after the header
 * (head_done) or at an error (bad). Informational 1xx responses are skipped. */
size_t pw_http_head(pw_http_t *h, const uint8_t *p, size_t n);
/* Takes body bytes and writes the body (chunk framing removed) to out,
 * which may be the same buffer as in. Returns how many bytes of in it used;
 * *out_n is how many body bytes it wrote (never more than it used). */
size_t pw_http_body(pw_http_t *h, const uint8_t *in, size_t n, uint8_t *out, size_t *out_n);
/* The connection closed: 1 if the body is whole (close-delimited body),
 * 0 if it was cut short. */
int pw_http_eof(pw_http_t *h);

/* Writes the GET request. Returns its length, 0 if it doesn't fit. */
size_t pw_http_request(char *out, size_t outsz, const pw_url_t *u);

int pw_http_is_redirect(int status);

#endif
