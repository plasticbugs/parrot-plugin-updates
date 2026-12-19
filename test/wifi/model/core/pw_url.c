#include "pw_url.h"
#include <string.h>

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

static int host_char(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_';
}

/* Appends the path bytes, escaping what can't go in a request line. */
static int put_path(char *out, size_t *len, const char *s, size_t n)
{
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7F)
            return -1;
        if (c == ' ' || c > 0x7E) {
            if (*len + 3 > PW_URL_MAX)
                return -1;
            out[(*len)++] = '%';
            out[(*len)++] = hex[c >> 4];
            out[(*len)++] = hex[c & 15];
        } else {
            if (*len + 1 > PW_URL_MAX)
                return -1;
            out[(*len)++] = (char)c;
        }
    }
    out[*len] = 0;
    return 0;
}

int pw_url_parse(pw_url_t *u, const char *s, size_t n)
{
    size_t i;
    memset(u, 0, sizeof *u);
    if (prefix_ci(s, n, "https://")) {
        u->https = 1;
        u->port = 443;
        i = 8;
    } else if (prefix_ci(s, n, "http://")) {
        u->port = 80;
        i = 7;
    } else {
        return -1;
    }
    /* the authority runs to the first / ? or # */
    size_t a = i;
    while (i < n && s[i] != '/' && s[i] != '?' && s[i] != '#') {
        if (s[i] == '@' || s[i] == '[')
            return -1;
        i++;
    }
    size_t aend = i;
    size_t hend = a;
    while (hend < aend && s[hend] != ':')
        hend++;
    if (hend == a || hend - a > PW_HOST_MAX)
        return -1;
    for (size_t k = a; k < hend; k++) {
        int c = lower((unsigned char)s[k]);
        if (!host_char(c))
            return -1;
        u->host[k - a] = (char)c;
    }
    u->host[hend - a] = 0;
    if (hend < aend) {          /* a port */
        size_t k = hend + 1;
        if (k < aend) {
            uint32_t port = 0;
            for (; k < aend; k++) {
                if (s[k] < '0' || s[k] > '9')
                    return -1;
                port = port * 10 + (uint32_t)(s[k] - '0');
                if (port > 65535)
                    return -1;
            }
            if (port == 0)
                return -1;
            u->port = (uint16_t)port;
        }
    }
    /* the path and query, up to a fragment */
    size_t pend = i;
    while (pend < n && s[pend] != '#')
        pend++;
    size_t len = 0;
    if (i == pend || s[i] != '/')
        u->path[len++] = '/';
    u->path[len] = 0;
    if (put_path(u->path, &len, s + i, pend - i))
        return -1;
    return 0;
}

/* "scheme://host[:port]" */
static size_t format_origin(const pw_url_t *u, char *out)
{
    const char *scheme = u->https ? "https://" : "http://";
    size_t k = strlen(scheme);
    memcpy(out, scheme, k);
    size_t h = strlen(u->host);
    memcpy(out + k, u->host, h);
    k += h;
    if (u->port != (u->https ? 443 : 80)) {
        char d[6];
        int nd = 0;
        unsigned p = u->port;
        do {
            d[nd++] = (char)('0' + p % 10);
            p /= 10;
        } while (p);
        out[k++] = ':';
        while (nd)
            out[k++] = d[--nd];
    }
    out[k] = 0;
    return k;
}

size_t pw_url_format(const pw_url_t *u, char *out, size_t outsz)
{
    char origin[PW_HOST_MAX + 16];
    size_t k = format_origin(u, origin);
    size_t p = strlen(u->path);
    if (k + p + 1 > outsz)
        return 0;
    memcpy(out, origin, k);
    memcpy(out + k, u->path, p + 1);
    return k + p;
}

int pw_url_resolve(pw_url_t *out, const pw_url_t *base, const char *loc, size_t n)
{
    /* trim spaces */
    while (n && (*loc == ' ' || *loc == '\t')) {
        loc++;
        n--;
    }
    while (n && (loc[n - 1] == ' ' || loc[n - 1] == '\t' || loc[n - 1] == '\r'))
        n--;
    if (n == 0)
        return -1;
    if (prefix_ci(loc, n, "http://") || prefix_ci(loc, n, "https://"))
        return pw_url_parse(out, loc, n);
    /* some other scheme ("ftp:", "mailto:") is unusable */
    for (size_t i = 0; i < n; i++) {
        char c = loc[i];
        if (c == ':')
            return -1;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'))
            break;
    }

    /* static: too big for a small stack (out may not alias base) */
    static char buf[PW_URL_MAX + PW_HOST_MAX + 32];
    size_t k;
    if (n >= 2 && loc[0] == '/' && loc[1] == '/') {
        const char *sch = base->https ? "https:" : "http:";
        k = strlen(sch);
        if (k + n > sizeof buf)
            return -1;
        memcpy(buf, sch, k);
        memcpy(buf + k, loc, n);
        return pw_url_parse(out, buf, k + n);
    }
    size_t plen = 0;
    if (loc[0] != '/') {
        /* relative: the base path up to its last '/' (before a query),
         * or all of the path for a bare ?query */
        size_t q = 0;
        while (base->path[q] && base->path[q] != '?')
            q++;
        plen = q;
        if (loc[0] != '?')
            while (plen > 0 && base->path[plen - 1] != '/')
                plen--;
    }
    k = format_origin(base, buf);
    if (k + plen + n > sizeof buf)
        return -1;
    memmove(buf + k, base->path, plen);
    memcpy(buf + k + plen, loc, n);
    return pw_url_parse(out, buf, k + plen + n);
}
