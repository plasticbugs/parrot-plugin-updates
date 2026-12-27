/* TLS 1.2 client over a platform TCP connection, on mbedTLS (2.28 on the
 * Pico, 3.x on the Mac). Built only with PW_WITH_TLS=1; without it every call
 * fails and pw_tls_missing() says why. */
#ifndef PW_TLS_H
#define PW_TLS_H

#include <stdint.h>
#include <stddef.h>

#define PW_IO_EOF  (-1)     /* closed (close_notify or the connection ended) */
#define PW_IO_ERR  (-2)     /* broke: see detail */
#define PW_TLS_ERR_NET (-0x004C) /* detail: the connection itself broke */

typedef struct pw_tls pw_tls_t;

/* Parses the built-in roots and seeds the random generator, once. 0 = ok. */
int pw_tls_init(void);
/* NULL if TLS is there, else a line saying why it isn't. */
const char *pw_tls_missing(void);
/* Adds a root from PEM text (Mac model: --ca). 0 = ok. */
int pw_tls_add_ca_pem(const char *pem, size_t len);

/* A client on connection conn (plat_tcp_*), checking the name host.
 * NULL: no memory. */
pw_tls_t *pw_tls_open(int conn, const char *host);
/* The same for a printer on the home network, whose certificate is its own:
 * the connection is encrypted, but nothing says who is at the other end. */
pw_tls_t *pw_tls_open_any(int conn, const char *host);
/* 1 = done, 0 = call again, -1 = failed: *result is PW_TLS, PW_CERT or
 * PW_MEMORY, *detail the mbedTLS code or the certificate flags. */
int pw_tls_handshake(pw_tls_t *t, int *result, int32_t *detail);
/* > 0 bytes, 0 = nothing yet, PW_IO_EOF, PW_IO_ERR. */
int pw_tls_read(pw_tls_t *t, uint8_t *buf, size_t n, int32_t *detail);
/* bytes taken (0 = not now) or PW_IO_ERR. */
int pw_tls_write(pw_tls_t *t, const uint8_t *buf, size_t n, int32_t *detail);
/* Bytes that came in from the network so far (to see a silent server). */
uint32_t pw_tls_rx_bytes(const pw_tls_t *t);
void pw_tls_close(pw_tls_t *t);

/* The adapter has no clock: certificates that ended before this time
 * (Unix seconds, the build time) are refused. Tests may change it. */
extern int64_t pw_tls_floor_time;

/* Checks a PEM chain (leaf first) as a handshake would: the built-in roots,
 * the date rule and the name. Returns the mbedTLS verify flags, 0 = good,
 * or -1 if it can't (no TLS, no PEM support, unparsable). For tests. */
int64_t pw_tls_check_chain_pem(const char *pem, size_t len, const char *host);

#endif
