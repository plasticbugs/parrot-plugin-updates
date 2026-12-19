/* The root certificates built into the adapter (core/pw_certs.c, made by
 * tools/mkcerts.py from the .pem files in certs/). */
#ifndef PW_CERTS_H
#define PW_CERTS_H

#include <stddef.h>

typedef struct {
    const char *name;
    const unsigned char *der;
    size_t len;
} pw_cert_t;

extern const pw_cert_t pw_certs[];
extern const unsigned pw_certs_count;

#endif
