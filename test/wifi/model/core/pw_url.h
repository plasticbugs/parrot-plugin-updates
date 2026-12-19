/* URLs: http and https only. */
#ifndef PW_URL_H
#define PW_URL_H

#include <stdint.h>
#include <stddef.h>

#define PW_URL_MAX   2048   /* longest URL kept (redirects carry long signed queries) */
#define PW_HOST_MAX  253

typedef struct {
    uint8_t https;
    uint16_t port;
    char host[PW_HOST_MAX + 1];
    char path[PW_URL_MAX + 1];      /* path and query, starts with '/' */
} pw_url_t;

/* 0 = ok, -1 = not a URL the adapter can fetch. Rejects user info ('@'),
 * IPv6 hosts, control characters and other schemes; drops a fragment;
 * escapes spaces and bytes over 0x7E as %XX. */
int pw_url_parse(pw_url_t *u, const char *s, size_t n);
/* The URL as text; returns its length (0 if out is too small). */
size_t pw_url_format(const pw_url_t *u, char *out, size_t outsz);
/* Resolves a Location against base: a full URL, //host/path, /path,
 * ?query or a relative path. 0 = ok, -1 = unusable. */
int pw_url_resolve(pw_url_t *out, const pw_url_t *base, const char *loc, size_t n);

#endif
