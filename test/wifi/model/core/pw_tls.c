#include "pw_tls.h"
#include "pw.h"
#include "pw_plat.h"
#include "pw_certs.h"
#include <stdlib.h>
#include <string.h>

/* The build time: -DPW_BUILD_TIME=<unix seconds>, else from __DATE__. */
#ifdef PW_BUILD_TIME
int64_t pw_tls_floor_time = (int64_t)PW_BUILD_TIME;
#else
int64_t pw_tls_floor_time = 0;
#endif

static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static int64_t unix_time(int y, int mo, int d, int h, int mi, int s)
{
    return days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
}

static void floor_time_from_date(void)
{
    if (pw_tls_floor_time)
        return;
    static const char mons[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *ds = __DATE__;      /* "Dec 19 2026" */
    int mo = 1;
    for (int i = 0; i < 12; i++)
        if (memcmp(ds, mons + 3 * i, 3) == 0)
            mo = i + 1;
    int d = atoi(ds + 4);
    int y = atoi(ds + 7);
    pw_tls_floor_time = unix_time(y, mo, d, 0, 0, 0);
}

#if PW_WITH_TLS

#include "mbedtls/version.h"
#include "mbedtls/ssl.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/bignum.h"
#include "mbedtls/ecp.h"
#include "mbedtls/pk.h"
#if MBEDTLS_VERSION_NUMBER >= 0x03000000 && defined(MBEDTLS_PSA_CRYPTO_C)
#include "psa/crypto.h"
#endif

#define PW_ERR_NET PW_TLS_ERR_NET  /* a broken connection, given to mbedTLS */

struct pw_tls {
    mbedtls_ssl_context ssl;
    int conn;
    uint32_t rx;
    int any;                /* pw_tls_open_any() */
};

static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static mbedtls_x509_crt g_roots;
static mbedtls_ssl_config g_conf, g_conf_any;
static int g_ready;

static const int g_ciphers[] = {
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
    MBEDTLS_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
    0
};

#if MBEDTLS_VERSION_NUMBER >= 0x03020000
static const uint16_t g_groups[] = {
    MBEDTLS_SSL_IANA_TLS_GROUP_X25519,
    MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1,
    MBEDTLS_SSL_IANA_TLS_GROUP_SECP384R1,
    MBEDTLS_SSL_IANA_TLS_GROUP_NONE
};
#else
static const mbedtls_ecp_group_id g_curves[] = {
    MBEDTLS_ECP_DP_CURVE25519,
    MBEDTLS_ECP_DP_SECP256R1,
    MBEDTLS_ECP_DP_SECP384R1,
    MBEDTLS_ECP_DP_NONE
};
#endif

static int64_t x509_unix(const mbedtls_x509_time *t)
{
    return unix_time(t->year, t->mon, t->day, t->hour, t->min, t->sec);
}

/* The date rule. mbedTLS sets EXPIRED and FUTURE from its own clock (the
 * Mac has one, the Pico doesn't); throw those away and refuse only a
 * certificate that ended before the adapter was built. */
static int verify_cb(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
    (void)ctx;
    (void)depth;
    *flags &= ~(uint32_t)(MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE);
    if (x509_unix(&crt->valid_to) < pw_tls_floor_time)
        *flags |= MBEDTLS_X509_BADCERT_EXPIRED;
    return 0;
}

const char *pw_tls_missing(void)
{
    return NULL;
}

static int config(mbedtls_ssl_config *c)
{
    mbedtls_ssl_config_init(c);
    int r = mbedtls_ssl_config_defaults(c, MBEDTLS_SSL_IS_CLIENT,
                                        MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (r)
        return r;
#if MBEDTLS_VERSION_NUMBER >= 0x03020000
    mbedtls_ssl_conf_min_tls_version(c, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(c, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_groups(c, g_groups);
#else
    mbedtls_ssl_conf_min_version(c, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
    mbedtls_ssl_conf_max_version(c, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
    mbedtls_ssl_conf_curves(c, g_curves);
#endif
    mbedtls_ssl_conf_ciphersuites(c, g_ciphers);
    mbedtls_ssl_conf_rng(c, mbedtls_ctr_drbg_random, &g_drbg);
    return 0;
}

int pw_tls_init(void)
{
    if (g_ready)
        return 0;
    floor_time_from_date();
#if MBEDTLS_VERSION_NUMBER >= 0x03000000 && defined(MBEDTLS_PSA_CRYPTO_C)
    if (psa_crypto_init() != PSA_SUCCESS)
        return -1;
#endif
    mbedtls_entropy_init(&g_entropy);
    mbedtls_ctr_drbg_init(&g_drbg);
    mbedtls_x509_crt_init(&g_roots);
    static const unsigned char pers[] = "parrot-wifi";
    int r = mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy, pers, sizeof pers - 1);
    if (r)
        return r;
    for (unsigned i = 0; i < pw_certs_count; i++) {
        r = mbedtls_x509_crt_parse_der(&g_roots, pw_certs[i].der, pw_certs[i].len);
        if (r) {
            char line[96];
            strcpy(line, "tls: a built-in root didn't parse: ");
            strncat(line, pw_certs[i].name, sizeof line - strlen(line) - 1);
            plat_log(line);
        }
    }
    r = config(&g_conf);
    if (!r)
        r = config(&g_conf_any);
    if (r)
        return r;
    mbedtls_ssl_conf_authmode(&g_conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&g_conf, &g_roots, NULL);
    mbedtls_ssl_conf_verify(&g_conf, verify_cb, NULL);
    mbedtls_ssl_conf_authmode(&g_conf_any, MBEDTLS_SSL_VERIFY_NONE);
    g_ready = 1;
    return 0;
}

int pw_tls_add_ca_pem(const char *pem, size_t len)
{
#if defined(MBEDTLS_PEM_PARSE_C)
    if (pw_tls_init())
        return -1;
    char *z = malloc(len + 1);
    if (!z)
        return -1;
    memcpy(z, pem, len);
    z[len] = 0;
    int r = mbedtls_x509_crt_parse(&g_roots, (const unsigned char *)z, len + 1);
    free(z);
    return r ? -1 : 0;
#else
    (void)pem;
    (void)len;
    return -1;
#endif
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    pw_tls_t *t = ctx;
    int n = plat_tcp_write(t->conn, buf, len > 16384 ? 16384 : (int)len);
    if (n < 0)
        return PW_ERR_NET;
    if (n == 0)
        return MBEDTLS_ERR_SSL_WANT_WRITE;
    return n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    pw_tls_t *t = ctx;
    int n = plat_tcp_read(t->conn, buf, len > 16384 ? 16384 : (int)len);
    if (n > 0) {
        t->rx += (uint32_t)n;
        return n;
    }
    if (n == 0)
        return MBEDTLS_ERR_SSL_WANT_READ;
    if (n == PLAT_EOF)
        return 0;               /* mbedTLS: the connection ended */
    return PW_ERR_NET;
}

static pw_tls_t *open_with(const mbedtls_ssl_config *c, int conn, const char *host)
{
    if (pw_tls_init())
        return NULL;
    pw_tls_t *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    t->conn = conn;
    t->any = c == &g_conf_any;
    mbedtls_ssl_init(&t->ssl);
    if (mbedtls_ssl_setup(&t->ssl, c) || mbedtls_ssl_set_hostname(&t->ssl, host)) {
        mbedtls_ssl_free(&t->ssl);
        free(t);
        return NULL;
    }
    mbedtls_ssl_set_bio(&t->ssl, t, bio_send, bio_recv, NULL);
    return t;
}

pw_tls_t *pw_tls_open(int conn, const char *host) { return open_with(&g_conf, conn, host); }
pw_tls_t *pw_tls_open_any(int conn, const char *host) { return open_with(&g_conf_any, conn, host); }

static int is_memory_error(int r)
{
    return r == MBEDTLS_ERR_SSL_ALLOC_FAILED || r == MBEDTLS_ERR_X509_ALLOC_FAILED ||
           r == MBEDTLS_ERR_MPI_ALLOC_FAILED || r == MBEDTLS_ERR_ECP_ALLOC_FAILED ||
           r == MBEDTLS_ERR_PK_ALLOC_FAILED;
}

int pw_tls_handshake(pw_tls_t *t, int *result, int32_t *detail)
{
    int r = mbedtls_ssl_handshake(&t->ssl);
    if (r == 0)
        return 1;
    if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
        return 0;
    uint32_t flags = mbedtls_ssl_get_verify_result(&t->ssl);
    if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED || (!t->any && flags != 0 && flags != (uint32_t)-1)) {
        *result = PW_CERT;
        *detail = (int32_t)flags;
    } else if (is_memory_error(r)) {
        *result = PW_MEMORY;
        *detail = r;
    } else {
        *result = PW_TLS;
        *detail = r;
    }
    return -1;
}

int pw_tls_read(pw_tls_t *t, uint8_t *buf, size_t n, int32_t *detail)
{
    int r = mbedtls_ssl_read(&t->ssl, buf, n);
    if (r > 0)
        return r;
    if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
        return 0;
#if defined(MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
    if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
        return 0;
#endif
    if (r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == MBEDTLS_ERR_SSL_CONN_EOF)
        return PW_IO_EOF;
    *detail = r;
    return PW_IO_ERR;
}

int pw_tls_write(pw_tls_t *t, const uint8_t *buf, size_t n, int32_t *detail)
{
    int r = mbedtls_ssl_write(&t->ssl, buf, n);
    if (r >= 0)
        return r;
    if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
        return 0;
    *detail = r;
    return PW_IO_ERR;
}

uint32_t pw_tls_rx_bytes(const pw_tls_t *t)
{
    return t->rx;
}

void pw_tls_close(pw_tls_t *t)
{
    if (!t)
        return;
    mbedtls_ssl_free(&t->ssl);
    free(t);
}

int64_t pw_tls_check_chain_pem(const char *pem, size_t len, const char *host)
{
#if defined(MBEDTLS_PEM_PARSE_C)
    if (pw_tls_init())
        return -1;
    mbedtls_x509_crt chain;
    mbedtls_x509_crt_init(&chain);
    char *z = malloc(len + 1);
    if (!z)
        return -1;
    memcpy(z, pem, len);
    z[len] = 0;
    int r = mbedtls_x509_crt_parse(&chain, (const unsigned char *)z, len + 1);
    free(z);
    if (r) {
        mbedtls_x509_crt_free(&chain);
        return -1;
    }
    uint32_t flags = 0;
    mbedtls_x509_crt_verify_with_profile(&chain, &g_roots, NULL, &mbedtls_x509_crt_profile_default,
                                         host, &flags, verify_cb, NULL);
    mbedtls_x509_crt_free(&chain);
    return (int64_t)flags;
#else
    (void)pem;
    (void)len;
    (void)host;
    return -1;
#endif
}

#else /* no TLS */

struct pw_tls {
    int unused;
};

const char *pw_tls_missing(void)
{
    return "built without mbedTLS, so no https";
}

int pw_tls_init(void)
{
    floor_time_from_date();
    return 0;
}

int pw_tls_add_ca_pem(const char *pem, size_t len)
{
    (void)pem;
    (void)len;
    return -1;
}

pw_tls_t *pw_tls_open(int conn, const char *host)
{
    (void)conn;
    (void)host;
    return NULL;
}

pw_tls_t *pw_tls_open_any(int conn, const char *host)
{
    return pw_tls_open(conn, host);
}

int pw_tls_handshake(pw_tls_t *t, int *result, int32_t *detail)
{
    (void)t;
    *result = PW_TLS;
    *detail = 0;
    return -1;
}

int pw_tls_read(pw_tls_t *t, uint8_t *buf, size_t n, int32_t *detail)
{
    (void)t;
    (void)buf;
    (void)n;
    *detail = 0;
    return PW_IO_ERR;
}

int pw_tls_write(pw_tls_t *t, const uint8_t *buf, size_t n, int32_t *detail)
{
    (void)t;
    (void)buf;
    (void)n;
    *detail = 0;
    return PW_IO_ERR;
}

uint32_t pw_tls_rx_bytes(const pw_tls_t *t)
{
    (void)t;
    return 0;
}

void pw_tls_close(pw_tls_t *t)
{
    (void)t;
}

int64_t pw_tls_check_chain_pem(const char *pem, size_t len, const char *host)
{
    (void)pem;
    (void)len;
    (void)host;
    return -1;
}

#endif
